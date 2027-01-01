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

// Real forwarding namespace so AOT-compiled `kit.imnodes` (`namespace kit::imnodes`)
// emits `imnodes_bridge::*` instead of `imnodes::*`, which C++ would resolve to `kit::imnodes::*`.
namespace imnodes_bridge {
inline void begin_editor() { ::imnodes::begin_editor(); }
inline void end_editor() { ::imnodes::end_editor(); }
inline void begin_node(int id, std::string const &title, double x, double y) {
  ::imnodes::begin_node(id, title, x, y);
}
inline void begin_node_static(int id, std::string const &title) {
  ::imnodes::begin_node_static(id, title);
}
inline void end_node() { ::imnodes::end_node(); }
inline void begin_input(int attr_id, std::string const &label) {
  ::imnodes::begin_input(attr_id, label);
}
inline void begin_output(int attr_id, std::string const &label) {
  ::imnodes::begin_output(attr_id, label);
}
inline void link(int link_id, int from_attr, int to_attr) {
  ::imnodes::link(link_id, from_attr, to_attr);
}
inline bool is_selected(int id) { return ::imnodes::is_selected(id); }
inline void select(int id) { ::imnodes::select(id); }
inline void clear_selection() { ::imnodes::clear_selection(); }
inline void push_title_color(double r, double g, double b) {
  ::imnodes::push_title_color(r, g, b);
}
inline void pop_title_color() { ::imnodes::pop_title_color(); }
inline void set_pos(int id, double x, double y) { ::imnodes::set_pos(id, x, y); }
inline double node_width(int id) { return ::imnodes::node_width(id); }
inline double node_height(int id) { return ::imnodes::node_height(id); }
} // namespace imnodes_bridge

