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
 :kit/version "0.7.0"            ; the only version you state
 :binaries
 [{:name "my-app" :kind :console :entry cli.core}
  {:name "my-studio" :kind :gui :entry studio.core}]
 :source-paths ["src"]}
```

- `:kind :console` — entry namespace provides `-main`.
- `:kind :gui` — entry namespace provides `draw-frame!`, called once
  per frame. State lives in an atom; widgets read and write it.
- **Auto-inferred native modules** — no `:capabilities` list in `app.edn`.
  Requiring `kit.implot`, `kit.imnodes`, `kit.imwindow`, `kit.file-dialog`,
  `kit.imgui-image`, `kit.net`, `kit.json`, or `kit.image` compiles and links
  only the libraries your code actually uses (zero bytes when unrequired).
- **Build-time instrumentation flags** — pass `--harness imgui-test-engine`,
  `--harness test-driver`, or `--profile` (with `--bin <name>` for mixed
  manifests) to `bin/cosmo build`; instrumented builds write to isolated
  object caches and output paths (`target/<mode>/<name>.com`) without touching `app.edn`.

Build in CI by calling the reusable workflow from your repo:

```yaml
jobs:
  build:
    uses: gavmor/cljn-cosmo/.github/workflows/build-app.yml@main
```

It reads `:kit/version`, checks out that kit tag, builds, and uploads `target/*.com` (and `target/*/*.com` for instrumented builds). Your smoke tests and releases stay in your repo. Locally: `kit/bin/cosmo build <app-dir>` (prebuilt kit) or `kit/bin/cosmo build <app-dir> --source-build` (source build). `bin/cosmo` is a jank CLI that bootstraps the pinned host jank into `.toolchain/host-jank` when none is found, so there is no Java or Leiningen prerequisite; `mise install` in the kit checkout provides the pinned cosmocc/cmake/ninja. For a REPL and host tests: `kit/bin/cosmo repl` and `kit/bin/cosmo test` (or `mise run repl` / `mise run test` in the kit checkout).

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
  dockable workspace showcase built on `kit.imwindow` (forked
  `thennequin/ImWindow`): tabbed/split panels, top & left toolbars,
  menus, status bar, live tab/style editor, and 4 layout presets.

Each holds sources, tests, examples, `app.edn`, and a thin workflow
caller. No build machinery.

## What you get

- One APE per binary, x86_64 + aarch64 (or single-arch via `KIT_ARCH=x86_64|aarch64`), slimmed by default (`-Os -fno-inline` for generated jank C++, `-Oz -fno-rtti -fno-exceptions` for UI vendor code, `-DIMPLOT_CUSTOM_NUMERIC_TYPES=(double)`, `-Wl,--gc-sections`, link strip).
- Compressed `/zip/` resource embedding via `:resource-paths` (default `["resources"]`) and `kit.resource` (`slurp-resource`, `read-edn`, `read-edn!`).
- GUI: Dear ImGui + auto-inferred `kit.implot`, `kit.imnodes`, `kit.imwindow`, `kit.file-dialog`, `kit.imgui-image` via sokol, light mode default,
  viewport-locked multi-pane layout, tables with fixed/stretch
  columns, log-x plots, node cross-highlighting.
- `fs.list_dir` for workspace discovery, `kit.file-dialog` in-app picker (ImGuiFileDialog; scan a
  directory at startup).
- Deterministic, offline, EDN in/out. Console and GUI share the
  same pure core.

## Status

Kit **v0.7.0** (removes `:capabilities`, `--caps`, `KIT_CAPABILITIES`, and `KIT_PALANTEER` in favor of auto-inferred native modules from `emit-cpp!`'s active closure, zero-`#ifdef` self-registering GUI lifecycle hooks in `cpp/gui_hooks.hpp`, complete `kit.*` wrappers `kit.implot`/`kit.imnodes`/`kit.imgui-image`/`kit.json`/`kit.image`, and explicit build-mode CLI flags `--bin`, `--harness <imgui-test-engine|test-driver>`, `--profile` with isolated object caches and output paths; v0.6.1: kit version pin drift check in `build-app.yml` plus `cosmo check-version`/`sync-version`/`bump-version` (#37) and `C.UTF-8`/`LC_ALL=C` lexer CI guard (#32); v0.6.0: replaces the Leiningen plugin with the jank CLI at `bin/cosmo`, bootstrapping host jank — no Java anywhere in the build; v0.5.13: fixes `nav-tabs!` / `nav-tab-bar!` external return flip-back, #38; v0.5.12: `kit.imwindow` backed by forked [`gavmor/ImWindow`](https://github.com/gavmor/ImWindow); v0.5.11: Palanteer `kit.prof` instrumentation; v0.5.7: Dear ImGui Test Engine `kit.imgui-te`; v0.5.0: thin immediate-mode `kit.imgui` + `kit.imgui-logic` — see KIT.md). CI-verified on Linux/macOS/Windows for rules-as-data, bom-propagator, depthcrawl-manager, and plumbline; BSD X11 dispatch compiled, unrun. ClojureNative is pinned by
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
