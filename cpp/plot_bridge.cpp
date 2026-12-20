#include "plot_bridge.hpp"

#include "imgui.h"
#ifdef KIT_UI_NODES
#include "imnodes.h"
#endif
#include "imsearch.h"
#include "imgui-knobs.h"
#include "imgui_toggle.h"
#ifdef KIT_UI_PLOTS
#include "implot.h"
#endif

#include <cstring>
#include <map>
#include <vector>

namespace
{
std::vector<double> series_x;
std::vector<double> series_y;
} // namespace

namespace ui
{

void set_light_style()
{
  ImGui::StyleColorsLight();
#ifdef KIT_UI_PLOTS
  ImPlot::StyleColorsLight();
#endif
#ifdef KIT_UI_NODES
  ImNodes::StyleColorsLight();
#endif
}

bool begin_window(std::string const &title)
{
  ImGui::SetNextWindowPos(ImVec2(20, 20), ImGuiCond_FirstUseEver);
  ImGui::SetNextWindowSize(ImVec2(1240, 680), ImGuiCond_FirstUseEver);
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

std::string input_text(std::string const &label, std::string const &initial)
{
  static std::map<std::string, std::array<char, 256>> buffers;
  auto &buf = buffers[label];
  if (buf[0] == '\0' && !initial.empty())
    std::strncpy(buf.data(), initial.c_str(), buf.size() - 1);
  ImGui::InputText(label.c_str(), buf.data(), buf.size());
  return std::string(buf.data());
}

#ifdef KIT_UI_NODES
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
#endif

std::string combo_search(std::string const &label, std::string const &current,
                         std::string const &options_csv)
{
  std::string selected = current;
  std::vector<std::string> options;
  std::string cur;
  for (char ch : options_csv)
  {
    if (ch == ',') { options.push_back(cur); cur.clear(); }
    else cur += ch;
  }
  if (!cur.empty()) options.push_back(cur);
  if (ImGui::BeginCombo(label.c_str(), current.c_str()))
  {
    ImGui::PushID(label.c_str());
    if (ImSearch::BeginSearch())
    {
      ImSearch::SearchBar();
      for (auto const &opt : options)
      {
        ImSearch::SearchableItem(opt.c_str(), [&](const char *name) {
          if (ImGui::Selectable(name, selected == name))
            selected = name;
        });
      }
      ImSearch::EndSearch();
    }
    ImGui::PopID();
    ImGui::EndCombo();
  }
  return selected;
}

double knob(std::string const &label, double value, double lo, double hi)
{
  float v = (float)value;
  ImGuiKnobs::Knob(label.c_str(), &v, (float)lo, (float)hi, 0.0f, "%.2f",
                   ImGuiKnobVariant_Tick, 0.0f,
                   ImGuiKnobFlags_ValueTooltip | ImGuiKnobFlags_DragHorizontal);
  return v;
}

bool toggle(std::string const &label, bool value)
{
  ImGui::Toggle(label.c_str(), &value);
  return value;
}

void tooltip(std::string const &text)
{
  if (ImGui::IsItemHovered())
    ImGui::SetTooltip("%s", text.c_str());
}

void progress(double fraction, std::string const &label)
{
  ImGui::ProgressBar((float)fraction, ImVec2(-1, 0), label.c_str());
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

bool begin_child(std::string const &id, double width, double height)
{
  return ImGui::BeginChild(id.c_str(), ImVec2(static_cast<float>(width),
                                              static_cast<float>(height)), true);
}

void end_child()
{
  ImGui::EndChild();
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

#ifdef KIT_UI_PLOTS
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
#endif

} // namespace ui
