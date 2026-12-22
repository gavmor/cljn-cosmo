// Opt-in :net/http implementation: cpp-httplib + mbedTLS 3.6 + ada-url + miniz gunzip.
// Private gray area: no raw pointers, sockets, or third-party types escape to jank.
#define CPPHTTPLIB_MBEDTLS_SUPPORT
#include "net_bridge.hpp"

#include "ada.h"
#include "httplib.h"

#define MINIZ_HEADER_FILE_ONLY
#include "miniz.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>

namespace net
{
namespace
{

constexpr size_t kMaxBodyBytes = 32ULL << 20; // 32 MiB cap (raw and gunzipped)

struct Slot
{
  std::atomic<int> status{ 0 }; // 0=pending, 1=complete, -1=error, -2=canceled
  std::atomic<bool> canceled{ false };
  int http_code{ 0 };
  std::string resp_headers;
  std::string resp_body;
  std::string err_msg;
};

std::mutex g_mu;
std::unordered_map<int64_t, std::shared_ptr<Slot>> g_slots;
int64_t g_next_id = 1;
std::once_flag g_sig_once;

void init_signals()
{
#ifdef SIGPIPE
  std::call_once(g_sig_once, [] { std::signal(SIGPIPE, SIG_IGN); });
#endif
}

std::shared_ptr<Slot> get_slot(int64_t id)
{
  std::lock_guard<std::mutex> lk(g_mu);
  auto it = g_slots.find(id);
  return it == g_slots.end() ? nullptr : it->second;
}

int64_t insert_slot(std::shared_ptr<Slot> s)
{
  std::lock_guard<std::mutex> lk(g_mu);
  int64_t const id = g_next_id++;
  g_slots.emplace(id, std::move(s));
  return id;
}

bool ascii_iequals(std::string const &a, char const *b)
{
  size_t const n = std::strlen(b);
  if (a.size() != n) return false;
  for (size_t i = 0; i < n; ++i)
  {
    if (std::tolower(static_cast<unsigned char>(a[i]))
        != std::tolower(static_cast<unsigned char>(b[i])))
      return false;
  }
  return true;
}

// RFC 1952 gzip decompression over miniz's streaming tinfl_decompress (already
// compiled in libjank-static-runtime.a via third-party/zip/src/zip.c).
// Enforces kMaxBodyBytes during inflation to guard against gzip bombs.
bool gunzip_buffer(std::string const &gz, std::string &out, std::string &err)
{
  auto const *p = reinterpret_cast<unsigned char const *>(gz.data());
  size_t const n = gz.size();
  if (n < 18 || p[0] != 0x1f || p[1] != 0x8b || p[2] != 8)
  {
    err = "Invalid gzip header";
    return false;
  }
  unsigned char const flg = p[3];
  size_t pos = 10;
  if (flg & 0x04) // FEXTRA
  {
    if (pos + 2 > n) { err = "Truncated gzip FEXTRA"; return false; }
    size_t const xlen = static_cast<size_t>(p[pos]) | (static_cast<size_t>(p[pos + 1]) << 8);
    pos += 2 + xlen;
  }
  if (flg & 0x08) // FNAME
  {
    while (pos < n && p[pos] != 0) ++pos;
    if (pos >= n) { err = "Truncated gzip FNAME"; return false; }
    ++pos;
  }
  if (flg & 0x10) // FCOMMENT
  {
    while (pos < n && p[pos] != 0) ++pos;
    if (pos >= n) { err = "Truncated gzip FCOMMENT"; return false; }
    ++pos;
  }
  if (flg & 0x02) // FHCRC
  {
    pos += 2;
  }
  if (pos + 8 > n)
  {
    err = "Truncated gzip payload";
    return false;
  }

  size_t const comp_len = n - pos - 8;
  unsigned char const *comp = p + pos;
  unsigned char const *trailer = p + n - 8;
  uint32_t const expected_crc = static_cast<uint32_t>(trailer[0])
      | (static_cast<uint32_t>(trailer[1]) << 8)
      | (static_cast<uint32_t>(trailer[2]) << 16)
      | (static_cast<uint32_t>(trailer[3]) << 24);
  uint32_t const expected_isize = static_cast<uint32_t>(trailer[4])
      | (static_cast<uint32_t>(trailer[5]) << 8)
      | (static_cast<uint32_t>(trailer[6]) << 16)
      | (static_cast<uint32_t>(trailer[7]) << 24);

  auto decomp = std::make_unique<tinfl_decompressor>();
  tinfl_init(decomp.get());
  auto ring = std::make_unique<unsigned char[]>(TINFL_LZ_DICT_SIZE);

  out.clear();
  size_t in_off = 0;
  size_t dict_ofs = 0;
  mz_ulong running_crc = mz_crc32(MZ_CRC32_INIT, nullptr, 0);

  for (;;)
  {
    size_t in_bytes = comp_len - in_off;
    size_t out_bytes = TINFL_LZ_DICT_SIZE - dict_ofs;
    mz_uint32 flags = TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF;
    // Actually use wrapping 32KB ring buffer so we stream safely with small memory.
    flags = (in_off + in_bytes < comp_len) ? TINFL_FLAG_HAS_MORE_INPUT : 0;
    tinfl_status const st = tinfl_decompress(
        decomp.get(), comp + in_off, &in_bytes,
        ring.get(), ring.get() + dict_ofs, &out_bytes, flags);
    in_off += in_bytes;
    if (out_bytes > 0)
    {
      if (out.size() + out_bytes > kMaxBodyBytes)
      {
        err = "Decompressed response exceeded 32 MiB limit";
        return false;
      }
      out.append(reinterpret_cast<char const *>(ring.get() + dict_ofs), out_bytes);
      running_crc = mz_crc32(running_crc, ring.get() + dict_ofs, out_bytes);
      dict_ofs = (dict_ofs + out_bytes) & (TINFL_LZ_DICT_SIZE - 1);
    }
    if (st == TINFL_STATUS_DONE) break;
    if (st < 0)
    {
      err = "Gzip decompression failed";
      return false;
    }
  }

  if (static_cast<uint32_t>(running_crc) != expected_crc
      || static_cast<uint32_t>(out.size()) != expected_isize)
  {
    err = "Gzip checksum or size mismatch";
    return false;
  }
  return true;
}

char const *resolve_ca_bundle()
{
  if (char const *kit_ca = std::getenv("KIT_CA_BUNDLE"); kit_ca && *kit_ca)
    return kit_ca;
  if (char const *ssl_ca = std::getenv("SSL_CERT_FILE"); ssl_ca && *ssl_ca)
    return ssl_ca;
  return "/zip/cacert.pem";
}

void run_http(std::shared_ptr<Slot> slot,
              std::string method,
              std::string url,
              std::string hdrs_raw,
              std::string body,
              int timeout_ms)
{
  try
  {
    auto u = ada::parse<ada::url_aggregator>(url);
    if (!u)
    {
      slot->err_msg = "Invalid URL";
      slot->status.store(-1, std::memory_order_release);
      return;
    }
    auto const proto = u->get_protocol();
    if (proto != "https:" && proto != "http:")
    {
      slot->err_msg = "Unsupported URL scheme";
      slot->status.store(-1, std::memory_order_release);
      return;
    }

    std::string const scheme_host = std::string(proto) + "//" + std::string(u->get_host());
    httplib::Client cli(scheme_host);
    if (proto == "https:")
    {
      cli.set_ca_cert_path(resolve_ca_bundle());
      cli.enable_server_certificate_verification(true);
    }
    cli.set_follow_location(false);
    cli.set_decompress(false); // we gunzip explicitly via miniz below
    int const secs = std::max(1, (timeout_ms + 999) / 1000);
    cli.set_connection_timeout(secs, 0);
    cli.set_read_timeout(secs, 0);
    cli.set_write_timeout(secs, 0);

    httplib::Request req;
    req.method = method.empty() ? "GET" : std::move(method);
    req.path = std::string(u->get_pathname()) + std::string(u->get_search());
    if (req.path.empty()) req.path = "/";
    req.body = std::move(body);

    for (size_t pos = 0; pos < hdrs_raw.size();)
    {
      size_t eol = hdrs_raw.find('\n', pos);
      if (eol == std::string::npos) eol = hdrs_raw.size();
      std::string line = hdrs_raw.substr(pos, eol - pos);
      pos = eol + 1;
      if (!line.empty() && line.back() == '\r') line.pop_back();
      if (auto const colon = line.find(':'); colon != std::string::npos)
      {
        std::string key = line.substr(0, colon);
        std::string val = line.substr(colon + 1);
        auto const first = val.find_first_not_of(" \t");
        val = (first == std::string::npos) ? "" : val.substr(first);
        if (!key.empty()) req.headers.emplace(std::move(key), std::move(val));
      }
    }

    std::string buf;
    bool size_exceeded = false;
    req.content_receiver = [&](char const *data, size_t len, uint64_t, uint64_t) {
      if (slot->canceled.load(std::memory_order_relaxed)) return false;
      if (buf.size() + len > kMaxBodyBytes)
      {
        size_exceeded = true;
        return false;
      }
      buf.append(data, len);
      return true;
    };

    auto res = cli.send(req);
    if (slot->canceled.load(std::memory_order_relaxed))
    {
      slot->status.store(-2, std::memory_order_release);
      return;
    }
    if (size_exceeded)
    {
      slot->err_msg = "Response exceeded 32 MiB limit";
      slot->status.store(-1, std::memory_order_release);
      return;
    }
    if (!res)
    {
      slot->err_msg = httplib::to_string(res.error());
      slot->status.store(-1, std::memory_order_release);
      return;
    }

    slot->http_code = res->status;
    bool is_gzip = false;
    for (auto const &[k, v] : res->headers)
    {
      if (ascii_iequals(k, "content-encoding") && ascii_iequals(v, "gzip"))
        is_gzip = true;
      slot->resp_headers += k;
      slot->resp_headers += ": ";
      slot->resp_headers += v;
      slot->resp_headers += '\n';
    }

    if (res->status == 204 || res->status == 304 || req.method == "HEAD")
    {
      slot->resp_body.clear();
    }
    else if (is_gzip && !buf.empty())
    {
      std::string decoded;
      std::string gz_err;
      if (!gunzip_buffer(buf, decoded, gz_err))
      {
        slot->err_msg = std::move(gz_err);
        slot->status.store(-1, std::memory_order_release);
        return;
      }
      slot->resp_body = std::move(decoded);
    }
    else
    {
      slot->resp_body = std::move(buf);
    }
    slot->status.store(1, std::memory_order_release);
  }
  catch (std::exception const &e)
  {
    slot->err_msg = e.what();
    slot->status.store(-1, std::memory_order_release);
  }
  catch (...)
  {
    slot->err_msg = "Unknown networking exception";
    slot->status.store(-1, std::memory_order_release);
  }
}

} // namespace

int64_t start(std::string const &method,
              std::string const &url,
              std::string const &headers_raw,
              std::string const &body,
              int timeout_ms)
{
  init_signals();
  auto slot = std::make_shared<Slot>();
  int64_t const id = insert_slot(slot);
  int const tmo = timeout_ms > 0 ? timeout_ms : 15000;
  std::thread(run_http, std::move(slot), method, url, headers_raw, body, tmo).detach();
  return id;
}

int poll(int64_t handle)
{
  auto slot = get_slot(handle);
  if (!slot) return -3;
  return slot->status.load(std::memory_order_acquire);
}

int http_status(int64_t handle)
{
  auto slot = get_slot(handle);
  if (!slot || slot->status.load(std::memory_order_acquire) != 1) return 0;
  return slot->http_code;
}

std::string response_headers(int64_t handle)
{
  auto slot = get_slot(handle);
  if (!slot || slot->status.load(std::memory_order_acquire) != 1) return "";
  return slot->resp_headers;
}

std::string response_body(int64_t handle)
{
  auto slot = get_slot(handle);
  if (!slot || slot->status.load(std::memory_order_acquire) != 1) return "";
  return slot->resp_body;
}

std::string error_message(int64_t handle)
{
  auto slot = get_slot(handle);
  if (!slot) return "Invalid handle";
  if (slot->status.load(std::memory_order_acquire) != -1) return "";
  return slot->err_msg;
}

void cancel(int64_t handle)
{
  if (auto slot = get_slot(handle))
    slot->canceled.store(true, std::memory_order_relaxed);
}

void release(int64_t handle)
{
  std::lock_guard<std::mutex> lk(g_mu);
  if (auto it = g_slots.find(handle); it != g_slots.end())
  {
    it->second->canceled.store(true, std::memory_order_relaxed);
    g_slots.erase(it);
  }
}

void sleep_ms(int ms)
{
  if (ms > 0)
    std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}

} // namespace net
