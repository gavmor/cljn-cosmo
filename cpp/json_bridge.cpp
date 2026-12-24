// Opt-in :data/json implementation over ibireme/yyjson (private gray area).
// All yyjson_doc* / yyjson_val* stay private; libc malloc keeps allocations
// completely off Boehm GC; std::to_chars preserves full IEEE-754 double precision.
#include "json_bridge.hpp"
#include "yyjson.h"

#include <charconv>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <string_view>

namespace json
{
namespace
{

using DocPtr = std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)>;

void emit_escaped_str(std::string &out, std::string_view sv)
{
  out.push_back('"');
  for (unsigned char c : sv)
  {
    switch (c)
    {
      case '"':  out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      case '\b': out += "\\b"; break;
      case '\f': out += "\\f"; break;
      default:
        if (c < 0x20)
        {
          char buf[8];
          std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
          out += buf;
        }
        else
        {
          out.push_back(static_cast<char>(c));
        }
        break;
    }
  }
  out.push_back('"');
}

void emit_double(std::string &out, double d)
{
  if (!std::isfinite(d))
  {
    out += "nil";
    return;
  }
  char buf[64];
  auto [ptr, ec] = std::to_chars(buf, buf + sizeof(buf), d);
  if (ec != std::errc{})
  {
    std::snprintf(buf, sizeof(buf), "%.17g", d);
    out += buf;
    return;
  }
  std::string_view sv(buf, static_cast<size_t>(ptr - buf));
  out.append(sv.data(), sv.size());
  // Ensure EDN reader parses floating-point reals as doubles (not integers).
  if (sv.find('.') == std::string_view::npos
      && sv.find('e') == std::string_view::npos
      && sv.find('E') == std::string_view::npos)
  {
    out += ".0";
  }
}

void emit_edn(std::string &out, yyjson_val *v)
{
  switch (yyjson_get_type(v))
  {
    case YYJSON_TYPE_NULL:
      out += "nil";
      break;
    case YYJSON_TYPE_BOOL:
      out += (yyjson_get_bool(v) ? "true" : "false");
      break;
    case YYJSON_TYPE_NUM:
      if (yyjson_is_sint(v))
      {
        char buf[32];
        auto [ptr, _] = std::to_chars(buf, buf + sizeof(buf), yyjson_get_sint(v));
        out.append(buf, static_cast<size_t>(ptr - buf));
      }
      else if (yyjson_is_uint(v))
      {
        char buf[32];
        auto [ptr, _] = std::to_chars(buf, buf + sizeof(buf), yyjson_get_uint(v));
        out.append(buf, static_cast<size_t>(ptr - buf));
      }
      else
      {
        emit_double(out, yyjson_get_real(v));
      }
      break;
    case YYJSON_TYPE_STR:
      emit_escaped_str(out, std::string_view(yyjson_get_str(v), yyjson_get_len(v)));
      break;
    case YYJSON_TYPE_ARR:
    {
      out.push_back('[');
      yyjson_val *el;
      size_t i, n;
      yyjson_arr_foreach(v, i, n, el)
      {
        if (i) out.push_back(' ');
        emit_edn(out, el);
      }
      out.push_back(']');
      break;
    }
    case YYJSON_TYPE_OBJ:
    {
      out.push_back('{');
      yyjson_val *k, *val;
      size_t i, n;
      yyjson_obj_foreach(v, i, n, k, val)
      {
        if (i) out.push_back(' ');
        emit_escaped_str(out, std::string_view(yyjson_get_str(k), yyjson_get_len(k)));
        out.push_back(' ');
        emit_edn(out, val);
      }
      out.push_back('}');
      break;
    }
    default:
      out += "nil";
      break;
  }
}

std::string make_err(char const *msg)
{
  std::string out = "[:err {:code :json-parse :msg ";
  emit_escaped_str(out, msg ? msg : "JSON parse error");
  out += "}]";
  return out;
}

} // namespace

std::string to_edn(std::string const &s)
{
  yyjson_read_err err{};
  DocPtr doc(yyjson_read_opts(const_cast<char *>(s.data()), s.size(), 0, nullptr, &err),
             &yyjson_doc_free);
  if (!doc) return make_err(err.msg);
  std::string out;
  out.reserve(s.size() + 32);
  out += "[:ok ";
  emit_edn(out, yyjson_doc_get_root(doc.get()));
  out.push_back(']');
  return out;
}

std::string jsonl_to_edn(std::string const &s)
{
  std::string out;
  out.reserve(s.size() + 32);
  out += "[:ok [";
  size_t count = 0;
  for (size_t off = 0; off < s.size();)
  {
    while (off < s.size() && (s[off] == '\n' || s[off] == '\r' || s[off] == ' ' || s[off] == '\t'))
      ++off;
    if (off >= s.size()) break;
    yyjson_read_err err{};
    DocPtr doc(yyjson_read_opts(const_cast<char *>(s.data() + off), s.size() - off,
                                YYJSON_READ_STOP_WHEN_DONE, nullptr, &err),
               &yyjson_doc_free);
    if (!doc) return make_err(err.msg);
    if (count++) out.push_back(' ');
    emit_edn(out, yyjson_doc_get_root(doc.get()));
    off += yyjson_doc_get_read_size(doc.get());
  }
  out += "]]";
  return out;
}

} // namespace json
