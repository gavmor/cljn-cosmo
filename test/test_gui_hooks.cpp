// Headless C++ integration test verifying kit::gui_hooks self-registration
// across linked bridge TUs (implot_bridge.cpp + imnodes_bridge.cpp) with
// zero #ifdefs in the caller.
#include "gui_hooks.hpp"
#include "imnodes_bridge.hpp"
#include "implot_bridge.hpp"
#include "imgui.h"
#include "imnodes.h"
#include "implot.h"

#include <cassert>
#include <cstdio>
#include <vector>

namespace
{

std::vector<int> g_order;

void custom_init() { g_order.push_back(1); }
void custom_shutdown() { g_order.push_back(-1); }
void custom_style(bool dark) { g_order.push_back(dark ? 10 : 11); }
void custom_palette(kit::gui_hooks::Palette const &) { g_order.push_back(20); }

} // namespace

int main()
{
  // Both implot_bridge.cpp and imnodes_bridge.cpp must have self-registered
  // before main() via static kit::gui_hooks::Registrar.
  assert(kit::gui_hooks::registry().count >= 2);

  kit::gui_hooks::register_hooks({custom_init, custom_shutdown, custom_style, custom_palette});

  IMGUI_CHECKVERSION();
  ImGuiContext *ctx = ImGui::CreateContext();
  ImGuiIO &io = ImGui::GetIO();
  io.DisplaySize = ImVec2(800.0f, 600.0f);
  io.DeltaTime = 1.0f / 60.0f;
  io.IniFilename = nullptr;
  unsigned char *pixels = nullptr;
  int w = 0, h = 0;
  io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);

  // Neither ImPlot nor ImNodes context exists yet until run_init().
  assert(ImPlot::GetCurrentContext() == nullptr);
  assert(ImNodes::GetCurrentContext() == nullptr);

  kit::gui_hooks::run_init();
  assert(ImPlot::GetCurrentContext() != nullptr);
  assert(ImNodes::GetCurrentContext() != nullptr);

  kit::gui_hooks::run_style(true);
  kit::gui_hooks::Palette pal{true, {0.1f, 0.1f, 0.1f}, {0.2f, 0.2f, 0.2f},
                              {0.3f, 0.6f, 0.9f}, {0.9f, 0.9f, 0.9f},
                              {0.4f, 0.4f, 0.4f, 1.0f}};
  kit::gui_hooks::run_palette(pal);

  // Exercise one headless frame calling both bridges.
  ImGui::NewFrame();
  if (ImGui::Begin("hooks-test"))
  {
    implot::series_clear();
    implot::series_push(0.0, 1.0);
    implot::series_push(1.0, 2.0);
    if (implot::begin_plot("p"))
    {
      implot::plot_line("s");
      implot::end_plot();
    }
    imnodes::begin_editor();
    imnodes::begin_node(1, "N1", 10.0, 20.0);
    imnodes::begin_input(2, "in");
    imnodes::begin_output(3, "out");
    imnodes::end_node();
    imnodes::end_editor();
  }
  ImGui::End();
  ImGui::Render();

  kit::gui_hooks::run_shutdown();
  assert(ImPlot::GetCurrentContext() == nullptr);
  assert(ImNodes::GetCurrentContext() == nullptr);

  // Custom hook saw init -> style(dark) -> palette -> shutdown.
  assert(g_order.size() == 4);
  assert(g_order[0] == 1);
  assert(g_order[1] == 10);
  assert(g_order[2] == 20);
  assert(g_order[3] == -1);

  ImGui::DestroyContext(ctx);
  std::printf("test_gui_hooks: PASS\n");
  return 0;
}
