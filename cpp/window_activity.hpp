#pragma once

#include <atomic>

namespace ui::detail
{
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

private:
  bool requested_fullscreen_ = false;
  mutable bool pending_fullscreen_ = false;
  bool pending_target_ = false;
  bool focused_ = true;
  bool (*is_fullscreen_)() = nullptr;
  void (*toggle_fullscreen_)() = nullptr;
  std::atomic<unsigned long long> input_sequence_{0};
};
} // namespace ui::detail
