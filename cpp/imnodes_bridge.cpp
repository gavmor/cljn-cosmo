#include "imnodes_bridge.hpp"
#include "gui_hooks.hpp"
#include "imgui.h"
#include "imnodes.h"

namespace
{

ImU32 col32(double r, double g, double b, int a = 255)
{
  auto clamp255 = [](double v) {
    int i = static_cast<int>(v * 255.0 + 0.5);
    return i < 0 ? 0 : (i > 255 ? 255 : i);
  };
  return IM_COL32(clamp255(r), clamp255(g), clamp255(b), a);
}

void on_init()
{
  ImNodes::CreateContext();
}

void on_shutdown()
{
  ImNodes::DestroyContext();
}

void on_style(bool dark)
{
  if (dark)
    ImNodes::StyleColorsDark();
  else
    ImNodes::StyleColorsLight();
}

void on_palette(kit::gui_hooks::Palette const &p)
{
  auto &ns = ImNodes::GetStyle();
  ns.Colors[ImNodesCol_GridBackground] = col32(p.sf[0], p.sf[1], p.sf[2], 255);
  ns.Colors[ImNodesCol_GridLine] = col32(p.tx[0], p.tx[1], p.tx[2], p.dark ? 28 : 22);
  ns.Colors[ImNodesCol_NodeBackground] = col32(p.bg[0], p.bg[1], p.bg[2], 255);
  ns.Colors[ImNodesCol_NodeBackgroundHovered] = col32(p.sf[0], p.sf[1], p.sf[2], 255);
  ns.Colors[ImNodesCol_NodeBackgroundSelected] = col32(p.sf[0], p.sf[1], p.sf[2], 255);
  ns.Colors[ImNodesCol_NodeOutline] = col32(p.ac[0], p.ac[1], p.ac[2], 180);
}

kit::gui_hooks::Registrar g_imnodes_hooks({on_init, on_shutdown, on_style, on_palette});

} // namespace

namespace imnodes
{

void begin_editor() { ImNodes::BeginNodeEditor(); }
void end_editor() { ImNodes::EndNodeEditor(); }

void begin_node(int id, std::string const &title, double x, double y)
{
  ImNodes::SetNodeGridSpacePos(id, ImVec2(static_cast<float>(x), static_cast<float>(y)));
  ImNodes::BeginNode(id);
  ImNodes::BeginNodeTitleBar();
  ImGui::TextUnformatted(title.c_str());
  ImNodes::EndNodeTitleBar();
}

void begin_node_static(int id, std::string const &title)
{
  ImNodes::BeginNode(id);
  ImNodes::BeginNodeTitleBar();
  ImGui::TextUnformatted(title.c_str());
  ImNodes::EndNodeTitleBar();
}

void end_node() { ImNodes::EndNode(); }

void begin_input(int attr_id, std::string const &label)
{
  ImNodes::BeginInputAttribute(attr_id);
  ImGui::TextUnformatted(label.c_str());
  ImNodes::EndInputAttribute();
}

void begin_output(int attr_id, std::string const &label)
{
  ImNodes::BeginOutputAttribute(attr_id);
  ImGui::TextUnformatted(label.c_str());
  ImNodes::EndOutputAttribute();
}

void link(int link_id, int from_attr, int to_attr)
{
  ImNodes::Link(link_id, from_attr, to_attr);
}

bool is_selected(int id) { return ImNodes::IsNodeSelected(id); }

void select(int id)
{
  if (!ImNodes::IsNodeSelected(id)) ImNodes::SelectNode(id);
}

void clear_selection() { ImNodes::ClearNodeSelection(); }

void push_title_color(double r, double g, double b)
{
  ImNodes::PushColorStyle(ImNodesCol_TitleBar, col32(r, g, b, 255));
}

void pop_title_color() { ImNodes::PopColorStyle(); }

void set_pos(int id, double x, double y)
{
  ImNodes::SetNodeGridSpacePos(id, ImVec2(static_cast<float>(x), static_cast<float>(y)));
}

double node_width(int id) { return ImNodes::GetNodeDimensions(id).x; }
double node_height(int id) { return ImNodes::GetNodeDimensions(id).y; }

} // namespace imnodes
