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

ImU32 col32(double r, double g, double b, int a = 255)
{
  auto clamp255 = [](double v) {
    int i = (int)(v * 255.0 + 0.5);
    return i < 0 ? 0 : (i > 255 ? 255 : i);
  };
  return IM_COL32(clamp255(r), clamp255(g), clamp255(b), a);
}

// RAII scoped style pushes: pop on every exit path.
struct StyleColors
{
  int n = 0;
  void push(ImGuiCol idx, ImVec4 col)
  {
    ImGui::PushStyleColor(idx, col);
    ++n;
  }
  ~StyleColors() { if (n) ImGui::PopStyleColor(n); }
};
struct FontScale
{
  FontScale(float scale) { ImGui::SetWindowFontScale(scale); }
  ~FontScale() { ImGui::SetWindowFontScale(1.0f); }
};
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

void set_palette(bool dark, double bg_r, double bg_g, double bg_b,
                 double sf_r, double sf_g, double sf_b,
                 double ac_r, double ac_g, double ac_b,
                 double tx_r, double tx_g, double tx_b)
{
  if (dark) set_dark_style(); else set_light_style();
  auto &style = ImGui::GetStyle();
  style.FrameRounding = 2.0f;
  style.ChildRounding = 2.0f;
  style.WindowRounding = 2.0f;
  ImVec4 bg((float)bg_r, (float)bg_g, (float)bg_b, 1.0f);
  ImVec4 sf((float)sf_r, (float)sf_g, (float)sf_b, 1.0f);
  ImVec4 ac((float)ac_r, (float)ac_g, (float)ac_b, 1.0f);
  ImVec4 tx((float)tx_r, (float)tx_g, (float)tx_b, 1.0f);
  auto mix = [](ImVec4 a, ImVec4 b, float t) {
    return ImVec4(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t,
                  a.z + (b.z - a.z) * t, 1.0f);
  };
  auto *col = style.Colors;
  col[ImGuiCol_WindowBg] = bg;
  col[ImGuiCol_ChildBg] = sf;
  col[ImGuiCol_PopupBg] = sf;
  col[ImGuiCol_Text] = tx;
  {
    ImVec4 dis = mix(tx, bg, 0.45f);
    float v = dis.x > dis.y ? (dis.x > dis.z ? dis.x : dis.z)
                            : (dis.y > dis.z ? dis.y : dis.z);
    // V floor/ceiling so disabled text never vanishes
    if (dark && v < 0.45f) dis = mix(dis, tx, 0.6f);
    if (!dark && v > 0.55f) dis = mix(dis, tx, 0.6f);
    col[ImGuiCol_TextDisabled] = dis;
  }
  col[ImGuiCol_Border] = mix(ac, bg, 0.35f);
  col[ImGuiCol_FrameBg] = mix(sf, tx, dark ? 0.10f : 0.06f);
  col[ImGuiCol_FrameBgHovered] = mix(sf, ac, 0.25f);
  col[ImGuiCol_FrameBgActive] = mix(sf, ac, 0.40f);
  col[ImGuiCol_Button] = mix(sf, ac, 0.35f);
  col[ImGuiCol_ButtonHovered] = mix(sf, ac, 0.55f);
  col[ImGuiCol_ButtonActive] = ac;
  col[ImGuiCol_Header] = mix(sf, ac, 0.45f);
  col[ImGuiCol_HeaderHovered] = mix(sf, ac, 0.60f);
  col[ImGuiCol_HeaderActive] = ac;
  col[ImGuiCol_Separator] = mix(ac, bg, 0.30f);
  col[ImGuiCol_CheckMark] = ac;
  col[ImGuiCol_SliderGrab] = ac;
  col[ImGuiCol_SliderGrabActive] = mix(ac, tx, 0.20f);
  col[ImGuiCol_ScrollbarBg] = sf;
  col[ImGuiCol_ScrollbarGrab] = mix(sf, ac, 0.45f);
}

double elapsed_seconds() { return gui_elapsed_seconds(); }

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

bool button_colored(std::string const &label, double width,
                    double r, double g, double b)
{
  ImVec4 bg((float)r, (float)g, (float)b, 1.0f);
  double lum = 0.299 * r + 0.587 * g + 0.114 * b;
  ImVec4 ink = lum > 0.55 ? ImVec4(0.10f, 0.08f, 0.05f, 1.0f)
                          : ImVec4(0.97f, 0.95f, 0.90f, 1.0f);
  StyleColors scope;
  scope.push(ImGuiCol_Button, bg);
  scope.push(ImGuiCol_ButtonHovered,
             ImVec4(bg.x * 1.15f, bg.y * 1.15f, bg.z * 1.15f, 1.0f));
  scope.push(ImGuiCol_ButtonActive,
             ImVec4(bg.x * 0.85f, bg.y * 0.85f, bg.z * 0.85f, 1.0f));
  scope.push(ImGuiCol_Text, ink);
  return ImGui::Button(label.c_str(), ImVec2((float)width, 0));
}

void text_strikethrough(double r, double g, double b,
                        std::string const &s)
{
  ImVec2 pos = ImGui::GetCursorScreenPos();
  ImGui::TextColored(ImVec4((float)r, (float)g, (float)b, 1.0f),
                     "%s", s.c_str());
  ImVec2 size = ImGui::CalcTextSize(s.c_str());
  float y = pos.y + size.y * 0.55f;
  ImGui::GetWindowDrawList()->AddLine(
      ImVec2(pos.x, y), ImVec2(pos.x + size.x, y),
      col32(r, g, b),
      1.5f);
}

void diamond_rule(double r, double g, double b)
{
  float width = ImGui::GetContentRegionAvail().x;
  if (width < 40.0f) width = 40.0f;
  ImVec2 pos = ImGui::GetCursorScreenPos();
  float cy = pos.y + 7.0f;
  ImU32 col = col32(r, g, b);
  auto *dl = ImGui::GetWindowDrawList();
  dl->AddLine(ImVec2(pos.x, cy), ImVec2(pos.x + width, cy), col, 1.0f);
  // diamond + octagram lattice: alternating rotated squares
  for (float x = pos.x + 8.0f; x < pos.x + width - 4.0f; x += 28.0f)
  {
    ImVec2 pts[4] = {ImVec2(x, cy - 5.0f), ImVec2(x + 5.0f, cy),
                     ImVec2(x, cy + 5.0f), ImVec2(x - 5.0f, cy)};
    dl->AddPolyline(pts, 4, col, ImDrawFlags_Closed, 1.2f);
    dl->AddCircleFilled(ImVec2(x, cy), 1.4f, col);
  }
  ImGui::Dummy(ImVec2(width, 14.0f));
}

void draw_connector(int style, double r, double g, double b)
{
  style = style < 0 ? 0 : (style > 2 ? 2 : style); // clamped
  ImVec2 pos = ImGui::GetCursorScreenPos();
  float cy = pos.y + 7.0f;
  float x0 = pos.x + 14.0f, x1 = pos.x + 74.0f;
  ImU32 col = col32(r, g, b);
  auto *dl = ImGui::GetWindowDrawList();
  dl->AddCircle(ImVec2(pos.x + 7.0f, cy), 4.0f, col, 0, 1.4f);
  if (style == 0)
    dl->AddLine(ImVec2(x0, cy), ImVec2(x1, cy), col, 1.6f);
  else if (style == 1)
    for (float x = x0; x < x1; x += 10.0f)
      dl->AddLine(ImVec2(x, cy), ImVec2(x + 6.0f, cy), col, 1.6f);
  else
    for (float x = x0; x < x1; x += 8.0f)
      dl->AddCircleFilled(ImVec2(x + 2.0f, cy), 1.6f, col);
  // arrowhead diamond at the target end
  ImVec2 pts[4] = {ImVec2(x1 + 6.0f, cy), ImVec2(x1 + 11.0f, cy - 4.0f),
                   ImVec2(x1 + 16.0f, cy), ImVec2(x1 + 11.0f, cy + 4.0f)};
  dl->AddPolyline(pts, 4, col, ImDrawFlags_Closed, 1.2f);
  ImGui::Dummy(ImVec2(96.0f, 14.0f));
}

void frame_rect(double height, double r, double g, double b)
{
  float width = ImGui::GetContentRegionAvail().x;
  ImVec2 pos = ImGui::GetCursorScreenPos();
  ImU32 col = col32(r, g, b);
  auto *dl = ImGui::GetWindowDrawList();
  dl->AddRect(pos, ImVec2(pos.x + width, pos.y + (float)height),
              col, 2.0f, 0, 1.2f);
  ImVec2 corners[4] = {pos, ImVec2(pos.x + width, pos.y),
                       ImVec2(pos.x + width, pos.y + (float)height),
                       ImVec2(pos.x, pos.y + (float)height)};
  for (auto corner : corners)
  {
    ImVec2 pts[4] = {ImVec2(corner.x, corner.y - 5.0f),
                     ImVec2(corner.x + 5.0f, corner.y),
                     ImVec2(corner.x, corner.y + 5.0f),
                     ImVec2(corner.x - 5.0f, corner.y)};
    dl->AddPolyline(pts, 4, col, ImDrawFlags_Closed, 1.2f);
  }
}

void badge(double r, double g, double b, std::string const &s)
{
  ImVec2 pos = ImGui::GetCursorScreenPos();
  ImVec2 size = ImGui::CalcTextSize(s.c_str());
  ImVec2 pad(6.0f, 2.0f);
  auto *dl = ImGui::GetWindowDrawList();
  dl->AddRectFilled(pos, ImVec2(pos.x + size.x + pad.x * 2,
                                pos.y + size.y + pad.y * 2),
                    col32(r, g, b), 3.0f);
  double lum = 0.299 * r + 0.587 * g + 0.114 * b;
  ImU32 ink = lum > 0.55 ? IM_COL32(26, 20, 13, 255)
                         : IM_COL32(247, 242, 230, 255);
  dl->AddText(ImVec2(pos.x + pad.x, pos.y + pad.y), ink, s.c_str());
  ImGui::Dummy(ImVec2(size.x + pad.x * 2, size.y + pad.y * 2));
}

void push_text_color(double r, double g, double b)
{
  ImGui::PushStyleColor(ImGuiCol_Text,
                        ImVec4((float)r, (float)g, (float)b, 1.0f));
}
void pop_style_color() { ImGui::PopStyleColor(); }

void text_scaled_wrapped(double r, double g, double b,
                         double scale, std::string const &s)
{
  FontScale scope((float)scale);
  text_wrapped(r, g, b, s);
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
