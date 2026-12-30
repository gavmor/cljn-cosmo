// Dear ImGui Test Engine bridge (:ui/imgui-test-engine opt-in capability).
// Wraps ocornut/imgui_test_engine (v1.91.5) behind a thin C++ boundary so
// cljn-cosmo GUI apps can be tested via:
//   - Line-delimited EDN RPC over stdio (--test-engine / KIT_TEST_ENGINE=1),
//     executing real ImGuiTestContext commands on the test-engine coroutine
//     thread (pure C++, zero Boehm GC on worker threads).
//   - Built-in headless smoke test (--te-smoke / KIT_TE_SMOKE=1) with optional
//     JUnit XML export (--te-junit PATH / KIT_TE_JUNIT=PATH).
//   - Interactive Test Engine UI (--te-ui / KIT_TE_UI=1) in windowed mode.
#pragma once

#include <functional>
#include <string>

struct ImGuiContext;

namespace kit::imgui_te
{

struct Config
{
  bool rpc_mode = false;
  bool smoke_mode = false;
  bool show_ui = false;
  bool null_backend = false;
  std::string junit_path;
};

// Framebuffer capture callback matching ImGuiScreenCaptureFunc semantics:
// fills top-down RGBA8 `pixels` for rect (x, y, w, h).
using CaptureFn = std::function<bool(unsigned int viewport_id, int x, int y,
                                     int w, int h, unsigned int *pixels)>;

// Initialize ImGuiTestEngine and bind it to `ctx`. Call after ImGui::CreateContext().
void init(ImGuiContext *ctx, Config const &cfg, CaptureFn capture_fn = nullptr);

// Frame lifecycle hooks called from the main GUI loop (null backend or Sokol).
void on_frame_begin();
void on_frame_gui();
void on_frame_end();
void post_swap();

// Non-interactive text/badge/image recording from plot_bridge.cpp so
// [:visible-texts] and [:visible-widgets] can observe plain ImGui::Text().
void record_text_widget(std::string const &label, char const *kind,
                        float x, float y, float w, float h);

// Returns true once queued automated tests (RPC session or smoke test) finish.
bool should_quit();

// Process exit code (0 if all executed tests passed, 1 on failure).
int exit_code();

// Shutdown sequence: call stop() BEFORE ImGui::DestroyContext()/simgui_shutdown(),
// then call destroy() AFTER the ImGui context is destroyed.
void stop();
void destroy();

} // namespace kit::imgui_te
