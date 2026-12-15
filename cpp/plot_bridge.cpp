#include "plot_bridge.hpp"

#include "imgui.h"
#include "imnodes.h"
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

void nodes_begin() { ImNodes::BeginNodeEditor(); }
void nodes_end() { ImNodes::EndNodeEditor(); }
void node_begin(int id, std::string const &title, double x, double y)
{
  ImNodes::SetNodeGridSpacePos(id, ImVec2((float)x, (float)y));
  ImNodes::BeginNode(id);
  ImNodes::BeginNodeTitleBar();
  ImGui::TextUnformatted(title.c_str());
  ImNodes::EndNodeTitleBar();
}
void node_end() { ImNodes::EndNode(); }
void node_input(int attr_id, std::string const &label)
{
  ImNodes::BeginInputAttribute(attr_id);
  ImGui::TextUnformatted(label.c_str());
  ImNodes::EndInputAttribute();
}
void node_output(int attr_id, std::string const &label)
{
  ImNodes::BeginOutputAttribute(attr_id);
  ImGui::TextUnformatted(label.c_str());
  ImNodes::EndOutputAttribute();
}
void node_link(int link_id, int from_attr, int to_attr)
{
  ImNodes::Link(link_id, from_attr, to_attr);
}

bool checkbox(std::string const &label, bool value)
{
  auto v = value;
  ImGui::Checkbox(label.c_str(), &v);
  return v;
}

void separator()
{
  ImGui::Separator();
}

void same_line()
{
  ImGui::SameLine();
}

bool begin_table(std::string const &id, int columns)
{
  return ImGui::BeginTable(id.c_str(), columns,
                           ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg);
}

void table_next_row()
{
  ImGui::TableNextRow();
}

bool table_next_column()
{
  return ImGui::TableNextColumn();
}

void end_table()
{
  ImGui::EndTable();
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
