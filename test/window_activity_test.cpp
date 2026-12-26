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
}
