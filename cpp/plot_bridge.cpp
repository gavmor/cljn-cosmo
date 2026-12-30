#include "plot_bridge.hpp"
#include "window_activity.hpp"
#include "imgui.h"
#ifdef KIT_UI_NODES
#include "imnodes.h"
#endif
#include "imsearch.h"
#ifdef KIT_MEDIA_IMAGE
#include "image_bridge.hpp"
#include "sokol_app.h" // must precede sokol_imgui.h
#include "sokol_gfx.h"
#include "util/sokol_imgui.h" // simgui_make_image / simgui_imtextureid
#endif
#include "imgui-knobs.h"
#include "imgui_toggle.h"
#ifdef KIT_UI_PLOTS
#include "implot.h"
#include "implot_internal.h"
#endif
#ifdef KIT_UI_TEST_DRIVER
#include "imgui_internal.h" // ImGui::FindRenderedTextEnd (combo label)
#include "kit_test_driver.hpp"
#endif
#ifdef KIT_UI_IMGUI_TEST_ENGINE
#include "imgui_te_bridge.hpp"
#endif

#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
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
int pane_color_depth = 0;
std::deque<std::string> dropped_files;

#if defined(KIT_UI_TEST_DRIVER) || defined(KIT_UI_IMGUI_TEST_ENGINE)
#define KIT_UI_RECORD_TEXT 1
// Gate text/combo/badge/separator widget recording globally on
// ImGui::IsItemVisible() so clipped off-screen rows and ImGuiListClipper
// Step-0 (-1.0f) probe rows never leak into kit::test_driver/visible_widgets().
void record_text_widget(std::string const &label, char const *kind,
                        float x, float y, float w, float h)
{
  if (!ImGui::IsItemVisible()) return;
#ifdef KIT_UI_TEST_DRIVER
  kit::test_driver::record_text_widget(label, kind, x, y, w, h);
#endif
#ifdef KIT_UI_IMGUI_TEST_ENGINE
  kit::imgui_te::record_text_widget(label, kind, x, y, w, h);
#endif
}
#endif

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
// One skeuomorphic treatment for EVERY button variant: a
// 1px bevel (light top/left, dark bottom/right) overlaid on
// the item rect ImGui just drew. Plain, width and colored
// buttons all pass through here, so shading can never be
// present on one button and absent on its neighbour.
bool shaded_button(std::string const &label, ImVec2 size)
{
#ifdef KIT_UI_TEST_DRIVER
  kit::test_driver::set_next_widget_kind_hint("button");
#endif
  bool clicked = ImGui::Button(label.c_str(), size);
  ImVec2 mn = ImGui::GetItemRectMin();
  ImVec2 mx = ImGui::GetItemRectMax();
  auto *dl = ImGui::GetWindowDrawList();
  bool held = ImGui::IsItemActive();
  ImU32 hi = held ? IM_COL32(0, 0, 0, 55)
                  : IM_COL32(255, 255, 255, 75);
  ImU32 lo = held ? IM_COL32(255, 255, 255, 45)
                  : IM_COL32(0, 0, 0, 70);
  dl->AddLine(ImVec2(mn.x + 2.0f, mn.y + 1.0f),
              ImVec2(mx.x - 2.0f, mn.y + 1.0f), hi, 1.0f);
  dl->AddLine(ImVec2(mn.x + 1.0f, mn.y + 2.0f),
              ImVec2(mn.x + 1.0f, mx.y - 2.0f), hi, 1.0f);
  dl->AddLine(ImVec2(mn.x + 2.0f, mx.y - 1.0f),
              ImVec2(mx.x - 2.0f, mx.y - 1.0f), lo, 1.0f);
  dl->AddLine(ImVec2(mx.x - 1.0f, mn.y + 2.0f),
              ImVec2(mx.x - 1.0f, mx.y - 2.0f), lo, 1.0f);
  return clicked;
}
} // namespace

extern ImFont *kit_bold_font;

namespace ui
{
namespace {
// Fixed buffers, no allocation on the ui-call path.
char last_fn[64] = "";
char last_label[64] = "";
char last_call_buf[160] = "";
long frame_no = 0;
char nil_warned[16][64] = {};
int nil_warned_count = 0;
void copy64(char *dst, char const *src) {
  std::strncpy(dst, src ? src : "", 63); dst[63] = '\0';
}
} // namespace
namespace {
int parse_debug_env(char const *name) {
  char const *v = name ? std::getenv(name) : nullptr;
  if (!v) return 0;
  int n = std::atoi(v);
  return n == 0 ? 1 : n; // bare/non-numeric flag still means level 1
}
int &debug_level_ref() {
  static int level = parse_debug_env("KIT_DEBUG");
  return level;
}
} // namespace
int debug_level() { return debug_level_ref(); }
void set_debug_env(char const *env_name) {
  int n = parse_debug_env(env_name);
  if (n > debug_level_ref()) debug_level_ref() = n;
}
bool debug_enabled() { return debug_level() >= 1; }
void debug_log(char const *msg) {
  if (debug_enabled()) { std::fprintf(stderr, "[kit-debug] %s\n", msg); std::fflush(stderr); }
}
namespace {
// Pointer-stable LIFO stack: ImGuiContext::ClipperTempData stores a raw
// `this` pointer (`data->ListClipper = this`) and asserts equality in End().
// std::deque guarantees pointer/reference stability on emplace_back/pop_back
// (NEVER std::vector).
std::deque<ImGuiListClipper> clipper_stack;
void reset_orphan_clippers()
{
  if (clipper_stack.empty()) return;
  debug_log("warning: draining unbalanced clipper stack at frame boundary");
  while (!clipper_stack.empty())
  {
    clipper_stack.back().End();
    clipper_stack.pop_back();
  }
}
} // namespace
void set_frame_no(long n) { reset_orphan_clippers(); frame_no = n; }
char const *last_ui_call() {
  std::snprintf(last_call_buf, sizeof last_call_buf,
                "frame %ld %s label=\"%s\"", frame_no, last_fn, last_label);
  return last_call_buf;
}
void note_ui_call(char const *fn, std::string const &label) {
  copy64(last_fn, fn);
  copy64(last_label, label.c_str());
  if (debug_level() >= 2)
    std::fprintf(stderr, "[kit-debug] frame %ld ui %s\n", frame_no, last_ui_call());
}
void note_nil_label(char const *fn) {
  copy64(last_fn, fn);
  copy64(last_label, "<nil>");
  if (!debug_enabled()) return;
  for (int i = 0; i < nil_warned_count; ++i)
    if (std::strcmp(nil_warned[i], fn) == 0) return; // dedupe per fn
  if (nil_warned_count < 16) copy64(nil_warned[nil_warned_count++], fn);
  std::fprintf(stderr, "[kit-debug] warning: nil label passed to %s (coerced to \"\", further warnings suppressed)\n", fn);
  std::fflush(stderr);
}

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
  style.TabRounding = 6.0f;
  style.TabBorderSize = 1.0f;
  style.TabBarBorderSize = 1.0f;
  style.TabBarOverlineSize = 3.0f;
  // No TabMinWidthBase in 1.91.5 (arrived 1.92); tab widths
  // are label-driven, heights/baseline ImGui-owned.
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
    // ADR-011 contrast floor: HSV value inversion strands
    // mid-grey (V~0.5) TextDisabled at mid-grey; enforce an
    // explicit V floor (dark) / ceiling (light) so small muted
    // GM notes never vanish against the surface.
    if (dark && v < 0.55f) dis = mix(dis, tx, 0.65f);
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
  // ADR-011: Header* is shared by collapsing headers, tree nodes,
  // selectables and menu items -- it must NOT borrow the
  // interactive accent, or static headings read as clickable.
  // Neutral surface/card tint; hover/active shift toward ink only.
  col[ImGuiCol_Header] = mix(sf, tx, dark ? 0.14f : 0.10f);
  col[ImGuiCol_HeaderHovered] = mix(sf, tx, dark ? 0.20f : 0.16f);
  col[ImGuiCol_HeaderActive] = mix(sf, tx, dark ? 0.26f : 0.22f);
  // Tab slots, 1.91.5 names (TabSelected/TabDimmed/
  // TabDimmedSelected; TabActive/TabUnfocused* are 1.90.9-
  // renamed aliases, not used). Selected carries the accent
  // overline only; dimmed tabs sink toward the canvas.
  col[ImGuiCol_Tab] = mix(sf, bg, 0.35f);
  col[ImGuiCol_TabHovered] = mix(sf, ac, 0.35f);
  col[ImGuiCol_TabSelected] = sf;
  col[ImGuiCol_TabSelectedOverline] = ac;
  col[ImGuiCol_TabDimmed] = mix(sf, bg, 0.60f);
  col[ImGuiCol_TabDimmedSelected] = mix(sf, bg, 0.30f);
  col[ImGuiCol_TabDimmedSelectedOverline] = mix(ac, bg, 0.45f);
  // Inline clickable links share the interactive accent.
  col[ImGuiCol_TextLink] = ac;
  col[ImGuiCol_BorderShadow] =
      ImVec4(0.0f, 0.0f, 0.0f, dark ? 0.45f : 0.22f);
  col[ImGuiCol_PlotHistogram] = ac;
  col[ImGuiCol_PlotHistogramHovered] = mix(ac, tx, 0.20f);
  col[ImGuiCol_TableHeaderBg] = mix(sf, tx, dark ? 0.16f : 0.12f);
  col[ImGuiCol_TableBorderStrong] = mix(ac, bg, 0.35f);
  col[ImGuiCol_TableBorderLight] = mix(sf, tx, 0.18f);
  col[ImGuiCol_TableRowBg] = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
  col[ImGuiCol_TableRowBgAlt] =
      ImVec4(tx.x, tx.y, tx.z, dark ? 0.06f : 0.05f);
  col[ImGuiCol_Separator] = mix(ac, bg, 0.30f);
  col[ImGuiCol_CheckMark] = ac;
  col[ImGuiCol_SliderGrab] = ac;
  col[ImGuiCol_SliderGrabActive] = mix(ac, tx, 0.20f);
  col[ImGuiCol_ScrollbarBg] = sf;
  col[ImGuiCol_ScrollbarGrab] = mix(sf, ac, 0.45f);
#ifdef KIT_UI_PLOTS
  {
    auto &ps = ImPlot::GetStyle();
    ps.Colors[ImPlotCol_FrameBg] = bg;
    ps.Colors[ImPlotCol_PlotBg] = sf;
    ps.Colors[ImPlotCol_PlotBorder] = col[ImGuiCol_Border];
    ps.Colors[ImPlotCol_LegendBg] = sf;
    ps.Colors[ImPlotCol_LegendBorder] = col[ImGuiCol_Border];
    ps.Colors[ImPlotCol_LegendText] = tx;
    ps.Colors[ImPlotCol_TitleText] = tx;
    ps.Colors[ImPlotCol_InlayText] = tx;
    ps.Colors[ImPlotCol_AxisText] = tx;
    ps.Colors[ImPlotCol_AxisGrid] = ImVec4(tx.x, tx.y, tx.z, dark ? 0.16f : 0.14f);
    ps.Colors[ImPlotCol_AxisTick] = ImVec4(tx.x, tx.y, tx.z, 0.35f);
  }
#endif
#ifdef KIT_UI_NODES
  {
    auto &ns = ImNodes::GetStyle();
    ns.Colors[ImNodesCol_GridBackground] = col32(sf.x, sf.y, sf.z, 255);
    ns.Colors[ImNodesCol_GridLine] = col32(tx.x, tx.y, tx.z, dark ? 28 : 22);
    ns.Colors[ImNodesCol_NodeBackground] = col32(bg.x, bg.y, bg.z, 255);
    ns.Colors[ImNodesCol_NodeBackgroundHovered] = col32(sf.x, sf.y, sf.z, 255);
    ns.Colors[ImNodesCol_NodeBackgroundSelected] = col32(sf.x, sf.y, sf.z, 255);
    ns.Colors[ImNodesCol_NodeOutline] = col32(ac.x, ac.y, ac.z, 180);
  }
#endif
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
  note_ui_call("text", s);
  ImGui::TextUnformatted(s.c_str());
#ifdef KIT_UI_RECORD_TEXT
  ImVec2 mn = ImGui::GetItemRectMin();
  ImVec2 mx = ImGui::GetItemRectMax();
  record_text_widget(s, "text", mn.x, mn.y, mx.x - mn.x, mx.y - mn.y);
#endif
}

double slider_double(std::string const &label, double value, double lo, double hi)
{
  auto v = static_cast<float>(value);
  // AlwaysClamp: Ctrl+Click typed values must not escape
  // [lo,hi] (facade bounded-numeric bounds guarantee).
  ImGui::SliderFloat(label.c_str(), &v, static_cast<float>(lo), static_cast<float>(hi), "%.3f",
                     ImGuiSliderFlags_AlwaysClamp);
  return v;
}

bool button(std::string const &label)
{
  note_ui_call("button", label);
  return shaded_button(label, ImVec2(0, 0));
}

std::string input_text(std::string const &label, std::string const &initial)
{
  note_ui_call("input_text", label);
  static std::map<std::string, std::array<char, 256>> buffers;
  auto &buf = buffers[label];
  if (buf[0] == '\0' && !initial.empty())
    std::strncpy(buf.data(), initial.c_str(), buf.size() - 1);
#ifdef KIT_UI_TEST_DRIVER
  kit::test_driver::set_next_widget_kind_hint("input");
#endif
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
  note_ui_call("combo_search", label);
  std::string selected = current;
  std::vector<std::string> options;
  std::string cur;
  for (char ch : options_csv)
  {
    if (ch == ',') { options.push_back(cur); cur.clear(); }
    else cur += ch;
  }
  if (!cur.empty()) options.push_back(cur);
  bool open = ImGui::BeginCombo(label.c_str(), current.c_str());
#ifdef KIT_UI_TEST_DRIVER
  {
    char const *end = ImGui::FindRenderedTextEnd(label.c_str());
    std::string vis(label.c_str(), static_cast<size_t>(end - label.c_str()));
    ImVec2 mn = ImGui::GetItemRectMin();
    ImVec2 mx = ImGui::GetItemRectMax();
    if (!vis.empty() && mx.x > mn.x && mx.y > mn.y)
      record_text_widget(vis, "combo", mn.x, mn.y, mx.x - mn.x, mx.y - mn.y);
  }
#endif
  if (open)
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

namespace
{
float channel01(long v)
{
  if (v < 0) v = 0;
  if (v > 255) v = 255;
  return static_cast<float>(v) / 255.0f;
}
long channel255(float v)
{
  long n = static_cast<long>(v * 255.0f + 0.5f);
  if (n < 0) n = 0;
  if (n > 255) n = 255;
  return n;
}
} // namespace

long color_edit(std::string const &label, long r, long g, long b)
{
  note_ui_call("color_edit", label);
  float col[3] = {channel01(r), channel01(g), channel01(b)};
  ImGui::ColorEdit3(label.c_str(), col, ImGuiColorEditFlags_NoInputs);
  return (channel255(col[0]) << 16) | (channel255(col[1]) << 8) |
         channel255(col[2]);
}

bool color_button(std::string const &label, long r, long g, long b)
{
  note_ui_call("color_button", label);
  ImVec4 col(channel01(r), channel01(g), channel01(b), 1.0f);
  return ImGui::ColorButton(label.c_str(), col);
}

void tooltip(std::string const &text)
{
  if (ImGui::IsItemHovered())
    ImGui::SetTooltip("%s", text.c_str());
}

void open_popup(std::string const &id)
{
  note_ui_call("open_popup", id);
  ImGui::OpenPopup(id.c_str());
}

bool begin_popup_modal(std::string const &title)
{
  note_ui_call("begin_popup_modal", title);
  ImVec2 center = ImGui::GetMainViewport()->GetCenter();
  ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  ImGui::SetNextWindowSizeConstraints(ImVec2(480.0f, 0.0f), ImVec2(820.0f, 640.0f));
  return ImGui::BeginPopupModal(title.c_str(), nullptr,
                                ImGuiWindowFlags_AlwaysAutoResize);
}

void end_popup()
{
  ImGui::EndPopup();
}

void close_current_popup()
{
  ImGui::CloseCurrentPopup();
}

void progress(double fraction, std::string const &label)
{
  ImGui::ProgressBar((float)fraction, ImVec2(-1, 0), label.c_str());
}

bool checkbox(std::string const &label, bool value)
{
  note_ui_call("checkbox", label);
  auto v = value;
#ifdef KIT_UI_TEST_DRIVER
  kit::test_driver::set_next_widget_kind_hint("checkbox");
#endif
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
  note_ui_call("begin_table", id);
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
  note_ui_call("text_colored", s);
  ImGui::TextColored(ImVec4((float)r, (float)g, (float)b, 1.0f), "%s", s.c_str());
#ifdef KIT_UI_RECORD_TEXT
  ImVec2 mn = ImGui::GetItemRectMin();
  ImVec2 mx = ImGui::GetItemRectMax();
  record_text_widget(s, "text", mn.x, mn.y, mx.x - mn.x, mx.y - mn.y);
#endif
}

void text_wrapped(double r, double g, double b, std::string const &s)
{
  note_ui_call("text_wrapped", s);
  ImGui::PushTextWrapPos(0.0f);
  ImGui::TextColored(ImVec4((float)r, (float)g, (float)b, 1.0f), "%s", s.c_str());
#ifdef KIT_UI_RECORD_TEXT
  ImVec2 mn = ImGui::GetItemRectMin();
  ImVec2 mx = ImGui::GetItemRectMax();
  record_text_widget(s, "text", mn.x, mn.y, mx.x - mn.x, mx.y - mn.y);
#endif
  ImGui::PopTextWrapPos();
}

double text_width(std::string const &s)
{
  return ImGui::CalcTextSize(s.c_str()).x;
}

bool selectable(std::string const &label, bool selected)
{
  note_ui_call("selectable", label);
  return ImGui::Selectable(label.c_str(), selected);
}

bool button_width(std::string const &label, double width)
{
  note_ui_call("button_width", label);
  return shaded_button(label, ImVec2((float)width, 0));
}

void dummy(double width, double height)
{
  ImGui::Dummy(ImVec2((float)width, (float)height));
}

bool button_colored(std::string const &label, double width,
                    double r, double g, double b)
{
  note_ui_call("button_colored", label);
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
  return shaded_button(label, ImVec2((float)width, 0));
}

// Real ImGui tab bar (kit 0.3.11+): BeginTabBar/BeginTabItem
// own the geometry -- equal height, shared baseline, selected
// tab connects to the content below (pane rendered decoupled,
// after end_tab_bar). Palette slots Tab / TabHovered /
// TabSelected (+Overline) / TabDimmed* set in set_palette;
// DrawSelectedOverline draws the accent overline.
// begin_tab_item: EndTabItem ONLY when it returns true
// (conditional End, unlike BeginChild). active=true passes
// ImGuiTabItemFlags_SetSelected ONLY when the active label
// changes for this tab bar (edge-triggered), avoiding the
// 2-frame ImGui ping-pong caused by passing SetSelected on
// every frame while a user clicks a different tab.
namespace {
std::string current_tab_bar_id;
std::map<std::string, std::string> last_active_tab;
} // namespace
bool begin_tab_bar(std::string const &id)
{
  note_ui_call("begin_tab_bar", id);
  current_tab_bar_id = id;
  return ImGui::BeginTabBar(
      id.c_str(), ImGuiTabBarFlags_DrawSelectedOverline);
}
void end_tab_bar() { ImGui::EndTabBar(); }
bool begin_tab_item(std::string const &label, bool active)
{
  note_ui_call("begin_tab_item", label);
  ImGuiTabItemFlags flags = ImGuiTabItemFlags_NoPushId;
  if (active)
  {
    auto &prev = last_active_tab[current_tab_bar_id];
    if (prev != label)
    {
      flags |= ImGuiTabItemFlags_SetSelected;
      prev = label;
    }
  }
#ifdef KIT_UI_TEST_DRIVER
  kit::test_driver::set_next_widget_kind_hint("tab");
#endif
  return ImGui::BeginTabItem(label.c_str(), nullptr, flags);
}
void end_tab_item() { ImGui::EndTabItem(); }
// Utility actions as trailing tab-item buttons: same bar,
// enforced right side, never selectable as a mode.
bool tab_item_button(std::string const &label)
{
  note_ui_call("tab_item_button", label);
  return ImGui::TabItemButton(
      label.c_str(), ImGuiTabItemFlags_Trailing);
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
  // Skeuomorphic depth: offset drop shadow, then bevel pair
  // (light inner top/left, dark inner bottom/right) inside the
  // filigree rect. Outer containers only -- callers keep inner
  // cards clean (ADR-011 clutter guard).
  dl->AddRect(ImVec2(pos.x + 2.0f, pos.y + 2.0f),
              ImVec2(pos.x + width + 2.0f, pos.y + (float)height + 2.0f),
              IM_COL32(0, 0, 0, 70), 2.0f, 0, 1.2f);
  dl->AddRect(pos, ImVec2(pos.x + width, pos.y + (float)height),
              col, 2.0f, 0, 1.2f);
  dl->AddLine(ImVec2(pos.x + 1.0f, pos.y + 1.0f),
              ImVec2(pos.x + width - 1.0f, pos.y + 1.0f),
              IM_COL32(255, 255, 255, 60), 1.0f);
  dl->AddLine(ImVec2(pos.x + 1.0f, pos.y + (float)height - 1.0f),
              ImVec2(pos.x + width - 1.0f,
                     pos.y + (float)height - 1.0f),
              IM_COL32(0, 0, 0, 60), 1.0f);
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
  // Drop shadow + multi-color gradient (lighter top edge) so
  // badges read as stamped medallions, not flat chips.
  dl->AddRectFilled(ImVec2(pos.x + 1.0f, pos.y + 2.0f),
                    ImVec2(pos.x + size.x + pad.x * 2 + 1.0f,
                           pos.y + size.y + pad.y * 2 + 2.0f),
                    IM_COL32(0, 0, 0, 80), 3.0f);
  dl->AddRectFilledMultiColor(
      pos, ImVec2(pos.x + size.x + pad.x * 2,
                  pos.y + size.y + pad.y * 2),
      col32(r * 1.18, g * 1.18, b * 1.18),
      col32(r * 1.18, g * 1.18, b * 1.18),
      col32(r * 0.82, g * 0.82, b * 0.82),
      col32(r * 0.82, g * 0.82, b * 0.82));
  double lum = 0.299 * r + 0.587 * g + 0.114 * b;
  ImU32 ink = lum > 0.55 ? IM_COL32(26, 20, 13, 255)
                         : IM_COL32(247, 242, 230, 255);
  dl->AddText(ImVec2(pos.x + pad.x, pos.y + pad.y), ink, s.c_str());
  ImGui::Dummy(ImVec2(size.x + pad.x * 2, size.y + pad.y * 2));
#ifdef KIT_UI_RECORD_TEXT
  record_text_widget(s, "text", pos.x, pos.y,
                                       size.x + pad.x * 2, size.y + pad.y * 2);
#endif
}

void push_text_color(double r, double g, double b)
{
  ImGui::PushStyleColor(ImGuiCol_Text,
                        ImVec4((float)r, (float)g, (float)b, 1.0f));
}
void pop_style_color() { ImGui::PopStyleColor(); }

// ---------- kit 0.3.7: ADR-011 stack + drawlist surface ----------
void push_color_slot(int slot, double r, double g, double b,
                     double a)
{
  if (slot < 0 || slot >= ImGuiCol_COUNT) return;
  ImGui::PushStyleColor((ImGuiCol)slot,
                        ImVec4((float)r, (float)g, (float)b,
                               (float)a));
}
void pop_style_colors(int n)
{
  if (n > 0) ImGui::PopStyleColor(n);
}
void push_id(std::string const &id) { ImGui::PushID(id.c_str()); }
void pop_id() { ImGui::PopID(); }
void push_font_default() { ImGui::PushFont(nullptr); }
void push_font_bold() { ImGui::PushFont(::kit_bold_font); }
void pop_font() { ImGui::PopFont(); }
double content_avail_x() { return ImGui::GetContentRegionAvail().x; }
double content_avail_y() { return ImGui::GetContentRegionAvail().y; }
double cursor_screen_x() { return ImGui::GetCursorScreenPos().x; }
double cursor_screen_y() { return ImGui::GetCursorScreenPos().y; }
void set_cursor_screen(double x, double y)
{
  ImGui::SetCursorScreenPos(ImVec2((float)x, (float)y));
}
bool begin_child_bordered(std::string const &id, double width,
                          double height, bool scrollable)
{
  ImGuiWindowFlags flags =
      scrollable ? ImGuiWindowFlags_None
                 : ImGuiWindowFlags_NoScrollbar;
  return ImGui::BeginChild(id.c_str(),
                           ImVec2((float)width, (float)height),
                           ImGuiChildFlags_Borders, flags);
}
bool begin_child_plain(std::string const &id, double width,
                       double height, bool scrollable)
{
  ImGuiWindowFlags flags =
      scrollable ? ImGuiWindowFlags_None
                 : ImGuiWindowFlags_NoScrollbar;
  return ImGui::BeginChild(id.c_str(),
                           ImVec2((float)width, (float)height),
                           ImGuiChildFlags_None, flags);
}
void separator_text(std::string const &label)
{
  ImGui::SeparatorText(label.c_str());
#ifdef KIT_UI_RECORD_TEXT
  ImVec2 mn = ImGui::GetItemRectMin();
  ImVec2 mx = ImGui::GetItemRectMax();
  record_text_widget(label, "text", mn.x, mn.y, mx.x - mn.x, mx.y - mn.y);
#endif
}
bool begin_table_plain(std::string const &id, int columns)
{
  note_ui_call("begin_table_plain", id);
  return ImGui::BeginTable(id.c_str(), columns,
                           ImGuiTableFlags_RowBg);
}
void indent(double width) { ImGui::Indent((float)width); }
void unindent(double width) { ImGui::Unindent((float)width); }
double cursor_pos_x() { return ImGui::GetCursorPos().x; }
double cursor_pos_y() { return ImGui::GetCursorPos().y; }
bool table_set_column_index(int column)
{
  return ImGui::TableSetColumnIndex(column);
}
void add_line_screen(double x1, double y1, double x2, double y2,
                     double r, double g, double b, double a,
                     double thickness)
{
  ImGui::GetWindowDrawList()->AddLine(
      ImVec2((float)x1, (float)y1), ImVec2((float)x2, (float)y2),
      col32(r, g, b, (int)(a * 255.0 + 0.5)), (float)thickness);
}
void add_rect_screen(double x1, double y1, double x2, double y2,
                     double r, double g, double b, double a,
                     double thickness)
{
  ImGui::GetWindowDrawList()->AddRect(
      ImVec2((float)x1, (float)y1), ImVec2((float)x2, (float)y2),
      col32(r, g, b, (int)(a * 255.0 + 0.5)), 2.0f, 0,
      (float)thickness);
}
void add_circle_filled_screen(double x, double y, double radius,
                              double r, double g, double b,
                              double a)
{
  ImGui::GetWindowDrawList()->AddCircleFilled(
      ImVec2((float)x, (float)y), (float)radius,
      col32(r, g, b, (int)(a * 255.0 + 0.5)));
}
void accent_rule(double r, double g, double b)
{
  float width = ImGui::GetContentRegionAvail().x;
  if (width < 40.0f) width = 40.0f;
  ImVec2 pos = ImGui::GetCursorScreenPos();
  auto *dl = ImGui::GetWindowDrawList();
  dl->AddRectFilledMultiColor(
      pos, ImVec2(pos.x + width, pos.y + 3.0f),
      col32(r * 1.15, g * 1.15, b * 1.15), col32(r, g, b),
      col32(r * 0.8, g * 0.8, b * 0.8),
      col32(r * 0.9, g * 0.9, b * 0.9));
  ImGui::Dummy(ImVec2(width, 6.0f));
}
void gradient_panel(double height, double tr, double tg, double tb,
                    double br, double bg, double bb)
{
  float width = ImGui::GetContentRegionAvail().x;
  ImVec2 pos = ImGui::GetCursorScreenPos();
  ImVec2 end(pos.x + width, pos.y + (float)height);
  auto *dl = ImGui::GetWindowDrawList();
  dl->AddRectFilled(ImVec2(pos.x + 2.0f, pos.y + 3.0f),
                    ImVec2(end.x + 2.0f, end.y + 3.0f),
                    IM_COL32(0, 0, 0, 70), 3.0f);
  dl->AddRectFilledMultiColor(pos, end, col32(tr, tg, tb),
                              col32(tr, tg, tb), col32(br, bg, bb),
                              col32(br, bg, bb));
  dl->AddLine(ImVec2(pos.x + 1.0f, pos.y + 1.0f),
              ImVec2(end.x - 1.0f, pos.y + 1.0f),
              IM_COL32(255, 255, 255, 55), 1.0f);
  dl->AddLine(ImVec2(pos.x + 1.0f, end.y - 1.0f),
              ImVec2(end.x - 1.0f, end.y - 1.0f),
              IM_COL32(0, 0, 0, 55), 1.0f);
}
void seal_medallion(double r, double g, double b,
                    std::string const &s)
{
  ImVec2 pos = ImGui::GetCursorScreenPos();
  ImVec2 size = ImGui::CalcTextSize(s.c_str());
  float radius = 9.0f;
  ImVec2 center(pos.x + radius + 2.0f, pos.y + radius + 1.0f);
  auto *dl = ImGui::GetWindowDrawList();
  // Out-of-order layering: channel 0 = shadow + gradient disc,
  // channel 1 = ring, diamond stamp and label.
  dl->ChannelsSplit(2);
  dl->ChannelsSetCurrent(0);
  dl->AddCircleFilled(ImVec2(center.x + 1.5f, center.y + 2.0f),
                      radius, IM_COL32(0, 0, 0, 90));
  dl->AddCircleFilled(center, radius, col32(r, g, b));
  dl->AddCircleFilled(ImVec2(center.x - 2.5f, center.y - 3.0f),
                      radius * 0.55f,
                      col32(r * 1.25, g * 1.25, b * 1.25, 160));
  dl->ChannelsSetCurrent(1);
  dl->AddCircle(center, radius - 1.5f,
                col32(r * 0.65, g * 0.65, b * 0.65), 0, 1.4f);
  ImVec2 pts[4] = {ImVec2(center.x, center.y - 4.0f),
                   ImVec2(center.x + 4.0f, center.y),
                   ImVec2(center.x, center.y + 4.0f),
                   ImVec2(center.x - 4.0f, center.y)};
  dl->AddPolyline(pts, 4, IM_COL32(247, 242, 230, 230),
                  ImDrawFlags_Closed, 1.2f);
  dl->AddText(ImVec2(pos.x + radius * 2 + 8.0f,
                     pos.y + (radius * 2 - size.y) * 0.5f + 1.0f),
              col32(r, g, b), s.c_str());
  dl->ChannelsMerge();
  ImGui::Dummy(ImVec2(radius * 2 + 8.0f + size.x, radius * 2 + 2.0f));
}
bool invisible_button(std::string const &id, double width,
                      double height)
{
  return ImGui::InvisibleButton(
      id.c_str(), ImVec2((float)width, (float)height));
}
bool item_hovered() { return ImGui::IsItemHovered(); }
bool item_active() { return ImGui::IsItemActive(); }
void begin_disabled(bool disabled) { ImGui::BeginDisabled(disabled); }
void end_disabled() { ImGui::EndDisabled(); }
bool item_hovered_allow_disabled()
{
  return ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled);
}
bool item_deactivated_after_edit()
{
  return ImGui::IsItemDeactivatedAfterEdit();
}
void channels_split(int count)
{
  ImGui::GetWindowDrawList()->ChannelsSplit(count);
}
void channels_set_current(int index)
{
  ImGui::GetWindowDrawList()->ChannelsSetCurrent(index);
}
void channels_merge() { ImGui::GetWindowDrawList()->ChannelsMerge(); }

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

void begin_clipper(int items_count, double item_height)
{
  note_ui_call("begin_clipper", "");
  int clamped = items_count < 0 ? 0 : items_count;
  if (clamped >= INT_MAX) clamped = INT_MAX - 1;
  float const h = item_height > 0.0 ? static_cast<float>(item_height) : -1.0f;
  clipper_stack.emplace_back();
  clipper_stack.back().Begin(clamped, h);
}

void clipper_include_item(int item_index)
{
  if (clipper_stack.empty() || item_index < 0) return;
  auto &c = clipper_stack.back();
  if (c.TempData != nullptr && c.DisplayStart < 0 && item_index < c.ItemsCount)
    c.IncludeItemByIndex(item_index);
}

void clipper_include_range(int item_begin, int item_end)
{
  if (clipper_stack.empty()) return;
  auto &c = clipper_stack.back();
  if (c.TempData == nullptr || c.DisplayStart >= 0) return;
  int lo = item_begin < 0 ? 0 : item_begin;
  int hi = item_end > c.ItemsCount ? c.ItemsCount : item_end;
  if (lo < hi) c.IncludeItemsByIndex(lo, hi);
}

bool clipper_step()
{
  if (clipper_stack.empty()) return false;
  return clipper_stack.back().Step();
}

int clipper_display_start()
{
  return clipper_stack.empty() ? 0 : clipper_stack.back().DisplayStart;
}

int clipper_display_end()
{
  return clipper_stack.empty() ? 0 : clipper_stack.back().DisplayEnd;
}

double clipper_items_height()
{
  return clipper_stack.empty() ? 0.0 : static_cast<double>(clipper_stack.back().ItemsHeight);
}

void end_clipper()
{
  if (clipper_stack.empty()) return;
  clipper_stack.back().End();
  clipper_stack.pop_back();
}

double text_line_height_with_spacing()
{
  return static_cast<double>(ImGui::GetTextLineHeightWithSpacing());
}

void table_setup_scroll_freeze(int cols, int rows)
{
  ImGui::TableSetupScrollFreeze(cols, rows);
}

double get_scroll_y() { return ImGui::GetScrollY(); }
double get_scroll_max_y() { return ImGui::GetScrollMaxY(); }
void set_scroll_y(double y) { ImGui::SetScrollY(static_cast<float>(y)); }
void set_scroll_here_y(double center_y_ratio)
{
  ImGui::SetScrollHereY(static_cast<float>(center_y_ratio));
}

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
double node_width(int id)
{
  return ImNodes::GetNodeDimensions(id).x;
}
double node_height(int id)
{
  return ImNodes::GetNodeDimensions(id).y;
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

void ohlc_clear(std::string const &name)
{
  auto &s = named_ohlc[name];
  s.t.clear(); s.o.clear(); s.h.clear(); s.l.clear(); s.c.clear();
}

void ohlc_push(std::string const &name, double t, double o, double h,
               double l, double c)
{
  auto &s = named_ohlc[name];
  s.t.push_back(t); s.o.push_back(o); s.h.push_back(h);
  s.l.push_back(l); s.c.push_back(c);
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

bool begin_plot_axes(std::string const &title, double width, double height,
                     std::string const &x_label, std::string const &y_label,
                     bool time_x, bool log_x)
{
  if (!ImPlot::BeginPlot(title.c_str(), ImVec2((float)width, (float)height)))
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
  ImPlot::SetNextLineStyle(ImVec4((float)r, (float)g, (float)b, 1.0f),
                           (float)weight);
  ImPlot::PlotLine(label.c_str(), xs.data(), ys.data(),
                   static_cast<int>(xs.size()));
}

void plot_named_segments(std::string const &name, std::string const &label,
                         double r, double g, double b, double weight)
{
  auto const &xs = named_x[name];
  auto const &ys = named_y[name];
  if (xs.empty()) return;
  ImPlot::SetNextLineStyle(ImVec4((float)r, (float)g, (float)b, 1.0f),
                           (float)weight);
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
  ImPlot::SetNextFillStyle(ImVec4((float)r, (float)g, (float)b, (float)a));
  ImPlot::PlotBars(label.c_str(), xs.data(), ys.data(),
                   static_cast<int>(xs.size()), bar_width);
}

void plot_named_scatter(std::string const &name, std::string const &label,
                        double marker_size, double r, double g, double b, double a)
{
  auto const &xs = named_x[name];
  auto const &ys = named_y[name];
  if (xs.empty()) return;
  ImPlot::SetNextMarkerStyle(ImPlotMarker_Circle, (float)marker_size,
                             ImVec4((float)r, (float)g, (float)b, (float)a),
                             IMPLOT_AUTO,
                             ImVec4((float)r, (float)g, (float)b, (float)a));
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
  ImPlot::SetNextLineStyle(ImVec4((float)r, (float)g, (float)b, 1.0f), 2.0f);
  ImPlot::PlotInfLines(label.c_str(), &x, 1);
}
#endif


namespace
{
ImGuiKey to_imgui_key(ui::detail::KeyCode key)
{
  using K = ui::detail::KeyCode;
  switch (key)
  {
    case K::Tab: return ImGuiKey_Tab;
    case K::Left: return ImGuiKey_LeftArrow;
    case K::Right: return ImGuiKey_RightArrow;
    case K::Up: return ImGuiKey_UpArrow;
    case K::Down: return ImGuiKey_DownArrow;
    case K::PageUp: return ImGuiKey_PageUp;
    case K::PageDown: return ImGuiKey_PageDown;
    case K::Home: return ImGuiKey_Home;
    case K::End: return ImGuiKey_End;
    case K::Insert: return ImGuiKey_Insert;
    case K::Delete: return ImGuiKey_Delete;
    case K::Backspace: return ImGuiKey_Backspace;
    case K::Space: return ImGuiKey_Space;
    case K::Enter: return ImGuiKey_Enter;
    case K::Escape: return ImGuiKey_Escape;
    default: break;
  }
  int v = static_cast<int>(key);
  if (v >= static_cast<int>(K::Digit0) && v <= static_cast<int>(K::Digit9))
    return static_cast<ImGuiKey>(ImGuiKey_0 + (v - static_cast<int>(K::Digit0)));
  if (v >= static_cast<int>(K::A) && v <= static_cast<int>(K::Z))
    return static_cast<ImGuiKey>(ImGuiKey_A + (v - static_cast<int>(K::A)));
  if (v >= static_cast<int>(K::F1) && v <= static_cast<int>(K::F12))
    return static_cast<ImGuiKey>(ImGuiKey_F1 + (v - static_cast<int>(K::F1)));
  return ImGuiKey_None;
}
} // namespace

bool shortcut_pressed(std::string const &chord)
{
  if (!ImGui::GetCurrentContext()) return false;
  auto const spec = ui::detail::parse_key_chord(chord);
  if (!spec.valid) return false;
  ImGuiKey const key = to_imgui_key(spec.key);
  if (key == ImGuiKey_None) return false;
  ImGuiKeyChord im_chord = static_cast<ImGuiKeyChord>(key);
  if (spec.ctrl) im_chord |= ImGuiMod_Ctrl;
  if (spec.shift) im_chord |= ImGuiMod_Shift;
  if (spec.alt) im_chord |= ImGuiMod_Alt;
  if (spec.super) im_chord |= ImGuiMod_Super;
  return ImGui::Shortcut(im_chord, ImGuiInputFlags_RouteGlobal);
}

double mouse_x()
{
  if (!ImGui::GetCurrentContext() || !ImGui::IsMousePosValid()) return -1.0;
  return static_cast<double>(ImGui::GetIO().MousePos.x);
}

double mouse_y()
{
  if (!ImGui::GetCurrentContext() || !ImGui::IsMousePosValid()) return -1.0;
  return static_cast<double>(ImGui::GetIO().MousePos.y);
}

bool mouse_down(long button)
{
  if (!ImGui::GetCurrentContext()) return false;
  if (button < 0 || button >= ImGuiMouseButton_COUNT) return false;
  return ImGui::IsMouseDown(static_cast<ImGuiMouseButton>(button));
}

bool mouse_clicked(long button)
{
  if (!ImGui::GetCurrentContext()) return false;
  if (button < 0 || button >= ImGuiMouseButton_COUNT) return false;
  return ImGui::IsMouseClicked(static_cast<ImGuiMouseButton>(button));
}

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

#ifdef KIT_MEDIA_IMAGE
void image(long handle, double w, double h, std::string const &label)
{
  note_ui_call("image", label);
  char const *null_env = std::getenv("KIT_GUI_NULL");
  bool null_backend = null_env && null_env[0] && std::strcmp(null_env, "0") != 0;
  if (null_backend || !image::pixels(handle))
  {
    ImGui::Dummy(ImVec2(static_cast<float>(w), static_cast<float>(h)));
#ifdef KIT_UI_RECORD_TEXT
    ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
    record_text_widget(label, "image", mn.x, mn.y, mx.x - mn.x, mx.y - mn.y);
#endif
    return;
  }
  // sokol_imgui does not take a raw sg_image id as ImTextureID: it
  // encodes an image+sampler pair in a simgui_image_t, converted via
  // simgui_imtextureid(). Casting sg_image.id directly rendered every
  // ui.image white (invalid handle -> fallback texture).
  struct Tex { sg_image img{}; simgui_image_t sim{}; unsigned long long gen = 0; int w = 0, h = 0; };
  static std::map<long, Tex> textures;
  Tex &tex = textures[handle];
  int iw = static_cast<int>(image::width(handle));
  int ih = static_cast<int>(image::height(handle));
  if (tex.gen != image::generation(handle) || tex.w != iw || tex.h != ih)
  {
    if (tex.sim.id) simgui_destroy_image(tex.sim);
    if (tex.img.id) sg_destroy_image(tex.img);
    sg_image_desc desc{};
    desc.width = iw;
    desc.height = ih;
    desc.pixel_format = SG_PIXELFORMAT_RGBA8;
    desc.data.subimage[0][0].ptr = image::pixels(handle);
    desc.data.subimage[0][0].size = static_cast<size_t>(iw) * ih * 4;
    tex.img = sg_make_image(&desc);
    simgui_image_desc_t sim_desc{};
    sim_desc.image = tex.img; // zero sampler -> builtin linear sampler
    tex.sim = simgui_make_image(&sim_desc);
    tex.gen = image::generation(handle);
    tex.w = iw;
    tex.h = ih;
  }
  ImGui::Image(static_cast<ImTextureID>(simgui_imtextureid(tex.sim)),
               ImVec2(static_cast<float>(w), static_cast<float>(h)));
#ifdef KIT_UI_RECORD_TEXT
  ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
  record_text_widget(label, "image", mn.x, mn.y, mx.x - mn.x, mx.y - mn.y);
#endif
}
#else
void image(long, double w, double h, std::string const &label)
{
  note_ui_call("image", label);
  ImGui::Dummy(ImVec2(static_cast<float>(w), static_cast<float>(h)));
}
#endif

void note_dropped_file(std::string const &path)
{
  if (dropped_files.size() < 16) dropped_files.push_back(path);
}

std::string dropped_file()
{
  if (dropped_files.empty()) return "";
  std::string path = dropped_files.front();
  dropped_files.pop_front();
  return path;
}

} // namespace ui
