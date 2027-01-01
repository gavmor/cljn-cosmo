#include "implot_bridge.hpp"
#include "gui_hooks.hpp"
#include "imgui.h"
#include "implot.h"
#include "implot_internal.h"

#include <map>
#include <vector>

namespace
{

struct OhlcSeries
{
  std::vector<double> t, o, h, l, c;
};

std::vector<double> series_x;
std::vector<double> series_y;
std::map<std::string, std::vector<double>> named_x;
std::map<std::string, std::vector<double>> named_y;
std::map<std::string, OhlcSeries> named_ohlc;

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
  ImPlot::CreateContext();
}

void on_shutdown()
{
  ImPlot::DestroyContext();
}

void on_style(bool dark)
{
  if (dark)
    ImPlot::StyleColorsDark();
  else
    ImPlot::StyleColorsLight();
}

void on_palette(kit::gui_hooks::Palette const &p)
{
  auto &ps = ImPlot::GetStyle();
  ImVec4 bg(p.bg[0], p.bg[1], p.bg[2], 1.0f);
  ImVec4 sf(p.sf[0], p.sf[1], p.sf[2], 1.0f);
  ImVec4 tx(p.tx[0], p.tx[1], p.tx[2], 1.0f);
  ImVec4 border(p.border[0], p.border[1], p.border[2], p.border[3]);
  ps.Colors[ImPlotCol_FrameBg] = bg;
  ps.Colors[ImPlotCol_PlotBg] = sf;
  ps.Colors[ImPlotCol_PlotBorder] = border;
  ps.Colors[ImPlotCol_LegendBg] = sf;
  ps.Colors[ImPlotCol_LegendBorder] = border;
  ps.Colors[ImPlotCol_LegendText] = tx;
  ps.Colors[ImPlotCol_TitleText] = tx;
  ps.Colors[ImPlotCol_InlayText] = tx;
  ps.Colors[ImPlotCol_AxisText] = tx;
  ps.Colors[ImPlotCol_AxisGrid] = ImVec4(tx.x, tx.y, tx.z, p.dark ? 0.16f : 0.14f);
  ps.Colors[ImPlotCol_AxisTick] = ImVec4(tx.x, tx.y, tx.z, 0.35f);
}

kit::gui_hooks::Registrar g_implot_hooks({on_init, on_shutdown, on_style, on_palette});

} // namespace

namespace implot
{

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

void ohlc_clear(std::string const &name)
{
  auto &s = named_ohlc[name];
  s.t.clear();
  s.o.clear();
  s.h.clear();
  s.l.clear();
  s.c.clear();
}

void ohlc_push(std::string const &name, double t, double o, double h,
               double l, double c)
{
  auto &s = named_ohlc[name];
  s.t.push_back(t);
  s.o.push_back(o);
  s.h.push_back(h);
  s.l.push_back(l);
  s.c.push_back(c);
}

bool begin_plot_ex(std::string const &title, double width, double height,
                   bool log_x)
{
  if (!ImPlot::BeginPlot(title.c_str(), ImVec2(static_cast<float>(width), static_cast<float>(height))))
    return false;
  if (log_x) ImPlot::SetupAxisScale(ImAxis_X1, ImPlotScale_Log10);
  ImPlot::SetupAxes("batch", "$/unit");
  return true;
}

bool begin_plot_axes(std::string const &title, double width, double height,
                     std::string const &x_label, std::string const &y_label,
                     bool time_x, bool log_x)
{
  if (!ImPlot::BeginPlot(title.c_str(), ImVec2(static_cast<float>(width), static_cast<float>(height))))
    return false;
  if (time_x)
    ImPlot::SetupAxisScale(ImAxis_X1, ImPlotScale_Time);
  else if (log_x)
    ImPlot::SetupAxisScale(ImAxis_X1, ImPlotScale_Log10);
  ImPlot::SetupAxes(x_label.empty() ? nullptr : x_label.c_str(),
                    y_label.empty() ? nullptr : y_label.c_str(),
                    ImPlotAxisFlags_AutoFit, ImPlotAxisFlags_AutoFit);
  return true;
}

void plot_named_line(std::string const &name, std::string const &label,
                     double r, double g, double b, double weight)
{
  auto const &xs = named_x[name];
  auto const &ys = named_y[name];
  if (xs.empty()) return;
  ImPlot::SetNextLineStyle(ImVec4(static_cast<float>(r), static_cast<float>(g), static_cast<float>(b), 1.0f),
                           static_cast<float>(weight));
  ImPlot::PlotLine(label.c_str(), xs.data(), ys.data(),
                   static_cast<int>(xs.size()));
}

void plot_named_segments(std::string const &name, std::string const &label,
                         double r, double g, double b, double weight)
{
  auto const &xs = named_x[name];
  auto const &ys = named_y[name];
  if (xs.empty()) return;
  ImPlot::SetNextLineStyle(ImVec4(static_cast<float>(r), static_cast<float>(g), static_cast<float>(b), 1.0f),
                           static_cast<float>(weight));
  ImPlot::PlotLine(label.c_str(), xs.data(), ys.data(),
                   static_cast<int>(xs.size()),
                   ImPlotLineFlags_Segments);
}

void plot_named_bars(std::string const &name, std::string const &label,
                     double bar_width, double r, double g, double b, double a)
{
  auto const &xs = named_x[name];
  auto const &ys = named_y[name];
  if (xs.empty()) return;
  ImPlot::SetNextFillStyle(ImVec4(static_cast<float>(r), static_cast<float>(g),
                                  static_cast<float>(b), static_cast<float>(a)));
  ImPlot::PlotBars(label.c_str(), xs.data(), ys.data(),
                   static_cast<int>(xs.size()), bar_width);
}

void plot_named_scatter(std::string const &name, std::string const &label,
                        double marker_size, double r, double g, double b, double a)
{
  auto const &xs = named_x[name];
  auto const &ys = named_y[name];
  if (xs.empty()) return;
  ImPlot::SetNextMarkerStyle(ImPlotMarker_Circle, static_cast<float>(marker_size),
                             ImVec4(static_cast<float>(r), static_cast<float>(g),
                                    static_cast<float>(b), static_cast<float>(a)),
                             IMPLOT_AUTO,
                             ImVec4(static_cast<float>(r), static_cast<float>(g),
                                    static_cast<float>(b), static_cast<float>(a)));
  ImPlot::PlotScatter(label.c_str(), xs.data(), ys.data(),
                      static_cast<int>(xs.size()));
}

void plot_ohlc_candles(std::string const &name, std::string const &label,
                       double width_pct,
                       double up_r, double up_g, double up_b, double up_a,
                       double dn_r, double dn_g, double dn_b, double dn_a)
{
  auto it = named_ohlc.find(name);
  if (it == named_ohlc.end() || it->second.t.empty()) return;
  auto const &s = it->second;
  int const count = static_cast<int>(s.t.size());
  double half_w = count > 1 ? (s.t[1] - s.t[0]) * width_pct : 0.35;
  if (half_w <= 0.0) half_w = 0.35;

  ImU32 const up_col = col32(up_r, up_g, up_b, static_cast<int>(up_a * 255.0 + 0.5));
  ImU32 const dn_col = col32(dn_r, dn_g, dn_b, static_cast<int>(dn_a * 255.0 + 0.5));

  if (ImPlot::BeginItem(label.c_str()))
  {
    if (ImPlot::FitThisFrame())
    {
      for (int i = 0; i < count; ++i)
      {
        ImPlot::FitPoint(ImPlotPoint(s.t[i] - half_w, s.l[i]));
        ImPlot::FitPoint(ImPlotPoint(s.t[i] + half_w, s.h[i]));
      }
    }
    ImDrawList *dl = ImPlot::GetPlotDrawList();
    for (int i = 0; i < count; ++i)
    {
      ImVec2 open_pos  = ImPlot::PlotToPixels(s.t[i] - half_w, s.o[i]);
      ImVec2 close_pos = ImPlot::PlotToPixels(s.t[i] + half_w, s.c[i]);
      ImVec2 low_pos   = ImPlot::PlotToPixels(s.t[i], s.l[i]);
      ImVec2 high_pos  = ImPlot::PlotToPixels(s.t[i], s.h[i]);
      ImU32 const c = (s.c[i] >= s.o[i]) ? up_col : dn_col;
      dl->AddLine(low_pos, high_pos, c, 1.2f);
      float y0 = open_pos.y < close_pos.y ? open_pos.y : close_pos.y;
      float y1 = open_pos.y > close_pos.y ? open_pos.y : close_pos.y;
      if (y1 - y0 < 1.5f) y1 = y0 + 1.5f;
      dl->AddRectFilled(ImVec2(open_pos.x, y0), ImVec2(close_pos.x, y1), c);
    }
    ImPlot::EndItem();
  }
}

void plot_vline(double x, std::string const &label,
                double r, double g, double b)
{
  ImPlot::SetNextLineStyle(ImVec4(static_cast<float>(r), static_cast<float>(g), static_cast<float>(b), 1.0f), 2.0f);
  ImPlot::PlotInfLines(label.c_str(), &x, 1);
}

} // namespace implot
