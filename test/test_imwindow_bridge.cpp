// Headless ImGui integration test for cpp/imwindow_bridge.cpp + gavmor/ImWindow.
#include "imwindow_bridge.hpp"
#include "imgui.h"

#include <cassert>
#include <cstdio>
#include <set>

namespace
{
struct FrameLog
{
  std::set<long> invoked;
  int total_calls = 0;
};

void record_cb(long slot_id, void *ud)
{
  auto *log = static_cast<FrameLog *>(ud);
  log->invoked.insert(slot_id);
  ++log->total_calls;
  if (slot_id == 100)
  {
    if (imw::begin_menu("File", true))
    {
      imw::menu_item("New", "Ctrl+N", false, true);
      imw::end_menu();
    }
  }
  else if (slot_id == 200 || slot_id == 201)
  {
    imw::small_button(slot_id == 200 ? "TopBtn" : "LeftBtn");
  }
  else if (slot_id == 300)
  {
    ImGui::TextUnformatted("Status OK");
  }
  else
  {
    ImGui::Text("Panel %ld", slot_id);
  }
}

void step_frame(FrameLog &log)
{
  log.invoked.clear();
  log.total_calls = 0;
  ImGuiIO &io = ImGui::GetIO();
  io.DisplaySize = ImVec2(1280.0f, 800.0f);
  io.DeltaTime = 1.0f / 60.0f;
  ImGui::NewFrame();
  imw::run_frame(&record_cb, &log);
  ImGui::Render();
}
} // namespace

int main()
{
  IMGUI_CHECKVERSION();
  ImGuiContext *ctx = ImGui::CreateContext();
  ImGuiIO &io = ImGui::GetIO();
  io.DisplaySize = ImVec2(1280.0f, 800.0f);
  io.DeltaTime = 1.0f / 60.0f;
  io.IniFilename = nullptr;
  unsigned char *pixels = nullptr;
  int w = 0, h = 0;
  io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);

  assert(imw::init());
  assert(imw::is_initialized());
  imw::set_main_title("Test Studio");

  // Register menu, top toolbar, left toolbar, status bar.
  assert(imw::ensure_menu(100, 0));
  assert(imw::ensure_toolbar(200, 0, 0)); // TOP
  assert(imw::ensure_toolbar(201, 1, 1)); // LEFT
  assert(imw::ensure_status_bar(300, 0));

  // Create and dock 3 panels: panel 1 center, panel 2 right split, panel 3 tabbed with panel 1.
  assert(imw::ensure_panel(1, "Workspace", false, 0, false));
  assert(imw::ensure_panel(2, "Inspector", true, 0, false));
  assert(imw::ensure_panel(3, "Console", true, 0, false));
  assert(imw::dock(1, 0, 0.5, true));
  assert(imw::dock_with(2, 1, 3, 0.3, true));
  assert(imw::dock_with(3, 1, 0, 0.5, false)); // tabbed behind Workspace

  assert(imw::open_panel_count() == 3);
  assert(imw::panel_exists(1) && imw::panel_exists(2) && imw::panel_exists(3));

  // Apply presets and config.
  imw::apply_tab_preset(1); // Chrome
  assert(imw::get_show_tab_shadows() == true);
  imw::apply_tab_preset(2); // Square
  assert(imw::get_show_tab_shadows() == false);
  assert(imw::get_tab_slop_width() == 0.0);
  imw::set_visible_dragger(true);
  assert(imw::get_visible_dragger() == true);
  imw::set_separator_size(7);
  assert(imw::get_separator_size() == 7);

  // Step 2 frames so deferred dock actions settle and layout rects populate.
  FrameLog log;
  step_frame(log);
  step_frame(log);

  // Menu, both toolbars, status bar, and the 2 active split panels (1 & 2) should render.
  // Panel 3 is tabbed behind panel 1 (focus=false), so panel 1 is active, panel 3 is hidden.
  assert(log.invoked.count(100) == 1);
  assert(log.invoked.count(200) == 1);
  assert(log.invoked.count(201) == 1);
  assert(log.invoked.count(300) == 1);
  assert(log.invoked.count(1) == 1);
  assert(log.invoked.count(2) == 1);
  assert(log.invoked.count(3) == 0);
  assert(imw::panel_last_w(1) > 100.0);
  assert(imw::panel_last_w(2) > 100.0);

  // Switch focus to panel 3 (tabbed with panel 1).
  assert(imw::focus_panel(3));
  step_frame(log);
  assert(log.invoked.count(3) == 1);
  assert(log.invoked.count(1) == 0);

  // Destroy all panels and verify live_window_count drops to 0 after one Update.
  imw::destroy_all_panels();
  assert(imw::open_panel_count() == 0);
  step_frame(log);
  assert(imw::live_window_count() == 0);

  imw::shutdown();
  assert(!imw::is_initialized());
  ImGui::DestroyContext(ctx);
  std::printf("test_imwindow_bridge: PASS\n");
  return 0;
}
