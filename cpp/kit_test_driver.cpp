// Thin ImGui test-driver adapter (:ui/test-driver capability).
// Keeps all ImGui/ImGuiIO mutation, IMGUI_ENABLE_TEST_ENGINE item hooks,
// frame-action queue, and per-frame widget snapshot inside a single runtime
// struct at the C++ edge. Never throws across the jank boundary; every
// operation returns a single-line EDN Result string ("[:ok ...]" / "[:err ...]").
#include "kit_test_driver.hpp"
#include "plot_bridge.hpp"
#include "window_activity.hpp"

#include "imgui.h"
#include "imgui_internal.h"

#define MINIZ_HEADER_FILE_ONLY
#include "miniz.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <iostream>
#include <mutex>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace kit::test_driver
{
namespace
{

// ---------- EDN Serialization Helpers (mirrors json_bridge.cpp) ----------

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

void emit_num(std::string &out, double v)
{
  if (!std::isfinite(v))
  {
    out += "0.0";
    return;
  }
  char buf[48];
  std::snprintf(buf, sizeof(buf), "%.2f", v);
  out += buf;
}

std::string edn_err(char const *code, std::string const &msg)
{
  std::string out = "[:err {:code :";
  out += code;
  out += " :msg ";
  emit_escaped_str(out, msg);
  out += "}]";
  return out;
}

// ---------- Per-Frame Action Queue & Single Runtime State ----------

struct FrameAction
{
  enum class Type
  {
    Noop,
    MouseMove,
    MouseDown,
    MouseUp,
    MouseWheel,
    SelectAllDown,
    SelectAllUp,
    BackspaceDown,
    BackspaceUp,
    TypeUtf8,
    EnterDown,
    EnterUp,
    KeyChordDown,
    KeyChordUp,
    Screenshot
  } type = Type::Noop;
  float x = 0.0f;
  float y = 0.0f;
  std::string payload;
  float wheel_y = 0.0f;
};

struct ActiveStdioCmd
{
  bool active = false;
  std::string pending_ok_reply;
  bool wants_screenshot = false;
  std::string screenshot_path;
};

struct DriverRuntime
{
  // Finished widget snapshot from the last completed frame
  std::vector<WidgetInfo> widgets;
  // In-progress snapshot accumulated during the current frame
  std::vector<WidgetInfo> building;
  std::unordered_map<ImGuiID, size_t> id_to_idx;
  std::unordered_map<ImGuiID, ImRect> pending_rects;
  std::unordered_map<ImGuiID, std::string> debug_labels;
  std::string next_kind_hint;

  // Frame stepping queue
  std::deque<FrameAction> actions;
  long frame_count = 0;
  bool has_queued_mouse_pos = false;
  float last_queued_mouse_x = 0.0f;
  float last_queued_mouse_y = 0.0f;

  // Swappable host backend callbacks
  std::function<void()> frame_runner;
  std::function<std::string(std::string const &)> screenshot_runner;

  // Stdio IPC state (pure C++, zero Boehm GC on reader thread)
  std::mutex mu;
  std::condition_variable cv_in;
  std::condition_variable cv_out;
  bool has_request = false;
  std::string request_line;
  bool has_response = false;
  std::string response_line;
  bool eof_reached = false;
  std::atomic<bool> stop_thread{false};
  std::thread reader_thread;
  ActiveStdioCmd stdio_cmd;
};

DriverRuntime &rt()
{
  static DriverRuntime instance;
  return instance;
}

std::string visible_label_of(char const *raw)
{
  if (!raw || !raw[0]) return {};
  char const *end = ImGui::FindRenderedTextEnd(raw);
  return std::string(raw, static_cast<size_t>(end - raw));
}

std::string classify_kind(ImGuiItemStatusFlags flags, std::string const &hint)
{
  if (!hint.empty()) return hint;
  if (flags & ImGuiItemStatusFlags_Inputable) return "input";
  if (flags & ImGuiItemStatusFlags_Checkable) return "checkbox";
  if (flags & ImGuiItemStatusFlags_Openable) return "combo";
  return "button";
}

bool is_interactive_kind(std::string const &kind)
{
  return kind == "tab" || kind == "button" || kind == "checkbox" ||
         kind == "combo" || kind == "input";
}

WidgetInfo const *find_widget_by_label(std::vector<WidgetInfo> const &ws,
                                       std::string const &label)
{
  if (label.empty()) return nullptr;
  // Pass 1: exact match on an interactive widget with positive bounding box
  for (auto const &w : ws)
  {
    if (w.label == label && is_interactive_kind(w.kind) && w.w > 0.0f && w.h > 0.0f)
      return &w;
  }
  // Pass 2: exact match on any widget with positive bounding box
  for (auto const &w : ws)
  {
    if (w.label == label && w.w > 0.0f && w.h > 0.0f)
      return &w;
  }
  return nullptr;
}

std::string edn_widget_not_found(std::string const &label,
                                 std::vector<WidgetInfo> const &ws)
{
  std::string out = "[:err {:code :widget-not-found :label ";
  emit_escaped_str(out, label);
  out += " :visible [";
  std::unordered_set<std::string> seen;
  bool first = true;
  for (auto const &w : ws)
  {
    if (w.label.empty() || !seen.insert(w.label).second) continue;
    if (!first) out.push_back(' ');
    first = false;
    emit_escaped_str(out, w.label);
  }
  out += "]}]";
  return out;
}

void apply_action(DriverRuntime &r, ImGuiIO &io, FrameAction const &act)
{
  switch (act.type)
  {
    case FrameAction::Type::MouseMove:
      if (!r.has_queued_mouse_pos || r.last_queued_mouse_x != act.x || r.last_queued_mouse_y != act.y)
        ui::note_input_activity();
      break;
    case FrameAction::Type::MouseDown:
    case FrameAction::Type::MouseWheel:
    case FrameAction::Type::SelectAllDown:
    case FrameAction::Type::BackspaceDown:
    case FrameAction::Type::EnterDown:
    case FrameAction::Type::KeyChordDown:
      ui::note_input_activity();
      break;
    case FrameAction::Type::TypeUtf8:
      if (!act.payload.empty())
        ui::note_input_activity();
      break;
    default:
      break;
  }

  switch (act.type)
  {
    case FrameAction::Type::Noop:
    case FrameAction::Type::Screenshot:
      break;
    case FrameAction::Type::MouseMove:
      r.has_queued_mouse_pos = true;
      r.last_queued_mouse_x = act.x;
      r.last_queued_mouse_y = act.y;
      io.AddMousePosEvent(act.x, act.y);
      break;
    case FrameAction::Type::MouseDown:
      r.has_queued_mouse_pos = true;
      r.last_queued_mouse_x = act.x;
      r.last_queued_mouse_y = act.y;
      io.AddMousePosEvent(act.x, act.y);
      io.AddMouseButtonEvent(0, true);
      break;
    case FrameAction::Type::MouseUp:
      r.has_queued_mouse_pos = true;
      r.last_queued_mouse_x = act.x;
      r.last_queued_mouse_y = act.y;
      io.AddMousePosEvent(act.x, act.y);
      io.AddMouseButtonEvent(0, false);
      break;
    case FrameAction::Type::MouseWheel:
      r.has_queued_mouse_pos = true;
      r.last_queued_mouse_x = act.x;
      r.last_queued_mouse_y = act.y;
      io.AddMousePosEvent(act.x, act.y);
      io.AddMouseWheelEvent(0.0f, act.wheel_y);
      break;
    case FrameAction::Type::SelectAllDown:
      io.AddKeyEvent(ImGuiMod_Ctrl, true);
      io.AddKeyEvent(ImGuiKey_A, true);
      break;
    case FrameAction::Type::SelectAllUp:
      io.AddKeyEvent(ImGuiKey_A, false);
      io.AddKeyEvent(ImGuiMod_Ctrl, false);
      break;
    case FrameAction::Type::BackspaceDown:
      io.AddKeyEvent(ImGuiKey_Backspace, true);
      break;
    case FrameAction::Type::BackspaceUp:
      io.AddKeyEvent(ImGuiKey_Backspace, false);
      break;
    case FrameAction::Type::TypeUtf8:
      if (!act.payload.empty())
        io.AddInputCharactersUTF8(act.payload.c_str());
      break;
    case FrameAction::Type::EnterDown:
      io.AddKeyEvent(ImGuiKey_Enter, true);
      break;
    case FrameAction::Type::EnterUp:
      io.AddKeyEvent(ImGuiKey_Enter, false);
      break;
    case FrameAction::Type::KeyChordDown:
    case FrameAction::Type::KeyChordUp:
    {
      bool const down = (act.type == FrameAction::Type::KeyChordDown);
      auto const spec = ui::detail::parse_key_chord(act.payload);
      if (!spec.valid) break;
      auto to_key = [](ui::detail::KeyCode key) -> ImGuiKey {
        using K = ui::detail::KeyCode;
        switch (key)
        {
          case K::Tab: return ImGuiKey_Tab;
          case K::Left: return ImGuiKey_LeftArrow;
          case K::Right: return ImGuiKey_RightArrow;
          case K::Up: return ImGuiKey_UpArrow;
          case K::Down: return ImGuiKey_DownArrow;
          case K::PageUp: return ImGuiKey_PageUp;
          case K::PageDown: return ImGuiKey_PageDown;
          case K::Home: return ImGuiKey_Home;
          case K::End: return ImGuiKey_End;
          case K::Insert: return ImGuiKey_Insert;
          case K::Delete: return ImGuiKey_Delete;
          case K::Backspace: return ImGuiKey_Backspace;
          case K::Space: return ImGuiKey_Space;
          case K::Enter: return ImGuiKey_Enter;
          case K::Escape: return ImGuiKey_Escape;
          default: break;
        }
        int v = static_cast<int>(key);
        if (v >= static_cast<int>(K::Digit0) && v <= static_cast<int>(K::Digit9))
          return static_cast<ImGuiKey>(ImGuiKey_0 + (v - static_cast<int>(K::Digit0)));
        if (v >= static_cast<int>(K::A) && v <= static_cast<int>(K::Z))
          return static_cast<ImGuiKey>(ImGuiKey_A + (v - static_cast<int>(K::A)));
        if (v >= static_cast<int>(K::F1) && v <= static_cast<int>(K::F12))
          return static_cast<ImGuiKey>(ImGuiKey_F1 + (v - static_cast<int>(K::F1)));
        return ImGuiKey_None;
      };
      ImGuiKey const key = to_key(spec.key);
      if (key == ImGuiKey_None) break;
      if (down)
      {
        if (spec.ctrl) io.AddKeyEvent(ImGuiMod_Ctrl, true);
        if (spec.shift) io.AddKeyEvent(ImGuiMod_Shift, true);
        if (spec.alt) io.AddKeyEvent(ImGuiMod_Alt, true);
        if (spec.super) io.AddKeyEvent(ImGuiMod_Super, true);
        io.AddKeyEvent(key, true);
      }
      else
      {
        io.AddKeyEvent(key, false);
        if (spec.super) io.AddKeyEvent(ImGuiMod_Super, false);
        if (spec.alt) io.AddKeyEvent(ImGuiMod_Alt, false);
        if (spec.shift) io.AddKeyEvent(ImGuiMod_Shift, false);
        if (spec.ctrl) io.AddKeyEvent(ImGuiMod_Ctrl, false);
      }
      break;
    }
  }
}

void enqueue_click_actions(DriverRuntime &r, float cx, float cy)
{
  r.actions.push_back({FrameAction::Type::MouseMove, cx, cy, {}});
  r.actions.push_back({FrameAction::Type::MouseDown, cx, cy, {}});
  r.actions.push_back({FrameAction::Type::MouseUp, cx, cy, {}});
}

void enqueue_type_actions(DriverRuntime &r, float cx, float cy, std::string const &text)
{
  enqueue_click_actions(r, cx, cy);
  r.actions.push_back({FrameAction::Type::SelectAllDown, 0.0f, 0.0f, {}});
  r.actions.push_back({FrameAction::Type::SelectAllUp, 0.0f, 0.0f, {}});
  r.actions.push_back({FrameAction::Type::BackspaceDown, 0.0f, 0.0f, {}});
  r.actions.push_back({FrameAction::Type::BackspaceUp, 0.0f, 0.0f, {}});
  r.actions.push_back({FrameAction::Type::TypeUtf8, 0.0f, 0.0f, text});
  r.actions.push_back({FrameAction::Type::EnterDown, 0.0f, 0.0f, {}});
  r.actions.push_back({FrameAction::Type::EnterUp, 0.0f, 0.0f, {}});
  r.actions.push_back({FrameAction::Type::Noop, 0.0f, 0.0f, {}});
}

void enqueue_wheel_actions(DriverRuntime &r, float cx, float cy, float delta_y)
{
  r.actions.push_back({FrameAction::Type::MouseMove, cx, cy, {}, 0.0f});
  r.actions.push_back({FrameAction::Type::MouseWheel, cx, cy, {}, delta_y});
  // Two settle frames so scroll clamping and ImGuiListClipper ranges stabilize.
  r.actions.push_back({FrameAction::Type::Noop, 0.0f, 0.0f, {}, 0.0f});
  r.actions.push_back({FrameAction::Type::Noop, 0.0f, 0.0f, {}, 0.0f});
}

// Drag from (cx, cy) by (dx, dy): hover, press, interpolated moves
// (one queued action per frame, so canvas code polling
// ui.mouse_x/y/down sees the pointer travel), release, settle.
void enqueue_drag_actions(DriverRuntime &r, float cx, float cy, float dx, float dy)
{
  constexpr int kSteps = 4;
  r.actions.push_back({FrameAction::Type::MouseMove, cx, cy, {}});
  r.actions.push_back({FrameAction::Type::MouseDown, cx, cy, {}});
  for (int i = 1; i <= kSteps; ++i)
  {
    float t = static_cast<float>(i) / static_cast<float>(kSteps);
    r.actions.push_back({FrameAction::Type::MouseMove, cx + dx * t, cy + dy * t, {}});
  }
  r.actions.push_back({FrameAction::Type::MouseUp, cx + dx, cy + dy, {}});
  r.actions.push_back({FrameAction::Type::Noop, 0.0f, 0.0f, {}});
}

// ---------- Tiny EDN Command Line Parser (for --test-driver stdio) ----------
// Accepts single-line EDN vectors:
//   [:step 3]
//   [:click "Charts"]
//   [:type "Label" "text"]
//   [:wheel "Label" -5.0]
//   [:drag "Label" 120.0 -40.0]
//   [:visible-widgets]
//   [:screenshot "/tmp/out.png"]
//   [:quit]

struct ParsedCmd
{
  bool ok = false;
  std::string op;
  std::vector<std::string> str_args;
  int int_arg = 0;
  double num_arg = 0.0;
  bool has_num_arg = false;
  std::vector<double> num_args; // every numeric arg, in order (drag dx dy)
  std::string err;
};

void skip_ws(std::string const &s, size_t &i)
{
  while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n' || s[i] == ','))
    ++i;
}

bool parse_edn_string(std::string const &s, size_t &i, std::string &out)
{
  if (i >= s.size() || s[i] != '"') return false;
  ++i;
  out.clear();
  while (i < s.size())
  {
    char c = s[i++];
    if (c == '"') return true;
    if (c == '\\' && i < s.size())
    {
      char e = s[i++];
      switch (e)
      {
        case '"': out.push_back('"'); break;
        case '\\': out.push_back('\\'); break;
        case 'n': out.push_back('\n'); break;
        case 'r': out.push_back('\r'); break;
        case 't': out.push_back('\t'); break;
        default: out.push_back(e); break;
      }
    }
    else
    {
      out.push_back(c);
    }
  }
  return false;
}

ParsedCmd parse_cmd_line(std::string const &line)
{
  ParsedCmd cmd;
  size_t i = 0;
  skip_ws(line, i);
  if (i >= line.size() || line[i] != '[')
  {
    cmd.err = "Expected EDN vector command starting with '['";
    return cmd;
  }
  ++i;
  skip_ws(line, i);
  if (i >= line.size() || line[i] != ':')
  {
    cmd.err = "Expected keyword command op (e.g. :step, :click, :type, :wheel, :drag, :visible-widgets, :screenshot, :quit)";
    return cmd;
  }
  ++i;
  size_t op_start = i;
  while (i < line.size() && line[i] != ' ' && line[i] != '\t' && line[i] != ']' && line[i] != ',')
    ++i;
  cmd.op = line.substr(op_start, i - op_start);

  while (true)
  {
    skip_ws(line, i);
    if (i >= line.size())
    {
      cmd.err = "Unterminated command vector (missing ']')";
      return cmd;
    }
    if (line[i] == ']')
    {
      cmd.ok = true;
      return cmd;
    }
    if (line[i] == '"')
    {
      std::string arg;
      if (!parse_edn_string(line, i, arg))
      {
        cmd.err = "Unterminated string literal in command";
        return cmd;
      }
      cmd.str_args.push_back(std::move(arg));
    }
    else if ((line[i] >= '0' && line[i] <= '9') || line[i] == '-' || line[i] == '+')
    {
      size_t num_start = i;
      char const *begin = line.c_str() + num_start;
      char *end = nullptr;
      double val = std::strtod(begin, &end);
      if (end == begin)
      {
        cmd.err = std::string("Invalid numeric argument at offset ") + std::to_string(num_start);
        return cmd;
      }
      i = static_cast<size_t>(end - line.c_str());
      if (!cmd.has_num_arg)
      {
        cmd.num_arg = val;
        cmd.int_arg = static_cast<int>(val);
      }
      cmd.has_num_arg = true;
      cmd.num_args.push_back(val);
    }
    else
    {
      cmd.err = std::string("Unexpected token in command at offset ") + std::to_string(i);
      return cmd;
    }
  }
}

void write_be32(std::vector<unsigned char> &dst, uint32_t v)
{
  dst.push_back(static_cast<unsigned char>((v >> 24) & 0xFF));
  dst.push_back(static_cast<unsigned char>((v >> 16) & 0xFF));
  dst.push_back(static_cast<unsigned char>((v >> 8) & 0xFF));
  dst.push_back(static_cast<unsigned char>(v & 0xFF));
}

void append_png_chunk(std::vector<unsigned char> &png, char const type[4],
                      unsigned char const *data, size_t len)
{
  write_be32(png, static_cast<uint32_t>(len));
  size_t crc_start = png.size();
  png.insert(png.end(), type, type + 4);
  if (len > 0 && data)
    png.insert(png.end(), data, data + len);
  mz_ulong crc = mz_crc32(MZ_CRC32_INIT, png.data() + crc_start, 4 + len);
  write_be32(png, static_cast<uint32_t>(crc));
}

} // namespace

// ---------- Public Host-Loop Wiring ----------

void install_hooks(ImGuiContext *ctx)
{
  if (ctx) ctx->TestEngineHookItems = true;
}

void set_frame_runner(std::function<void()> fn)
{
  rt().frame_runner = std::move(fn);
}

void set_screenshot_runner(std::function<std::string(std::string const &)> fn)
{
  rt().screenshot_runner = std::move(fn);
}

void set_next_widget_kind_hint(char const *kind)
{
  rt().next_kind_hint = kind ? std::string(kind) : std::string();
}

void record_text_widget(std::string const &label, char const *kind,
                        float x, float y, float w, float h)
{
  auto &r = rt();
  if (label.empty()) return;
  r.building.push_back({label, kind ? std::string(kind) : std::string("text"), x, y, w, h});
}

void begin_frame(ImGuiIO &io)
{
  auto &r = rt();
  r.building.clear();
  r.id_to_idx.clear();
  r.pending_rects.clear();
  r.next_kind_hint.clear();

  if (!r.actions.empty())
  {
    FrameAction act = std::move(r.actions.front());
    r.actions.pop_front();
    apply_action(r, io, act);
  }
}

void end_frame()
{
  auto &r = rt();
  r.widgets.clear();
  r.widgets.reserve(r.building.size());
  for (auto &w : r.building)
  {
    if (w.label.empty()) continue;
    if (is_interactive_kind(w.kind) && (w.w <= 0.0f || w.h <= 0.0f)) continue;
    r.widgets.push_back(std::move(w));
  }
  r.building.clear();
  ++r.frame_count;
}

// ---------- Synchronous Boundary Operations ----------

std::string step_frames(int n)
{
  auto &r = rt();
  if (n < 0) return edn_err("invalid-arg", "step_frames requires n >= 0");
  if (!r.frame_runner) return edn_err("no-frame-runner", "Host frame runner is not configured");
  for (int i = 0; i < n; ++i)
  {
    r.actions.push_back({FrameAction::Type::Noop, 0.0f, 0.0f, {}});
    r.frame_runner();
  }
  return std::string("[:ok {:frames ") + std::to_string(n) + " :total-frames " + std::to_string(r.frame_count) + "}]";
}

std::string click_label(std::string const &label)
{
  auto &r = rt();
  if (!r.frame_runner) return edn_err("no-frame-runner", "Host frame runner is not configured");
  WidgetInfo const *w = find_widget_by_label(r.widgets, label);
  if (!w) return edn_widget_not_found(label, r.widgets);
  float cx = w->x + w->w * 0.5f;
  float cy = w->y + w->h * 0.5f;
  enqueue_click_actions(r, cx, cy);
  for (int i = 0; i < 3; ++i) r.frame_runner();
  std::string out = "[:ok {:clicked ";
  emit_escaped_str(out, label);
  out += " :x ";
  emit_num(out, cx);
  out += " :y ";
  emit_num(out, cy);
  out += "}]";
  return out;
}

std::string type_text(std::string const &label, std::string const &text)
{
  auto &r = rt();
  if (!r.frame_runner) return edn_err("no-frame-runner", "Host frame runner is not configured");
  WidgetInfo const *w = find_widget_by_label(r.widgets, label);
  if (!w) return edn_widget_not_found(label, r.widgets);
  float cx = w->x + w->w * 0.5f;
  float cy = w->y + w->h * 0.5f;
  enqueue_type_actions(r, cx, cy, text);
  while (!r.actions.empty()) r.frame_runner();
  std::string out = "[:ok {:typed ";
  emit_escaped_str(out, text);
  out += " :label ";
  emit_escaped_str(out, label);
  out += "}]";
  return out;
}

std::string scroll_wheel(std::string const &label, double delta_y)
{
  auto &r = rt();
  if (!r.frame_runner) return edn_err("no-frame-runner", "Host frame runner is not configured");
  if (!std::isfinite(delta_y)) return edn_err("invalid-arg", "scroll_wheel requires finite delta_y");
  float cx = 0.0f;
  float cy = 0.0f;
  if (label.empty())
  {
    if (ImGui::GetCurrentContext())
    {
      ImGuiIO const &io = ImGui::GetIO();
      cx = io.DisplaySize.x * 0.5f;
      cy = io.DisplaySize.y * 0.5f;
    }
  }
  else
  {
    WidgetInfo const *w = find_widget_by_label(r.widgets, label);
    if (!w) return edn_widget_not_found(label, r.widgets);
    cx = w->x + w->w * 0.5f;
    cy = w->y + w->h * 0.5f;
  }
  enqueue_wheel_actions(r, cx, cy, static_cast<float>(delta_y));
  while (!r.actions.empty()) r.frame_runner();
  std::string out = "[:ok {:wheeled ";
  emit_escaped_str(out, label);
  out += " :delta-y ";
  emit_num(out, delta_y);
  out += " :x ";
  emit_num(out, cx);
  out += " :y ";
  emit_num(out, cy);
  out += "}]";
  return out;
}

std::string drag_label(std::string const &label, double dx, double dy)
{
  auto &r = rt();
  if (!r.frame_runner) return edn_err("no-frame-runner", "Host frame runner is not configured");
  if (!std::isfinite(dx) || !std::isfinite(dy))
    return edn_err("invalid-arg", "drag_label requires finite dx and dy");
  WidgetInfo const *w = find_widget_by_label(r.widgets, label);
  if (!w) return edn_widget_not_found(label, r.widgets);
  float cx = w->x + w->w * 0.5f;
  float cy = w->y + w->h * 0.5f;
  enqueue_drag_actions(r, cx, cy, static_cast<float>(dx), static_cast<float>(dy));
  while (!r.actions.empty()) r.frame_runner();
  std::string out = "[:ok {:dragged ";
  emit_escaped_str(out, label);
  out += " :dx ";
  emit_num(out, dx);
  out += " :dy ";
  emit_num(out, dy);
  out += " :x ";
  emit_num(out, cx);
  out += " :y ";
  emit_num(out, cy);
  out += " :to-x ";
  emit_num(out, cx + dx);
  out += " :to-y ";
  emit_num(out, cy + dy);
  out += "}]";
  return out;
}

std::string press_key(std::string const &chord)
{
  auto &r = rt();
  if (!r.frame_runner)
    return edn_err("no-frame-runner", "Test driver frame runner not installed");
  auto const spec = ui::detail::parse_key_chord(chord);
  if (!spec.valid)
    return edn_err("invalid-key", std::string("Invalid key chord: ") + chord);

  r.actions.push_back({FrameAction::Type::KeyChordDown, 0.0f, 0.0f, chord});
  r.actions.push_back({FrameAction::Type::KeyChordUp, 0.0f, 0.0f, chord});
  r.actions.push_back({FrameAction::Type::Noop, 0.0f, 0.0f, {}});
  while (!r.actions.empty()) r.frame_runner();

  std::string out = "[:ok {:key ";
  emit_escaped_str(out, chord);
  out += "}]";
  return out;
}

std::string visible_widgets()
{
  auto const &ws = rt().widgets;
  std::string out = "[:ok [";
  for (size_t i = 0; i < ws.size(); ++i)
  {
    auto const &w = ws[i];
    if (i > 0) out.push_back(' ');
    out += "{:label ";
    emit_escaped_str(out, w.label);
    out += " :kind ";
    emit_escaped_str(out, w.kind);
    out += " :x ";
    emit_num(out, w.x);
    out += " :y ";
    emit_num(out, w.y);
    out += " :w ";
    emit_num(out, w.w);
    out += " :h ";
    emit_num(out, w.h);
    out.push_back('}');
  }
  out += "]]";
  return out;
}

std::string capture_screenshot(std::string const &path)
{
  auto &r = rt();
  if (path.empty()) return edn_err("invalid-arg", "Screenshot path must be non-empty");
  if (!r.screenshot_runner)
    return edn_err("null-backend", "Screenshots require OpenGL/Xvfb backend");
  return r.screenshot_runner(path);
}

// ---------- PNG Encoder (miniz) ----------

std::string write_rgba_png(std::string const &path, int w, int h,
                           unsigned char const *rgba_bottom_up)
{
  if (w <= 0 || h <= 0 || !rgba_bottom_up)
    return edn_err("screenshot-failed", "Invalid framebuffer dimensions for PNG capture");

  size_t row_bytes = static_cast<size_t>(w) * 4;
  std::vector<unsigned char> raw(static_cast<size_t>(h) * (1 + row_bytes));
  for (int y = 0; y < h; ++y)
  {
    int src_y = h - 1 - y; // OpenGL glReadPixels origin is bottom-left
    unsigned char *dst = raw.data() + static_cast<size_t>(y) * (1 + row_bytes);
    dst[0] = 0; // PNG filter type 0 (None)
    std::memcpy(dst + 1, rgba_bottom_up + static_cast<size_t>(src_y) * row_bytes, row_bytes);
  }

  mz_ulong comp_len = mz_compressBound(static_cast<mz_ulong>(raw.size()));
  std::vector<unsigned char> comp(comp_len);
  int rc = mz_compress(comp.data(), &comp_len, raw.data(), static_cast<mz_ulong>(raw.size()));
  if (rc != MZ_OK)
    return edn_err("screenshot-failed", "miniz PNG compression failed");

  std::vector<unsigned char> png;
  static unsigned char const sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
  png.insert(png.end(), sig, sig + 8);

  unsigned char ihdr[13];
  ihdr[0] = static_cast<unsigned char>((w >> 24) & 0xFF);
  ihdr[1] = static_cast<unsigned char>((w >> 16) & 0xFF);
  ihdr[2] = static_cast<unsigned char>((w >> 8) & 0xFF);
  ihdr[3] = static_cast<unsigned char>(w & 0xFF);
  ihdr[4] = static_cast<unsigned char>((h >> 24) & 0xFF);
  ihdr[5] = static_cast<unsigned char>((h >> 16) & 0xFF);
  ihdr[6] = static_cast<unsigned char>((h >> 8) & 0xFF);
  ihdr[7] = static_cast<unsigned char>(h & 0xFF);
  ihdr[8] = 8; // bit depth
  ihdr[9] = 6; // RGBA
  ihdr[10] = 0;
  ihdr[11] = 0;
  ihdr[12] = 0;
  append_png_chunk(png, "IHDR", ihdr, 13);
  append_png_chunk(png, "IDAT", comp.data(), static_cast<size_t>(comp_len));
  append_png_chunk(png, "IEND", nullptr, 0);

  std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
  if (!ofs)
    return edn_err("io-error", std::string("Cannot write PNG file: ") + path);
  ofs.write(reinterpret_cast<char const *>(png.data()), static_cast<std::streamsize>(png.size()));
  if (!ofs)
    return edn_err("io-error", std::string("Failed writing PNG file: ") + path);

  std::string out = "[:ok {:path ";
  emit_escaped_str(out, path);
  out += " :width " + std::to_string(w) + " :height " + std::to_string(h) + "}]";
  return out;
}

// ---------- Stdio Server: Synchronous (Null Backend) ----------

void run_stdio_loop_sync()
{
  std::string line;
  while (std::getline(std::cin, line))
  {
    if (line.empty()) continue;
    ParsedCmd cmd = parse_cmd_line(line);
    std::string reply;
    if (!cmd.ok)
    {
      reply = edn_err("invalid-command", cmd.err);
    }
    else if (cmd.op == "step")
    {
      reply = step_frames(cmd.int_arg > 0 ? cmd.int_arg : 1);
    }
    else if (cmd.op == "click")
    {
      reply = cmd.str_args.size() == 1
                  ? click_label(cmd.str_args[0])
                  : edn_err("invalid-command", "[:click \"label\"] requires 1 string argument");
    }
    else if (cmd.op == "type")
    {
      reply = cmd.str_args.size() == 2
                  ? type_text(cmd.str_args[0], cmd.str_args[1])
                  : edn_err("invalid-command", "[:type \"label\" \"text\"] requires 2 string arguments");
    }
    else if (cmd.op == "wheel")
    {
      reply = (cmd.str_args.size() == 1 && cmd.has_num_arg)
                  ? scroll_wheel(cmd.str_args[0], cmd.num_arg)
                  : edn_err("invalid-command", "[:wheel \"label\" delta-y] requires 1 string and 1 numeric argument");
    }
    else if (cmd.op == "drag")
    {
      reply = (cmd.str_args.size() == 1 && cmd.num_args.size() == 2)
                  ? drag_label(cmd.str_args[0], cmd.num_args[0], cmd.num_args[1])
                  : edn_err("invalid-command", "[:drag \"label\" dx dy] requires 1 string and 2 numeric arguments");
    }
    else if (cmd.op == "key")
    {
      reply = cmd.str_args.size() == 1
                  ? press_key(cmd.str_args[0])
                  : edn_err("invalid-command", "[:key \"chord\"] requires 1 string argument");
    }
    else if (cmd.op == "visible-widgets")
    {
      reply = visible_widgets();
    }
    else if (cmd.op == "screenshot")
    {
      reply = cmd.str_args.size() == 1
                  ? capture_screenshot(cmd.str_args[0])
                  : edn_err("invalid-command", "[:screenshot \"path\"] requires 1 string argument");
    }
    else if (cmd.op == "quit")
    {
      std::cout << "[:ok {:quit true}]\n" << std::flush;
      break;
    }
    else
    {
      reply = edn_err("unknown-command", std::string("Unknown command op: :") + cmd.op);
    }
    std::cout << reply << '\n' << std::flush;
  }
}

// ---------- Stdio Server: Frame-Stepped (Sokol / OpenGL / Xvfb) ----------

void start_stdio_thread()
{
  auto &r = rt();
  r.stop_thread = false;
  r.eof_reached = false;
  r.has_request = false;
  r.has_response = false;
  r.reader_thread = std::thread([] {
    auto &r = rt();
    std::string line;
    while (!r.stop_thread && std::getline(std::cin, line))
    {
      if (line.empty()) continue;
      std::unique_lock<std::mutex> lk(r.mu);
      r.request_line = line;
      r.has_request = true;
      r.has_response = false;
      r.cv_in.notify_one();
      r.cv_out.wait(lk, [&] { return r.has_response || r.stop_thread; });
      if (r.stop_thread) break;
      std::string resp = std::move(r.response_line);
      r.has_response = false;
      lk.unlock();
      std::cout << resp << '\n' << std::flush;
      if (resp == "[:ok {:quit true}]") break;
    }
    std::lock_guard<std::mutex> lk(r.mu);
    r.eof_reached = true;
    r.cv_in.notify_one();
  });
}

void send_stdio_reply(DriverRuntime &r, std::string reply)
{
  std::lock_guard<std::mutex> lk(r.mu);
  r.response_line = std::move(reply);
  r.has_response = true;
  r.cv_out.notify_one();
}

bool poll_stdio_frame(ImGuiIO &io, bool &quit_requested)
{
  auto &r = rt();
  quit_requested = false;

  // If a multi-frame command is still draining its action queue, run the next frame.
  if (r.stdio_cmd.active)
  {
    begin_frame(io);
    return true;
  }

  // Otherwise check if a new stdio command has arrived (non-blocking if none yet,
  // or handle instant commands immediately without advancing extra frames).
  while (true)
  {
    std::string line;
    {
      std::lock_guard<std::mutex> lk(r.mu);
      if (r.eof_reached && !r.has_request)
      {
        quit_requested = true;
        begin_frame(io);
        return false;
      }
      if (!r.has_request)
      {
        // Keep Sokol pumping smoothly while waiting for the next client command
        begin_frame(io);
        return false;
      }
      line = std::move(r.request_line);
      r.has_request = false;
    }

    ParsedCmd cmd = parse_cmd_line(line);
    if (!cmd.ok)
    {
      send_stdio_reply(r, edn_err("invalid-command", cmd.err));
      continue;
    }
    if (cmd.op == "quit")
    {
      quit_requested = true;
      send_stdio_reply(r, "[:ok {:quit true}]");
      begin_frame(io);
      return false;
    }
    if (cmd.op == "visible-widgets")
    {
      send_stdio_reply(r, visible_widgets());
      continue;
    }
    if (cmd.op == "step")
    {
      int n = cmd.int_arg > 0 ? cmd.int_arg : 1;
      for (int i = 0; i < n; ++i)
        r.actions.push_back({FrameAction::Type::Noop, 0.0f, 0.0f, {}});
      r.stdio_cmd.active = true;
      r.stdio_cmd.wants_screenshot = false;
      r.stdio_cmd.pending_ok_reply =
          std::string("[:ok {:frames ") + std::to_string(n) + "}]";
      begin_frame(io);
      return true;
    }
    if (cmd.op == "click")
    {
      if (cmd.str_args.size() != 1)
      {
        send_stdio_reply(r, edn_err("invalid-command", "[:click \"label\"] requires 1 string argument"));
        continue;
      }
      WidgetInfo const *w = find_widget_by_label(r.widgets, cmd.str_args[0]);
      if (!w)
      {
        send_stdio_reply(r, edn_widget_not_found(cmd.str_args[0], r.widgets));
        continue;
      }
      float cx = w->x + w->w * 0.5f;
      float cy = w->y + w->h * 0.5f;
      enqueue_click_actions(r, cx, cy);
      r.stdio_cmd.active = true;
      r.stdio_cmd.wants_screenshot = false;
      std::string out = "[:ok {:clicked ";
      emit_escaped_str(out, cmd.str_args[0]);
      out += " :x ";
      emit_num(out, cx);
      out += " :y ";
      emit_num(out, cy);
      out += "}]";
      r.stdio_cmd.pending_ok_reply = std::move(out);
      begin_frame(io);
      return true;
    }
    if (cmd.op == "type")
    {
      if (cmd.str_args.size() != 2)
      {
        send_stdio_reply(r, edn_err("invalid-command", "[:type \"label\" \"text\"] requires 2 string arguments"));
        continue;
      }
      WidgetInfo const *w = find_widget_by_label(r.widgets, cmd.str_args[0]);
      if (!w)
      {
        send_stdio_reply(r, edn_widget_not_found(cmd.str_args[0], r.widgets));
        continue;
      }
      float cx = w->x + w->w * 0.5f;
      float cy = w->y + w->h * 0.5f;
      enqueue_type_actions(r, cx, cy, cmd.str_args[1]);
      r.stdio_cmd.active = true;
      r.stdio_cmd.wants_screenshot = false;
      std::string out = "[:ok {:typed ";
      emit_escaped_str(out, cmd.str_args[1]);
      out += " :label ";
      emit_escaped_str(out, cmd.str_args[0]);
      out += "}]";
      r.stdio_cmd.pending_ok_reply = std::move(out);
      begin_frame(io);
      return true;
    }
    if (cmd.op == "wheel")
    {
      if (cmd.str_args.size() != 1 || !cmd.has_num_arg)
      {
        send_stdio_reply(r, edn_err("invalid-command", "[:wheel \"label\" delta-y] requires 1 string and 1 numeric argument"));
        continue;
      }
      if (!std::isfinite(cmd.num_arg))
      {
        send_stdio_reply(r, edn_err("invalid-arg", "scroll_wheel requires finite delta_y"));
        continue;
      }
      float cx = 0.0f;
      float cy = 0.0f;
      if (cmd.str_args[0].empty())
      {
        cx = io.DisplaySize.x * 0.5f;
        cy = io.DisplaySize.y * 0.5f;
      }
      else
      {
        WidgetInfo const *w = find_widget_by_label(r.widgets, cmd.str_args[0]);
        if (!w)
        {
          send_stdio_reply(r, edn_widget_not_found(cmd.str_args[0], r.widgets));
          continue;
        }
        cx = w->x + w->w * 0.5f;
        cy = w->y + w->h * 0.5f;
      }
      enqueue_wheel_actions(r, cx, cy, static_cast<float>(cmd.num_arg));
      r.stdio_cmd.active = true;
      r.stdio_cmd.wants_screenshot = false;
      std::string out = "[:ok {:wheeled ";
      emit_escaped_str(out, cmd.str_args[0]);
      out += " :delta-y ";
      emit_num(out, cmd.num_arg);
      out += " :x ";
      emit_num(out, cx);
      out += " :y ";
      emit_num(out, cy);
      out += "}]";
      r.stdio_cmd.pending_ok_reply = std::move(out);
      begin_frame(io);
      return true;
    }
    if (cmd.op == "drag")
    {
      if (cmd.str_args.size() != 1 || cmd.num_args.size() != 2)
      {
        send_stdio_reply(r, edn_err("invalid-command", "[:drag \"label\" dx dy] requires 1 string and 2 numeric arguments"));
        continue;
      }
      if (!std::isfinite(cmd.num_args[0]) || !std::isfinite(cmd.num_args[1]))
      {
        send_stdio_reply(r, edn_err("invalid-arg", "drag_label requires finite dx and dy"));
        continue;
      }
      WidgetInfo const *w = find_widget_by_label(r.widgets, cmd.str_args[0]);
      if (!w)
      {
        send_stdio_reply(r, edn_widget_not_found(cmd.str_args[0], r.widgets));
        continue;
      }
      float cx = w->x + w->w * 0.5f;
      float cy = w->y + w->h * 0.5f;
      enqueue_drag_actions(r, cx, cy, static_cast<float>(cmd.num_args[0]),
                           static_cast<float>(cmd.num_args[1]));
      r.stdio_cmd.active = true;
      r.stdio_cmd.wants_screenshot = false;
      std::string out = "[:ok {:dragged ";
      emit_escaped_str(out, cmd.str_args[0]);
      out += " :dx ";
      emit_num(out, cmd.num_args[0]);
      out += " :dy ";
      emit_num(out, cmd.num_args[1]);
      out += " :x ";
      emit_num(out, cx);
      out += " :y ";
      emit_num(out, cy);
      out += " :to-x ";
      emit_num(out, cx + cmd.num_args[0]);
      out += " :to-y ";
      emit_num(out, cy + cmd.num_args[1]);
      out += "}]";
      r.stdio_cmd.pending_ok_reply = std::move(out);
      begin_frame(io);
      return true;
    }
    if (cmd.op == "key")
    {
      if (cmd.str_args.size() != 1)
      {
        send_stdio_reply(r, edn_err("invalid-command", "[:key \"chord\"] requires 1 string argument"));
        continue;
      }
      auto const spec = ui::detail::parse_key_chord(cmd.str_args[0]);
      if (!spec.valid)
      {
        send_stdio_reply(r, edn_err("invalid-key", std::string("Invalid key chord: ") + cmd.str_args[0]));
        continue;
      }
      r.actions.push_back({FrameAction::Type::KeyChordDown, 0.0f, 0.0f, cmd.str_args[0]});
      r.actions.push_back({FrameAction::Type::KeyChordUp, 0.0f, 0.0f, cmd.str_args[0]});
      r.actions.push_back({FrameAction::Type::Noop, 0.0f, 0.0f, {}});
      r.stdio_cmd.active = true;
      r.stdio_cmd.wants_screenshot = false;
      std::string out = "[:ok {:key ";
      emit_escaped_str(out, cmd.str_args[0]);
      out += "}]";
      r.stdio_cmd.pending_ok_reply = std::move(out);
      begin_frame(io);
      return true;
    }
    if (cmd.op == "screenshot")
    {
      if (cmd.str_args.size() != 1)
      {
        send_stdio_reply(r, edn_err("invalid-command", "[:screenshot \"path\"] requires 1 string argument"));
        continue;
      }
      r.actions.push_back({FrameAction::Type::Screenshot, 0.0f, 0.0f, cmd.str_args[0]});
      r.stdio_cmd.active = true;
      r.stdio_cmd.wants_screenshot = true;
      r.stdio_cmd.screenshot_path = cmd.str_args[0];
      begin_frame(io);
      return true;
    }

    send_stdio_reply(r, edn_err("unknown-command", std::string("Unknown command op: :") + cmd.op));
  }
}

void finish_stdio_frame(std::function<std::string(std::string const &)> screenshot_fn)
{
  auto &r = rt();
  end_frame();
  if (!r.stdio_cmd.active) return;
  if (!r.actions.empty()) return;

  std::string reply;
  if (r.stdio_cmd.wants_screenshot)
  {
    reply = screenshot_fn
                ? screenshot_fn(r.stdio_cmd.screenshot_path)
                : edn_err("null-backend", "Screenshots require OpenGL/Xvfb backend");
  }
  else
  {
    reply = std::move(r.stdio_cmd.pending_ok_reply);
  }
  r.stdio_cmd.active = false;
  r.stdio_cmd.wants_screenshot = false;
  r.stdio_cmd.screenshot_path.clear();
  send_stdio_reply(r, std::move(reply));
}

void stop_stdio_thread()
{
  auto &r = rt();
  r.stop_thread = true;
  r.cv_out.notify_all();
  if (r.reader_thread.joinable())
    r.reader_thread.detach();
}

} // namespace kit::test_driver

// ---------- Dear ImGui IMGUI_ENABLE_TEST_ENGINE Global Hooks ----------

void ImGuiTestEngineHook_ItemAdd(ImGuiContext * /*ctx*/, ImGuiID id,
                                 ImRect const &bb,
                                 ImGuiLastItemData const * /*item_data*/)
{
  auto &r = kit::test_driver::rt();
  auto it = r.id_to_idx.find(id);
  if (it != r.id_to_idx.end() && it->second < r.building.size())
  {
    auto &w = r.building[it->second];
    w.x = bb.Min.x;
    w.y = bb.Min.y;
    w.w = bb.GetWidth();
    w.h = bb.GetHeight();
  }
  else
  {
    r.pending_rects[id] = bb;
  }
}

void ImGuiTestEngineHook_ItemInfo(ImGuiContext *ctx, ImGuiID id,
                                  char const *label,
                                  ImGuiItemStatusFlags flags)
{
  if (!label || !label[0] || std::strcmp(label, "Debug##Default") == 0) return;
  auto &r = kit::test_driver::rt();
  std::string vis = kit::test_driver::visible_label_of(label);
  if (!vis.empty())
    r.debug_labels[id] = vis;

  // Skip internal ImGui child/table window entries ("Root/child_HEXID"),
  // which are container IDs rather than human-visible UI widgets.
  if (ctx && ctx->CurrentWindow && id == ctx->CurrentWindow->ID &&
      vis.find('/') != std::string::npos)
  {
    return;
  }

  ImRect bb;
  auto pit = r.pending_rects.find(id);
  if (pit != r.pending_rects.end())
  {
    bb = pit->second;
    r.pending_rects.erase(pit);
  }
  else if (ctx && ctx->LastItemData.ID == id)
  {
    bb = ctx->LastItemData.Rect;
  }

  std::string kind = kit::test_driver::classify_kind(flags, r.next_kind_hint);
  r.next_kind_hint.clear();

  kit::test_driver::WidgetInfo info{vis, std::move(kind),
                                    bb.Min.x, bb.Min.y,
                                    bb.GetWidth(), bb.GetHeight()};
  auto it = r.id_to_idx.find(id);
  if (it != r.id_to_idx.end() && it->second < r.building.size())
  {
    r.building[it->second] = std::move(info);
  }
  else
  {
    r.id_to_idx[id] = r.building.size();
    r.building.push_back(std::move(info));
  }
}

void ImGuiTestEngineHook_Log(ImGuiContext * /*ctx*/, char const * /*fmt*/, ...)
{
  // Silent by default; avoids polluting stdio EDN protocol.
}

char const *ImGuiTestEngine_FindItemDebugLabel(ImGuiContext * /*ctx*/, ImGuiID id)
{
  auto const &r = kit::test_driver::rt();
  auto it = r.debug_labels.find(id);
  return it != r.debug_labels.end() ? it->second.c_str() : "";
}
