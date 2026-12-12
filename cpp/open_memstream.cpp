// open_memstream(3) for Cosmopolitan, which does not provide it (nor
// fopencookie/funopen). jank's clojure.core with-out-str expands to
// open_memstream on non-Windows hosts at macroexpansion time, so the
// generated C++ references it; app code using with-out-str does too.
//
// Implementation: a tmpfile() plus a registry. POSIX semantics update
// *buf/*size on fflush and fclose, which are libc calls, so the link
// wraps them (-Wl,--wrap=fflush,--wrap=fclose in build-app.sh) and the
// wrappers below materialise the buffer from the tmpfile. The buffer
// is malloc'd separately and survives fclose, as POSIX requires.
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <unordered_map>

extern "C" int __real_fflush(FILE* f);
extern "C" int __real_fclose(FILE* f);

namespace {
struct MemStream {
  char** buf;
  size_t* size;
};
std::mutex& registry_mutex() {
  static std::mutex m;
  return m;
}
std::unordered_map<FILE*, MemStream>& registry() {
  static std::unordered_map<FILE*, MemStream> r;
  return r;
}
// Caller holds registry_mutex. Reads the tmpfile back into *buf.
void materialise(FILE* f, MemStream const& ms) {
  long pos = ftell(f);
  if (pos < 0) {
    pos = 0;
  }
  char* next = static_cast<char*>(realloc(*ms.buf, pos + 1));
  if (!next) {
    return;
  }
  *ms.buf = next;
  fseek(f, 0, SEEK_SET);
  size_t got = pos > 0 ? fread(next, 1, pos, f) : 0;
  next[got] = '\0';
  *ms.size = got;
  fseek(f, pos, SEEK_SET);
}
} // namespace

extern "C" FILE* open_memstream(char** buf, size_t* size) {
  FILE* f = tmpfile();
  if (!f) {
    return nullptr;
  }
  *buf = static_cast<char*>(malloc(1));
  if (*buf) {
    (*buf)[0] = '\0';
  }
  *size = 0;
  std::lock_guard<std::mutex> lock(registry_mutex());
  registry()[f] = MemStream{buf, size};
  return f;
}

extern "C" int __wrap_fflush(FILE* f) {
  int ret = __real_fflush(f);
  if (f) {
    std::lock_guard<std::mutex> lock(registry_mutex());
    auto it = registry().find(f);
    if (it != registry().end()) {
      materialise(f, it->second);
    }
  }
  return ret;
}

extern "C" int __wrap_fclose(FILE* f) {
  if (f) {
    std::lock_guard<std::mutex> lock(registry_mutex());
    auto it = registry().find(f);
    if (it != registry().end()) {
      __real_fflush(f);
      materialise(f, it->second);
      registry().erase(it);
    }
  }
  return __real_fclose(f);
}
