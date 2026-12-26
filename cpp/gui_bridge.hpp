// Versioned GUI bridge contract for cljn-cosmo.
//
// Design invariants:
// - Public header is pure C++20: hides all Sokol and Dear ImGui structs.
// - Events are copied by value into kit-owned POD structs (no borrowed pointers).
// - Bounded ring queue latches overflowed instead of silently dropping events.
// - Capture flags are frame-level snapshots tagged with sampling timing, never
//   fabricated as 1:1 per-event ImGui verdicts.
// - Fullscreen separates requested/desired state from platform-observed state
//   and supports idempotent save/restore without blind repeated toggles.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#ifndef KIT_GUI_BRIDGE_ABI_VERSION
#define KIT_GUI_BRIDGE_ABI_VERSION 1u
#endif

namespace kit::gui
{

inline constexpr bool check_abi(std::uint32_t expected_version) noexcept
{
  return expected_version == KIT_GUI_BRIDGE_ABI_VERSION;
}

enum class EventType : std::uint8_t
{
  Key = 0,
  Char = 1,
  MousePos = 2,
  MouseButton = 3,
  MouseWheel = 4,
  Focus = 5,
  Resize = 6,
};

enum class CaptureTiming : std::uint8_t
{
  BeforeNewFrame = 0,
  AfterNewFrame = 1,
};

struct BridgeEvent
{
  EventType type{ EventType::Key };
  std::uint32_t key_or_codepoint{ 0 };
  std::int32_t button{ 0 };
  float x{ 0.0f };
  float y{ 0.0f };
  std::int32_t width{ 0 };
  std::int32_t height{ 0 };
  bool down{ false };
  bool os_repeat{ false };
  bool focused{ false };
};

struct CaptureSnapshot
{
  std::uint64_t frame_index{ 0 };
  CaptureTiming timing{ CaptureTiming::BeforeNewFrame };
  bool want_capture_mouse{ false };
  bool want_capture_mouse_unless_popup_close{ false };
  bool want_capture_keyboard{ false };
  bool want_text_input{ false };
  bool overflowed{ false };
};

// Fixed-capacity FIFO event queue for single-UI-thread callback->frame handoff.
template <std::size_t Capacity = 1024>
class EventQueue
{
public:
  bool push(BridgeEvent const &ev) noexcept
  {
    if (count_ >= Capacity)
    {
      overflowed_ = true;
      return false;
    }
    buf_[tail_] = ev;
    tail_ = (tail_ + 1) % Capacity;
    ++count_;
    return true;
  }

  // Drains all queued events in FIFO order and returns whether overflow occurred
  // since the previous drain.
  bool drain(std::vector<BridgeEvent> &out)
  {
    out.reserve(out.size() + count_);
    while (count_ > 0)
    {
      out.push_back(buf_[head_]);
      head_ = (head_ + 1) % Capacity;
      --count_;
    }
    bool was_overflow = overflowed_;
    overflowed_ = false;
    return was_overflow;
  }

  bool overflowed() const noexcept { return overflowed_; }
  std::size_t size() const noexcept { return count_; }

private:
  std::array<BridgeEvent, Capacity> buf_{};
  std::size_t head_{ 0 };
  std::size_t tail_{ 0 };
  std::size_t count_{ 0 };
  bool overflowed_{ false };
};

// Reconciles requested fullscreen target against platform-observed state.
class FullscreenState
{
public:
  explicit FullscreenState(std::uint32_t max_in_flight_frames = 30) noexcept
    : max_in_flight_frames_(max_in_flight_frames)
  {
  }

  bool observed() const noexcept { return observed_; }
  bool desired() const noexcept { return desired_; }
  bool saved_before_override() const noexcept { return saved_before_override_; }

  void request(bool target) noexcept
  {
    desired_ = target;
    if (desired_ == observed_)
    {
      in_flight_ = false;
      in_flight_frames_ = 0;
    }
  }

  void save_observed_for_restore() noexcept
  {
    saved_before_override_ = observed_;
  }

  void request_restore() noexcept
  {
    request(saved_before_override_);
  }

  bool needs_toggle() const noexcept
  {
    return (desired_ != observed_) && !in_flight_;
  }

  void mark_toggle_dispatched() noexcept
  {
    in_flight_ = true;
    in_flight_frames_ = 0;
  }

  void sync_observed(bool actual) noexcept
  {
    observed_ = actual;
    if (observed_ == desired_)
    {
      in_flight_ = false;
      in_flight_frames_ = 0;
    }
    else if (in_flight_)
    {
      ++in_flight_frames_;
      if (in_flight_frames_ >= max_in_flight_frames_)
      {
        // WM rejected or user canceled transition: clear wedge and resync.
        in_flight_ = false;
        in_flight_frames_ = 0;
        desired_ = observed_;
      }
    }
  }

private:
  std::uint32_t max_in_flight_frames_{ 30 };
  std::uint32_t in_flight_frames_{ 0 };
  bool observed_{ false };
  bool desired_{ false };
  bool saved_before_override_{ false };
  bool in_flight_{ false };
};

// Pure routing policy helpers.
inline bool is_global_user_activity(BridgeEvent const &ev) noexcept
{
  switch (ev.type)
  {
    case EventType::Key:
      return ev.down && !ev.os_repeat;
    case EventType::MouseButton:
      return ev.down;
    case EventType::MouseWheel:
      return true;
    default:
      return false;
  }
}

inline bool app_should_handle_event(BridgeEvent const &ev, CaptureSnapshot const &cap) noexcept
{
  switch (ev.type)
  {
    case EventType::Key:
    case EventType::Char:
      return !cap.want_capture_keyboard;
    case EventType::MousePos:
    case EventType::MouseButton:
    case EventType::MouseWheel:
      return !cap.want_capture_mouse;
    case EventType::Focus:
    case EventType::Resize:
      return true;
  }
  return false;
}

} // namespace kit::gui
