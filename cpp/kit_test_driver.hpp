// Headless & Xvfb Dear ImGui test driver adapter (opt-in :ui/test-driver capability).
// Ports & Adapters boundary: all domain assertions and retries stay in pure jank
// (ApplicationForAT); this header exposes only the minimal primitives that cannot
// be built above C++ (step, click, type, visible-widgets, screenshot), returning
// structured EDN Result strings ("[:ok ...]" | "[:err {:code ...}]").
#pragma once

#include <functional>
#include <string>
#include <vector>

struct ImGuiContext;
struct ImGuiIO;

namespace kit::test_driver
{

struct WidgetInfo
{
  std::string label;
  std::string kind;   // "button" | "input" | "tab" | "combo" | "checkbox" | "text"
  float x, y, w, h;
};

// Pure data commands enqueued by jank and interpreted per frame.
struct StepCmd
{
  enum class Kind { ClickLabel, TypeText, ScrollWheel, Screenshot } kind;
  std::string label;
  std::string payload; // text to type, or output PNG path
  double delta_y = 0.0;
};

// Hooked into ImGui's test-engine item callback & frame loop:
void install_hooks(ImGuiContext *ctx);
void begin_frame(ImGuiIO &io);     // clears widget snapshot; pops 1 queued input step
void end_frame();                  // records frame completion

// Host-loop wiring (swappable interpreter: null backend vs Sokol/OpenGL under Xvfb):
void set_frame_runner(std::function<void()> fn);
void set_screenshot_runner(std::function<std::string(std::string const &)> fn);
void set_next_widget_kind_hint(char const *kind);
void record_text_widget(std::string const &label, char const *kind,
                        float x, float y, float w, float h);

// Boundary operations returning EDN-encoded Result strings:
//   [:ok ...]  |  [:err {:code :widget-not-found :label "..." :visible [...]}]
std::string step_frames(int n);
std::string click_label(std::string const &label);
std::string type_text(std::string const &label, std::string const &text);
std::string scroll_wheel(std::string const &label, double delta_y);
std::string drag_label(std::string const &label, double dx, double dy);
std::string press_key(std::string const &chord);
std::string visible_widgets();
std::string capture_screenshot(std::string const &path);

// Line-delimited EDN stdio server (--test-driver) for external host-jank drivers.
// Null backend runs synchronously on main thread; Sokol/OpenGL polls per frame_cb
// so all ImGui, OpenGL, and Boehm-GC work stays strictly on the main thread.
void run_stdio_loop_sync();
void start_stdio_thread();
bool poll_stdio_frame(ImGuiIO &io, bool &quit_requested);
void finish_stdio_frame(std::function<std::string(std::string const &)> screenshot_fn);
void stop_stdio_thread();

// Minimal RGBA (bottom-up glReadPixels) -> PNG encoder using runtime miniz.
std::string write_rgba_png(std::string const &path, int w, int h,
                           unsigned char const *rgba_bottom_up);

} // namespace kit::test_driver
