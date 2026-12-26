#pragma once

#include <atomic>

namespace ui::detail
{
// Keeps requests usable before a native window exists and in the null backend.
// Fullscreen operations must run on the window thread.
class WindowActivity
{
public:
  bool fullscreen() const
  {
    return is_fullscreen_ ? is_fullscreen_() : requested_fullscreen_;
  }

  void set_fullscreen(bool enabled)
  {
    requested_fullscreen_ = enabled;
    if (is_fullscreen_ && is_fullscreen_() != enabled)
      toggle_fullscreen_();
  }

  void activate(bool (*is_fullscreen)(), void (*toggle_fullscreen)())
  {
    is_fullscreen_ = is_fullscreen;
    toggle_fullscreen_ = toggle_fullscreen;
    if (is_fullscreen_() != requested_fullscreen_)
      toggle_fullscreen_();
  }

  void deactivate()
  {
    requested_fullscreen_ = is_fullscreen_();
    is_fullscreen_ = nullptr;
    toggle_fullscreen_ = nullptr;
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
  bool (*is_fullscreen_)() = nullptr;
  void (*toggle_fullscreen_)() = nullptr;
  std::atomic<unsigned long long> input_sequence_{0};
};
} // namespace ui::detail
