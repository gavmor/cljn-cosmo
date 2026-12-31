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
// KIT_DEBUG=1 (or the app alias registered via set_debug_env):
// last ui call label recorded; printed on exception. Release
// APEs link -s (stripped), so runtime stack frames are empty;
// this breadcrumb is the diagnostic. KIT_KEEP_SYMBOLS=1 at
// build time omits -s for a symbol-bearing debug build.
int debug_level(); // cached max(KIT_DEBUG, app alias); 1 milestones/warnings, 2 per-frame echo
void set_debug_env(char const *env_name); // register <APP>_DEBUG alias; call from entry load
bool debug_enabled();
void debug_log(char const *msg);
void set_frame_no(long n);
char const *last_ui_call();
void note_ui_call(char const *fn, std::string const &label);
// App wrappers call this when a label was nil (coerced to "");
// warns once per fn at level>=1, breadcrumb shows <nil> not "".
void note_nil_label(char const *fn);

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
// Fullscreen requests made before the window starts are applied at startup.
// Snapshot activity after requesting fullscreen: a platform may generate mouse
// motion during the transition.
bool fullscreen();
void set_fullscreen(bool enabled);
unsigned long long input_activity_sequence();
void note_input_activity();
// Flushes ImGui's pending event queue and current key/mouse state (call on
// screensaver dismissal so the dismissing click/key does not activate
// underlying widgets on the same or trickled next frame).
void clear_pending_input();
// Requests an orderly GUI shutdown at the end of the current frame (calls
// sapp_request_quit() on native backends; stops the finite null-backend loop
// and latches quit_requested() for test inspection).
void request_quit();
bool quit_requested();
// Global keyboard shortcut check via ImGui::Shortcut(RouteGlobal).
// chord is '+'-joined modifiers + key, e.g. "Ctrl+Q", "Ctrl+Shift+S",
// "Alt+F4", "Escape" (case-insensitive). Returns false if chord is invalid
// or no ImGui context is active.
bool shortcut_pressed(std::string const &chord);
// Mouse pointer for canvas drawing (kit 0.5.5): screen-space position
// from ImGuiIO.MousePos; -1 when no context is active or the pointer
// is not over the window (IsMousePosValid false). button is an
// ImGuiMouseButton index (0 left, 1 right, 2 middle); out-of-range
// buttons and no-context both read false. Test-driver queued
// MouseMove/MouseDown actions land in the IO before NewFrame, so
// these read the queued position/state during that frame's draw.
double mouse_x();
double mouse_y();
bool mouse_down(long button);
bool mouse_clicked(long button);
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
// Built-in Dear ImGui color picker (kit 0.5.5): r/g/b are 0-255
// channels; returns the (possibly edited) color packed as
// (r<<16)|(g<<8)|b. ColorEdit3 with NoInputs: swatch + picker
// popup, no numeric fields. color_button is the plain swatch
// button (true on click) for layer/palette rows that open their
// own picker.
long color_edit(std::string const &label, long r, long g, long b);
bool color_button(std::string const &label, long r, long g, long b);
void tooltip(std::string const &text);
void open_popup(std::string const &id);
// Centered auto-resizing modal popup; call end_popup() ONLY when this returns true.
bool begin_popup_modal(std::string const &title);
void end_popup();
void close_current_popup();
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
// Measured width of s in the current font (CalcTextSize) --
// layout math must use this, not per-character guesses (B612
// metrics are wider than the old ProggyClean assumptions).
double text_width(std::string const &s);
bool selectable(std::string const &label, bool selected);
bool button_width(std::string const &label, double width);
void dummy(double width, double height);
// Draw an image:: handle (see image_bridge.hpp) at w x h. Texture is
// uploaded once per handle and re-uploaded when its generation moves.
// Null backend: labelled placeholder box (no GPU), still recorded for
// the test driver. label is the accessible/test name.
void image(long handle, double w, double h, std::string const &label);
// Drag-and-drop (kit 0.4.15): gui_main enables sokol dragndrop and
// queues dropped file paths; dropped_file() pops the oldest queued
// path, or "" when none. Poll once per frame from draw-frame!.
void note_dropped_file(std::string const &path);
std::string dropped_file();
// Colored button (width 0 = auto); label ink chosen by luminance.
bool button_colored(std::string const &label, double width,
                    double r, double g, double b);
// Real ImGui tab bar (kit 0.3.11+): begin_tab_bar/end_tab_bar
// bracket begin_tab_item(label, active)/end_tab_item pairs
// (End ONLY when begin returned true; NoPushId so tab body
// IDs are not silently re-seeded -- pane renders decoupled
// below the bar). tab_item_button is DEPRECATED: tabs
// navigate, actions act (kit.ui-facade gate bans it in apps).
// active=true passes ImGuiTabItemFlags_SetSelected directly
// (one-shot trigger managed by caller-owned sync state in
// kit.imgui/nav-tabs! and kit.ui-components/nav-tab-bar!;
// no hidden C++ cache). TabSelected / TabDimmed palette slots
// come from set_palette.
bool begin_tab_bar(std::string const &id);
void end_tab_bar();
bool begin_tab_item(std::string const &label, bool active);
void end_tab_item();
bool tab_item_button(std::string const &label);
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
// Kit 0.3.7 (ADR-011): generic scoped stack + drawlist surface.
// push_color_slot takes an ImGuiCol_ index (app theme module owns
// the name->index table, verified vs Dear ImGui 1.91.5 imgui.h);
// pop_style_colors(n) balances n pushes. push_font_default is
// PushFont(nullptr): 1.91.5 has no 2-arg PushFont(font,0.0f)
// (that arrived in 1.92), so default-font push preserves the
// current unscaled size without double-scaling.
void push_color_slot(int slot, double r, double g, double b,
                     double a);
void pop_style_colors(int n);
void push_id(std::string const &id);
void pop_id();
void push_font_default();
void push_font_bold(); // B612 Bold (kit 0.3.9+); pair with pop_font
void pop_font();
double content_avail_x();
double content_avail_y();
double cursor_screen_x();
double cursor_screen_y();
void set_cursor_screen(double x, double y);
// BeginChild with ImGuiChildFlags_Borders; caller must call
// end_child() unconditionally (try/finally), whatever this returns.
bool begin_child_bordered(std::string const &id, double width,
                          double height, bool scrollable);
// Borderless child (no ImGuiChildFlags_Borders): grouping by
// surface shift / whitespace, one bordered layer per zone.
// Caller must call end_child() unconditionally.
bool begin_child_plain(std::string const &id, double width,
                       double height, bool scrollable);
// Spanning section heading with rule (ImGui::SeparatorText).
void separator_text(std::string const &label);
// Borderless table (RowBg only, no Borders flags).
bool begin_table_plain(std::string const &id, int columns);
void indent(double width);
void unindent(double width);
double cursor_pos_x();
double cursor_pos_y();
bool table_set_column_index(int column);
// Screen-space ImDrawList primitives (IM_COL32 via col32 helper).
void add_line_screen(double x1, double y1, double x2, double y2,
                     double r, double g, double b, double a,
                     double thickness);
void add_rect_screen(double x1, double y1, double x2, double y2,
                     double r, double g, double b, double a,
                     double thickness);
void add_circle_filled_screen(double x, double y, double radius,
                              double r, double g, double b,
                              double a);
// Full-content-width semantic top rule at cursor; advances 6px.
void accent_rule(double r, double g, double b);
// Skeuomorphic panel backdrop at cursor (does not advance):
// offset drop shadow + AddRectFilledMultiColor gradient + bevel
// (light top/left, dark bottom/right). Width = content region.
void gradient_panel(double height, double tr, double tg, double tb,
                    double br, double bg, double bb);
// Wax-seal medallion + label: ChannelsSplit shadow/gradient disc
// under foreground ring + text; advances cursor.
void seal_medallion(double r, double g, double b,
                    std::string const &s);
// InvisibleButton hitbox paired with custom drawlist art.
bool invisible_button(std::string const &id, double width,
                      double height);
bool item_hovered();
bool item_active();
// Facade boundary primitives (kit 0.3.22): disabled scope
// (pair unconditionally, try/finally), hover that sees
// disabled items (disabled-reason tooltips), text commit
// signal (Enter/blur via IsItemDeactivatedAfterEdit), and
// modal popup at one ID-stack level: open_popup and
// begin_popup_modal MUST be called at the same ID level
// (shell root overlay), EndPopup ONLY when begin returned
// true (conditional bracket, like BeginTabItem/BeginCombo).
void begin_disabled(bool disabled);
void end_disabled();
bool item_hovered_allow_disabled();
bool item_deactivated_after_edit();
void open_popup(std::string const &id);
bool begin_popup_modal(std::string const &id);
void end_popup();
void close_current_popup();
// ImDrawListSplitter channels on the window draw list; caller
// balances split/merge (try/finally macro on the jank side).
void channels_split(int count);
void channels_set_current(int index);
void channels_merge();
void text_scaled_wrapped(double r, double g, double b,
                         double scale, std::string const &s);
bool begin_table_ex(std::string const &id, int columns, double height);
void table_setup_column(std::string const &label, double width);
void table_headers_row();
// Kit 0.4.3: ImGuiListClipper LIFO stack surface (caller balances
// begin_clipper/end_clipper unconditionally via try/finally).
// items_count is clamped to finite [0, INT_MAX - 1]; item_height <= 0.0
// passes -1.0f for Dear ImGui's Step-0 auto-measure probe (or pass
// text_line_height_with_spacing() for explicit fixed row height).
// TableHeadersRow MUST be called BEFORE begin_clipper.
void begin_clipper(int items_count, double item_height);
void clipper_include_item(int item_index);
void clipper_include_range(int item_begin, int item_end);
bool clipper_step();
int clipper_display_start();
int clipper_display_end();
double clipper_items_height();
void end_clipper();
double text_line_height_with_spacing();
// Sticky table headers/columns (ImGui::TableSetupScrollFreeze) and
// table/window vertical scroll helpers.
void table_setup_scroll_freeze(int cols, int rows);
double get_scroll_y();
double get_scroll_max_y();
void set_scroll_y(double y);
void set_scroll_here_y(double center_y_ratio);
bool node_selected(int id);
void node_select(int id);
void node_clear_selection();
void node_title_color(double r, double g, double b);
void node_title_color_pop();
void node_begin_static(int id, std::string const &title);
void node_set_pos(int id, double x, double y);
// Actual rendered node size from the previous frame
// (ImNodes::GetNodeDimensions); 0 before first render. Layout
// code spaces columns/rows from these, never fixed guesses.
double node_width(int id);
double node_height(int id);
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

} // namespace ui
