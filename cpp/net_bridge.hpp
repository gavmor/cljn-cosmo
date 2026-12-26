// Thin HTTP/HTTPS networking surface for jank apps (opt-in :net/http capability).
// The jank side includes this header via (:include "net_bridge.hpp") and calls
// cpp/net.start, cpp/net.poll, etc. All TLS (mbedTLS), HTTP/1.1 (cpp-httplib),
// URL parsing (ada-url), gzip inflation (miniz), and socket details stay private
// inside cpp/net_bridge.cpp; generated jank C++ never sees those headers.
//
// Threading & GC safety: each request runs on a detached pure-C++ thread that
// allocates only standard C++ heap objects (never Boehm GC or OpenGL/sokol).
// Calling release(handle) is safe at any lifecycle state (including in-flight).
#pragma once

#include <cstdint>
#include <string>

namespace net
{

// Poll status codes:
//    0 = pending
//    1 = complete (HTTP response received)
//   -1 = transport / TLS / URL / timeout / size-limit error
//   -2 = canceled
//   -3 = invalid handle

// Non-blocking HTTP/HTTPS request. Returns opaque handle > 0.
// headers_raw: newline-separated "Key: Value" lines (empty if none).
// timeout_ms: <= 0 defaults to 15000 ms.
int64_t start(std::string const &method,
              std::string const &url,
              std::string const &headers_raw,
              std::string const &body,
              int timeout_ms);

int poll(int64_t handle);
int http_status(int64_t handle);
std::string response_headers(int64_t handle);
std::string response_body(int64_t handle);
std::string error_message(int64_t handle);
void cancel(int64_t handle);
void release(int64_t handle);

// Portable millisecond sleep for :console polling loops (never call in draw-frame!).
void sleep_ms(int ms);

} // namespace net

// Real forwarding namespace so AOT-compiled `kit.net` (`namespace kit::net`)
// emits `net_bridge::*` instead of canonical `net::*`, which C++ would resolve
// to `kit::net::*`.
namespace net_bridge {
inline int64_t start(std::string const &method,
                     std::string const &url,
                     std::string const &headers_raw,
                     std::string const &body,
                     int timeout_ms) {
  return ::net::start(method, url, headers_raw, body, timeout_ms);
}
inline int poll(int64_t handle) { return ::net::poll(handle); }
inline int http_status(int64_t handle) { return ::net::http_status(handle); }
inline std::string response_headers(int64_t handle) { return ::net::response_headers(handle); }
inline std::string response_body(int64_t handle) { return ::net::response_body(handle); }
inline std::string error_message(int64_t handle) { return ::net::error_message(handle); }
inline void cancel(int64_t handle) { ::net::cancel(handle); }
inline void release(int64_t handle) { ::net::release(handle); }
inline void sleep_ms(int ms) { ::net::sleep_ms(ms); }
} // namespace net_bridge
