# cljn-cosmo

Build [ClojureNative](https://github.com/clojurenative/clojurenative)
(formerly jank) apps as single
[Cosmopolitan](https://cosmo.zip/) APE binaries that run on
Linux, macOS, and Windows — console or native Dear ImGui GUI.

cljn-cosmo is a **versioned build kit**, not a template to clone.
Your app repo holds your sources and one manifest; the kit owns the
toolchain, build scripts, C++ entry points, and GUI bridge.
Upgrading is bumping one version string.

## Quickstart

Write `app.edn` in your app repo:

```edn
{:app/name "my-app"
 :kit/version "0.6.1"            ; the only version you state
 :binaries
 [{:name "my-app" :kind :console :entry cli.core}
  {:name "my-studio" :kind :gui :entry studio.core
   :capabilities #{:ui/core :ui/plots :ui/nodes}}]
 :source-paths ["src"]}
```

- `:kind :console` — entry namespace provides `-main`.
- `:kind :gui` — entry namespace provides `draw-frame!`, called once
  per frame. State lives in an atom; widgets read and write it.
- `:capabilities` — optional, default `#{:ui/core}`. `:ui/plots`
  adds ImPlot, `:ui/nodes` adds the imnodes canvas. Unrequested
  capabilities are not compiled.

Build in CI by calling the reusable workflow from your repo:

```yaml
jobs:
  build:
    uses: gavmor/cljn-cosmo/.github/workflows/build-app.yml@main
```

It reads `:kit/version`, checks out that kit tag, builds, and uploads `target/*.com`. Your smoke tests and releases stay in your repo. Locally: `kit/bin/cosmo build <app-dir>` (prebuilt kit) or `kit/bin/cosmo build <app-dir> --source-build` (source build). `bin/cosmo` is a jank CLI that bootstraps the pinned host jank into `.toolchain/host-jank` when none is found, so there is no Java or Leiningen prerequisite; `mise install` in the kit checkout provides the pinned cosmocc/cmake/ninja. For a REPL and host tests: `kit/bin/cosmo repl` and `kit/bin/cosmo test` (or `mise run repl` / `mise run test` in the kit checkout).

Full contract: [KIT.md](KIT.md).

## Apps built on the kit

- [rules-as-data](https://github.com/gavmor/rules-as-data) — decision
  tables as EDN data: engine, simulation lab, review/release,
  monitoring dashboard, ImGui studio.
- [bom-propagator](https://github.com/gavmor/bom-propagator) —
  parametric BOM cost/lead-time rollup: MOQ price tiers, yield,
  critical path, baseline diffs, DAG studio.
- [depthcrawl-manager](https://github.com/gavmor/depthcrawl-manager) —
  TTRPG GM desktop tool: setting-agnostic pure engine, runtime-loaded
  EDN datasets, character creation, conflict resolution.
- [plumbline](https://github.com/gavmor/plumbline) —
  CLI + Dear ImGui/ImPlot desktop workbench for Sparcero EU/UK
  MiFID II, US IEX, FX, and ISIN APIs.
- [imwindow-showcase](https://github.com/gavmor/imwindow-showcase) —
  dockable workspace showcase built on `:ui/imwindow` (forked
  `thennequin/ImWindow`): tabbed/split panels, top & left toolbars,
  menus, status bar, live tab/style editor, and 4 layout presets.

Each holds sources, tests, examples, `app.edn`, and a thin workflow
caller. No build machinery.

## What you get

- One APE per binary, x86_64 + aarch64 (or single-arch via `KIT_ARCH=x86_64|aarch64`), slimmed by default (`-Os -fno-inline` for generated jank C++, `-Oz -fno-rtti -fno-exceptions` for UI vendor code, `-DIMPLOT_CUSTOM_NUMERIC_TYPES=(double)`, `-Wl,--gc-sections`, link strip).
- Compressed `/zip/` resource embedding via `:resource-paths` (default `["resources"]`) and `kit.resource` (`slurp-resource`, `read-edn`, `read-edn!`).
- GUI: Dear ImGui + ImPlot + imnodes via sokol, light mode default,
  viewport-locked multi-pane layout, tables with fixed/stretch
  columns, log-x plots, node cross-highlighting.
- `fs.list_dir` for workspace discovery, opt-in `:ui/file-dialog` in-app picker (ImGuiFileDialog; scan a
  directory at startup).
- Deterministic, offline, EDN in/out. Console and GUI share the
  same pure core.

## Status

Kit **v0.6.1** (single-source-of-truth kit version pin drift check in `build-app.yml` plus `cosmo check-version` / `sync-version` / `bump-version`, #37; `C.UTF-8` locale defaults in `mise.toml` and `LC_ALL=C` CI lexer check, #32); v0.6.0: (the Leiningen plugin is replaced by the jank CLI at `bin/cosmo`, which bootstraps host jank — no Java anywhere in the build; v0.5.13: (fixes `nav-tabs!` / `nav-tab-bar!` external return flip-back by removing stale C++ `last_active_tab` cache in `ui.begin_tab_item` and guarding unrendered syncing frames in `kit.imgui-logic/nav-tab-step`, #38); v0.5.12: (opt-in `:ui/imwindow` capability backed by forked [`gavmor/ImWindow`](https://github.com/gavmor/ImWindow) over Dear ImGui 1.91.5: single-window dockable/splittable/tabbed panels); v0.5.11: (opt-in `:diag/palanteer` capability and `kit.prof` instrumentation); v0.5.10: (render-path retired-key guard in `kit.ui-components` / `kit.ui-facade`; fixes Dear ImGui 1-frame `SetSelected` lag in `kit.imgui/nav-tabs!` & `kit.ui-components/nav-tab-bar!`); v0.5.9: static stb symbols in `:media/image`, so it links beside `:ui/imgui-test-engine` capture; v0.5.7: (opt-in `:ui/imgui-test-engine` capability wrapping `ocornut/imgui_test_engine` `v1.91.5` over `--null-backend` and Sokol/Xvfb with host-jank `kit.imgui-te` EDN RPC, `--te-smoke` + JUnit XML export, `--te-ui`, and expanded thin `kit.imgui` window/pane/modal/layout/disclosure helpers; v0.5.6: ClojureNative pin `046a4a0`; v0.5.5: mouse pointer API `ui.mouse_x/mouse_y/mouse_down/mouse_clicked` for canvas drawing, built-in `ui.color_edit`/`ui.color_button` color picker, test-driver `drag!`; v0.5.4: stb_image_resize2 downscale/mips, miniz tdefl streaming PNG, opt-in `:ui/file-dialog` ImGuiFileDialog picker; v0.5.1 fixes `ui.image` rendering white: sokol_imgui needs `simgui_make_image`/`simgui_imtextureid`, not a raw `sg_image` id cast to `ImTextureID`; v0.5.0 (retires the `kit.ui-tree` command-opcode mini-language in favor of plain Clojure functions, gates 60Hz runtime descriptor validation behind opt-in `kit.ui-components/set-validate-frames!`, drops legacy boolean-paired shims in `kit.ui-facade`, narrows `lein cosmo check-ui-facade` `.ui-facade-views` to C++/raw-`ui.*` isolation, and introduces thin immediate-mode `kit.imgui` + pure `kit.imgui-logic` with `docs/rfc-v0.5-thin-imgui.md` benchmarks; v0.4.10–v0.4.12: `kit.ui-tree`, unified `kit.ui-components/render!`, `kit.ui-facade` sum-type encodings, stratified `.ui-facade-views` gate; v0.4.9: `kit.edn`, `kit.color`, `kit.rng`; v0.4.8: slim APE build defaults + `:resource-paths` DEFLATE `/zip/` bundling and `kit.resource` — see KIT.md). CI-verified on Linux/macOS/Windows for rules-as-data, bom-propagator, depthcrawl-manager, and plumbline; BSD X11 dispatch compiled, unrun. ClojureNative is pinned by
commit (upstream has no versioned releases yet; alpha, beta
upcoming). Cosmopolitan 5.1.0 — macOS users need a current APE
loader for its `cosmo_dlopen`.

Known limits: widget vocabulary is the bridge (see KIT.md),
long computations block the frame loop unless chunked.

## How it works

Host ClojureNative AOT-compiles your namespaces to C++; cosmoc++
compiles that plus the static runtime (compiled TU-by-TU, since
upstream CMake requires Clang) and links a fat APE. GUI entry runs
sokol's loop inside the runtime context and calls your
`draw-frame!` each frame through a thin C++ bridge — the only code
that touches ImGui types.

The gory details — scaffold corrections, GC thread registration,
va_arg evaluation order, errno constants, sysroot caching — are in
[docs/internals.md](docs/internals.md).
