// Header-only GUI bridge lifecycle and theme hook registry (kit 0.7.0).
// Optional GUI bridge TUs (implot_bridge.cpp, imnodes_bridge.cpp,
// imwindow_bridge.cpp) self-register their context init/shutdown and
// style/palette callbacks via a static Registrar, so gui_main.cpp and
// plot_bridge.cpp have zero #ifdef knowledge of optional UI libraries.
// Zero heap allocations, safe under -fno-rtti -fno-exceptions.
#pragma once

namespace kit::gui_hooks
{

struct Palette
{
  bool dark;
  float bg[3];
  float sf[3];
  float ac[3];
  float tx[3];
  float border[4];
};

struct Hooks
{
  void (*on_init)() = nullptr;
  void (*on_shutdown)() = nullptr;
  void (*on_style)(bool dark) = nullptr;
  void (*on_palette)(Palette const &p) = nullptr;
};

struct Registry
{
  static constexpr int kMaxHooks = 16;
  Hooks entries[kMaxHooks]{};
  int count = 0;
};

inline Registry &registry()
{
  static Registry reg;
  return reg;
}

inline void register_hooks(Hooks const &h)
{
  auto &r = registry();
  if (r.count < Registry::kMaxHooks)
    r.entries[r.count++] = h;
}

inline void run_init()
{
  auto &r = registry();
  for (int i = 0; i < r.count; ++i)
    if (r.entries[i].on_init) r.entries[i].on_init();
}

inline void run_shutdown()
{
  auto &r = registry();
  for (int i = r.count - 1; i >= 0; --i)
    if (r.entries[i].on_shutdown) r.entries[i].on_shutdown();
}

inline void run_style(bool dark)
{
  auto &r = registry();
  for (int i = 0; i < r.count; ++i)
    if (r.entries[i].on_style) r.entries[i].on_style(dark);
}

inline void run_palette(Palette const &p)
{
  auto &r = registry();
  for (int i = 0; i < r.count; ++i)
    if (r.entries[i].on_palette) r.entries[i].on_palette(p);
}

struct Registrar
{
  explicit Registrar(Hooks const &h) { register_hooks(h); }
};

} // namespace kit::gui_hooks
