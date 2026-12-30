# RFC: Thin Immediate-Mode ImGui Layer for `cljn-cosmo v0.5`

- **Status:** Draft / Prototype Implemented (`gavmor/cljn-cosmo#21`)
- **Target Release:** `cljn-cosmo v0.5` (additive; zero breaking changes for `v0.4.x` apps)
- **New Modules:**
  - `src/kit/imgui_logic.jank` (`kit.imgui-logic` — 100% pure, zero C++ headers)
  - `src/kit/imgui.jank` (`kit.imgui` — thin immediate-mode widgets & `try`/`finally` brackets)
  - `test/kit/imgui_logic_test.jank` (`kit.imgui-logic-test` — 5 tests, 83 assertions)

---

## 1. Motivation

Dear ImGui is an **immediate-mode** GUI library: widgets execute directly in control flow and return booleans or updated values on the frame an interaction occurs.

Across `cljn-cosmo v0.3.22–v0.4.12`, the kit accumulated a three-layer retained-style abstraction over `cpp/plot_bridge.hpp`:

1. **`kit.ui-facade`** — Smart constructors for descriptor maps (`:action`, `:toggle`, `:selection`, `:bounded-numeric`, `:text-input`, `:mode`, `:disclosure`, `:display`), a data-directed `control-specs` schema table, Applicative `validate-descriptor`/`validate-surface`, `simulate-select`, and `gate-styled-action`.
2. **`kit.ui-tree`** — Hiccup vector normalization (`split-attrs`, `flatten-nodes`), closed-choice command opcode templates (`resolve-cmd`, `[:assoc ...]`, `[:ui/set ...]`), a tag-directed `interpret` walk, and `fold-tree` catamorphisms.
3. **`kit.ui-components`** — Descriptor renderers that re-validate every descriptor via `check-descriptor` on every frame, resolve command templates, and interpret Hiccup trees through `default-handlers`.

While this architecture enabled display-free structural checks (`fold-tree` / `check-surface`), in practice it introduced real complexity and runtime cost:

- **Per-frame churn:** Every 60 FPS frame allocates fresh Hiccup vectors, descriptor maps, command template vectors, and intermediate validation sets/vectors for every visible control, then walks and validates them before calling ImGui.
- **Indirection tax:** Simple interactions (`click -> update state`) pass through descriptor construction -> Hiccup tree -> `tree/interpret` -> `check-descriptor` -> `render-*!` -> `resolve-cmd` -> `emit!` -> event reducer.
- **AOT C++ footprint:** Every app using the facade stack AOT-compiles ~8,566 lines of kit C++ (`ui_components.cpp` + `ui_facade.cpp` + `ui_tree.cpp`) into its APE binary before compiling a single app pane.
- **Overlap with domain projections:** Well-structured apps already isolate pure state transitions and view projections (`state -> view-model`), leaving the UI layer mostly responsible for calling ImGui and forwarding clicks/edits.

This RFC evaluates a **thin immediate-mode layer** (`kit.imgui` + `kit.imgui-logic`) that retains the genuinely high-value safety nets (ImGui stack hygiene, 2-step destructive confirmation, clamped sliders, normalized combos, disabled-reason tooltips, `label##id` separation) while dropping Hiccup ASTs, per-frame schema validation, and command opcodes.

---

## 2. Proposed Architecture

```text
v0.4.x Declarative Stack (3 kit layers)          v0.5 Thin Stack (2 kit layers)
───────────────────────────────────────          ──────────────────────────────
  App View  (Hiccup + facade descriptors)          App Pane  (direct control flow)
      │                                                │
      ▼                                                ▼
  kit.ui-tree        (AST walk + cmd opcodes)      kit.imgui        (thin widgets + try/finally brackets)
      │                                                │
      ▼                                                ├──► kit.imgui-logic (pure, zero-C++ logic)
  kit.ui-facade      (runtime schema checks)           │
      │                                                ▼
      ▼                                            cpp/plot_bridge.hpp (Dear ImGui bridge)
  kit.ui-components  (renderer + handlers)
      │
      ▼
  cpp/plot_bridge.hpp (Dear ImGui bridge)
```

### 2.1 `kit.imgui-logic` (100% pure, zero C++ headers)

Holds only the small, deterministic interaction logic that benefits from fast headless unit testing:

- **ImGui label/ID formatting:** `id->str`, `imgui-label` (`"Save##save-btn"`, preserving namespaced keywords and handling `nil`/blank cleanly).
- **2-step arm-relabel destructive confirmation:** `default-confirm-window-ms` (`4000`), `confirm-armed?`, `confirm-click`, `confirm-label` (first click arms and relabels `"Confirm: <label>"`; second click within timeout confirms and clears; different ID replaces; expiry re-arms).
- **Width resolution:** `resolve-width` (`:fill` -> `-1.0`, `:auto`/`nil` -> `nil`, positive number -> `double`, non-positive/invalid -> `nil`).
- **Total numeric clamping:** `clamp-numeric` (clamps to `[lo, hi]` as `double`, returns `nil` on inverted bounds or non-numeric inputs).
- **Combo option normalization:** `normalize-options` (accepts `[id ...]`, `[{:id :label} ...]`, or `options` + `labels-map`; deduplicates by `:id`; guarantees `current` is always selectable), plus `options->csv`, `label-for-value`, and `value-for-label` (preserving `nil` as a valid `:id`).

### 2.2 `kit.imgui` (thin immediate-mode Dear ImGui helpers)

Wraps `plot_bridge.hpp` + `kit.imgui-logic` directly, with **zero** Hiccup AST, **zero** `kit.ui-tree`, **zero** `kit.ui-facade`, and **zero** command opcodes:

- **Stack-hygiene `try`/`finally` brackets** encoding Dear ImGui's exact conditional vs. unconditional pairing rules:
  - `with-id!` (unconditional `PushID`/`PopID`)
  - `with-disabled!` (unconditional `BeginDisabled`/`EndDisabled` + `AllowWhenDisabled` tooltip)
  - `with-child!` (unconditional `BeginChild*`/`EndChild`)
  - `with-table!` (conditional `BeginTable*`/`EndTable`, with optional `:height`, `:columns`, `:freeze-cols`, `:freeze-rows`, plus `table-next-row!`, `table-next-column!`, `table-set-column!`)
  - `with-tab-bar!` (conditional `BeginTabBar`/`EndTabBar`)
  - `with-list-clipper!` (unconditional `begin_clipper`/`end_clipper` LIFO stack)
- **Immediate-mode widgets** returning plain booleans or new values directly when clicked/edited:
  - `button!`, `primary-button!`, `destructive-button!` (2-step arm-relabel via `confirm-atom` + `imgui-logic/confirm-click`)
  - `toggle!`, `combo!`, `slider!`, `text-input!`, `nav-tabs!`
  - `row!`, `same-line!`, `text!`, `muted!`, `separator!`, `badge!`, `tooltip!`

### 2.3 Side-by-Side: Representative 8-Control Pane

**With `kit.imgui` (`same-line!` style):**

```clojure
(defn render-pane! [state confirm-atom emit!]
  (ui/with-child! :settings-pane {:border? true :scroll? true}
    (fn []
      (ui/separator! "Deployment Settings")
      (when (ui/primary-button! "Save Changes" {:id :save}) (emit! {:cmd :save}))
      (ui/same-line!)
      (when (ui/button! "Refresh" {:id :refresh}) (emit! {:cmd :refresh}))
      (ui/same-line!)
      (when (ui/destructive-button! :reset "Reset All" confirm-atom) (emit! {:cmd :reset}))
      (ui/same-line!)
      (when (ui/button! "Publish" {:id :publish :disabled "Requires review"}) (emit! {:cmd :publish}))
      (ui/separator!)
      (when-some [v (ui/toggle! "Auto-sync" (:auto-sync? state) {:id :auto-sync})]
        (emit! {:cmd :set-auto-sync :value v}))
      (when-let [r (ui/combo! "Region" (:region state) region-options
                              {:id :region :labels region-labels :width 220})]
        (emit! {:cmd :set-region :value r}))
      (when-let [w (ui/slider! "Workers" (:workers state) 1.0 16.0 {:id :workers :width 220})]
        (emit! {:cmd :set-workers :value w}))
      (when-let [n (ui/text-input! "Project Name" (:project-name state)
                                   {:id :project-name :width 220 :commit-on-deactivate? true})]
        (emit! {:cmd :set-project-name :value n})))))
```

---

## 3. Exact Measured Comparison

All measurements below were run on host `jank-0.1-alpha` in this repository against an identical **8-control pane** (primary action, standard action, 2-step destructive action, disabled action with tooltip reason, toggle, labeled combo, clamped slider, commit-on-deactivate text input).

### 3.1 Source Footprint & Layers

| Metric | Thin (`kit.imgui` + `kit.imgui-logic`) | Facade (`ui-tree` + `ui-facade` + `ui-components`) | Delta |
|---|---:|---:|---:|
| Kit UI namespaces | **2** | **3** | −1 layer |
| Kit total LOC | **690** (`207` + `483`) | **1,365** (`189` + `552` + `624`) | **−49.5%** |
| Kit non-blank code LOC | **624** (`178` + `446`) | **1,201** (`162` + `475` + `564`) | **−48.0%** |
| Kit source bytes | **27,632 B** | **56,596 B** | **−51.2%** |
| 8-control pane LOC | **36** (`row!`) / **38** (`same-line!`) | **40** | −5% to −10% |
| Runtime schema checks/frame | **0** | **8** (`check-descriptor` per widget) | −100% |
| Hiccup AST & cmd opcodes | **0** | **Yes** (tree + `[:assoc ...]` templates) | Eliminated |

### 3.2 Jank AOT C++ Codegen (`jank --no-debug --output-target cpp compile-module`)

Emitted C++ measured per module (excluding shared `clojure.core` / `clojure.string`):

| Variant | Emitted `.cpp` Modules | C++ Lines | C++ Bytes | Closure Structs | Emit Wall Time |
|---|---|---:|---:|---:|---:|
| **Thin (`same-line!`)** | `bench/thin_pane_flat.cpp` (434 L, 22,392 B, 1 struct)<br>`kit/imgui.cpp` (2,904 L, 139,788 B, 6 structs)<br>`kit/imgui_logic.cpp` (1,091 L, 49,635 B, 1 struct) | **4,429** | **211,815 B** | **8** | **2.17 s** |
| **Thin (`row!`)** | `bench/thin_pane.cpp` (476 L, 24,131 B, 5 structs)<br>`kit/imgui.cpp` (2,904 L, 139,788 B, 6 structs)<br>`kit/imgui_logic.cpp` (1,091 L, 49,635 B, 1 struct) | **4,471** | **213,554 B** | **12** | **2.32 s** |
| **Facade (`ui-tree` + `ui-facade` + `ui-components`)** | `bench/facade_pane.cpp` (362 L, 22,643 B, 0 structs)<br>`kit/ui_components.cpp` (4,493 L, 210,963 B, 18 structs)<br>`kit/ui_facade.cpp` (2,943 L, 146,347 B, 5 structs)<br>`kit/ui_tree.cpp` (1,130 L, 47,230 B, 4 structs) | **8,928** | **427,183 B** | **27** | **2.37 s** |

**Key AOT Codegen Findings:**

1. **Kit + single-pane C++ shrinks by ~50.4%** (`4,429` vs. `8,928` lines; `211.8 KiB` vs. `427.2 KiB`) and generated C++ closure structs shrink by **70.4%** (`8` vs. `27`), directly reducing `cosmoc++` compile time and final APE binary size.
2. **Per-pane nuance (closures matter in jank):** On the pane module alone, data-only `facade_pane.cpp` (`362` lines, `22,643 B`, `0` structs) is slightly *smaller* than `thin_pane.cpp` (`476` lines, `24,131 B`, `5` structs) because each `#(...)` passed to `row!` compiles to its own C++ closure struct. Replacing thunk-based `row!` with `same-line!` eliminates 4 closure structs and brings `thin_pane_flat.cpp` down to `434` lines / `22,392 B` (fewer bytes than `facade_pane.cpp`). Recommendation: **use `same-line!` in large/hot panes, reserve `row!` for tiny helper strips.**

### 3.3 Per-Frame UI-Layer Runtime Overhead (`jank --no-debug -O 2`)

Measured across **2,000 simulated frames** (after 100 warmup frames, 3 independent runs) executing the Clojure/jank per-frame work of the 8-control pane without ImGui draw calls:

- **Facade frame:** builds the 8-control Hiccup + `kit.ui-facade` tree, runs `tree/interpret` with mock handlers that run `facade/check-descriptor` + `facade/imgui-label` + `facade/confirm-armed?` (a *conservative lower bound* — omits `render-selection!` CSV mapping, `clamp-bounded`, and `resolve-cmd`).
- **Thin frame:** runs the full `kit.imgui-logic` per-frame work for all 8 controls (`imgui-label`, `confirm-armed?`, `confirm-label`, `resolve-width`, `normalize-options`, `label-for-value`, `options->csv`, `clamp-numeric`).

| Run | Facade (2,000 frames) | Facade µs/frame | Thin (2,000 frames) | Thin µs/frame | Speedup |
|---|---:|---:|---:|---:|---:|
| Run 1 | 633.90 ms | 316.95 µs | 36.14 ms | 18.07 µs | **17.5x** |
| Run 2 | 558.29 ms | 279.14 µs | 32.53 ms | 16.26 µs | **17.2x** |
| Run 3 | 520.09 ms | 260.05 µs | 33.61 ms | 16.80 µs | **15.5x** |
| **Median** | **558.29 ms** | **279.14 µs** | **33.61 ms** | **16.80 µs** | **16.6x** |

Even under a conservative benchmark favoring the facade path, eliminating per-frame AST construction, tree traversal, and runtime schema validation cuts per-frame Clojure/jank UI overhead by **~16.6x** (~0.26 ms saved per 8-control pane, or ~2.6 ms/frame on a 10-pane dashboard under a 16.6 ms 60 FPS frame budget) while eliminating the associated Boehm GC allocation churn.

---

## 4. Trade-Offs: Pure Projections vs. Full-Tree Tests

The core architectural question for `v0.5` is: **what test coverage do we lose by not constructing a Hiccup + `kit.ui-facade` data tree on every frame?**

| Concern | Covered by Pure Projections + `kit.imgui-logic` + `:ui/test-driver`? | Covered by Full `ui-tree` / `ui-facade` Tree Tests? |
|---|---|---|
| Domain rules, enable/disable predicates, formatted strings, option lists, bounds | **Yes** — tested directly on pure `state -> view-model` projection functions (0 ms, no GUI). | **Yes** — tested indirectly by extracting descriptors from the rendered tree. |
| Destructive 2-step arm/expiry/relabel, clamping, option dedup/current preservation, `##id` | **Yes** — unit-tested once in `kit.imgui-logic-test` (83 assertions). | **Yes** — unit-tested in `kit.ui-facade-test`. |
| End-to-end widget visibility, click/type/scroll interaction, layout regressions | **Yes** — real ImGui execution via `:ui/test-driver` (`--null-backend` or Xvfb). | **Yes** — same `:ui/test-driver`. |
| Display-free structural observation laws (*"at most 1 primary button per surface"*, *"no duplicate control IDs"*, *"no silent disabled buttons"*, *"every destructive action is confirm-gated"*) | **No** — immediate-mode control flow cannot be folded without running the pane (must be checked via code review, projection tests, or `--null-backend` driver tests). | **Yes** — `tree/fold-tree`, `collect-descriptors`, `check-surface`, and `simulate-select` check whole views without a GUI binary. |
| Static CI enforcement (`lein cosmo check-ui-facade`) | **N/A** (apps using `kit.imgui` opt out of `.ui-facade-views` / `.ui-facade-panes`). | **Yes** — bans raw `ui.*` widgets and C++ interop in declarative views. |

**Assessment:** In practice, 90%+ of application bugs live in **domain state transitions and pure projections** (which do not require a UI AST to test) or in **actual Dear ImGui layout/interaction behavior** (which Hiccup AST tests cannot catch anyway and already require `:ui/test-driver`). The unique value of `kit.ui-facade` + `kit.ui-tree` — display-free structural UI invariants across many form-heavy surfaces — is real for strict multi-screen workflows, but overkill as a mandatory default for every immediate-mode desktop tool.

---

## 5. Concrete Recommendation for `cljn-cosmo v0.5`

1. **Ship `kit.imgui-logic` and `kit.imgui` as additive, zero-churn `v0.5` modules.**
   - Existing `v0.4.x` apps using `kit.ui-tree`, `kit.ui-facade`, `kit.ui-components`, and `lein cosmo check-ui-facade` remain **100% intact and unchurned**.
   - Because `cljn-cosmo` only AOT-compiles required namespaces, `kit.imgui` apps pay **0 bytes** for `kit.ui-*`, and `kit.ui-*` apps pay **0 bytes** for `kit.imgui`.
2. **Adopt `kit.imgui` as the recommended default for new `v0.5` apps and custom panes.**
   - Keep business logic and derived display data in pure projection namespaces (`state -> view-model`), unit-tested via `clojure.test` / `kit.test-runner`.
   - Render directly with `kit.imgui` (preferring `same-line!` over closure-creating `row!` in large panes to keep per-pane AOT C++ compact).
   - Verify real widget interactions and flows headlessly via `:ui/test-driver` (`--null-backend`).
3. **Retain `kit.ui-facade` / `kit.ui-tree` / `kit.ui-components` as a stable opt-in "Strict Declarative" track.**
   - Do not break or remove it in `v0.5`; do not force existing apps to rewrite working views.
   - Freeze new feature expansion on `kit.ui-facade` / `kit.ui-tree`: add new Dear ImGui wrappers (popups, trees, drag inputs, draw-list helpers) to `kit.imgui` (+ pure helpers in `kit.imgui-logic`) first.
4. **Update `lein cosmo check-ui-facade` in a follow-up `v0.5` PR (out of scope for this prototype)** so `.ui-facade-allow` / kit documentation explicitly recognizes `kit.imgui` as a first-class supported UI layer alongside the strict declarative gate.
