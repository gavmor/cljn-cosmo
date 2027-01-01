// Thin ImNodes bridge for jank apps (auto-inferred when kit.imnodes or
// imnodes_bridge.hpp is referenced; zero bytes compiled when unused).
// Backed by Nelarius/imnodes; context creation, destruction, and palette
// synchronization self-register with kit::gui_hooks.
#pragma once

#include <string>

namespace imnodes
{

void begin_editor();
void end_editor();
void begin_node(int id, std::string const &title, double x, double y);
void begin_node_static(int id, std::string const &title);
void end_node();
void begin_input(int attr_id, std::string const &label);
void begin_output(int attr_id, std::string const &label);
void link(int link_id, int from_attr, int to_attr);

bool is_selected(int id);
void select(int id);
void clear_selection();
void push_title_color(double r, double g, double b);
void pop_title_color();
void set_pos(int id, double x, double y);
// Actual rendered node size from the previous frame
// (ImNodes::GetNodeDimensions); 0 before first render.
double node_width(int id);
double node_height(int id);

} // namespace imnodes
