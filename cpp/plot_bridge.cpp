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
std::map<std::string, std::vector<double>> named_x;
std::map<std::string, std::vector<double>> named_y;
int pane_color_depth = 0;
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

void set_dark_style()
{
  ImGui::StyleColorsDark();
#ifdef KIT_UI_PLOTS
  ImPlot::StyleColorsDark();
#endif
#ifdef KIT_UI_NODES
  ImNodes::StyleColorsDark();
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

// CI smoke (KIT_SMOKE_COMBO): exercise the ImSearch path a user hits
// opening a combo_search dropdown, which asserts without a context.
void smoke_combo_search()
{
  if (ImGui::Begin("kit-smoke-combo"))
  {
    if (ImSearch::BeginSearch())
    {
      ImSearch::SearchBar();
      ImSearch::SearchableItem("alpha", [](const char *name) {
        ImGui::Selectable(name, false);
      });
      ImSearch::EndSearch();
    }
  }
  ImGui::End();
}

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

double viewport_width() { return ImGui::GetIO().DisplaySize.x; }
double viewport_height() { return ImGui::GetIO().DisplaySize.y; }

bool begin_root(std::string const &title)
{
  auto const display = ImGui::GetIO().DisplaySize;
  ImGui::SetNextWindowPos(ImVec2(0, 0));
  ImGui::SetNextWindowSize(display);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8, 8));
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8, 4));
  return ImGui::Begin(title.c_str(), nullptr,
                      ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                      ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                      ImGuiWindowFlags_NoScrollbar |
                      ImGuiWindowFlags_NoScrollWithMouse |
                      ImGuiWindowFlags_NoBringToFrontOnFocus);
}

void end_root()
{
  ImGui::End();
  ImGui::PopStyleVar(2);
}

bool begin_pane(std::string const &id, double width, double height,
                bool scrollable, double r, double g, double b)
{
  ImGui::PushStyleColor(ImGuiCol_ChildBg,
                        ImVec4((float)r, (float)g, (float)b, 1.0f));
  ++pane_color_depth;
  ImGuiWindowFlags flags = ImGuiWindowFlags_NoScrollbar;
  if (scrollable) flags = ImGuiWindowFlags_None;
  return ImGui::BeginChild(id.c_str(),
                           ImVec2((float)width, (float)height), true, flags);
}

void end_pane()
{
  ImGui::EndChild();
  if (pane_color_depth > 0) { ImGui::PopStyleColor(); --pane_color_depth; }
}

void same_line_at(double x) { ImGui::SameLine((float)x); }
void set_cursor(double x, double y) { ImGui::SetCursorPos(ImVec2((float)x, (float)y)); }
void set_next_item_width(double width) { ImGui::SetNextItemWidth((float)width); }

void text_colored(double r, double g, double b, std::string const &s)
{
  ImGui::TextColored(ImVec4((float)r, (float)g, (float)b, 1.0f), "%s", s.c_str());
}

void text_wrapped(double r, double g, double b, std::string const &s)
{
  ImGui::PushTextWrapPos(0.0f);
  ImGui::TextColored(ImVec4((float)r, (float)g, (float)b, 1.0f), "%s", s.c_str());
  ImGui::PopTextWrapPos();
}

bool selectable(std::string const &label, bool selected)
{
  return ImGui::Selectable(label.c_str(), selected);
}

bool button_width(std::string const &label, double width)
{
  return ImGui::Button(label.c_str(), ImVec2((float)width, 0));
}

void dummy(double width, double height)
{
  ImGui::Dummy(ImVec2((float)width, (float)height));
}

bool begin_table_ex(std::string const &id, int columns, double height)
{
  return ImGui::BeginTable(id.c_str(), columns,
                           ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                           ImGuiTableFlags_ScrollY |
                           ImGuiTableFlags_SizingFixedFit,
                           ImVec2(0, (float)height));
}

void table_setup_column(std::string const &label, double width)
{
  if (width > 0)
    ImGui::TableSetupColumn(label.c_str(),
                            ImGuiTableColumnFlags_WidthFixed, (float)width);
  else
    ImGui::TableSetupColumn(label.c_str(),
                            ImGuiTableColumnFlags_WidthStretch, 1.0f);
}

void table_headers_row() { ImGui::TableHeadersRow(); }

#ifdef KIT_UI_NODES
bool node_selected(int id) { return ImNodes::IsNodeSelected(id); }
void node_select(int id)
{
  if (!ImNodes::IsNodeSelected(id)) ImNodes::SelectNode(id);
}
void node_clear_selection() { ImNodes::ClearNodeSelection(); }
void node_title_color(double r, double g, double b)
{
  ImNodes::PushColorStyle(ImNodesCol_TitleBar,
                          IM_COL32((int)(r*255), (int)(g*255), (int)(b*255), 255));
}
void node_title_color_pop() { ImNodes::PopColorStyle(); }
void node_begin_static(int id, std::string const &title)
{
  ImNodes::BeginNode(id);
  ImNodes::BeginNodeTitleBar();
  ImGui::TextUnformatted(title.c_str());
  ImNodes::EndNodeTitleBar();
}
void node_set_pos(int id, double x, double y)
{
  ImNodes::SetNodeGridSpacePos(id, ImVec2((float)x, (float)y));
}
#endif

void named_series_clear(std::string const &name)
{
  named_x[name].clear();
  named_y[name].clear();
}

void named_series_push(std::string const &name, double x, double y)
{
  named_x[name].push_back(x);
  named_y[name].push_back(y);
}

#ifdef KIT_UI_PLOTS
bool begin_plot_ex(std::string const &title, double width, double height,
                   bool log_x)
{
  if (!ImPlot::BeginPlot(title.c_str(), ImVec2((float)width, (float)height)))
    return false;
  if (log_x) ImPlot::SetupAxisScale(ImAxis_X1, ImPlotScale_Log10);
  ImPlot::SetupAxes("batch", "$/unit");
  return true;
}

void plot_named_line(std::string const &name, std::string const &label,
                     double r, double g, double b, double weight)
{
  ImPlot::SetNextLineStyle(ImVec4((float)r, (float)g, (float)b, 1.0f),
                           (float)weight);
  ImPlot::PlotLine(label.c_str(), named_x[name].data(), named_y[name].data(),
                   static_cast<int>(named_x[name].size()));
}

void plot_named_segments(std::string const &name, std::string const &label,
                         double r, double g, double b, double weight)
{
  ImPlot::SetNextLineStyle(ImVec4((float)r, (float)g, (float)b, 1.0f),
                           (float)weight);
  ImPlot::PlotLine(label.c_str(), named_x[name].data(), named_y[name].data(),
                   static_cast<int>(named_x[name].size()),
                   ImPlotLineFlags_Segments);
}

void plot_vline(double x, std::string const &label,
                double r, double g, double b)
{
  ImPlot::SetNextLineStyle(ImVec4((float)r, (float)g, (float)b, 1.0f), 2.0f);
  ImPlot::PlotInfLines(label.c_str(), &x, 1);
}
#endif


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
