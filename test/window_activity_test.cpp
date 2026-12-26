#include "window_activity.hpp"

#include <cassert>

namespace
{
bool native_fullscreen = false;
int toggles = 0;
bool get_native_fullscreen() { return native_fullscreen; }
void toggle_native_fullscreen() { native_fullscreen = !native_fullscreen; ++toggles; }

void exercise_saver(ui::detail::WindowActivity &window, bool initial_fullscreen)
{
  window.set_fullscreen(initial_fullscreen);
  bool const previous = window.fullscreen();
  window.set_fullscreen(true);
  auto const first_observer = window.input_activity_sequence();
  auto const second_observer = window.input_activity_sequence();
  assert(window.fullscreen());
  assert(window.input_activity_sequence() == first_observer);
  assert(first_observer == second_observer);

  // A frame with no input must not dismiss a newly activated saver.
  assert(window.input_activity_sequence() == first_observer);
  window.note_input_activity();
  assert(window.input_activity_sequence() > first_observer);
  assert(window.input_activity_sequence() > second_observer);
  auto const after_input = window.input_activity_sequence();
  assert(window.input_activity_sequence() == after_input);
  window.set_fullscreen(previous);
  assert(window.fullscreen() == initial_fullscreen);
}
}

int main()
{
  ui::detail::WindowActivity window;
  assert(!window.fullscreen());
  exercise_saver(window, false);
  exercise_saver(window, true);

  // A pre-window request is applied once when the native backend activates.
  window.set_fullscreen(true);
  native_fullscreen = false;
  toggles = 0;
  window.activate(get_native_fullscreen, toggle_native_fullscreen);
  assert(window.fullscreen());
  assert(native_fullscreen && toggles == 1);
  window.set_fullscreen(true);
  assert(toggles == 1);
  exercise_saver(window, false);
  exercise_saver(window, true);

  // Observe fullscreen changes made by the window system, not just requests.
  native_fullscreen = false;
  assert(!window.fullscreen());
  window.deactivate();
  assert(!window.fullscreen());
  int const before = toggles;
  window.set_fullscreen(true);
  assert(window.fullscreen());
  assert(toggles == before);
  window.activate(get_native_fullscreen, toggle_native_fullscreen);
  assert(window.fullscreen());
  assert(toggles == before + 1);

  // Async WM toggle: repeated set_fullscreen(true) before native state flips must not double-toggle.
  bool async_fs = false;
  int async_toggles = 0;
  static bool *async_fs_ptr = nullptr;
  static int *async_toggles_ptr = nullptr;
  async_fs_ptr = &async_fs;
  async_toggles_ptr = &async_toggles;
  ui::detail::WindowActivity async_win;
  async_win.activate(
      []() { return *async_fs_ptr; },
      []() { ++(*async_toggles_ptr); }); // WM has not updated async_fs yet
  async_win.set_fullscreen(true);
  assert(async_toggles == 1);
  async_win.set_fullscreen(true); // second frame while WM still reports false
  assert(async_toggles == 1);
  // Once WM catches up, pending clears and external OS toggle is observed cleanly.
  async_fs = true;
  assert(async_win.fullscreen());
  async_fs = false; // user pressed OS fullscreen exit hotkey
  assert(!async_win.fullscreen());
  async_win.set_fullscreen(true);
  assert(async_toggles == 2);
  // Reversing request while still pending cancels the in-flight toggle.
  async_win.set_fullscreen(false);
  assert(async_toggles == 3);

  // Event classification: key repeat, unfocused motion, and invalid pointer are ignored.
  auto const s0 = async_win.input_activity_sequence();
  assert(!async_win.note_event(ui::detail::InputEventKind::KeyDown, /*key_repeat=*/true));
  assert(!async_win.note_event(ui::detail::InputEventKind::Char, /*key_repeat=*/true));
  assert(async_win.input_activity_sequence() == s0);
  assert(async_win.note_event(ui::detail::InputEventKind::KeyDown, /*key_repeat=*/false));
  assert(async_win.note_event(ui::detail::InputEventKind::Char, /*key_repeat=*/false));
  assert(async_win.input_activity_sequence() == s0 + 2);

  // Invalid pointer or unfocused window ignores mouse motion.
  assert(!async_win.note_event(ui::detail::InputEventKind::MouseMove, false, /*nonzero=*/true, /*valid=*/false));
  assert(!async_win.note_event(ui::detail::InputEventKind::MouseMove, false, /*nonzero=*/false, /*valid=*/true));
  async_win.set_focused(false);
  assert(!async_win.note_event(ui::detail::InputEventKind::MouseMove, false, /*nonzero=*/true, /*valid=*/true));
  assert(async_win.input_activity_sequence() == s0 + 2);
  async_win.set_focused(true);
  assert(async_win.note_event(ui::detail::InputEventKind::MouseMove, false, /*nonzero=*/true, /*valid=*/true));
  assert(async_win.input_activity_sequence() == s0 + 3);

  // Quit request latch (null backend & native orderly shutdown).
  {
    ui::detail::WindowActivity state;
    assert(!state.quit_requested());
    state.request_quit();
    assert(state.quit_requested());
    state.request_quit();
    assert(state.quit_requested());
  }

  // Key chord parser: valid chords, case-insensitivity, whitespace, aliases.
  {
    auto q = ui::detail::parse_key_chord("Ctrl+Q");
    assert(q.valid && q.ctrl && !q.shift && !q.alt && !q.super);
    assert(q.key == ui::detail::KeyCode::Q);

    auto q_lower = ui::detail::parse_key_chord("  control + q ");
    assert(q_lower.valid && q_lower.ctrl && q_lower.key == ui::detail::KeyCode::Q);

    auto multi = ui::detail::parse_key_chord("Shift+Alt+Cmd+F12");
    assert(multi.valid && !multi.ctrl && multi.shift && multi.alt && multi.super);
    assert(multi.key == ui::detail::KeyCode::F12);

    auto esc = ui::detail::parse_key_chord("Esc");
    assert(esc.valid && !esc.ctrl && esc.key == ui::detail::KeyCode::Escape);

    auto digit = ui::detail::parse_key_chord("Ctrl+0");
    assert(digit.valid && digit.ctrl && digit.key == ui::detail::KeyCode::Digit0);

    // Invalid chords must be rejected cleanly.
    assert(!ui::detail::parse_key_chord("").valid);
    assert(!ui::detail::parse_key_chord("Ctrl").valid);
    assert(!ui::detail::parse_key_chord("Ctrl+").valid);
    assert(!ui::detail::parse_key_chord("+Q").valid);
    assert(!ui::detail::parse_key_chord("Ctrl+A+B").valid);
    assert(!ui::detail::parse_key_chord("Ctrl+F13").valid);
    assert(!ui::detail::parse_key_chord("Ctrl+F0").valid);
    assert(!ui::detail::parse_key_chord("Ctrl+Bogus").valid);
  }
}
