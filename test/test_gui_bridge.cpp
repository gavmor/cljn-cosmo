#include "gui_bridge.hpp"

#include <cassert>
#include <cstdio>
#include <vector>

namespace
{

void test_abi_version_check()
{
  assert(kit::gui::check_abi(KIT_GUI_BRIDGE_ABI_VERSION));
  assert(!kit::gui::check_abi(KIT_GUI_BRIDGE_ABI_VERSION + 1));
  assert(!kit::gui::check_abi(0));
}

void test_bounded_event_queue_order_and_overflow()
{
  kit::gui::EventQueue<3> q;
  assert(!q.overflowed());

  kit::gui::BridgeEvent e1{};
  e1.type = kit::gui::EventType::Key;
  e1.key_or_codepoint = 65;
  e1.down = true;
  e1.os_repeat = false;

  kit::gui::BridgeEvent e2{};
  e2.type = kit::gui::EventType::Char;
  e2.key_or_codepoint = 'A';

  kit::gui::BridgeEvent e3{};
  e3.type = kit::gui::EventType::MouseButton;
  e3.button = 0;
  e3.down = true;

  kit::gui::BridgeEvent e4{};
  e4.type = kit::gui::EventType::Key;
  e4.key_or_codepoint = 65;
  e4.down = false;

  assert(q.push(e1));
  assert(q.push(e2));
  assert(q.push(e3));
  assert(!q.overflowed());

  // 4th push exceeds capacity 3: must fail and latch overflowed
  assert(!q.push(e4));
  assert(q.overflowed());

  std::vector<kit::gui::BridgeEvent> drained;
  bool was_overflow = q.drain(drained);
  assert(was_overflow);
  assert(!q.overflowed());
  assert(drained.size() == 3);
  assert(drained[0].type == kit::gui::EventType::Key && drained[0].down);
  assert(drained[1].type == kit::gui::EventType::Char && drained[1].key_or_codepoint == 'A');
  assert(drained[2].type == kit::gui::EventType::MouseButton && drained[2].button == 0);

  // Subsequent drain is empty and clean
  drained.clear();
  assert(!q.drain(drained));
  assert(drained.empty());
}

void test_fullscreen_requested_vs_observed_and_restore()
{
  kit::gui::FullscreenState fs;
  assert(!fs.observed());
  assert(!fs.desired());
  assert(!fs.needs_toggle());

  // Save prior observed windowed state (false), request fullscreen
  fs.save_observed_for_restore();
  fs.request(true);
  // Requesting does NOT pretend observed changed immediately
  assert(!fs.observed());
  assert(fs.desired());
  assert(fs.needs_toggle());

  // Once toggle is dispatched, do not blindly toggle again while in-flight
  fs.mark_toggle_dispatched();
  assert(!fs.needs_toggle());

  // Platform reports fullscreen observed
  fs.sync_observed(true);
  assert(fs.observed());
  assert(!fs.needs_toggle());

  // Restore returns to saved windowed state (false)
  fs.request_restore();
  assert(!fs.desired());
  assert(fs.needs_toggle());
  fs.mark_toggle_dispatched();
  fs.sync_observed(false);
  assert(!fs.observed());
  assert(!fs.needs_toggle());

  // Case 2: already fullscreen before override -> restore is a no-op
  fs.sync_observed(true);
  fs.save_observed_for_restore();
  fs.request(true);
  assert(!fs.needs_toggle());
  fs.request_restore();
  assert(fs.desired());
  assert(!fs.needs_toggle());

  // Case 3: WM rejects fullscreen toggle -> in_flight_ expires and resyncs
  kit::gui::FullscreenState rejected(3); // 3-frame deadline
  rejected.request(true);
  assert(rejected.needs_toggle());
  rejected.mark_toggle_dispatched();
  assert(!rejected.needs_toggle());
  rejected.sync_observed(false); // frame 1
  assert(!rejected.needs_toggle());
  rejected.sync_observed(false); // frame 2
  assert(!rejected.needs_toggle());
  rejected.sync_observed(false); // frame 3 -> expires & resyncs desired_=false
  assert(!rejected.desired());
  assert(!rejected.needs_toggle());
  // Future request is NOT permanently wedged
  rejected.request(true);
  assert(rejected.needs_toggle());
}

void test_capture_routing_and_global_activity()
{
  kit::gui::CaptureSnapshot captured{};
  captured.frame_index = 10;
  captured.timing = kit::gui::CaptureTiming::BeforeNewFrame;
  captured.want_capture_keyboard = true;
  captured.want_capture_mouse = true;

  kit::gui::BridgeEvent key_down{};
  key_down.type = kit::gui::EventType::Key;
  key_down.key_or_codepoint = 300; // e.g., F11
  key_down.down = true;
  key_down.os_repeat = false;

  kit::gui::BridgeEvent key_repeat = key_down;
  key_repeat.os_repeat = true;

  // Normal app shortcut suppressed when ImGui wants keyboard
  assert(!kit::gui::app_should_handle_event(key_down, captured));
  // Global activity intentionally sees raw non-repeat key press even when ImGui captures
  assert(kit::gui::is_global_user_activity(key_down));
  // OS repeat does not count as fresh global activity
  assert(!kit::gui::is_global_user_activity(key_repeat));

  // Uncaptured keyboard allows app shortcut
  kit::gui::CaptureSnapshot free_cap = captured;
  free_cap.want_capture_keyboard = false;
  free_cap.want_capture_mouse = false;
  assert(kit::gui::app_should_handle_event(key_down, free_cap));

  // Mouse button obeys want_capture_mouse
  kit::gui::BridgeEvent click{};
  click.type = kit::gui::EventType::MouseButton;
  click.button = 0;
  click.down = true;
  assert(!kit::gui::app_should_handle_event(click, captured));
  assert(kit::gui::app_should_handle_event(click, free_cap));
  assert(kit::gui::is_global_user_activity(click));
}

} // namespace

int main()
{
  test_abi_version_check();
  test_bounded_event_queue_order_and_overflow();
  test_fullscreen_requested_vs_observed_and_restore();
  test_capture_routing_and_global_activity();
  std::printf("all gui_bridge C++ tests passed\n");
  return 0;
}
