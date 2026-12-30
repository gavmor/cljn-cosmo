// Dear ImGui Test Engine bridge (:ui/imgui-test-engine opt-in capability).
// Runs ocornut/imgui_test_engine on its Coroutine_ImplStdThread worker while
// keeping all jank/Boehm-GC execution strictly on the main thread.
#include "imgui_te_bridge.hpp"
#include "plot_bridge.hpp"
#include "window_activity.hpp"

#include "imgui.h"
#include "imgui_internal.h"
#include "imgui_te_context.h"
#include "imgui_te_coroutine.h"
#include "imgui_te_engine.h"
#include "imgui_te_exporters.h"
#include "imgui_te_ui.h"

#include <atomic>
#include <cfloat>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace kit::imgui_te
{
namespace
{

struct TextRecord
{
  std::string label;
  std::string kind;
  float x = 0.0f;
  float y = 0.0f;
  float w = 0.0f;
  float h = 0.0f;
};

struct BridgeState
{
  ImGuiTestEngine *engine = nullptr;
  Config cfg{};
  CaptureFn capture_fn;
  bool started = false;

  // Recorded non-interactive text widgets from plot_bridge.cpp (main thread writes,
  // coroutine reads while main thread is paused inside ImGui::NewFrame/EndFrame).
  std::vector<TextRecord> building_texts;
  std::vector<TextRecord> texts;

  // Stdin reader thread -> coroutine mailbox (pure C++, zero Boehm GC).
  std::mutex mu;
  std::condition_variable cv_in;
  std::condition_variable cv_out;
  bool has_request = false;
  std::string request_line;
  bool has_response = false;
  std::string response_line;
  bool eof_reached = false;
  std::atomic<bool> stop_reader{false};
  std::thread reader_thread;
  std::atomic<bool> rpc_done{false};
};

BridgeState &st()
{
  static BridgeState instance;
  return instance;
}

// ---------- EDN Formatting & Parsing Helpers ----------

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
  std::snprintf(buf, sizeof(buf), "%.4f", v);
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

struct ParsedCmd
{
  bool ok = false;
  std::string op;
  std::vector<std::string> str_args;
  std::vector<double> num_args;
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
    cmd.err = "Expected keyword command op (e.g. :set-ref, :click, :input, :gather-items, :quit)";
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
      cmd.num_args.push_back(val);
    }
    else
    {
      cmd.err = std::string("Unexpected token in command at offset ") + std::to_string(i);
      return cmd;
    }
  }
}

ImGuiKeyChord to_imgui_key_chord(std::string const &chord)
{
  auto const spec = ui::detail::parse_key_chord(chord);
  if (!spec.valid) return ImGuiKey_None;
  using K = ui::detail::KeyCode;
  ImGuiKey key = ImGuiKey_None;
  switch (spec.key)
  {
    case K::Tab: key = ImGuiKey_Tab; break;
    case K::Left: key = ImGuiKey_LeftArrow; break;
    case K::Right: key = ImGuiKey_RightArrow; break;
    case K::Up: key = ImGuiKey_UpArrow; break;
    case K::Down: key = ImGuiKey_DownArrow; break;
    case K::PageUp: key = ImGuiKey_PageUp; break;
    case K::PageDown: key = ImGuiKey_PageDown; break;
    case K::Home: key = ImGuiKey_Home; break;
    case K::End: key = ImGuiKey_End; break;
    case K::Insert: key = ImGuiKey_Insert; break;
    case K::Delete: key = ImGuiKey_Delete; break;
    case K::Backspace: key = ImGuiKey_Backspace; break;
    case K::Space: key = ImGuiKey_Space; break;
    case K::Enter: key = ImGuiKey_Enter; break;
    case K::Escape: key = ImGuiKey_Escape; break;
    default:
    {
      int v = static_cast<int>(spec.key);
      if (v >= static_cast<int>(K::Digit0) && v <= static_cast<int>(K::Digit9))
        key = static_cast<ImGuiKey>(ImGuiKey_0 + (v - static_cast<int>(K::Digit0)));
      else if (v >= static_cast<int>(K::A) && v <= static_cast<int>(K::Z))
        key = static_cast<ImGuiKey>(ImGuiKey_A + (v - static_cast<int>(K::A)));
      else if (v >= static_cast<int>(K::F1) && v <= static_cast<int>(K::F12))
        key = static_cast<ImGuiKey>(ImGuiKey_F1 + (v - static_cast<int>(K::F1)));
      break;
    }
  }
  if (key == ImGuiKey_None) return ImGuiKey_None;
  ImGuiKeyChord out = key;
  if (spec.ctrl) out |= ImGuiMod_Ctrl;
  if (spec.shift) out |= ImGuiMod_Shift;
  if (spec.alt) out |= ImGuiMod_Alt;
  if (spec.super) out |= ImGuiMod_Super;
  return out;
}

void emit_item_info_map(std::string &out, ImGuiTestItemInfo const &info)
{
  out += "{:id ";
  out += std::to_string(static_cast<unsigned long long>(info.ID));
  out += " :label ";
  emit_escaped_str(out, info.DebugLabel);
  out += " :depth ";
  out += std::to_string(info.Depth);
  out += " :x ";
  emit_num(out, info.RectFull.Min.x);
  out += " :y ";
  emit_num(out, info.RectFull.Min.y);
  out += " :w ";
  emit_num(out, info.RectFull.GetWidth());
  out += " :h ";
  emit_num(out, info.RectFull.GetHeight());
  out += " :checked ";
  out += (info.StatusFlags & ImGuiItemStatusFlags_Checked) ? "true" : "false";
  out += " :opened ";
  out += (info.StatusFlags & ImGuiItemStatusFlags_Opened) ? "true" : "false";
  out += " :hovered ";
  out += (info.StatusFlags & ImGuiItemStatusFlags_HoveredRect) ? "true" : "false";
  out += "}";
}

std::string consume_te_error(ImGuiTestContext *ctx)
{
  if (!ctx->IsError()) return {};
  ImGuiTextBuffer buf;
  ctx->TestOutput->Log.ExtractLinesForVerboseLevels(
      ImGuiTestVerboseLevel_Error, ImGuiTestVerboseLevel_Error, &buf);
  std::string msg = buf.empty() ? "ImGuiTestEngine operation failed" : std::string(buf.c_str());
  while (!msg.empty() && (msg.back() == '\n' || msg.back() == '\r'))
    msg.pop_back();
  // Reset per-command error state so the interactive RPC session remains usable.
  ctx->ErrorCounter = 0;
  ctx->Abort = false;
  ctx->TestOutput->Status = ImGuiTestStatus_Running;
  ctx->TestOutput->Log.Clear();
  return edn_err("te-error", msg);
}

// ---------- Stdin Reader Thread (Pure C++, Zero Boehm GC) ----------

void start_reader_thread()
{
  auto &s = st();
  s.stop_reader = false;
  s.eof_reached = false;
  s.has_request = false;
  s.has_response = false;
  s.reader_thread = std::thread([] {
    auto &s = st();
    std::string line;
    while (!s.stop_reader && std::getline(std::cin, line))
    {
      if (line.empty()) continue;
      std::unique_lock<std::mutex> lk(s.mu);
      s.request_line = line;
      s.has_request = true;
      s.has_response = false;
      s.cv_in.notify_one();
      s.cv_out.wait(lk, [&] { return s.has_response || s.stop_reader; });
      if (s.stop_reader) break;
      std::string resp = std::move(s.response_line);
      s.has_response = false;
      lk.unlock();
      std::cout << resp << '\n' << std::flush;
      if (resp == "[:ok {:quit true}]") break;
    }
    std::lock_guard<std::mutex> lk(s.mu);
    s.eof_reached = true;
    s.cv_in.notify_one();
  });
}

void send_rpc_reply(std::string reply)
{
  auto &s = st();
  std::lock_guard<std::mutex> lk(s.mu);
  s.response_line = std::move(reply);
  s.has_response = true;
  s.cv_out.notify_one();
}

// ---------- Coroutine RPC Session TestFunc ----------

std::string execute_rpc_cmd(ImGuiTestContext *ctx, ParsedCmd const &cmd, bool &quit_now)
{
  quit_now = false;
  ctx->ErrorCounter = 0;
  ctx->TestOutput->Status = ImGuiTestStatus_Running;
  ctx->TestOutput->Log.Clear();

  auto const &op = cmd.op;
  if (op == "quit")
  {
    quit_now = true;
    return "[:ok {:quit true}]";
  }
  if (op == "step" || op == "yield")
  {
    int n = cmd.num_args.empty() ? 1 : static_cast<int>(cmd.num_args[0]);
    if (n < 0) return edn_err("invalid-arg", "step/yield requires n >= 0");
    if (n > 0) ctx->Yield(n);
    return std::string("[:ok {:frames ") + std::to_string(n) + " :frame-count " + std::to_string(ctx->FrameCount) + "}]";
  }
  if (op == "set-ref")
  {
    if (cmd.str_args.size() != 1)
      return edn_err("invalid-command", "[:set-ref \"window-or-path\"] requires 1 string argument");
    ctx->SetRef(cmd.str_args[0].c_str());
    if (auto err = consume_te_error(ctx); !err.empty()) return err;
    std::string out = "[:ok {:ref ";
    emit_escaped_str(out, cmd.str_args[0]);
    out += " :ref-id " + std::to_string(static_cast<unsigned long long>(ctx->RefID)) + "}]";
    return out;
  }
  if (op == "window-focus")
  {
    if (cmd.str_args.size() != 1)
      return edn_err("invalid-command", "[:window-focus \"window\"] requires 1 string argument");
    ctx->WindowFocus(cmd.str_args[0].c_str());
    if (auto err = consume_te_error(ctx); !err.empty()) return err;
    std::string out = "[:ok {:focused ";
    emit_escaped_str(out, cmd.str_args[0]);
    out += "}]";
    return out;
  }
  if (op == "window-move")
  {
    if (cmd.str_args.size() != 1 || cmd.num_args.size() != 2)
      return edn_err("invalid-command", "[:window-move \"window\" x y] requires 1 string and 2 numeric arguments");
    ctx->WindowMove(cmd.str_args[0].c_str(),
                    ImVec2(static_cast<float>(cmd.num_args[0]), static_cast<float>(cmd.num_args[1])));
    if (auto err = consume_te_error(ctx); !err.empty()) return err;
    return "[:ok {:moved true}]";
  }
  if (op == "window-resize")
  {
    if (cmd.str_args.size() != 1 || cmd.num_args.size() != 2)
      return edn_err("invalid-command", "[:window-resize \"window\" w h] requires 1 string and 2 numeric arguments");
    ctx->WindowResize(cmd.str_args[0].c_str(),
                      ImVec2(static_cast<float>(cmd.num_args[0]), static_cast<float>(cmd.num_args[1])));
    if (auto err = consume_te_error(ctx); !err.empty()) return err;
    return "[:ok {:resized true}]";
  }
  if (op == "click" || op == "double-click" || op == "check" || op == "uncheck" ||
      op == "open" || op == "close" || op == "combo-click" || op == "menu-click" ||
      op == "menu-check")
  {
    if (cmd.str_args.size() != 1)
      return edn_err("invalid-command", std::string("[:") + op + " \"path\"] requires 1 string argument");
    ui::note_input_activity();
    char const *ref = cmd.str_args[0].c_str();
    if (op == "click") ctx->ItemClick(ref);
    else if (op == "double-click") ctx->ItemDoubleClick(ref);
    else if (op == "check") ctx->ItemCheck(ref);
    else if (op == "uncheck") ctx->ItemUncheck(ref);
    else if (op == "open") ctx->ItemOpen(ref);
    else if (op == "close") ctx->ItemClose(ref);
    else if (op == "combo-click") ctx->ComboClick(ref);
    else if (op == "menu-click") ctx->MenuClick(ref);
    else if (op == "menu-check") ctx->MenuCheck(ref);
    if (auto err = consume_te_error(ctx); !err.empty()) return err;
    ctx->Yield(1);
    std::string out = "[:ok {:op :";
    out += op;
    out += " :path ";
    emit_escaped_str(out, cmd.str_args[0]);
    out += "}]";
    return out;
  }
  if (op == "combo-select")
  {
    if (cmd.str_args.size() != 2)
      return edn_err("invalid-command", "[:combo-select \"combo-path\" \"option-label\"] requires 2 string arguments");
    ui::note_input_activity();
    std::string const &combo_path = cmd.str_args[0];
    std::string const &option = cmd.str_args[1];
    ctx->ItemClick(combo_path.c_str());
    if (auto err = consume_te_error(ctx); !err.empty()) return err;
    ImGuiWindow *popup = ctx->GetWindowByRef("//$FOCUSED");
    if (!popup)
    {
      consume_te_error(ctx);
      return edn_err("combo-not-open", std::string("Combo popup did not open for: ") + combo_path);
    }
    // Escape forward slashes in option label for ImGuiTestRef path syntax.
    std::string escaped_opt;
    escaped_opt.reserve(option.size() + 4);
    for (char c : option)
    {
      if (c == '/' || c == '\\') escaped_opt.push_back('\\');
      escaped_opt.push_back(c);
    }
    std::string item_path = std::string("//") + popup->Name + "/**/" + escaped_opt;
    ctx->ItemClick(item_path.c_str());
    if (auto err = consume_te_error(ctx); !err.empty())
    {
      ctx->PopupCloseOne();
      consume_te_error(ctx);
      return err;
    }
    ctx->Yield(1);
    std::string out = "[:ok {:combo ";
    emit_escaped_str(out, combo_path);
    out += " :option ";
    emit_escaped_str(out, option);
    out += "}]";
    return out;
  }
  if (op == "input" || op == "type")
  {
    ui::note_input_activity();
    if (cmd.str_args.size() == 2 && cmd.num_args.empty())
    {
      ctx->ItemInputValue(cmd.str_args[0].c_str(), cmd.str_args[1].c_str());
    }
    else if (cmd.str_args.size() == 1 && cmd.num_args.size() == 1)
    {
      ctx->ItemInputValue(cmd.str_args[0].c_str(), static_cast<float>(cmd.num_args[0]));
    }
    else
    {
      return edn_err("invalid-command", "[:input \"path\" \"str-or-number\"] requires a path and string or numeric value");
    }
    if (auto err = consume_te_error(ctx); !err.empty()) return err;
    ctx->Yield(1);
    std::string out = "[:ok {:input ";
    emit_escaped_str(out, cmd.str_args[0]);
    out += "}]";
    return out;
  }
  if (op == "read-value")
  {
    if (cmd.str_args.size() != 1)
      return edn_err("invalid-command", "[:read-value \"path\"] requires 1 string argument");
    float val = 0.0f;
    ctx->ItemSelectAndReadValue(cmd.str_args[0].c_str(), &val);
    if (auto err = consume_te_error(ctx); !err.empty()) return err;
    std::string out = "[:ok {:path ";
    emit_escaped_str(out, cmd.str_args[0]);
    out += " :value ";
    emit_num(out, val);
    out += "}]";
    return out;
  }
  if (op == "drag")
  {
    if (cmd.str_args.size() != 1 || cmd.num_args.size() != 2)
      return edn_err("invalid-command", "[:drag \"path\" dx dy] requires 1 string and 2 numeric arguments");
    ui::note_input_activity();
    ctx->ItemDragWithDelta(cmd.str_args[0].c_str(),
                           ImVec2(static_cast<float>(cmd.num_args[0]), static_cast<float>(cmd.num_args[1])));
    if (auto err = consume_te_error(ctx); !err.empty()) return err;
    ctx->Yield(1);
    return "[:ok {:dragged true}]";
  }
  if (op == "wheel")
  {
    if (cmd.str_args.size() != 1 || cmd.num_args.size() != 1)
      return edn_err("invalid-command", "[:wheel \"path-or-empty\" delta-y] requires 1 string and 1 numeric argument");
    ui::note_input_activity();
    if (cmd.str_args[0].empty())
    {
      ImGuiIO const &io = ImGui::GetIO();
      ctx->MouseMoveToPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f));
    }
    else
    {
      ctx->MouseMove(cmd.str_args[0].c_str());
    }
    ctx->MouseWheelY(static_cast<float>(cmd.num_args[0]));
    if (auto err = consume_te_error(ctx); !err.empty()) return err;
    ctx->Yield(1);
    return "[:ok {:wheeled true}]";
  }
  if (op == "scroll-to-y")
  {
    if (cmd.str_args.size() != 1 || cmd.num_args.size() != 1)
      return edn_err("invalid-command", "[:scroll-to-y \"window\" y] requires 1 string and 1 numeric argument");
    ImGuiTestRef target;
    if (cmd.str_args[0].empty())
    {
      target = ctx->GetRef();
    }
    else if (ImGuiWindow *top = ImGui::FindWindowByName(cmd.str_args[0].c_str()))
    {
      target = ImGuiTestRef(top->ID);
    }
    else
    {
      ImGuiTestItemInfo wi = ctx->WindowInfo(cmd.str_args[0].c_str(), ImGuiTestOpFlags_NoError);
      target = wi.Window ? ImGuiTestRef(wi.Window->ID) : ImGuiTestRef(cmd.str_args[0].c_str());
    }
    ctx->ScrollToY(target, static_cast<float>(cmd.num_args[0]));
    if (auto err = consume_te_error(ctx); !err.empty()) return err;
    ctx->Yield(1);
    return "[:ok {:scrolled true}]";
  }
  if (op == "scroll-to-item")
  {
    if (cmd.str_args.size() != 1)
      return edn_err("invalid-command", "[:scroll-to-item \"path\"] requires 1 string argument");
    ctx->ScrollToItemY(cmd.str_args[0].c_str());
    if (auto err = consume_te_error(ctx); !err.empty()) return err;
    ctx->Yield(1);
    return "[:ok {:scrolled true}]";
  }
  if (op == "key")
  {
    if (cmd.str_args.size() != 1)
      return edn_err("invalid-command", "[:key \"chord\"] requires 1 string argument");
    ImGuiKeyChord kc = to_imgui_key_chord(cmd.str_args[0]);
    if (kc == ImGuiKey_None)
      return edn_err("invalid-key", std::string("Invalid key chord: ") + cmd.str_args[0]);
    ui::note_input_activity();
    ctx->KeyPress(kc);
    if (auto err = consume_te_error(ctx); !err.empty()) return err;
    ctx->Yield(1);
    std::string out = "[:ok {:key ";
    emit_escaped_str(out, cmd.str_args[0]);
    out += "}]";
    return out;
  }
  if (op == "exists")
  {
    if (cmd.str_args.size() != 1)
      return edn_err("invalid-command", "[:exists \"path\"] requires 1 string argument");
    bool ex = ctx->ItemExists(cmd.str_args[0].c_str());
    return std::string("[:ok {:exists ") + (ex ? "true" : "false") + "}]";
  }
  if (op == "item-info")
  {
    if (cmd.str_args.size() != 1)
      return edn_err("invalid-command", "[:item-info \"path\"] requires 1 string argument");
    ImGuiTestItemInfo info = ctx->ItemInfo(cmd.str_args[0].c_str(), ImGuiTestOpFlags_NoError);
    if (info.ID == 0)
      return edn_err("item-not-found", std::string("Item not found: ") + cmd.str_args[0]);
    std::string out = "[:ok ";
    emit_item_info_map(out, info);
    out += "]";
    return out;
  }
  if (op == "gather-items")
  {
    ImGuiTestItemList items;
    ImGuiTestRef target = cmd.str_args.empty() ? ctx->GetRef() : ImGuiTestRef(cmd.str_args[0].c_str());
    ctx->GatherItems(&items, target);
    if (auto err = consume_te_error(ctx); !err.empty()) return err;
    std::string out = "[:ok [";
    for (int i = 0; i < items.GetSize(); ++i)
    {
      if (i > 0) out.push_back(' ');
      emit_item_info_map(out, *items.GetByIndex(i));
    }
    out += "]]";
    return out;
  }
  if (op == "visible-texts")
  {
    auto const &ts = st().texts;
    std::string out = "[:ok [";
    for (size_t i = 0; i < ts.size(); ++i)
    {
      if (i > 0) out.push_back(' ');
      out += "{:label ";
      emit_escaped_str(out, ts[i].label);
      out += " :kind ";
      emit_escaped_str(out, ts[i].kind);
      out += " :x ";
      emit_num(out, ts[i].x);
      out += " :y ";
      emit_num(out, ts[i].y);
      out += " :w ";
      emit_num(out, ts[i].w);
      out += " :h ";
      emit_num(out, ts[i].h);
      out += "}";
    }
    out += "]]";
    return out;
  }
  if (op == "screenshot" || op == "screenshot-window")
  {
    if (!st().capture_fn)
      return edn_err("null-backend", "Screenshots require OpenGL/Xvfb backend");
    std::string path;
    ctx->CaptureReset();
    if (op == "screenshot-window")
    {
      if (cmd.str_args.size() != 2)
        return edn_err("invalid-command", "[:screenshot-window \"window\" \"path\"] requires 2 string arguments");
      std::string const &wname = cmd.str_args[0];
      bool added = false;
      if (ImGuiWindow *w = ImGui::FindWindowByName(wname.c_str()))
      {
        ctx->CaptureArgs->InCaptureWindows.push_back(w);
        added = true;
      }
      else
      {
        added = ctx->CaptureAddWindow(wname.c_str());
      }
      if (!added)
      {
        consume_te_error(ctx);
        return edn_err("window-not-found", std::string("Window not found: ") + wname);
      }
      path = cmd.str_args[1];
    }
    else
    {
      if (cmd.str_args.size() != 1)
        return edn_err("invalid-command", "[:screenshot \"path\"] requires 1 string argument");
      path = cmd.str_args[0];
      ImGuiViewport *vp = ImGui::GetMainViewport();
      ctx->CaptureArgs->InCaptureRect = ImRect(vp->Pos, ImVec2(vp->Pos.x + vp->Size.x, vp->Pos.y + vp->Size.y));
    }
    std::snprintf(ctx->CaptureArgs->InOutputFile, sizeof(ctx->CaptureArgs->InOutputFile), "%s", path.c_str());
    bool ok = ctx->CaptureScreenshot(op == "screenshot" ? ImGuiCaptureFlags_IncludeOtherWindows : 0);
    if (auto err = consume_te_error(ctx); !err.empty()) return err;
    if (!ok)
      return edn_err("screenshot-failed", std::string("CaptureScreenshot failed for: ") + path);
    std::string out = "[:ok {:path ";
    emit_escaped_str(out, path);
    out += " :width " + std::to_string(static_cast<int>(ctx->CaptureArgs->OutImageSize.x));
    out += " :height " + std::to_string(static_cast<int>(ctx->CaptureArgs->OutImageSize.y)) + "}]";
    return out;
  }

  return edn_err("unknown-command", std::string("Unknown test-engine command op: :") + op);
}

void rpc_test_func(ImGuiTestContext *ctx)
{
  auto &s = st();
  // Let the app render its initial frames before serving RPCs.
  ctx->Yield(2);

  while (!ctx->Abort)
  {
    std::string line;
    bool got_line = false;
    bool eof = false;
    {
      std::unique_lock<std::mutex> lk(s.mu);
      if (s.cfg.null_backend)
      {
        s.cv_in.wait(lk, [&] { return s.has_request || s.eof_reached || s.stop_reader; });
      }
      if (s.has_request)
      {
        line = std::move(s.request_line);
        s.has_request = false;
        got_line = true;
      }
      else if (s.eof_reached || s.stop_reader)
      {
        eof = true;
      }
    }

    if (eof) break;
    if (!got_line)
    {
      // Windowed/Sokol mode: yield a frame so OS events keep pumping smoothly.
      ctx->Yield(1);
      continue;
    }

    ParsedCmd cmd = parse_cmd_line(line);
    if (!cmd.ok)
    {
      send_rpc_reply(edn_err("invalid-command", cmd.err));
      continue;
    }

    bool quit_now = false;
    std::string reply = execute_rpc_cmd(ctx, cmd, quit_now);
    send_rpc_reply(std::move(reply));
    if (quit_now) break;
  }

  s.rpc_done = true;
}

void smoke_test_func(ImGuiTestContext *ctx)
{
  ctx->Yield(3);
  ImGuiContext *g = ctx->UiContext;
  ImGuiWindow *app_win = nullptr;
  for (int i = 0; i < g->Windows.Size; ++i)
  {
    ImGuiWindow *w = g->Windows[i];
    if (w->WasActive && !w->Hidden && !(w->Flags & ImGuiWindowFlags_ChildWindow) &&
        std::strcmp(w->Name, "Debug##Default") != 0 &&
        std::strcmp(w->Name, "Dear ImGui Test Engine") != 0)
    {
      app_win = w;
      break;
    }
  }
  IM_CHECK(app_win != nullptr);
  if (!app_win) return;

  ctx->SetRef(app_win);
  ImGuiTestItemList items;
  ctx->GatherItems(&items, app_win->ID);
  ctx->LogInfo("smoke: window='%s', gathered %d items, recorded %zu texts",
               app_win->Name, items.GetSize(), st().texts.size());
  IM_CHECK_GT(items.GetSize(), 0);
}

bool screen_capture_trampoline(ImGuiID viewport_id, int x, int y, int w, int h,
                               unsigned int *pixels, void * /*user_data*/)
{
  auto &fn = st().capture_fn;
  if (!fn) return false;
  return fn(viewport_id, x, y, w, h, pixels);
}

} // namespace

void init(ImGuiContext *ctx, Config const &cfg, CaptureFn capture_fn)
{
  auto &s = st();
  s.cfg = cfg;
  s.capture_fn = std::move(capture_fn);
  s.rpc_done = false;

  ImGuiIO &io = ImGui::GetIO();
  io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
  if (cfg.rpc_mode || cfg.smoke_mode)
    io.IniFilename = nullptr;

  s.engine = ImGuiTestEngine_CreateContext();
  ImGuiTestEngineIO &test_io = ImGuiTestEngine_GetIO(s.engine);
  test_io.CoroutineFuncs = Coroutine_ImplStdThread_GetInterface();
  test_io.ConfigSavedSettings = false;
  test_io.ConfigRunSpeed = (cfg.rpc_mode || cfg.smoke_mode)
                               ? ImGuiTestRunSpeed_Fast
                               : ImGuiTestRunSpeed_Normal;
  test_io.ConfigNoThrottle = (cfg.rpc_mode || cfg.smoke_mode);
  test_io.ConfigVerboseLevel = cfg.rpc_mode ? ImGuiTestVerboseLevel_Error : ImGuiTestVerboseLevel_Info;
  test_io.ConfigVerboseLevelOnError = ImGuiTestVerboseLevel_Debug;
  // Never pollute stdout in RPC mode (stdout carries the EDN protocol).
  test_io.ConfigLogToTTY = cfg.smoke_mode && !cfg.rpc_mode;
  test_io.ConfigCaptureEnabled = static_cast<bool>(s.capture_fn);
  if (s.capture_fn)
    test_io.ScreenCaptureFunc = screen_capture_trampoline;

  if (cfg.rpc_mode)
  {
    // Long-lived interactive stdio RPC session must not hit watchdog timers.
    test_io.ConfigWatchdogWarning = FLT_MAX;
    test_io.ConfigWatchdogKillTest = FLT_MAX;
    test_io.ConfigWatchdogKillApp = FLT_MAX;
  }

  if (!cfg.junit_path.empty())
  {
    test_io.ExportResultsFilename = s.cfg.junit_path.c_str();
    test_io.ExportResultsFormat = ImGuiTestEngineExportFormat_JUnitXml;
  }

  ImGuiTestEngine_Start(s.engine, ctx);
  s.started = true;

  if (cfg.rpc_mode)
  {
    start_reader_thread();
    ImGuiTest *t = IM_REGISTER_TEST(s.engine, "kit_rpc", "stdio_session");
    t->TestFunc = rpc_test_func;
    ImGuiTestEngine_QueueTest(s.engine, t, ImGuiTestRunFlags_RunFromCommandLine);
  }
  else if (cfg.smoke_mode)
  {
    ImGuiTest *t = IM_REGISTER_TEST(s.engine, "kit_smoke", "app_smoke");
    t->TestFunc = smoke_test_func;
    ImGuiTestEngine_QueueTest(s.engine, t, ImGuiTestRunFlags_RunFromCommandLine);
  }
}

void on_frame_begin()
{
  st().building_texts.clear();
}

void on_frame_gui()
{
  auto &s = st();
  if (s.engine && s.cfg.show_ui)
    ImGuiTestEngine_ShowTestEngineWindows(s.engine, nullptr);
}

void on_frame_end()
{
  auto &s = st();
  s.texts.swap(s.building_texts);
  s.building_texts.clear();
}

void post_swap()
{
  auto &s = st();
  if (s.engine)
    ImGuiTestEngine_PostSwap(s.engine);
}

void record_text_widget(std::string const &label, char const *kind,
                        float x, float y, float w, float h)
{
  if (label.empty()) return;
  st().building_texts.push_back(
      TextRecord{label, kind ? std::string(kind) : std::string("text"), x, y, w, h});
}

bool should_quit()
{
  auto &s = st();
  if (!s.engine) return false;
  if (s.cfg.rpc_mode)
    return s.rpc_done.load() || ImGuiTestEngine_IsTestQueueEmpty(s.engine);
  if (s.cfg.smoke_mode)
    return ImGuiTestEngine_IsTestQueueEmpty(s.engine);
  return false;
}

int exit_code()
{
  auto &s = st();
  if (!s.engine || !s.cfg.smoke_mode) return 0;
  int tested = 0;
  int success = 0;
  ImGuiTestEngine_GetResult(s.engine, tested, success);
  return (tested > 0 && tested == success) ? 0 : 1;
}

void stop()
{
  auto &s = st();
  if (s.cfg.rpc_mode)
  {
    s.stop_reader = true;
    s.cv_in.notify_all();
    s.cv_out.notify_all();
  }
  if (s.engine && s.started)
  {
    if (s.cfg.smoke_mode && !s.cfg.rpc_mode)
      ImGuiTestEngine_PrintResultSummary(s.engine);
    ImGuiTestEngine_Stop(s.engine);
    s.started = false;
  }
  if (s.reader_thread.joinable())
    s.reader_thread.detach();
}

void destroy()
{
  auto &s = st();
  if (s.engine)
  {
    ImGuiTestEngine_DestroyContext(s.engine);
    s.engine = nullptr;
  }
}

} // namespace kit::imgui_te
