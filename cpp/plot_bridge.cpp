#include "plot_bridge.hpp"

#include "imgui.h"
#include "implot.h"

#include <vector>

namespace
{
std::vector<double> series_x;
std::vector<double> series_y;
} // namespace

namespace ui
{

bool begin_window(std::string const &title)
{
  ImGui::SetNextWindowPos(ImVec2(20, 20), ImGuiCond_FirstUseEver);
  ImGui::SetNextWindowSize(ImVec2(900, 620), ImGuiCond_FirstUseEver);
  return ImGui::Begin(title.c_str());
}

void end_window()
{
  ImGui::End();
}

void text(std::string const &s)
{
  ImGui::TextUnformatted(s.c_str());
}

double slider_double(std::string const &label, double value, double lo, double hi)
{
  auto v = static_cast<float>(value);
  ImGui::SliderFloat(label.c_str(), &v, static_cast<float>(lo), static_cast<float>(hi), "%.3f");
  return v;
}

bool button(std::string const &label)
{
  return ImGui::Button(label.c_str());
}

void series_clear()
{
  series_x.clear();
  series_y.clear();
}

void series_push(double x, double y)
{
  series_x.push_back(x);
  series_y.push_back(y);
}

bool begin_plot(std::string const &title)
{
  return ImPlot::BeginPlot(title.c_str(), ImVec2(-1, 0));
}

void plot_line(std::string const &label)
{
  ImPlot::PlotLine(label.c_str(),
                   series_x.data(),
                   series_y.data(),
                   static_cast<int>(series_x.size()));
}

void end_plot()
{
  ImPlot::EndPlot();
}

} // namespace ui
