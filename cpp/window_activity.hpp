#pragma once

#include <atomic>
#include <cctype>
#include <cstdint>
#include <string>
#include <string_view>

namespace ui::detail
{
enum class KeyCode : std::uint8_t
{
  None = 0,
  Tab,
  Left,
  Right,
  Up,
  Down,
  PageUp,
  PageDown,
  Home,
  End,
  Insert,
  Delete,
  Backspace,
  Space,
  Enter,
  Escape,
  Digit0, Digit1, Digit2, Digit3, Digit4, Digit5, Digit6, Digit7, Digit8, Digit9,
  A, B, C, D, E, F, G, H, I, J, K, L, M,
  N, O, P, Q, R, S, T, U, V, W, X, Y, Z,
  F1, F2, F3, F4, F5, F6, F7, F8, F9, F10, F11, F12
};

struct KeyChordSpec
{
  bool valid = false;
  bool ctrl = false;
  bool shift = false;
  bool alt = false;
  bool super = false;
  KeyCode key = KeyCode::None;
};

inline KeyChordSpec parse_key_chord(std::string_view input)
{
  KeyChordSpec spec{};
  if (input.empty()) return spec;

  auto ascii_lower = [](std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (unsigned char c : sv)
      out.push_back(static_cast<char>(std::tolower(c)));
    return out;
  };

  auto trim = [](std::string_view sv) {
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front())))
      sv.remove_prefix(1);
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back())))
      sv.remove_suffix(1);
    return sv;
  };

  std::size_t pos = 0;
  while (pos <= input.size())
  {
    std::size_t plus = input.find('+', pos);
    std::string_view raw = (plus == std::string_view::npos)
                               ? input.substr(pos)
                               : input.substr(pos, plus - pos);
    std::string tok = ascii_lower(trim(raw));
    if (tok.empty()) return KeyChordSpec{};

    if (tok == "ctrl" || tok == "control")
      spec.ctrl = true;
    else if (tok == "shift")
      spec.shift = true;
    else if (tok == "alt")
      spec.alt = true;
    else if (tok == "super" || tok == "cmd" || tok == "meta")
      spec.super = true;
    else
    {
      if (spec.key != KeyCode::None) return KeyChordSpec{}; // duplicate primary key
      if (tok.size() == 1 && tok[0] >= 'a' && tok[0] <= 'z')
        spec.key = static_cast<KeyCode>(static_cast<int>(KeyCode::A) + (tok[0] - 'a'));
      else if (tok.size() == 1 && tok[0] >= '0' && tok[0] <= '9')
        spec.key = static_cast<KeyCode>(static_cast<int>(KeyCode::Digit0) + (tok[0] - '0'));
      else if (tok.size() >= 2 && tok[0] == 'f')
      {
        int n = 0;
        bool ok = true;
        for (std::size_t i = 1; i < tok.size(); ++i)
        {
          if (tok[i] < '0' || tok[i] > '9') { ok = false; break; }
          n = n * 10 + (tok[i] - '0');
        }
        if (!ok || n < 1 || n > 12) return KeyChordSpec{};
        spec.key = static_cast<KeyCode>(static_cast<int>(KeyCode::F1) + (n - 1));
      }
      else if (tok == "escape" || tok == "esc") spec.key = KeyCode::Escape;
      else if (tok == "enter" || tok == "return") spec.key = KeyCode::Enter;
      else if (tok == "tab") spec.key = KeyCode::Tab;
      else if (tok == "space") spec.key = KeyCode::Space;
      else if (tok == "backspace") spec.key = KeyCode::Backspace;
      else if (tok == "delete" || tok == "del") spec.key = KeyCode::Delete;
      else if (tok == "insert" || tok == "ins") spec.key = KeyCode::Insert;
      else if (tok == "left") spec.key = KeyCode::Left;
      else if (tok == "right") spec.key = KeyCode::Right;
      else if (tok == "up") spec.key = KeyCode::Up;
      else if (tok == "down") spec.key = KeyCode::Down;
      else if (tok == "home") spec.key = KeyCode::Home;
      else if (tok == "end") spec.key = KeyCode::End;
      else if (tok == "pageup" || tok == "pgup") spec.key = KeyCode::PageUp;
      else if (tok == "pagedown" || tok == "pgdn") spec.key = KeyCode::PageDown;
      else return KeyChordSpec{};
    }

    if (plus == std::string_view::npos) break;
    pos = plus + 1;
  }

  spec.valid = (spec.key != KeyCode::None);
  return spec;
}
// Keeps requests usable before a native window exists and in the null backend.
// Fullscreen operations must run on the window thread.
enum class InputEventKind
{
  KeyDown,
  Char,
  MouseDown,
  MouseScroll,
  MouseMove,
  Other
};

class WindowActivity
{
public:
  bool fullscreen() const
  {
    if (!is_fullscreen_) return requested_fullscreen_;
    bool const actual = is_fullscreen_();
    if (pending_fullscreen_ && actual == pending_target_)
      pending_fullscreen_ = false;
    return actual;
  }

  void set_fullscreen(bool enabled)
  {
    requested_fullscreen_ = enabled;
    if (!is_fullscreen_)
    {
      pending_fullscreen_ = false;
      return;
    }
    bool const actual = is_fullscreen_();
    if (pending_fullscreen_ && actual == pending_target_)
      pending_fullscreen_ = false;
    if (pending_fullscreen_)
    {
      if (pending_target_ == enabled)
        return;
      pending_target_ = enabled;
      toggle_fullscreen_();
      return;
    }
    if (actual != enabled)
    {
      pending_fullscreen_ = true;
      pending_target_ = enabled;
      toggle_fullscreen_();
    }
  }

  void activate(bool (*is_fullscreen)(), void (*toggle_fullscreen)())
  {
    is_fullscreen_ = is_fullscreen;
    toggle_fullscreen_ = toggle_fullscreen;
    pending_fullscreen_ = false;
    if (is_fullscreen_() != requested_fullscreen_)
    {
      pending_fullscreen_ = true;
      pending_target_ = requested_fullscreen_;
      toggle_fullscreen_();
    }
  }

  void deactivate()
  {
    requested_fullscreen_ = is_fullscreen_();
    pending_fullscreen_ = false;
    is_fullscreen_ = nullptr;
    toggle_fullscreen_ = nullptr;
  }

  void set_focused(bool focused)
  {
    focused_ = focused;
  }

  bool focused() const
  {
    return focused_;
  }

  // Canonical activity filter shared by native event_cb and unit tests.
  bool note_event(InputEventKind kind, bool key_repeat = false,
                  bool nonzero_motion = false, bool pointer_valid = true)
  {
    switch (kind)
    {
      case InputEventKind::KeyDown:
      case InputEventKind::Char:
        if (key_repeat) return false;
        note_input_activity();
        return true;
      case InputEventKind::MouseDown:
      case InputEventKind::MouseScroll:
        note_input_activity();
        return true;
      case InputEventKind::MouseMove:
        if (!focused_ || !pointer_valid || !nonzero_motion) return false;
        note_input_activity();
        return true;
      case InputEventKind::Other:
        return false;
    }
    return false;
  }

  unsigned long long input_activity_sequence() const
  {
    return input_sequence_.load(std::memory_order_relaxed);
  }

  void note_input_activity()
  {
    input_sequence_.fetch_add(1, std::memory_order_relaxed);
  }

  void request_quit()
  {
    quit_requested_.store(true, std::memory_order_relaxed);
  }

  bool quit_requested() const
  {
    return quit_requested_.load(std::memory_order_relaxed);
  }

private:
  bool requested_fullscreen_ = false;
  mutable bool pending_fullscreen_ = false;
  bool pending_target_ = false;
  bool focused_ = true;
  bool (*is_fullscreen_)() = nullptr;
  void (*toggle_fullscreen_)() = nullptr;
  std::atomic<unsigned long long> input_sequence_{0};
  std::atomic<bool> quit_requested_{false};
};
} // namespace ui::detail
