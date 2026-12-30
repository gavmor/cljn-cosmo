// GUI entrypoint: sokol_app owns the event loop, jank owns the frame.
// main() enters jank_init_static and runs sapp_run inside its callback so
// the jank runtime context stays alive for the whole loop; frame_cb calls
// <entry-ns>/draw-frame! once per frame. All GUI/GL work stays on this
// thread (cosmo_dlopen TLS hazards on worker threads).
//
// Headless smoke test: JANK_GUI_FRAMES=N quits after N frames and prints
// the count, so CI/Xvfb can verify the loop actually ran.
#define SOKOL_GLCORE
#define SOKOL_NO_ENTRY
#include "sokol_app.h"
#include "sokol_gfx.h"
#include "sokol_glue.h"
#include "sokol_log.h"

#include "imgui.h"
#include "imsearch.h"
#include "plot_bridge.hpp"
#include "gui_bridge.hpp"
#include "palanteer_bridge.hpp"
#include "window_activity.hpp"
#include "fonts/b612_regular.h"
#include "fonts/b612_bold.h"
#ifdef KIT_UI_NODES
#include "imnodes.h"
#endif
#ifdef KIT_UI_PLOTS
#include "implot.h"
#endif
#ifdef KIT_UI_IMWINDOW
#include "imwindow_bridge.hpp"
#endif
#ifdef KIT_UI_TEST_DRIVER
#include "kit_test_driver.hpp"
#include <cosmo.h>
#include <vector>
extern "C" void glReadPixels(int x, int y, int width, int height,
                             unsigned int format, unsigned int type, void *pixels);
#endif
#ifdef KIT_UI_IMGUI_TEST_ENGINE
#include "imgui_te_bridge.hpp"
#include <cosmo.h>
extern "C" void glReadPixels(int x, int y, int width, int height,
                             unsigned int format, unsigned int type, void *pixels);
#endif
#define SOKOL_IMGUI_IMPL
#include "util/sokol_imgui.h"

#include <jank/c_api.h>

#include <chrono>
#include <cstdio>
#include <unistd.h>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <vector>

#define JANK_MODULE(ns, load_fn) extern "C" void load_fn();
#include "modules.inc"
#undef JANK_MODULE
#ifndef JANK_GUI_ENTRY_NS
#define JANK_GUI_ENTRY_NS "app.core"
#endif
#ifndef JANK_GUI_ENTRY_LOAD_FN
#define JANK_GUI_ENTRY_LOAD_FN jank_load_app_core
#endif
extern "C" void JANK_GUI_ENTRY_LOAD_FN();

ImFont *kit_bold_font = nullptr;

namespace
{
sg_pass_action pass_action;
jank_object_ref draw_frame_var = nullptr;
long frame_count = 0;
long frame_limit = 0; // 0 = run until window closes
double elapsed = 0.0;
kit::gui::EventQueue<1024> bridge_event_queue;
std::vector<kit::gui::BridgeEvent> frame_events;
kit::gui::CaptureSnapshot frame_capture{};
kit::gui::FullscreenState fullscreen_state;

bool test_driver_mode = false;
bool null_backend_mode = false;
#ifdef KIT_UI_IMGUI_TEST_ENGINE
kit::imgui_te::Config te_cfg{};
int te_exit_code = 0;
#endif
ui::detail::WindowActivity window_activity;

void reconcile_fullscreen()
{
  fullscreen_state.sync_observed(sapp_is_fullscreen());
  if (fullscreen_state.needs_toggle())
  {
    fullscreen_state.mark_toggle_dispatched();
    window_activity.set_fullscreen(fullscreen_state.desired());
  }
}
int init_window_w = 1280;
int init_window_h = 800;

void load_kit_fonts(ImGuiIO &io)
{
  // B612 (Airbus/PolarSys cockpit font, OFL-1.1, cpp/fonts/OFL.txt),
  // embedded compressed-base85; first font added is the default.
  ImFont *regular = io.Fonts->AddFontFromMemoryCompressedBase85TTF(
      B612_Regular_compressed_data_base85, 15.0f);
  kit_bold_font = io.Fonts->AddFontFromMemoryCompressedBase85TTF(
      B612_Bold_compressed_data_base85, 15.0f);
  if (!regular) io.Fonts->AddFontDefault();
}

void call_draw_frame()
{
  pal::Scope s("frame/draw-frame!");
  ui::set_frame_no(frame_count + 1);
  if (frame_count == 0) ui::debug_log("frame 1: calling draw-frame!");
  try { jank_call0(jank_deref(draw_frame_var)); }
  catch (std::exception const &e) {
    std::fprintf(stderr, "[kit-debug] C++ exception in draw-frame! frame %ld: %s; last ui call: %s\n",
                 frame_count + 1, e.what(), ui::last_ui_call());
    throw;
  }
  catch (...) {
    std::fprintf(stderr, "[kit-debug] jank/unknown exception in draw-frame! frame %ld; last ui call: %s\n",
                 frame_count + 1, ui::last_ui_call());
    throw;
  }
  if (frame_count == 0) ui::debug_log("frame 1: draw-frame! returned");
}

#ifdef KIT_UI_TEST_DRIVER
std::string capture_gl_screenshot(std::string const &path)
{
  if (!(IsLinux() || IsFreebsd() || IsOpenbsd() || IsNetbsd()))
    return "[:err {:code :unsupported-platform :msg \"OpenGL framebuffer screenshot requires Linux/BSD Xvfb backend\"}]";
  int w = sapp_width();
  int h = sapp_height();
  if (w <= 0 || h <= 0)
    return "[:err {:code :screenshot-failed :msg \"Framebuffer dimensions are zero\"}]";
  std::vector<unsigned char> rgba(static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
  constexpr unsigned int kGL_RGBA = 0x1908;
  constexpr unsigned int kGL_UNSIGNED_BYTE = 0x1401;
  glReadPixels(0, 0, w, h, kGL_RGBA, kGL_UNSIGNED_BYTE, rgba.data());
  return kit::test_driver::write_rgba_png(path, w, h, rgba.data());
}

int run_null_backend_loop()
{
  pal::Scope loop_init("init/null-backend");
  ui::debug_log("null-backend: headless ImGui setup (no display/GL)");
  IMGUI_CHECKVERSION();
  ImGuiContext *ctx = ImGui::CreateContext();
  ImGuiIO &io = ImGui::GetIO();
  io.DisplaySize = ImVec2(static_cast<float>(init_window_w), static_cast<float>(init_window_h));
  io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
  io.DeltaTime = 1.0f / 60.0f;
  io.IniFilename = nullptr;
  io.BackendPlatformName = "kit_null";
  io.BackendRendererName = "kit_null";
  load_kit_fonts(io);
  unsigned char *pixels = nullptr;
  int tex_w = 0, tex_h = 0;
  io.Fonts->GetTexDataAsRGBA32(&pixels, &tex_w, &tex_h);

  ImSearch::CreateContext();
#ifdef KIT_UI_PLOTS
  ImPlot::CreateContext();
#endif
#ifdef KIT_UI_NODES
  ImNodes::CreateContext();
#endif

  kit::test_driver::install_hooks(ctx);
  kit::test_driver::set_screenshot_runner(nullptr); // returns :null-backend error
  kit::test_driver::set_frame_runner([] {
    using clock = std::chrono::steady_clock;
    auto const t0 = clock::now();
    pal::Scope fs("frame");
    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2(static_cast<float>(init_window_w), static_cast<float>(init_window_h));
    io.DeltaTime = 1.0f / 60.0f;
    kit::test_driver::begin_frame(io);
    {
      pal::Scope nf("frame/imgui-new-frame");
      ImGui::NewFrame();
    }
    elapsed += io.DeltaTime;
    auto const t_draw0 = clock::now();
    call_draw_frame();
    auto const t_draw1 = clock::now();
    if (std::getenv("KIT_SMOKE_COMBO"))
      ui::smoke_combo_search();
    auto const t_ren0 = clock::now();
    {
      pal::Scope rs("frame/imgui-render");
      ImGui::Render();
    }
    auto const t_ren1 = clock::now();
    kit::test_driver::end_frame();
    ++frame_count;
    if (pal::enabled())
    {
      double const total_ms = std::chrono::duration<double, std::milli>(t_ren1 - t0).count();
      double const draw_ms = std::chrono::duration<double, std::milli>(t_draw1 - t_draw0).count();
      double const ren_ms = std::chrono::duration<double, std::milli>(t_ren1 - t_ren0).count();
      pal::data_double("frame_total##ms", total_ms);
      pal::data_double("draw_frame##ms", draw_ms);
      pal::data_double("imgui_render##ms", ren_ms);
      if (ImDrawData const *dd = ImGui::GetDrawData())
      {
        pal::data_i64("imgui_vertices##count", dd->TotalVtxCount);
        pal::data_i64("imgui_indices##count", dd->TotalIdxCount);
      }
      pal::record_gc_stats();
    }
  });

  if (test_driver_mode)
  {
    kit::test_driver::run_stdio_loop_sync();
  }
  else
  {
    long n = frame_limit > 0 ? frame_limit : 10;
    for (long i = 0; i < n && !window_activity.quit_requested(); ++i)
      kit::test_driver::step_frames(1);
    std::printf("gui-null: %ld frames, %.2f s elapsed\n", frame_count, elapsed);
  }

#ifdef KIT_UI_IMWINDOW
  imw::shutdown();
#endif
  ImSearch::DestroyContext();
#ifdef KIT_UI_NODES
  ImNodes::DestroyContext();
#endif
#ifdef KIT_UI_PLOTS
  ImPlot::DestroyContext();
#endif
  ImGui::DestroyContext(ctx);
  return 0;
}
#endif

#ifdef KIT_UI_IMGUI_TEST_ENGINE
bool capture_gl_rect(unsigned int /*viewport_id*/, int x, int y, int w, int h,
                     unsigned int *pixels)
{
  if (!(IsLinux() || IsFreebsd() || IsOpenbsd() || IsNetbsd())) return false;
  int fb_w = sapp_width();
  int fb_h = sapp_height();
  if (w <= 0 || h <= 0 || fb_w <= 0 || fb_h <= 0 || !pixels) return false;
  int y2 = fb_h - (y + h);
  if (y2 < 0) y2 = 0;
  constexpr unsigned int kGL_RGBA = 0x1908;
  constexpr unsigned int kGL_UNSIGNED_BYTE = 0x1401;
  glReadPixels(x, y2, w, h, kGL_RGBA, kGL_UNSIGNED_BYTE, pixels);
  // Flip vertically from OpenGL bottom-left to top-left RGBA8.
  size_t stride = static_cast<size_t>(w) * 4;
  std::vector<unsigned char> tmp(stride);
  auto *base = reinterpret_cast<unsigned char *>(pixels);
  for (int row = 0; row < h / 2; ++row)
  {
    unsigned char *a = base + static_cast<size_t>(row) * stride;
    unsigned char *b = base + static_cast<size_t>(h - 1 - row) * stride;
    std::memcpy(tmp.data(), a, stride);
    std::memcpy(a, b, stride);
    std::memcpy(b, tmp.data(), stride);
  }
  return true;
}

int run_null_backend_te_loop()
{
  ui::debug_log("null-backend-te: headless ImGui + ImGuiTestEngine setup (no display/GL)");
  IMGUI_CHECKVERSION();
  ImGuiContext *ctx = ImGui::CreateContext();
  ImGuiIO &io = ImGui::GetIO();
  io.DisplaySize = ImVec2(static_cast<float>(init_window_w), static_cast<float>(init_window_h));
  io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
  io.DeltaTime = 1.0f / 60.0f;
  io.IniFilename = nullptr;
  io.BackendPlatformName = "kit_null";
  io.BackendRendererName = "kit_null";
  load_kit_fonts(io);
  unsigned char *pixels = nullptr;
  int tex_w = 0, tex_h = 0;
  io.Fonts->GetTexDataAsRGBA32(&pixels, &tex_w, &tex_h);

  ImSearch::CreateContext();
#ifdef KIT_UI_PLOTS
  ImPlot::CreateContext();
#endif
#ifdef KIT_UI_NODES
  ImNodes::CreateContext();
#endif

  te_cfg.null_backend = true;
  kit::imgui_te::init(ctx, te_cfg, nullptr);

  while (!window_activity.quit_requested())
  {
    if (frame_limit > 0 && frame_count >= frame_limit) break;
    if (kit::imgui_te::should_quit()) break;

    io.DisplaySize = ImVec2(static_cast<float>(init_window_w), static_cast<float>(init_window_h));
    io.DeltaTime = 1.0f / 60.0f;
    kit::imgui_te::on_frame_begin();
    ImGui::NewFrame();
    elapsed += io.DeltaTime;
    call_draw_frame();
    if (std::getenv("KIT_SMOKE_COMBO"))
      ui::smoke_combo_search();
    kit::imgui_te::on_frame_gui();
    ImGui::Render();
    kit::imgui_te::on_frame_end();
    kit::imgui_te::post_swap();
    ++frame_count;
  }

  te_exit_code = kit::imgui_te::exit_code();
  kit::imgui_te::stop();
  ImSearch::DestroyContext();
#ifdef KIT_UI_NODES
  ImNodes::DestroyContext();
#endif
#ifdef KIT_UI_PLOTS
  ImPlot::DestroyContext();
#endif
  ImGui::DestroyContext(ctx);
  kit::imgui_te::destroy();
  return te_exit_code;
}
#endif

void init_cb()
{
  pal::Scope s("startup/init-cb");
  window_activity.activate(sapp_is_fullscreen, sapp_toggle_fullscreen);
  ui::debug_log("init_cb: sokol/imgui setup");
  IMGUI_CHECKVERSION();
  {
    pal::Scope sg_s("init/sokol-gfx");
    sg_desc desc{};
    desc.environment = sglue_environment();
    desc.logger.func = slog_func;
    sg_setup(&desc);
  }

  {
    pal::Scope si_s("init/sokol-imgui");
    simgui_desc_t simgui_desc{};
    simgui_desc.logger.func = slog_func;
    simgui_desc.no_default_font = true; // B612 below replaces ProggyClean
    simgui_setup(&simgui_desc);
  }

  {
    pal::Scope f_s("init/load-fonts");
    ImGuiIO &io = ImGui::GetIO();
    load_kit_fonts(io);
    simgui_font_tex_desc_t font_desc{};
    simgui_create_fonts_texture(&font_desc);
  }

  // Bridge contexts after simgui_setup creates the ImGui context.
  // ImSearch backs ui.combo_search (core capability): always create.
  ImSearch::CreateContext();
#ifdef KIT_UI_PLOTS
  ImPlot::CreateContext();
#endif
#ifdef KIT_UI_NODES
  ImNodes::CreateContext();
#endif

#ifdef KIT_UI_TEST_DRIVER
  if (test_driver_mode)
  {
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    kit::test_driver::install_hooks(ImGui::GetCurrentContext());
    kit::test_driver::start_stdio_thread();
  }
#endif
#ifdef KIT_UI_IMGUI_TEST_ENGINE
  if (te_cfg.rpc_mode || te_cfg.smoke_mode || te_cfg.show_ui)
  {
    te_cfg.null_backend = false;
    kit::imgui_te::init(ImGui::GetCurrentContext(), te_cfg, capture_gl_rect);
  }
#endif

  pass_action.colors[0].load_action = SG_LOADACTION_CLEAR;
  pass_action.colors[0].clear_value = { 0.10f, 0.11f, 0.13f, 1.0f };
  pal::record_gc_stats();
}

void frame_cb()
{
  using clock = std::chrono::steady_clock;
  auto const t0 = clock::now();
  pal::Scope fs("frame");

  bool td_quit = false;
#ifdef KIT_UI_TEST_DRIVER
  if (test_driver_mode)
    kit::test_driver::poll_stdio_frame(ImGui::GetIO(), td_quit);
#endif
#ifdef KIT_UI_IMGUI_TEST_ENGINE
  kit::imgui_te::on_frame_begin();
#endif

  // Sample ImGui capture flags before simgui_new_frame (documented boundary)
  // and drain raw bridge events in FIFO order without double-forwarding to ImGui.
  {
    pal::Scope ev_s("frame/drain-events");
    frame_events.clear();
    bool overflowed = bridge_event_queue.drain(frame_events);
    {
      ImGuiIO const &io = ImGui::GetIO();
      // BeforeNewFrame reflects the WantCapture* flags computed on frame_count (previous frame).
      frame_capture.frame_index = static_cast<std::uint64_t>(frame_count);
      frame_capture.timing = kit::gui::CaptureTiming::BeforeNewFrame;
      frame_capture.want_capture_mouse = io.WantCaptureMouse;
      frame_capture.want_capture_mouse_unless_popup_close = io.WantCaptureMouseUnlessPopupClose;
      frame_capture.want_capture_keyboard = io.WantCaptureKeyboard;
      frame_capture.want_text_input = io.WantTextInput;
      frame_capture.overflowed = overflowed;
    }
    reconcile_fullscreen();
  }

  simgui_frame_desc_t frame{};
  {
    pal::Scope nf_s("frame/simgui-new-frame");
    frame.width = sapp_width();
    frame.height = sapp_height();
    frame.delta_time = sapp_frame_duration();
    frame.dpi_scale = sapp_dpi_scale();
    simgui_new_frame(&frame);
  }

  elapsed += frame.delta_time;
  auto const t_draw0 = clock::now();
  call_draw_frame();
  auto const t_draw1 = clock::now();
  if (std::getenv("KIT_SMOKE_COMBO"))
    ui::smoke_combo_search();
#ifdef KIT_UI_IMGUI_TEST_ENGINE
  kit::imgui_te::on_frame_gui();
#endif

  auto const t_ren0 = clock::now();
  {
    pal::Scope ren_s("frame/sg-render");
    sg_pass pass{};
    pass.action = pass_action;
    pass.swapchain = sglue_swapchain();
    sg_begin_pass(&pass);
    simgui_render();
    sg_end_pass();
#ifdef KIT_UI_TEST_DRIVER
    if (test_driver_mode)
      kit::test_driver::finish_stdio_frame(capture_gl_screenshot);
#endif
    sg_commit();
  }
  auto const t_ren1 = clock::now();
#ifdef KIT_UI_IMGUI_TEST_ENGINE
  kit::imgui_te::on_frame_end();
  kit::imgui_te::post_swap();
  if (kit::imgui_te::should_quit())
    td_quit = true;
#endif

  ++frame_count;
  if (pal::enabled())
  {
    double const total_ms = std::chrono::duration<double, std::milli>(t_ren1 - t0).count();
    double const draw_ms = std::chrono::duration<double, std::milli>(t_draw1 - t_draw0).count();
    double const ren_ms = std::chrono::duration<double, std::milli>(t_ren1 - t_ren0).count();
    pal::data_double("frame_total##ms", total_ms);
    pal::data_double("draw_frame##ms", draw_ms);
    pal::data_double("sg_render##ms", ren_ms);
    if (ImDrawData const *dd = ImGui::GetDrawData())
    {
      pal::data_i64("imgui_vertices##count", dd->TotalVtxCount);
      pal::data_i64("imgui_indices##count", dd->TotalIdxCount);
    }
    pal::record_gc_stats();
  }
  if (td_quit || window_activity.quit_requested() ||
      (frame_limit > 0 && frame_count >= frame_limit))
  {
    sapp_request_quit();
  }
}

void event_cb(sapp_event const *ev)
{
  if (ev)
  {
    switch (ev->type)
    {
      case SAPP_EVENTTYPE_FOCUSED:
        window_activity.set_focused(true);
        break;
      case SAPP_EVENTTYPE_UNFOCUSED:
        window_activity.set_focused(false);
        break;
      case SAPP_EVENTTYPE_KEY_DOWN:
        window_activity.note_event(ui::detail::InputEventKind::KeyDown, ev->key_repeat);
        break;
      case SAPP_EVENTTYPE_CHAR:
        window_activity.note_event(ui::detail::InputEventKind::Char, ev->key_repeat);
        break;
      case SAPP_EVENTTYPE_MOUSE_DOWN:
        window_activity.note_event(ui::detail::InputEventKind::MouseDown);
        break;
      case SAPP_EVENTTYPE_MOUSE_SCROLL:
        window_activity.note_event(ui::detail::InputEventKind::MouseScroll);
        break;
      case SAPP_EVENTTYPE_FILES_DROPPED:
        for (int i = 0; i < sapp_get_num_dropped_files(); ++i)
          ui::note_dropped_file(sapp_get_dropped_file_path(i));
        break;
      case SAPP_EVENTTYPE_MOUSE_MOVE:
        window_activity.note_event(
            ui::detail::InputEventKind::MouseMove,
            /*key_repeat=*/false,
            ev->mouse_dx != 0.0f || ev->mouse_dy != 0.0f,
            !ImGui::GetCurrentContext() || ImGui::IsMousePosValid());
        break;
      default:
        break;
    }
  }
  // Sole ImGui forwarding path (never double-forward when draining bridge queue).
  simgui_handle_event(ev);
  if (!ev) return;

  kit::gui::BridgeEvent copy{};
  switch (ev->type)
  {
    case SAPP_EVENTTYPE_KEY_DOWN:
    case SAPP_EVENTTYPE_KEY_UP:
      copy.type = kit::gui::EventType::Key;
      copy.key_or_codepoint = static_cast<std::uint32_t>(ev->key_code);
      copy.down = (ev->type == SAPP_EVENTTYPE_KEY_DOWN);
      copy.os_repeat = ev->key_repeat;
      bridge_event_queue.push(copy);
      break;
    case SAPP_EVENTTYPE_CHAR:
      copy.type = kit::gui::EventType::Char;
      copy.key_or_codepoint = ev->char_code;
      copy.os_repeat = ev->key_repeat;
      bridge_event_queue.push(copy);
      break;
    case SAPP_EVENTTYPE_MOUSE_MOVE:
      copy.type = kit::gui::EventType::MousePos;
      copy.x = ev->mouse_x;
      copy.y = ev->mouse_y;
      bridge_event_queue.push(copy);
      break;
    case SAPP_EVENTTYPE_MOUSE_DOWN:
    case SAPP_EVENTTYPE_MOUSE_UP:
      copy.type = kit::gui::EventType::MouseButton;
      copy.button = static_cast<std::int32_t>(ev->mouse_button);
      copy.down = (ev->type == SAPP_EVENTTYPE_MOUSE_DOWN);
      copy.x = ev->mouse_x;
      copy.y = ev->mouse_y;
      bridge_event_queue.push(copy);
      break;
    case SAPP_EVENTTYPE_MOUSE_SCROLL:
      copy.type = kit::gui::EventType::MouseWheel;
      copy.x = ev->scroll_x;
      copy.y = ev->scroll_y;
      bridge_event_queue.push(copy);
      break;
    case SAPP_EVENTTYPE_FOCUSED:
    case SAPP_EVENTTYPE_UNFOCUSED:
      copy.type = kit::gui::EventType::Focus;
      copy.focused = (ev->type == SAPP_EVENTTYPE_FOCUSED);
      bridge_event_queue.push(copy);
      break;
    case SAPP_EVENTTYPE_RESIZED:
      copy.type = kit::gui::EventType::Resize;
      copy.width = ev->window_width;
      copy.height = ev->window_height;
      bridge_event_queue.push(copy);
      break;
    default:
      break;
  }
}

void cleanup_cb()
{
  window_activity.deactivate();
#ifdef KIT_UI_TEST_DRIVER
  if (test_driver_mode)
  {
    kit::test_driver::stop_stdio_thread();
    std::fprintf(stderr, "gui: %ld frames, %.2f s elapsed\n", frame_count, elapsed);
  }
  else
#endif
#ifdef KIT_UI_IMGUI_TEST_ENGINE
  if (te_cfg.rpc_mode || te_cfg.smoke_mode || te_cfg.show_ui)
  {
    te_exit_code = kit::imgui_te::exit_code();
    kit::imgui_te::stop();
    std::fprintf(stderr, "gui: %ld frames, %.2f s elapsed\n", frame_count, elapsed);
  }
  else
#endif
  {
    std::printf("gui: %ld frames, %.2f s elapsed\n", frame_count, elapsed);
  }
#ifdef KIT_UI_IMWINDOW
  imw::shutdown();
#endif
  ImSearch::DestroyContext();
#ifdef KIT_UI_NODES
  ImNodes::DestroyContext();
#endif
#ifdef KIT_UI_PLOTS
  ImPlot::DestroyContext();
#endif
  simgui_shutdown();
#ifdef KIT_UI_IMGUI_TEST_ENGINE
  kit::imgui_te::destroy();
#endif
  sg_shutdown();
}
} // namespace

namespace ui
{
bool fullscreen()
{
  return window_activity.fullscreen();
}

void set_fullscreen(bool enabled)
{
  fullscreen_state.request(enabled);
  if (fullscreen_state.needs_toggle())
    fullscreen_state.mark_toggle_dispatched();
  window_activity.set_fullscreen(enabled);
}

unsigned long long input_activity_sequence()
{
  return window_activity.input_activity_sequence();
}

void note_input_activity()
{
  window_activity.note_input_activity();
}

void clear_pending_input()
{
  if (ImGui::GetCurrentContext())
  {
    ImGuiIO &io = ImGui::GetIO();
    io.ClearEventsQueue();
    io.ClearInputKeys();
    io.ClearInputMouse();
  }
}

void request_quit()
{
  window_activity.request_quit();
}

bool quit_requested()
{
  return window_activity.quit_requested();
}
} // namespace ui

// Read by app.core via cpp/gui_elapsed_seconds (declared in plot_bridge.hpp).
extern "C" double gui_elapsed_seconds()
{
  return elapsed;
}

int main(int argc, char const **argv)
{
  pal::init_from_env(JANK_GUI_ENTRY_NS, "cljn-cosmo-gui");
  if (char const *env = std::getenv("JANK_GUI_FRAMES"))
    frame_limit = std::atol(env);
  if (char const *env = std::getenv("KIT_TEST_DRIVER"))
    test_driver_mode = (env[0] != '\0' && std::strcmp(env, "0") != 0);
  if (char const *env = std::getenv("KIT_GUI_NULL"))
    null_backend_mode = (env[0] != '\0' && std::strcmp(env, "0") != 0);
#ifdef KIT_UI_IMGUI_TEST_ENGINE
  if (char const *env = std::getenv("KIT_TEST_ENGINE"))
    te_cfg.rpc_mode = (env[0] != '\0' && std::strcmp(env, "0") != 0);
  if (char const *env = std::getenv("KIT_TE_SMOKE"))
    te_cfg.smoke_mode = (env[0] != '\0' && std::strcmp(env, "0") != 0);
  if (char const *env = std::getenv("KIT_TE_UI"))
    te_cfg.show_ui = (env[0] != '\0' && std::strcmp(env, "0") != 0);
  if (char const *env = std::getenv("KIT_TE_JUNIT"))
    if (env[0] != '\0') te_cfg.junit_path = env;
#endif
  for (int i = 1; i < argc; ++i)
  {
    if (std::strcmp(argv[i], "--test-driver") == 0) test_driver_mode = true;
    else if (std::strcmp(argv[i], "--null-backend") == 0) null_backend_mode = true;
#ifdef KIT_UI_IMGUI_TEST_ENGINE
    else if (std::strcmp(argv[i], "--test-engine") == 0) te_cfg.rpc_mode = true;
    else if (std::strcmp(argv[i], "--te-smoke") == 0) te_cfg.smoke_mode = true;
    else if (std::strcmp(argv[i], "--te-ui") == 0) te_cfg.show_ui = true;
    else if (std::strcmp(argv[i], "--te-junit") == 0 && i + 1 < argc) te_cfg.junit_path = argv[++i];
#endif
  }
  if (auto const *w = std::getenv("KIT_WINDOW_W")) init_window_w = std::atoi(w);
  if (auto const *h = std::getenv("KIT_WINDOW_H")) init_window_h = std::atoi(h);

  auto const fn = [](int const, char const **) {
    ui::debug_log("loading clojure.core");
    {
      pal::Scope s("startup/clojure.core");
      jank_load_clojure_core();
    }
    {
      pal::Scope s("startup/register-modules");
#define JANK_MODULE(ns, load_fn) jank_module_register(ns, &load_fn);
#include "modules.inc"
#undef JANK_MODULE
    }
    ui::debug_log("loading entry module");
    {
      pal::Scope s("startup/load-entry");
      JANK_GUI_ENTRY_LOAD_FN();
      pal::record_gc_stats();
    }
    ui::debug_log("entry loaded; starting GUI loop");
    draw_frame_var = jank_var_intern_c(JANK_GUI_ENTRY_NS, "draw-frame!");

#ifdef KIT_UI_TEST_DRIVER
    if (null_backend_mode)
      return run_null_backend_loop();
#endif
#ifdef KIT_UI_IMGUI_TEST_ENGINE
    if (null_backend_mode)
      return run_null_backend_te_loop();
#endif

    sapp_desc desc{};
    desc.init_cb = init_cb;
    desc.frame_cb = frame_cb;
    desc.cleanup_cb = cleanup_cb;
    desc.event_cb = event_cb;
    desc.width = init_window_w;
    desc.height = init_window_h;
    desc.window_title = "jank + Dear ImGui + ImPlot (APE)";
    desc.high_dpi = true;
    desc.enable_clipboard = true;
    desc.enable_dragndrop = true;
    desc.max_dropped_files = 4;
    desc.max_dropped_file_path_length = 8192;
    desc.logger.func = [](const char *tag, uint32_t log_level, uint32_t log_item_id,
                          const char *message_or_null, uint32_t line_nr,
                          const char *filename_or_null, void *user_data) {
      if (log_item_id == SAPP_LOGITEM_LINUX_X11_QUERY_SYSTEM_DPI_FAILED &&
          !ui::debug_enabled())
        return;
      slog_func(tag, log_level, log_item_id, message_or_null, line_nr,
                filename_or_null, user_data);
    };
    sapp_run(&desc);
#ifdef KIT_UI_IMGUI_TEST_ENGINE
    return te_exit_code;
#else
    return 0;
#endif
  };
  int const rc = jank_init_static(argc, argv, /*init_default_ctx=*/1, fn);
  // Flush Palanteer before _Exit so offline .pltraw files and TCP streams complete cleanly.
  pal::shutdown();
  // Same cosmocc 5.1 teardown segfault as ape_main (Windows GUI:
  // frames print, then SIGSEGV in static teardown). Skip it.
  std::fflush(nullptr);
  _Exit(rc);
}
