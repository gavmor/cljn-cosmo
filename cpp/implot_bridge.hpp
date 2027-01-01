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
