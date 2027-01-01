// Thin ImPlot bridge for jank apps (auto-inferred when kit.implot or
// implot_bridge.hpp is referenced; zero bytes compiled when unused).
// Backed by epezent/implot; context creation, destruction, and palette
// synchronization self-register with kit::gui_hooks.
#pragma once

#include <string>

namespace implot
{

void series_clear();
void series_push(double x, double y);
bool begin_plot(std::string const &title);
void plot_line(std::string const &label);
void end_plot();

void named_series_clear(std::string const &name);
void named_series_push(std::string const &name, double x, double y);
bool begin_plot_ex(std::string const &title, double width, double height,
                   bool log_x);
bool begin_plot_axes(std::string const &title, double width, double height,
                     std::string const &x_label, std::string const &y_label,
                     bool time_x, bool log_x);
void plot_named_line(std::string const &name, std::string const &label,
                     double r, double g, double b, double weight);
void plot_named_segments(std::string const &name, std::string const &label,
                         double r, double g, double b, double weight);
void plot_named_bars(std::string const &name, std::string const &label,
                     double bar_width, double r, double g, double b, double a);
void plot_named_scatter(std::string const &name, std::string const &label,
                        double marker_size, double r, double g, double b, double a);
void ohlc_clear(std::string const &name);
void ohlc_push(std::string const &name, double t, double o, double h,
               double l, double c);
void plot_ohlc_candles(std::string const &name, std::string const &label,
                       double width_pct,
                       double up_r, double up_g, double up_b, double up_a,
                       double dn_r, double dn_g, double dn_b, double dn_a);
void plot_vline(double x, std::string const &label,
                double r, double g, double b);

} // namespace implot

// Real forwarding namespace so AOT-compiled `kit.implot` (`namespace kit::implot`)
// emits `implot_bridge::*` instead of `implot::*`, which C++ would resolve to `kit::implot::*`.
namespace implot_bridge {
inline void series_clear() { ::implot::series_clear(); }
inline void series_push(double x, double y) { ::implot::series_push(x, y); }
inline bool begin_plot(std::string const &title) { return ::implot::begin_plot(title); }
inline void plot_line(std::string const &label) { ::implot::plot_line(label); }
inline void end_plot() { ::implot::end_plot(); }
inline void named_series_clear(std::string const &name) { ::implot::named_series_clear(name); }
inline void named_series_push(std::string const &name, double x, double y) {
  ::implot::named_series_push(name, x, y);
}
inline bool begin_plot_ex(std::string const &title, double width, double height, bool log_x) {
  return ::implot::begin_plot_ex(title, width, height, log_x);
}
inline bool begin_plot_axes(std::string const &title, double width, double height,
                            std::string const &x_label, std::string const &y_label,
                            bool time_x, bool log_x) {
  return ::implot::begin_plot_axes(title, width, height, x_label, y_label, time_x, log_x);
}
inline void plot_named_line(std::string const &name, std::string const &label,
                            double r, double g, double b, double weight) {
  ::implot::plot_named_line(name, label, r, g, b, weight);
}
inline void plot_named_segments(std::string const &name, std::string const &label,
                                double r, double g, double b, double weight) {
  ::implot::plot_named_segments(name, label, r, g, b, weight);
}
inline void plot_named_bars(std::string const &name, std::string const &label,
                            double bar_width, double r, double g, double b, double a) {
  ::implot::plot_named_bars(name, label, bar_width, r, g, b, a);
}
inline void plot_named_scatter(std::string const &name, std::string const &label,
                               double marker_size, double r, double g, double b, double a) {
  ::implot::plot_named_scatter(name, label, marker_size, r, g, b, a);
}
inline void ohlc_clear(std::string const &name) { ::implot::ohlc_clear(name); }
inline void ohlc_push(std::string const &name, double t, double o, double h, double l, double c) {
  ::implot::ohlc_push(name, t, o, h, l, c);
}
inline void plot_ohlc_candles(std::string const &name, std::string const &label,
                              double width_pct,
                              double up_r, double up_g, double up_b, double up_a,
                              double dn_r, double dn_g, double dn_b, double dn_a) {
  ::implot::plot_ohlc_candles(name, label, width_pct, up_r, up_g, up_b, up_a, dn_r, dn_g, dn_b, dn_a);
}
inline void plot_vline(double x, std::string const &label, double r, double g, double b) {
  ::implot::plot_vline(x, label, r, g, b);
}
} // namespace implot_bridge

