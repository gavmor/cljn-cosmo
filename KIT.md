# cljn-cosmo kit contract (prototype)

cljn-cosmo is a versioned build kit, not a template to clone. An app
repo contains its sources and one manifest, `app.edn`; the kit owns
the toolchain pins (cosmocc, cosmo-sokol, vendor), build scripts,
C++ entry points, and the `ui.*` bridge.

## app.edn

```edn
{:app/name "rules-as-data"
 :kit/version "0.2.0"            ; the only version the app states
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
