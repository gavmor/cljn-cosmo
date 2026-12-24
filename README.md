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
 :kit/version "0.3.22"            ; the only version you state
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

It reads `:kit/version`, checks out that kit tag, builds, and
uploads `target/*.com`. Your smoke tests and releases stay in your
repo. Locally: `kit/bin/build-app.sh <app-dir> --fetch --sysroot`.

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
- [sparcero-workbench](https://github.com/gavmor/sparcero-workbench) —
  CLI + Dear ImGui/ImPlot desktop workbench for Sparcero EU/UK
  MiFID II, US IEX, FX, and ISIN APIs.

Each holds sources, tests, examples, `app.edn`, and a thin workflow
caller. No build machinery.

## What you get

- One APE per binary, x86_64 + aarch64, ~18–24 MB (kit 0.3.2+: runtime -Os, function-sections, link strip).
- GUI: Dear ImGui + ImPlot + imnodes via sokol, light mode default,
  viewport-locked multi-pane layout, tables with fixed/stretch
  columns, log-x plots, node cross-highlighting.
- `fs.list_dir` for workspace discovery (no file picker; scan a
  directory at startup).
- Deterministic, offline, EDN in/out. Console and GUI share the
  same pure core.

## Status

Kit **v0.3.22** (`kit.ui-facade` typed ImGui facade + kit-owned gate script, extracted from depthcrawl-manager; bridge AlwaysClamp/NoPushId/disabled/popup primitives; ClojureNative pin `1341afc`; `KIT_DEBUG` diagnostics: bridge guard, last-ui-call breadcrumb, `kit.diag` state watch with per-app `<APP>_DEBUG` alias; generic scenario-catalog runner `kit.scenarios`; ImGui tab bar + uniform button bevel; B612 cockpit font embedded, OFL-1.1; border-discipline primitives before it:
SeparatorText, indent; ADR-011 bridge before it — see KIT.md). CI-verified on Linux/macOS/Windows for rules-as-data,
bom-propagator, and depthcrawl-manager; sparcero-workbench
currently pins a kit version ahead of this release, so it is
not yet verified against a published kit; BSD X11 dispatch compiled, unrun. ClojureNative is pinned by
commit (upstream has no versioned releases yet; alpha, beta
upcoming). Cosmopolitan 5.1.0 — macOS users need a current APE
loader for its `cosmo_dlopen`.

Known limits: no networking story, no asset embedding (data files
read by path), widget vocabulary is the bridge (see KIT.md),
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
