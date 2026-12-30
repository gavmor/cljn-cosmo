// Opt-in :ui/imwindow bridge (gavmor/ImWindow fork over Dear ImGui 1.91.5).
// Pure C++20 public header: hides all ImWindow and Dear ImGui headers so
// generated jank C++ never sees them. Zero bytes linked unless :ui/imwindow
// is listed in :capabilities.
#pragma once

#include <string>

namespace imw
{

using SlotCallback = void (*)(long slot_id, void *user_data);

// Lifecycle: attaches ImwWindowManager to the currently active ImGui context
// in single-window external-context mode. Idempotent.
bool init();
void shutdown();
bool is_initialized();

void set_main_title(std::string const &title);

// Menus, toolbars, status bars, and dockable panels are identified by caller-
// assigned positive slot IDs. During run_frame(), ImWindow invokes cb(slot_id,
// user_data) synchronously inside the corresponding ImGui menu bar, toolbar,
// docked container child window, or status bar column.
//
// toolbar side: 0 = TOP, 1 = LEFT.
// panel mode:   0 = NORMAL, 1 = ALONE, 2 = PLACEHOLDER.
// orientation:  0 = CENTER (tabbed), 1 = TOP, 2 = LEFT, 3 = RIGHT, 4 = BOTTOM.

bool ensure_menu(long slot_id, int priority);
void remove_menu(long slot_id);

bool ensure_toolbar(long slot_id, int priority, int side);
void remove_toolbar(long slot_id);

bool ensure_status_bar(long slot_id, int priority);
void remove_status_bar(long slot_id);

bool ensure_panel(long slot_id, std::string const &title, bool closable,
                  int mode, bool filling);
void destroy_panel(long slot_id);
void destroy_all_panels();
bool panel_exists(long slot_id);
bool panel_is_focused(long slot_id);
void set_panel_title(long slot_id, std::string const &title);
void set_panel_closable(long slot_id, bool closable);
void set_panel_filling(long slot_id, bool filling);
double panel_last_x(long slot_id);
double panel_last_y(long slot_id);
double panel_last_w(long slot_id);
double panel_last_h(long slot_id);
long open_panel_count();
long live_window_count();

// Docking & tab focus (deferred by ImWindow to the next Update step).
bool dock(long slot_id, int orientation, double ratio, bool focus);
bool dock_with(long slot_id, long target_slot_id, int orientation,
               double ratio, bool focus);
bool focus_panel(long slot_id);

// Drive one ImWindow Update/Paint/PostPaint frame inside an active
// ImGui::NewFrame() .. ImGui::Render() host bracket.
void run_frame(SlotCallback cb, void *user_data);

// ImwWindowManager::Config accessors & tab geometry presets.
// tab_color_mode: 0 = TITLE, 1 = BACKGROUND, 2 = CUSTOM.
void set_tab_color_mode(int mode);
int get_tab_color_mode();
void set_visible_dragger(bool visible);
bool get_visible_dragger();
void set_show_tab_border(bool show);
bool get_show_tab_border();
void set_show_tab_shadows(bool show);
bool get_show_tab_shadows();
void set_tab_geometry(double overlap, double slop_width,
                      double slop_p1, double slop_p2, double slop_h,
                      double shadow_drop, double shadow_slop,
                      double shadow_alpha);
double get_tab_overlap();
double get_tab_slop_width();
double get_tab_slop_p1();
double get_tab_slop_p2();
double get_tab_slop_h();
double get_tab_shadow_drop();
double get_tab_shadow_slop();
double get_tab_shadow_alpha();
void set_drag_margins(double margin_ratio, double margin_size_ratio);
double get_drag_margin_ratio();
double get_drag_margin_size_ratio();
void set_separator_size(int size);
int get_separator_size();
void set_status_bar_padding(double pad_x, double pad_y);
void set_tab_colors(double act_r, double act_g, double act_b, double act_a,
                    double norm_r, double norm_g, double norm_b, double norm_a,
                    double brd_r, double brd_g, double brd_b, double brd_a);
void set_highlight_color(double r, double g, double b, double a);
// 0 = Default, 1 = Chrome, 2 = Square.
void apply_tab_preset(int preset);

// Menu bar & compact toolbar helpers for use inside ImwMenu / ImwToolBar callbacks.
bool begin_menu(std::string const &label, bool enabled);
void end_menu();
bool menu_item(std::string const &label, std::string const &shortcut,
               bool selected, bool enabled);
bool small_button(std::string const &label);

} // namespace imw
