// Thin Palanteer instrumentation bridge for cljn-cosmo (C++ and jank).
//
// Just like plot_bridge.hpp hides ImGui types from generated jank C++,
// this header never includes palanteer.h: palanteer_bridge.cpp is the
// sole TU that defines PL_IMPLEMENTATION and compiles palanteer.h.
//
// When KIT_PALANTEER is NOT defined (default builds and host jank JIT
// tests), every function below is an inline no-op with zero overhead and
// no external symbol dependencies. When KIT_PALANTEER IS defined (via
// :diag/palanteer capability or KIT_PALANTEER=1 at build time), calls
// forward into Palanteer's nanosecond lock-free collector.
#pragma once

#include <cstdint>
#include <string>

namespace pal
{
#ifdef KIT_PALANTEER
void init_from_env(char const *app_name, char const *build_name = nullptr);
void shutdown();
bool enabled();
void declare_thread(char const *name);
void begin_scope(char const *name);
void end_scope(char const *name);
void begin_scope_str(std::string const &name);
void end_scope_str(std::string const &name);
void data_double(char const *name, double value);
void data_double_str(std::string const &name, double value);
void data_i64(char const *name, std::int64_t value);
void data_i64_str(std::string const &name, std::int64_t value);
void log_info(char const *category, char const *message);
void log_info_str(std::string const &category, std::string const &message);
void marker(char const *category, char const *message);
void marker_str(std::string const &category, std::string const &message);
void record_gc_stats();
#else
inline void init_from_env(char const *, char const * = nullptr) {}
inline void shutdown() {}
inline bool enabled() { return false; }
inline void declare_thread(char const *) {}
inline void begin_scope(char const *) {}
inline void end_scope(char const *) {}
inline void begin_scope_str(std::string const &) {}
inline void end_scope_str(std::string const &) {}
inline void data_double(char const *, double) {}
inline void data_double_str(std::string const &, double) {}
inline void data_i64(char const *, std::int64_t) {}
inline void data_i64_str(std::string const &, std::int64_t) {}
inline void log_info(char const *, char const *) {}
inline void log_info_str(std::string const &, std::string const &) {}
inline void marker(char const *, char const *) {}
inline void marker_str(std::string const &, std::string const &) {}
inline void record_gc_stats() {}
#endif

struct Scope
{
  char const *name;
  explicit Scope(char const *n) : name(n) { begin_scope(n); }
  ~Scope() { end_scope(name); }
  Scope(Scope const &) = delete;
  Scope &operator=(Scope const &) = delete;
};

} // namespace pal
