// Thin ImGui/ImPlot surface for jank. The jank side includes this header
// via (:include "plot_bridge.hpp") and calls cpp/ui.begin_window etc.;
// the implementation (plot_bridge.cpp) is the only TU that touches
// ImGui/ImPlot types, so generated jank C++ never sees their headers.
//
// Series data crosses as scalars: jank pushes points, the bridge keeps
// contiguous double buffers and hands .data() to ImPlot. Push only when
// the underlying data changed if frame cost matters.
#pragma once

#include <cmath>
#include <string>

extern "C" double gui_elapsed_seconds();

namespace ui
{

void set_light_style();
bool begin_window(std::string const &title);
void end_window();
void text(std::string const &s);
double slider_double(std::string const &label, double value, double lo, double hi);
bool button(std::string const &label);
void nodes_begin();
void nodes_end();
void node_begin(int id, std::string const &title, double x, double y);
void node_end();
void node_input(int attr_id, std::string const &label);
void node_output(int attr_id, std::string const &label);
void node_link(int link_id, int from_attr, int to_attr);
std::string combo_search(std::string const &label, std::string const &current,
                         std::string const &options_csv);
double knob(std::string const &label, double value, double lo, double hi);
bool toggle(std::string const &label, bool value);
void tooltip(std::string const &text);
void progress(double fraction, std::string const &label);
bool checkbox(std::string const &label, bool value);
std::string input_text(std::string const &label, std::string const &initial);
void separator();
bool begin_child(std::string const &id, double width, double height);
void end_child();
void same_line();
bool begin_table(std::string const &id, int columns);
void table_next_row();
bool table_next_column();
void end_table();

void series_clear();
void series_push(double x, double y);
bool begin_plot(std::string const &title);
void plot_line(std::string const &label);
void end_plot();

} // namespace ui
