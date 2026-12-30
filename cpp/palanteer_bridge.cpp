// Palanteer instrumentation bridge implementation (sole TU including palanteer.h).
//
// Runtime configuration via environment variables:
//   KIT_PALANTEER_DISABLE=1       - disable collection (PL_MODE_INACTIVE)
//   KIT_PALANTEER_FILE=<path>     - record offline to a .pltraw file
//   KIT_PALANTEER_HOST=<host>     - TCP server host (default: 127.0.0.1)
//   KIT_PALANTEER_PORT=<port>     - TCP server port (default: 59059)
//   KIT_PALANTEER_TIMEOUT_MS=<ms> - TCP connect timeout (default: 2000)
//   KIT_PALANTEER_APP=<name>      - override app name shown in Palanteer
//   KIT_PALANTEER_BUILD=<name>    - override build name shown in Palanteer

#define USE_PL 1
#define PL_IMPLEMENTATION 1
// Boehm GC owns jank heap allocations; avoid conflicting global new/delete
// overrides across Cosmopolitan libc++ and static runtime objects.
#define PL_IMPL_OVERLOAD_NEW_DELETE 0
// Kernel ftrace context switches require root on Linux and are Linux-only;
// keep APE binaries portable across Linux/macOS/Windows.
#define PL_IMPL_CONTEXT_SWITCH 0
#define PL_IMPL_STACKTRACE 0
// Catching signals interferes with APE crash diagnostics unless desired.
#define PL_IMPL_CATCH_SIGNALS 0
#define PL_IMPL_COLLECTION_BUFFER_BYTE_QTY (8 * 1024 * 1024)
#define PL_IMPL_MAX_EXPECTED_STRING_QTY 8192

#include "palanteer.h"
#include "palanteer_bridge.hpp"

#ifdef KIT_PALANTEER_HAS_GC
#include <gc/gc.h>
#endif

#include <atomic>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>

namespace pal
{
namespace
{

std::atomic<bool> g_started{false};
#ifdef KIT_PALANTEER_HAS_GC
std::uint64_t g_prev_gc_total_bytes = 0;
#endif

plString_t intern_string(char const *raw)
{
  char const *s = (raw && raw[0] != '\0') ? raw : "<unnamed>";
  static std::mutex mu;
  static std::unordered_map<std::string, plString_t> pool;
  std::lock_guard<std::mutex> lock(mu);
  auto it = pool.find(s);
  if (it != pool.end())
    return it->second;
  auto [ins, _] = pool.emplace(std::string(s), plString_t(nullptr, 0));
  char const *stable = ins->first.c_str();
  plPriv::hashStr_t h = plPriv::fnv1a_(stable, PL_FNV_HASH_OFFSET_);
  if (h == 0)
    h = 1;
  ins->second = plString_t(stable, h);
  return ins->second;
}

} // namespace

void init_from_env(char const *app_name, char const *build_name)
{
  if (g_started.exchange(true))
    return;

  if (char const *dis = std::getenv("KIT_PALANTEER_DISABLE"))
  {
    if (dis[0] != '\0' && std::strcmp(dis, "0") != 0)
    {
      plInitAndStart(app_name ? app_name : "cljn-cosmo", PL_MODE_INACTIVE, build_name);
      return;
    }
  }

  char const *app = app_name ? app_name : "cljn-cosmo";
  if (char const *env_app = std::getenv("KIT_PALANTEER_APP"))
    if (env_app[0] != '\0')
      app = env_app;

  char const *build = build_name ? build_name : "cljn-cosmo";
  if (char const *env_build = std::getenv("KIT_PALANTEER_BUILD"))
    if (env_build[0] != '\0')
      build = env_build;

  // Keep CLI stdout/stderr clean: record all levels in Palanteer,
  // only echo errors on console.
  plSetLogLevelRecord(PL_LOG_LEVEL_ALL);
  plSetLogLevelConsole(PL_LOG_LEVEL_ERROR);

  if (char const *file = std::getenv("KIT_PALANTEER_FILE"))
  {
    if (file[0] != '\0')
    {
      plSetFilename(file);
      plInitAndStart(app, PL_MODE_STORE_IN_FILE, build);
      plDeclareThread("Main");
      return;
    }
  }

  char const *host = "127.0.0.1";
  if (char const *env_host = std::getenv("KIT_PALANTEER_HOST"))
    if (env_host[0] != '\0')
      host = env_host;

  int port = 59059;
  if (char const *env_port = std::getenv("KIT_PALANTEER_PORT"))
    if (env_port[0] != '\0')
      port = std::atoi(env_port);

  int timeout_ms = 2000;
  if (char const *env_to = std::getenv("KIT_PALANTEER_TIMEOUT_MS"))
    if (env_to[0] != '\0')
      timeout_ms = std::atoi(env_to);

  plSetServer(host, port);
  plInitAndStart(app, PL_MODE_CONNECTED, build, timeout_ms);
  plDeclareThread("Main");
}

void shutdown()
{
  if (!g_started.exchange(false))
    return;
  plStopAndUninit();
}

bool enabled()
{
  return plIsEnabled() != 0;
}

void declare_thread(char const *name)
{
  if (!plIsEnabled())
    return;
  plDeclareThreadDyn("%s", name ? name : "Worker");
}

void begin_scope(char const *name)
{
  if (!plIsEnabled())
    return;
  plString_t ps = intern_string(name);
  plPriv::eventLogRawDynName(PL_STRINGHASH("cljn-cosmo"), "cljn-cosmo", ps, 0,
                             false, PL_FLAG_SCOPE_BEGIN | PL_FLAG_TYPE_DATA_TIMESTAMP,
                             PL_GET_CLOCK_TICK_FUNC());
}

void end_scope(char const *name)
{
  if (!plIsEnabled())
    return;
  plString_t ps = intern_string(name);
  plPriv::eventLogRawDynName(PL_STRINGHASH("cljn-cosmo"), "cljn-cosmo", ps, 0,
                             false, PL_FLAG_SCOPE_END | PL_FLAG_TYPE_DATA_TIMESTAMP,
                             PL_GET_CLOCK_TICK_FUNC());
}

void begin_scope_str(std::string const &name)
{
  begin_scope(name.c_str());
}

void end_scope_str(std::string const &name)
{
  end_scope(name.c_str());
}

void data_double(char const *name, double value)
{
  if (!plIsEnabled())
    return;
  plString_t ps = intern_string(name);
  plPriv::eventLogData(PL_STRINGHASH("cljn-cosmo"), ps.hash, "cljn-cosmo",
                       ps.value, 0, false, value);
}

void data_double_str(std::string const &name, double value)
{
  data_double(name.c_str(), value);
}

void data_i64(char const *name, std::int64_t value)
{
  if (!plIsEnabled())
    return;
  plString_t ps = intern_string(name);
  plPriv::eventLogData(PL_STRINGHASH("cljn-cosmo"), ps.hash, "cljn-cosmo",
                       ps.value, 0, false, value);
}

void data_i64_str(std::string const &name, std::int64_t value)
{
  data_i64(name.c_str(), value);
}

void log_info(char const *category, char const *message)
{
  if (!plIsEnabled())
    return;
  plString_t cat = intern_string(category ? category : "app");
  plPriv::eventLogLog(PL_STRINGHASH("%s"), cat.hash, "%s", cat.value,
                      PL_LOG_LEVEL_INFO, message ? message : "");
}

void log_info_str(std::string const &category, std::string const &message)
{
  log_info(category.c_str(), message.c_str());
}

void marker(char const *category, char const *message)
{
  if (!plIsEnabled())
    return;
  plString_t cat = intern_string(category ? category : "marker");
  plPriv::eventLogLog(PL_STRINGHASH("%s"), cat.hash, "%s", cat.value,
                      PL_LOG_LEVEL_WARN, message ? message : "");
}

void marker_str(std::string const &category, std::string const &message)
{
  marker(category.c_str(), message.c_str());
}

void record_gc_stats()
{
  if (!plIsEnabled())
    return;
#ifdef KIT_PALANTEER_HAS_GC
  std::size_t const heap_bytes = GC_get_heap_size();
  std::size_t const free_bytes = GC_get_free_bytes();
  std::uint64_t const total_bytes = static_cast<std::uint64_t>(GC_get_total_bytes());
  std::int64_t const gc_no = static_cast<std::int64_t>(GC_get_gc_no());
  double const heap_kb = static_cast<double>(heap_bytes) / 1024.0;
  double const live_kb = static_cast<double>(heap_bytes > free_bytes ? heap_bytes - free_bytes : 0) / 1024.0;
  std::uint64_t const delta_bytes =
      (g_prev_gc_total_bytes > 0 && total_bytes >= g_prev_gc_total_bytes)
          ? (total_bytes - g_prev_gc_total_bytes)
          : 0;
  g_prev_gc_total_bytes = total_bytes;
  double const alloc_delta_kb = static_cast<double>(delta_bytes) / 1024.0;

  plData("gc_heap##KB", heap_kb);
  plData("gc_live##KB", live_kb);
  plData("gc_alloc_delta##KB", alloc_delta_kb);
  plData("gc_collections##count", gc_no);
#endif
}

} // namespace prof
