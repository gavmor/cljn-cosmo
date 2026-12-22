# cljn-cosmo kit contract (prototype)

cljn-cosmo is a versioned build kit, not a template to clone. An app
repo contains its sources and one manifest, `app.edn`; the kit owns
the toolchain pins (cosmocc, cosmo-sokol, vendor), build scripts,
C++ entry points, and the `ui.*` bridge.

## app.edn

```edn
{:app/name "rules-as-data"
 :kit/version "0.3.6"            ; the only version the app states
 :binaries
 [{:name "rules" :kind :console :entry cli.core}
  {:name "rules-studio" :kind :gui :entry studio.core
   :capabilities #{:ui/core :ui/plots :ui/nodes}}]
 :source-paths ["src"]}
```

- `:kind :console` — entry namespace provides `-main`.
- `:kind :gui` — entry namespace provides `draw-frame!`.
  `:capabilities` is an optional set, default `#{:ui/core}`;
  `:ui/plots` compiles ImPlot, `:ui/nodes` compiles imnodes.
  Unrequested capabilities are not compiled or linked.
- No flags, paths to scripts, or toolchain versions in the manifest.
  No `:assets` in v1; data files stay plain files read by path.

## Building

Local: `kit/bin/build-app.sh <app-dir> [--fetch] [--sysroot]`
(host jank reads/validates the manifest; Python build machinery is
kit-internal).

CI: the app's workflow calls the reusable
`.github/workflows/build-app.yml`, which reads `:kit/version`,
checks out the kit at `v<:kit/version>`, builds, and uploads
`target/*.com` as an artifact. App smoke tests and releases stay
in the app repo. Upgrading the kit is bumping `:kit/version`.

## Versioning

`:kit/version` versions the manifest schema, the two entry
contracts, and capability contents. Breaking any of those is a
major bump.

## Kit primitives

- `fs.list_dir` (`(:include "fs_bridge.hpp")`, rename `fs.list_dir`): sorted entry names of a directory, newline-joined, empty on failure. Portable via Cosmopolitan POSIX `opendir/readdir`; available in console and GUI binaries. Call at startup or on explicit rescan, not per frame.
- `ui.begin_child`/`ui.end_child`: multi-pane layout inside a window.
- `ui.begin_root`/`ui.end_root`: window locked to viewport, outer scrolling disabled; `ui.viewport_width/height` for per-frame layout math. `ui.begin_pane(id,w,h,scrollable,r,g,b)`/`ui.end_pane`: sized child pane with surface color, scrollbar only when scrollable. `ui.same_line_at`, `ui.set_next_item_width`, `ui.text_colored`, `ui.selectable`, `ui.button_width`, `ui.dummy`: layout/emphasis primitives.
- `ui.text_wrapped(r,g,b,s)`: coloured text wrapped at the pane edge (kit 0.3.3+).
- Kit 0.3.6 theming: `ui.set_palette(dark,bg,surface,accent,text)` (4 RGB triples; recolors base light/dark style), `ui.button_colored(label,width,r,g,b)` (ink by luminance), `ui.text_strikethrough(r,g,b,s)`, `ui.diamond_rule(r,g,b)` (lattice rule), `ui.elapsed_seconds()` (frame clock for pulse/shimmer).
- Kit 0.3.6 drawlist: `ui.draw_connector(style,r,g,b)` (0 solid/1 dashed/2 dotted, node circle + diamond arrowhead), `ui.frame_rect(h,r,g,b)` (outer-container filigree rect, diamond corners), `ui.badge(r,g,b,s)`, `ui.text_scaled_wrapped(r,g,b,scale,s)`. Bridge style pushes are RAII-scoped; colors convert via one IM_COL32 helper. Kit 0.3.6: `ui.push_text_color/pop_style_color` scoped tokens (caller balances, try/finally), TextDisabled value floor in `set_palette`, connector style clamped 0..2. Enum names verified against Dear ImGui 1.91.5 (no tab-item enums used; tabs are selectables).
- `ui.begin_table_ex(id,cols,h)` + `ui.table_setup_column(label,width)` (0 = stretch) + `ui.table_headers_row`: fixed numeric columns, vertical scroll body.
- Plots: `ui.named_series_clear/push`, `ui.begin_plot_ex(title,w,h,log_x)`, `ui.plot_named_line`, `ui.plot_vline`.
- Nodes: `ui.node_selected/select/clear_selection`, `ui.node_title_color/pop` for cross-highlighting and semantic accents.
- `KIT_WINDOW_W`/`KIT_WINDOW_H` env override initial GUI window size.

## Binary size

Kit 0.3.2+: runtime compiled `-Os` with `-ffunction-sections
-fdata-sections`, linked `-s` (strip at link; post-hoc `strip`
assimilates/destroys an APE). Fat APE ~18 MB console / ~23 MB GUI,
down from ~52/57 MB at `-O0`. App/GUI TUs stay `-O0`+sections
(generated core at `-Os` OOMs); `math.cpp`/`range.cpp` pinned `-O0`.
