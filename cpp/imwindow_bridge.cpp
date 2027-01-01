// Auto-inferred ImWindow bridge over gavmor/ImWindow (external-context
// single-window mode). Compiled at -Oz -fno-rtti -fno-exceptions ONLY when
// kit.imwindow / imwindow_bridge.hpp is referenced.
#include "imwindow_bridge.hpp"
#include "gui_hooks.hpp"

#include "ImwWindowManager.h"

#include <map>
#include <vector>

namespace
{

imw::SlotCallback g_active_cb = nullptr;
void *g_active_ud = nullptr;

class CallbackWindow;
class CallbackMenu;
class CallbackToolBar;
class CallbackStatusBar;

ImWindow::ImwWindowManager *g_manager = nullptr;
std::map<long, CallbackWindow *> g_panels;
std::map<long, CallbackMenu *> g_menus;
std::map<long, CallbackToolBar *> g_toolbars;
std::map<long, CallbackStatusBar *> g_status_bars;

ImWindow::EDockOrientation to_orientation(int o)
{
  switch (o)
  {
    case 1: return ImWindow::E_DOCK_ORIENTATION_TOP;
    case 2: return ImWindow::E_DOCK_ORIENTATION_LEFT;
    case 3: return ImWindow::E_DOCK_ORIENTATION_RIGHT;
    case 4: return ImWindow::E_DOCK_ORIENTATION_BOTTOM;
    default: return ImWindow::E_DOCK_ORIENTATION_CENTER;
  }
}

ImWindow::EWindowMode to_window_mode(int m)
{
  switch (m)
  {
    case 1: return ImWindow::E_WINDOW_MODE_ALONE;
    case 2: return ImWindow::E_WINDOW_MODE_PLACEHOLDER;
    default: return ImWindow::E_WINDOW_MODE_NORMAL;
  }
}

ImWindow::EToolbarSideEnum to_toolbar_side(int side)
{
  return side == 1 ? ImWindow::E_TOOLBAR_SIDE_LEFT
                   : ImWindow::E_TOOLBAR_SIDE_TOP;
}

class CallbackWindow final : public ImWindow::ImwWindow
{
public:
  CallbackWindow(long slot_id, ImWindow::EWindowMode mode)
    : ImWindow::ImwWindow(mode)
    , m_slot_id(slot_id)
    , m_tracked(true)
  {
  }

  ~CallbackWindow() override
  {
    if (m_tracked)
    {
      auto it = g_panels.find(m_slot_id);
      if (it != g_panels.end() && it->second == this)
        g_panels.erase(it);
    }
  }

  void OnGui() override
  {
    if (g_active_cb)
      g_active_cb(m_slot_id, g_active_ud);
  }

  long m_slot_id;
  bool m_tracked;
};

class CallbackMenu final : public ImWindow::ImwMenu
{
public:
  CallbackMenu(long slot_id, int priority)
    : ImWindow::ImwMenu(priority, true)
    , m_slot_id(slot_id)
    , m_tracked(true)
  {
  }

  ~CallbackMenu() override
  {
    if (m_tracked)
    {
      auto it = g_menus.find(m_slot_id);
      if (it != g_menus.end() && it->second == this)
        g_menus.erase(it);
    }
  }

  void OnMenu() override
  {
    if (g_active_cb)
      g_active_cb(m_slot_id, g_active_ud);
  }

  long m_slot_id;
  bool m_tracked;
};

class CallbackToolBar final : public ImWindow::ImwToolBar
{
public:
  CallbackToolBar(long slot_id, int priority, ImWindow::EToolbarSideEnum side)
    : ImWindow::ImwToolBar(priority, true, side)
    , m_slot_id(slot_id)
    , m_tracked(true)
  {
  }

  ~CallbackToolBar() override
  {
    if (m_tracked)
    {
      auto it = g_toolbars.find(m_slot_id);
      if (it != g_toolbars.end() && it->second == this)
        g_toolbars.erase(it);
    }
  }

  void OnToolBar() override
  {
    if (g_active_cb)
      g_active_cb(m_slot_id, g_active_ud);
  }

  long m_slot_id;
  bool m_tracked;
};

class CallbackStatusBar final : public ImWindow::ImwStatusBar
{
public:
  CallbackStatusBar(long slot_id, int priority)
    : ImWindow::ImwStatusBar(priority, true)
    , m_slot_id(slot_id)
    , m_tracked(true)
  {
  }

  ~CallbackStatusBar() override
  {
    if (m_tracked)
    {
      auto it = g_status_bars.find(m_slot_id);
      if (it != g_status_bars.end() && it->second == this)
        g_status_bars.erase(it);
    }
  }

  void OnStatusBar() override
  {
    if (g_active_cb)
      g_active_cb(m_slot_id, g_active_ud);
  }

  long m_slot_id;
  bool m_tracked;
};

struct ActiveCallbackGuard
{
  ActiveCallbackGuard(imw::SlotCallback cb, void *ud)
    : prev_cb(g_active_cb), prev_ud(g_active_ud)
  {
    g_active_cb = cb;
    g_active_ud = ud;
  }
  ~ActiveCallbackGuard()
  {
    g_active_cb = prev_cb;
    g_active_ud = prev_ud;
  }
  imw::SlotCallback prev_cb;
  void *prev_ud;
};

CallbackWindow *find_panel(long slot_id)
{
  auto it = g_panels.find(slot_id);
  return it == g_panels.end() ? nullptr : it->second;
}

} // namespace

namespace imw
{

bool init()
{
  if (g_manager != nullptr) return true;
  if (ImGui::GetCurrentContext() == nullptr) return false;
  g_manager = new ImWindow::ImwWindowManager();
  if (!g_manager->Init(true))
  {
    delete g_manager;
    g_manager = nullptr;
    return false;
  }
  return true;
}

void shutdown()
{
  g_active_cb = nullptr;
  g_active_ud = nullptr;
  for (auto &kv : g_panels) kv.second->m_tracked = false;
  g_panels.clear();
  for (auto &kv : g_menus) kv.second->m_tracked = false;
  g_menus.clear();
  for (auto &kv : g_toolbars) kv.second->m_tracked = false;
  g_toolbars.clear();
  for (auto &kv : g_status_bars) kv.second->m_tracked = false;
  g_status_bars.clear();
  if (g_manager != nullptr)
  {
    delete g_manager;
    g_manager = nullptr;
  }
}

bool is_initialized()
{
  return g_manager != nullptr;
}

void set_main_title(std::string const &title)
{
  if (g_manager) g_manager->SetMainTitle(title.c_str());
}

bool ensure_menu(long slot_id, int priority)
{
  if (!g_manager && !init()) return false;
  if (g_menus.find(slot_id) != g_menus.end()) return true;
  g_menus[slot_id] = new CallbackMenu(slot_id, priority);
  return true;
}

void remove_menu(long slot_id)
{
  auto it = g_menus.find(slot_id);
  if (it == g_menus.end()) return;
  CallbackMenu *m = it->second;
  m->m_tracked = false;
  g_menus.erase(it);
  delete m;
}

bool ensure_toolbar(long slot_id, int priority, int side)
{
  if (!g_manager && !init()) return false;
  ImWindow::EToolbarSideEnum want = to_toolbar_side(side);
  auto it = g_toolbars.find(slot_id);
  if (it != g_toolbars.end())
  {
    if (it->second->GetSide() == want) return true;
    CallbackToolBar *old = it->second;
    old->m_tracked = false;
    g_toolbars.erase(it);
    old->Destroy();
  }
  g_toolbars[slot_id] = new CallbackToolBar(slot_id, priority, want);
  return true;
}

void remove_toolbar(long slot_id)
{
  auto it = g_toolbars.find(slot_id);
  if (it == g_toolbars.end()) return;
  CallbackToolBar *tb = it->second;
  tb->m_tracked = false;
  g_toolbars.erase(it);
  tb->Destroy();
}

bool ensure_status_bar(long slot_id, int priority)
{
  if (!g_manager && !init()) return false;
  if (g_status_bars.find(slot_id) != g_status_bars.end()) return true;
  g_status_bars[slot_id] = new CallbackStatusBar(slot_id, priority);
  return true;
}

void remove_status_bar(long slot_id)
{
  auto it = g_status_bars.find(slot_id);
  if (it == g_status_bars.end()) return;
  CallbackStatusBar *sb = it->second;
  sb->m_tracked = false;
  g_status_bars.erase(it);
  delete sb;
}

bool ensure_panel(long slot_id, std::string const &title, bool closable,
                  int mode, bool filling)
{
  if (!g_manager && !init()) return false;
  auto it = g_panels.find(slot_id);
  if (it != g_panels.end())
  {
    it->second->SetTitle(title.c_str());
    it->second->SetClosable(closable);
    it->second->SetFillingSpace(filling);
    return true;
  }
  CallbackWindow *win = new CallbackWindow(slot_id, to_window_mode(mode));
  win->SetTitle(title.c_str());
  win->SetClosable(closable);
  win->SetFillingSpace(filling);
  g_panels[slot_id] = win;
  return true;
}

void destroy_panel(long slot_id)
{
  auto it = g_panels.find(slot_id);
  if (it == g_panels.end()) return;
  CallbackWindow *win = it->second;
  win->m_tracked = false;
  g_panels.erase(it);
  win->Destroy();
}

void destroy_all_panels()
{
  std::vector<CallbackWindow *> to_destroy;
  to_destroy.reserve(g_panels.size());
  for (auto &kv : g_panels)
  {
    kv.second->m_tracked = false;
    to_destroy.push_back(kv.second);
  }
  g_panels.clear();
  for (CallbackWindow *win : to_destroy)
    win->Destroy();
}

bool panel_exists(long slot_id)
{
  return g_panels.find(slot_id) != g_panels.end();
}

bool panel_is_focused(long slot_id)
{
  if (!g_manager || !g_manager->GetMainPlatformWindow()) return false;
  CallbackWindow *win = find_panel(slot_id);
  if (!win) return false;
  return g_manager->GetMainPlatformWindow()->IsFocusedWindow(win);
}

void set_panel_title(long slot_id, std::string const &title)
{
  if (CallbackWindow *win = find_panel(slot_id))
    win->SetTitle(title.c_str());
}

void set_panel_closable(long slot_id, bool closable)
{
  if (CallbackWindow *win = find_panel(slot_id))
    win->SetClosable(closable);
}

void set_panel_filling(long slot_id, bool filling)
{
  if (CallbackWindow *win = find_panel(slot_id))
    win->SetFillingSpace(filling);
}

double panel_last_x(long slot_id)
{
  CallbackWindow *win = find_panel(slot_id);
  return win ? static_cast<double>(win->GetLastPosition().x) : 0.0;
}

double panel_last_y(long slot_id)
{
  CallbackWindow *win = find_panel(slot_id);
  return win ? static_cast<double>(win->GetLastPosition().y) : 0.0;
}

double panel_last_w(long slot_id)
{
  CallbackWindow *win = find_panel(slot_id);
  return win ? static_cast<double>(win->GetLastSize().x) : 0.0;
}

double panel_last_h(long slot_id)
{
  CallbackWindow *win = find_panel(slot_id);
  return win ? static_cast<double>(win->GetLastSize().y) : 0.0;
}

long open_panel_count()
{
  return static_cast<long>(g_panels.size());
}

long live_window_count()
{
  return g_manager ? static_cast<long>(g_manager->GetWindowList().size()) : 0L;
}

bool dock(long slot_id, int orientation, double ratio, bool focus)
{
  if (!g_manager) return false;
  CallbackWindow *win = find_panel(slot_id);
  if (!win) return false;
  g_manager->Dock(win, to_orientation(orientation), static_cast<float>(ratio),
                  nullptr, focus);
  return true;
}

bool dock_with(long slot_id, long target_slot_id, int orientation,
               double ratio, bool focus)
{
  if (!g_manager) return false;
  CallbackWindow *win = find_panel(slot_id);
  CallbackWindow *target = find_panel(target_slot_id);
  if (!win || !target) return false;
  g_manager->DockWith(win, target, to_orientation(orientation),
                      static_cast<float>(ratio), focus);
  return true;
}

bool focus_panel(long slot_id)
{
  if (!g_manager) return false;
  CallbackWindow *win = find_panel(slot_id);
  if (!win) return false;
  g_manager->FocusWindow(win);
  return true;
}

void run_frame(SlotCallback cb, void *user_data)
{
  if (!g_manager && !init()) return;
  ActiveCallbackGuard guard(cb, user_data);
  g_manager->Run(false);
}

void set_tab_color_mode(int mode)
{
  if (!g_manager) return;
  auto &cfg = g_manager->GetConfig();
  if (mode == 0) cfg.m_eTabColorMode = ImWindow::ImwWindowManager::E_TABCOLORMODE_TITLE;
  else if (mode == 2) cfg.m_eTabColorMode = ImWindow::ImwWindowManager::E_TABCOLORMODE_CUSTOM;
  else cfg.m_eTabColorMode = ImWindow::ImwWindowManager::E_TABCOLORMODE_BACKGROUND;
}

int get_tab_color_mode()
{
  if (!g_manager) return 1;
  switch (g_manager->GetConfig().m_eTabColorMode)
  {
    case ImWindow::ImwWindowManager::E_TABCOLORMODE_TITLE: return 0;
    case ImWindow::ImwWindowManager::E_TABCOLORMODE_CUSTOM: return 2;
    default: return 1;
  }
}

void set_visible_dragger(bool visible)
{
  if (g_manager) g_manager->GetConfig().m_bVisibleDragger = visible;
}

bool get_visible_dragger()
{
  return g_manager ? g_manager->GetConfig().m_bVisibleDragger : false;
}

void set_show_tab_border(bool show)
{
  if (g_manager) g_manager->GetConfig().m_bShowTabBorder = show;
}

bool get_show_tab_border()
{
  return g_manager ? g_manager->GetConfig().m_bShowTabBorder : false;
}

void set_show_tab_shadows(bool show)
{
  if (g_manager) g_manager->GetConfig().m_bShowTabShadows = show;
}

bool get_show_tab_shadows()
{
  return g_manager ? g_manager->GetConfig().m_bShowTabShadows : false;
}

void set_tab_geometry(double overlap, double slop_width,
                      double slop_p1, double slop_p2, double slop_h,
                      double shadow_drop, double shadow_slop,
                      double shadow_alpha)
{
  if (!g_manager) return;
  auto &cfg = g_manager->GetConfig();
  cfg.m_fTabOverlap = static_cast<float>(overlap);
  cfg.m_fTabSlopWidth = static_cast<float>(slop_width);
  cfg.m_fTabSlopP1Ratio = static_cast<float>(slop_p1);
  cfg.m_fTabSlopP2Ratio = static_cast<float>(slop_p2);
  cfg.m_fTabSlopHRatio = static_cast<float>(slop_h);
  cfg.m_fTabShadowDropSize = static_cast<float>(shadow_drop);
  cfg.m_fTabShadowSlopRatio = static_cast<float>(shadow_slop);
  cfg.m_fTabShadowAlpha = static_cast<float>(shadow_alpha);
}

double get_tab_overlap() { return g_manager ? static_cast<double>(g_manager->GetConfig().m_fTabOverlap) : 15.0; }
double get_tab_slop_width() { return g_manager ? static_cast<double>(g_manager->GetConfig().m_fTabSlopWidth) : 30.0; }
double get_tab_slop_p1() { return g_manager ? static_cast<double>(g_manager->GetConfig().m_fTabSlopP1Ratio) : 0.6; }
double get_tab_slop_p2() { return g_manager ? static_cast<double>(g_manager->GetConfig().m_fTabSlopP2Ratio) : 0.4; }
double get_tab_slop_h() { return g_manager ? static_cast<double>(g_manager->GetConfig().m_fTabSlopHRatio) : 0.0; }
double get_tab_shadow_drop() { return g_manager ? static_cast<double>(g_manager->GetConfig().m_fTabShadowDropSize) : 15.0; }
double get_tab_shadow_slop() { return g_manager ? static_cast<double>(g_manager->GetConfig().m_fTabShadowSlopRatio) : 0.6; }
double get_tab_shadow_alpha() { return g_manager ? static_cast<double>(g_manager->GetConfig().m_fTabShadowAlpha) : 0.75; }

void set_drag_margins(double margin_ratio, double margin_size_ratio)
{
  if (!g_manager) return;
  auto &cfg = g_manager->GetConfig();
  cfg.m_fDragMarginRatio = static_cast<float>(margin_ratio);
  cfg.m_fDragMarginSizeRatio = static_cast<float>(margin_size_ratio);
}

double get_drag_margin_ratio() { return g_manager ? static_cast<double>(g_manager->GetConfig().m_fDragMarginRatio) : 0.1; }
double get_drag_margin_size_ratio() { return g_manager ? static_cast<double>(g_manager->GetConfig().m_fDragMarginSizeRatio) : 0.25; }

void set_separator_size(int size)
{
  if (g_manager) g_manager->GetConfig().m_iSeparatorSize = size < 1 ? 1 : size;
}

int get_separator_size()
{
  return g_manager ? g_manager->GetConfig().m_iSeparatorSize : 5;
}

void set_status_bar_padding(double pad_x, double pad_y)
{
  if (!g_manager) return;
  g_manager->GetConfig().m_oStatusBarFramePadding =
      ImVec2(static_cast<float>(pad_x), static_cast<float>(pad_y));
}

void set_tab_colors(double act_r, double act_g, double act_b, double act_a,
                    double norm_r, double norm_g, double norm_b, double norm_a,
                    double brd_r, double brd_g, double brd_b, double brd_a)
{
  if (!g_manager) return;
  auto &cfg = g_manager->GetConfig();
  cfg.m_oTabColorActive = ImColor(static_cast<float>(act_r), static_cast<float>(act_g),
                                  static_cast<float>(act_b), static_cast<float>(act_a));
  cfg.m_oTabColorNormal = ImColor(static_cast<float>(norm_r), static_cast<float>(norm_g),
                                  static_cast<float>(norm_b), static_cast<float>(norm_a));
  cfg.m_oTabColorBorder = ImColor(static_cast<float>(brd_r), static_cast<float>(brd_g),
                                  static_cast<float>(brd_b), static_cast<float>(brd_a));
}

void set_highlight_color(double r, double g, double b, double a)
{
  if (!g_manager) return;
  g_manager->GetConfig().m_oHightlightAreaColor =
      ImColor(static_cast<float>(r), static_cast<float>(g),
              static_cast<float>(b), static_cast<float>(a));
}

void apply_tab_preset(int preset)
{
  if (!g_manager) return;
  auto &cfg = g_manager->GetConfig();
  if (preset == 1) // Chrome
  {
    cfg.m_bShowTabShadows = true;
    cfg.m_fTabOverlap = 10.f;
    cfg.m_fTabSlopWidth = 15.f;
    cfg.m_fTabSlopP1Ratio = 1.f;
    cfg.m_fTabSlopP2Ratio = 1.f;
    cfg.m_fTabSlopHRatio = 0.f;
    cfg.m_fTabShadowDropSize = 7.5f;
    cfg.m_fTabShadowSlopRatio = 1.f;
    cfg.m_fTabShadowAlpha = 1.f;
  }
  else if (preset == 2) // Square
  {
    cfg.m_bShowTabShadows = false;
    cfg.m_fTabOverlap = 3.f;
    cfg.m_fTabSlopWidth = 0.f;
    cfg.m_fTabSlopP1Ratio = 0.f;
    cfg.m_fTabSlopP2Ratio = 0.f;
    cfg.m_fTabSlopHRatio = 0.f;
    cfg.m_fTabShadowDropSize = 7.5f;
    cfg.m_fTabShadowSlopRatio = 1.f;
    cfg.m_fTabShadowAlpha = 1.f;
  }
  else // Default
  {
    cfg.m_bShowTabShadows = false;
    cfg.m_fTabOverlap = 15.f;
    cfg.m_fTabSlopWidth = 30.f;
    cfg.m_fTabSlopP1Ratio = 0.6f;
    cfg.m_fTabSlopP2Ratio = 0.4f;
    cfg.m_fTabSlopHRatio = 0.f;
    cfg.m_fTabShadowDropSize = 15.f;
    cfg.m_fTabShadowSlopRatio = 0.6f;
    cfg.m_fTabShadowAlpha = 0.75f;
  }
}

bool begin_menu(std::string const &label, bool enabled)
{
  return ImGui::BeginMenu(label.c_str(), enabled);
}

void end_menu()
{
  ImGui::EndMenu();
}

bool menu_item(std::string const &label, std::string const &shortcut,
               bool selected, bool enabled)
{
  return ImGui::MenuItem(label.c_str(),
                         shortcut.empty() ? nullptr : shortcut.c_str(),
                         selected, enabled);
}

bool small_button(std::string const &label)
{
  return ImGui::SmallButton(label.c_str());
}

} // namespace imw

namespace
{
kit::gui_hooks::Registrar g_imwindow_hooks({nullptr, imw::shutdown, nullptr, nullptr});
} // namespace
