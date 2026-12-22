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
void set_dark_style();
// Palette: base light/dark style recolored from 4 RGB triples
// (window bg, frame/surface, accent, text). Generic theming
// primitive; apps own their named palettes.
void set_palette(bool dark, double bg_r, double bg_g, double bg_b,
                 double sf_r, double sf_g, double sf_b,
                 double ac_r, double ac_g, double ac_b,
                 double tx_r, double tx_g, double tx_b);
double elapsed_seconds();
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
void smoke_combo_search();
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

double viewport_width();
double viewport_height();
bool begin_root(std::string const &title);
void end_root();
bool begin_pane(std::string const &id, double width, double height,
                bool scrollable, double r, double g, double b);
void end_pane();
void same_line_at(double x);
void set_cursor(double x, double y);
void set_next_item_width(double width);
void text_colored(double r, double g, double b, std::string const &s);
void text_wrapped(double r, double g, double b, std::string const &s);
bool selectable(std::string const &label, bool selected);
bool button_width(std::string const &label, double width);
void dummy(double width, double height);
// Colored button (width 0 = auto); label ink chosen by luminance.
bool button_colored(std::string const &label, double width,
                    double r, double g, double b);
// Colored text with a rule through its midline (crossed-out state).
void text_strikethrough(double r, double g, double b,
                        std::string const &s);
// Full-width rule with diamond/octagram lattice marks.
void diamond_rule(double r, double g, double b);
// ImDrawList connector from cursor: style 0 solid, 1 dashed,
// 2 dotted; end node circle. Advances cursor one line.
void draw_connector(int style, double r, double g, double b);
// Outer-container filigree: rect + diamond corners at cursor,
// width = content region, given height. Does not advance.
void frame_rect(double height, double r, double g, double b);
// Filled rounded badge with luminance-chosen ink.
void badge(double r, double g, double b, std::string const &s);
// Wrapped colored text at a font scale (read-aloud inset).
// Scoped-token push/pop (balanced by caller try/finally).
void push_text_color(double r, double g, double b);
void pop_style_color();
void text_scaled_wrapped(double r, double g, double b,
                         double scale, std::string const &s);
bool begin_table_ex(std::string const &id, int columns, double height);
void table_setup_column(std::string const &label, double width);
void table_headers_row();
bool node_selected(int id);
void node_select(int id);
void node_clear_selection();
void node_title_color(double r, double g, double b);
void node_title_color_pop();
void node_begin_static(int id, std::string const &title);
void node_set_pos(int id, double x, double y);
void series_clear();
void series_push(double x, double y);
bool begin_plot(std::string const &title);
void plot_line(std::string const &label);
void end_plot();
void named_series_clear(std::string const &name);
void named_series_push(std::string const &name, double x, double y);
bool begin_plot_ex(std::string const &title, double width, double height,
                   bool log_x);
void plot_named_line(std::string const &name, std::string const &label,
                     double r, double g, double b, double weight);
void plot_named_segments(std::string const &name, std::string const &label,
                         double r, double g, double b, double weight);
void plot_vline(double x, std::string const &label,
                double r, double g, double b);

} // namespace ui
