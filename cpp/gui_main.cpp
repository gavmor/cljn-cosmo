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
#include "fonts/b612_regular.h"
#include "fonts/b612_bold.h"
#ifdef KIT_UI_NODES
#include "imnodes.h"
#endif
#ifdef KIT_UI_PLOTS
#include "implot.h"
#endif
#define SOKOL_IMGUI_IMPL
#include "util/sokol_imgui.h"

#include <jank/c_api.h>

#include <cstdio>
#include <unistd.h>
#include <cstdlib>
#include <cstring>
#include <exception>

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

void init_cb()
{
  ui::debug_log("init_cb: sokol/imgui setup");
  sg_desc desc{};
  desc.environment = sglue_environment();
  desc.logger.func = slog_func;
  sg_setup(&desc);

  simgui_desc_t simgui_desc{};
  simgui_desc.logger.func = slog_func;
  simgui_desc.no_default_font = true; // B612 below replaces ProggyClean
  simgui_setup(&simgui_desc);

  // B612 (Airbus/PolarSys cockpit font, OFL-1.1, cpp/fonts/OFL.txt),
  // embedded compressed-base85; first font added is the default.
  ImGuiIO &io = ImGui::GetIO();
  ImFont *regular = io.Fonts->AddFontFromMemoryCompressedBase85TTF(
      B612_Regular_compressed_data_base85, 15.0f);
  kit_bold_font = io.Fonts->AddFontFromMemoryCompressedBase85TTF(
      B612_Bold_compressed_data_base85, 15.0f);
  if (!regular) io.Fonts->AddFontDefault();
  simgui_font_tex_desc_t font_desc{};
  simgui_create_fonts_texture(&font_desc);

  // Bridge contexts after simgui_setup creates the ImGui context.
  // ImSearch backs ui.combo_search (core capability): always create.
  ImSearch::CreateContext();
#ifdef KIT_UI_PLOTS
  ImPlot::CreateContext();
#endif
#ifdef KIT_UI_NODES
  ImNodes::CreateContext();
#endif

  pass_action.colors[0].load_action = SG_LOADACTION_CLEAR;
  pass_action.colors[0].clear_value = { 0.10f, 0.11f, 0.13f, 1.0f };
}

void frame_cb()
{
  simgui_frame_desc_t frame{};
  frame.width = sapp_width();
  frame.height = sapp_height();
  frame.delta_time = sapp_frame_duration();
  frame.dpi_scale = sapp_dpi_scale();
  simgui_new_frame(&frame);

  elapsed += frame.delta_time;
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
  if (std::getenv("KIT_SMOKE_COMBO"))
    ui::smoke_combo_search();

  sg_pass pass{};
  pass.action = pass_action;
  pass.swapchain = sglue_swapchain();
  sg_begin_pass(&pass);
  simgui_render();
  sg_end_pass();
  sg_commit();

  ++frame_count;
  if (frame_limit > 0 && frame_count >= frame_limit)
  {
    sapp_request_quit();
  }
}

void event_cb(sapp_event const *ev)
{
  simgui_handle_event(ev);
}

void cleanup_cb()
{
  std::printf("gui: %ld frames, %.2f s elapsed\n", frame_count, elapsed);
  ImSearch::DestroyContext();
#ifdef KIT_UI_NODES
  ImNodes::DestroyContext();
#endif
#ifdef KIT_UI_PLOTS
  ImPlot::DestroyContext();
#endif
  simgui_shutdown();
  sg_shutdown();
}
} // namespace

// Read by app.core via cpp/gui_elapsed_seconds (declared in plot_bridge.hpp).
extern "C" double gui_elapsed_seconds()
{
  return elapsed;
}

int main(int argc, char const **argv)
{
  if (char const *env = std::getenv("JANK_GUI_FRAMES"))
  {
    frame_limit = std::atol(env);
  }

  auto const fn = [](int const, char const **) {
    ui::debug_log("loading clojure.core");
    jank_load_clojure_core();
#define JANK_MODULE(ns, load_fn) jank_module_register(ns, &load_fn);
#include "modules.inc"
#undef JANK_MODULE
    ui::debug_log("loading entry module");
    JANK_GUI_ENTRY_LOAD_FN();
    ui::debug_log("entry loaded; starting sapp_run");
    draw_frame_var = jank_var_intern_c(JANK_GUI_ENTRY_NS, "draw-frame!");

    sapp_desc desc{};
    desc.init_cb = init_cb;
    desc.frame_cb = frame_cb;
    desc.cleanup_cb = cleanup_cb;
    desc.event_cb = event_cb;
    desc.width = 1280;
    desc.height = 800;
    if (auto const *w = std::getenv("KIT_WINDOW_W")) desc.width = std::atoi(w);
    if (auto const *h = std::getenv("KIT_WINDOW_H")) desc.height = std::atoi(h);
    desc.window_title = "jank + Dear ImGui + ImPlot (APE)";
    desc.high_dpi = true;
    desc.enable_clipboard = true;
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
    return 0;
  };
  int const rc = jank_init_static(argc, argv, /*init_default_ctx=*/1, fn);
  // Same cosmocc 5.1 teardown segfault as ape_main (Windows GUI:
  // frames print, then SIGSEGV in static teardown). Skip it.
  std::fflush(nullptr);
  _Exit(rc);
}
