# cljn-cosmo kit contract (prototype)

cljn-cosmo is a versioned build kit, not a template to clone. An app
repo contains its sources and one manifest, `app.edn`; the kit owns
the toolchain pins (cosmocc, cosmo-sokol, vendor), build scripts,
C++ entry points, and the `ui.*` bridge.

## app.edn

```edn
{:app/name "rules-as-data"
 :kit/version "0.7.0"             ; the only version the app states
 :binaries
 [{:name "rules" :kind :console :entry cli.core}
  {:name "rules-sync" :kind :console :entry cli.sync}
  {:name "rules-studio" :kind :gui :entry studio.core}]
 :source-paths ["src"]
 :resource-paths ["resources"]}  ; optional, default ["resources"]
```

- `:kind :console` — entry namespace provides `-main`.
  Shared native modules (`kit.net`, `kit.json`, `kit.image`) are auto-inferred
  from your emitted namespace closure; transitively including any GUI-only
  bridge header fails fast with `:kit/gui-module-in-console`.
- `:kind :gui` — entry namespace provides `draw-frame!`.
  Core Dear ImGui + Sokol is always included; optional GUI and shared modules
  (`kit.implot`, `kit.imnodes`, `kit.imwindow`, `kit.file-dialog`,
  `kit.imgui-image`, `kit.net`, `kit.json`, `kit.image`) are compiled and
  linked automatically if and only if your active closure requires them
  (zero bytes when unrequired; lifecycle and palette hooks self-register via
  `cpp/gui_hooks.hpp`).
- **Retired in 0.7.0:** `:capabilities` in `app.edn`/`project.clj`, `--caps`,
  `KIT_CAPABILITIES`, and `KIT_PALANTEER` are rejected loudly with migration
  messages. Cross-cutting instrumentation is passed on the CLI via
  `--harness <imgui-test-engine|test-driver>` and `--profile`.
- `:resource-paths` — optional vector of directories (default `["resources"]`);
  any existing files under them are DEFLATE-compressed (`zip -9`) into the APE's
  `/zip/` virtual filesystem and read portably via `kit.resource` (falling back
  to `KIT_RESOURCE_DIR` / `resources/` on disk in host-jank).
- No flags, paths to scripts, or toolchain versions in the manifest.

## Building

### Using the kit (prebuilt, default)

Local (all via the jank CLI at `bin/cosmo` in the kit checkout; it bootstraps the pinned host jank into `.toolchain/host-jank` when none is found, and there is no Java or Leiningen prerequisite — `mise install` provides the pinned cosmocc/cmake/ninja):

- `bin/cosmo doctor` — checks host prerequisites (`tar`, `g++`/libstdc++ headers, `curl`) with actionable install hints.
- `bin/cosmo build [app-dir] [--bin NAME ...] [--harness imgui-test-engine|test-driver] [--profile] [--offline] [--cache-dir <dir>] [--release-manifest <path|url>] [--manifest-sha256 <hex>]` — reads `:kit/version` from `app.edn` or `project.clj` (`:cosmo`), validates selected binaries and harness compatibility eagerly, resolves the host-specific prebuilt archive from `kit-release.json`, verifies its SHA-256, atomically installs it into the shared cache (`~/.cache/cljn-cosmo/kits/<version>/<host>-<sha>/`) under a per-artifact file lock, and builds each selected binary.
  - `--bin <name>` (repeatable) selects specific binaries from the manifest.
  - `--harness <imgui-test-engine|test-driver>` enables a mutually exclusive GUI test harness (`:kind :gui` only; on mixed `:console` + `:gui` manifests, pass `--bin <gui-name>` explicitly or the CLI fails fast).
  - `--profile` enables Palanteer profiling instrumentation (`kit.prof`, works on `:console` and `:gui` and combines orthogonally with `--harness`).
  - Instrumented builds isolate both object caches (`target/obj-<name>-<mode>`) and output binaries (`target/<mode>/<name>.com`) so CI or profiling builds never poison standard caches or overwrite clean `target/<name>.com` binaries.
- `bin/cosmo cache list|prune` — inspects or prunes cached prebuilt kits.
- `bin/cosmo check-ui-facade [app-dir] [src-dir]` — runs the kit-owned UI facade gate.
- `bin/cosmo check-version [app-dir]`, `sync-version [app-dir] [NEW_VER]`, `bump-version [app-dir] <NEW_VER>` — verifies or aligns kit version pins across `app.edn`, `project.clj`, and `.github/workflows/`.
- `bin/cosmo test [test-namespace ...]` — runs the kit and cosmo CLI host-jank test suites directly; `bin/cosmo repl` starts a host jank REPL.
- Offline builds (`--offline`) require a warm verified cache and fail with an actionable error on cache miss; they never silently fall back to fetching sources.

CI: the app's workflow calls the reusable `.github/workflows/build-app.yml`, which reads `:kit/version`, checks out that kit tag, runs `kit/bin/cosmo doctor`, caches `~/.cache/cljn-cosmo`, builds via `kit/bin/cosmo build` (forwarding optional `bin`, `harness`, and `profile` inputs), and uploads `target/*.com` / `target/*/*.com`. Pass `source-build: true` only when an explicit source build is needed. App smoke tests and releases stay in the app repo. Upgrading the kit is bumping `:kit/version`.

### Building the kit (kit development / explicit source builds)

- Explicit source build: `bin/cosmo build [app-dir] --source-build` (or step by step: `bin/cosmo fetch all`, `bin/cosmo sysroot all`).
- Release packaging: `bin/cosmo package --version <ver> --host linux-x86_64 --out-dir target/kit-dist` produces `cljn-cosmo-kit-<ver>-<host>.tar.gz` (stripping `.git` and scratch trees) and `kit-release.json`.

## Versioning

`:kit/version` versions the manifest schema, the two entry contracts, inferred native module contracts, the `kit-release.json` prebuilt artifact bundle, and the GUI bridge ABI (`KIT_GUI_BRIDGE_ABI_VERSION`). Breaking any of those is a version bump. Kit **0.7.0** removes `:capabilities` (`app.edn`/`project.clj`), `--caps`, `KIT_CAPABILITIES`, and `KIT_PALANTEER`; auto-infers optional native C++ modules from `emit-cpp!`'s active closure via one declarative table (`tools/cosmo/modules.jank`); decouples `gui_main.cpp` and `plot_bridge.cpp` via self-registering `cpp/gui_hooks.hpp` hooks and dedicated bridges (`implot_bridge`, `imnodes_bridge`, `ui_image_bridge`); completes the `kit.*` ClojureNative wrapper barrier (`kit.implot`, `kit.imnodes`, `kit.imgui-image`, `kit.json`, `kit.image` headless); and moves cross-cutting instrumentation to CLI flags `--bin`, `--harness <imgui-test-engine|test-driver>`, and `--profile` with isolated cache/output paths. Prior 0.6.1 added early workflow/project kit-version drift checks in `build-app.yml` plus `bin/cosmo check-version`/`sync-version`/`bump-version` (#37) and `C.UTF-8`/`LC_ALL=C` lexer checks (#32); 0.6.0 replaced the Leiningen plugin with the jank CLI at `bin/cosmo` (no Java required); 0.5.13 fixed `nav-tabs!`/`nav-tab-bar!` external-return flip-back (#38); 0.5.12 added `kit.imwindow` (forked `gavmor/ImWindow`); 0.5.11 added Palanteer `kit.prof`; 0.5.10 added the render-path retired-key guard and fixed the Dear ImGui 1-frame `SetSelected` lag.

## Kit primitives

- `fs.list_dir` (`(:include "fs_bridge.hpp")`, rename `fs.list_dir`): sorted entry names of a directory, newline-joined, empty on failure. Portable via Cosmopolitan POSIX `opendir/readdir`; available in console and GUI binaries. Call at startup or on explicit rescan, not per frame.
- Kit 0.4.0 `:net/http` (`(:include "net_bridge.hpp")`, opt-in on `:console` and `:gui`; zero bytes compiled/linked when omitted): non-blocking handle-based HTTP/1.1 + TLS 1.2/1.3 client (`cpp-httplib` + `mbedTLS 3.6` with `MBEDTLS_THREADING_C` + `ada-url` + streaming `miniz` gzip inflation). Runs on detached pure-C++ threads off Boehm GC and OpenGL (`shared_ptr<Slot>` with acquire/release ordering so `release(h)` is safe at any lifecycle state including in-flight). Primitives: `net.start(method,url,headers_raw,body,timeout_ms)` → handle, `net.poll(h)` (`0` pending, `1` complete, `-1` error, `-2` canceled, `-3` invalid), `net.http_status(h)`, `net.response_headers(h)`, `net.response_body(h)`, `net.error_message(h)`, `net.cancel(h)`, `net.release(h)`, `net.sleep_ms(ms)`. Redirects are disabled (`set_follow_location(false)`) to prevent cross-origin `Authorization` leaks; responses capped at 32 MiB; Mozilla `cacert.pem` packed into `/zip/cacert.pem` with `KIT_CA_BUNDLE`/`SSL_CERT_FILE` override.
- Native window/input (`:ui/core`, GUI thread only; `(:include "plot_bridge.hpp")`): `ui.fullscreen()` returns the current fullscreen state; `ui.set_fullscreen(bool)` requests that state and guards against duplicate toggles while an asynchronous window-manager transition is in flight. Save the value before entering fullscreen and restore that value on exit rather than unconditionally leaving fullscreen. `ui.input_activity_sequence()` returns a non-consuming activity counter; snapshot it after activation and compare it on subsequent frames to detect non-repeat keyboard/character input, mouse button presses, nonzero focused valid-pointer motion, or scrolling, regardless of ImGui capture. Activity is window-local, not global system input. Call `ui.clear_pending_input()` on dismissal to flush Dear ImGui's event queue and current key/mouse state so the dismissing click or key cannot activate underlying widgets on the same or trickled next frame. Fullscreen changes and window-system pointer warps can still generate mouse motion; applications needing to ignore transition motion should apply their own activation grace period. `ui.request_quit()` requests an orderly shutdown at the end of the current frame (`sapp_request_quit()` on native backends; stops the finite null-backend loop and latches `ui.quit_requested()`). `ui.shortcut_pressed(chord)` checks a global keyboard shortcut via `ImGui::Shortcut(..., ImGuiInputFlags_RouteGlobal)` where `chord` is `'+'`-joined modifiers (`Ctrl`, `Shift`, `Alt`, `Super`/`Cmd`) and key (`A`–`Z`, `0`–`9`, `F1`–`F12`, `Escape`, `Enter`, `Tab`, `Space`, `Backspace`, `Delete`, `Insert`, `Left`/`Right`/`Up`/`Down`, `Home`/`End`, `PageUp`/`PageDown`; case-insensitive); returns `false` on invalid chords or outside an active ImGui context. The null backend models fullscreen and quit in memory and test-driver input (including `type!` and `(td/key! "Ctrl+Q")`) contributes to the counter and shortcuts.

  ```clojure
  (ns example.screen
    (:include "plot_bridge.hpp")
    (:refer-global :rename {ui.fullscreen fullscreen?
                            ui.set_fullscreen set-fullscreen!
                            ui.input_activity_sequence activity-sequence
                            ui.clear_pending_input clear-pending-input!}))

  ;; On activation, from draw-frame!:
  (let [prior (fullscreen?)]
    (set-fullscreen! true)
    {:prior-fullscreen prior :activity (activity-sequence)})
  ;; On a later frame, when (not= saved-activity (activity-sequence)):
  ;; call (clear-pending-input!) and (set-fullscreen! prior-fullscreen).
  ```
- `ui.begin_child`/`ui.end_child`: multi-pane layout inside a window.
- `ui.begin_root`/`ui.end_root`: window locked to viewport, outer scrolling disabled; `ui.viewport_width/height` for per-frame layout math. `ui.begin_pane(id,w,h,scrollable,r,g,b)`/`ui.end_pane`: sized child pane with surface color, scrollbar only when scrollable. `ui.same_line_at`, `ui.set_next_item_width`, `ui.text_colored`, `ui.selectable`, `ui.button_width`, `ui.dummy`: layout/emphasis primitives.
- `ui.text_wrapped(r,g,b,s)`: coloured text wrapped at the pane edge (kit 0.3.3+).
- Kit 0.3.4+ theming: `ui.set_palette(dark,bg,surface,accent,text)` (4 RGB triples; recolors base light/dark style), `ui.button_colored(label,width,r,g,b)` (ink by luminance), `ui.text_strikethrough(r,g,b,s)`, `ui.diamond_rule(r,g,b)` (lattice rule), `ui.elapsed_seconds()` (frame clock for pulse/shimmer).
- Kit 0.3.5+ drawlist: `ui.draw_connector(style,r,g,b)` (0 solid/1 dashed/2 dotted, node circle + diamond arrowhead), `ui.frame_rect(h,r,g,b)` (outer-container filigree rect, diamond corners), `ui.badge(r,g,b,s)`, `ui.text_scaled_wrapped(r,g,b,scale,s)`. Bridge style pushes are RAII-scoped; colors convert via one IM_COL32 helper. Kit 0.3.6: `ui.push_text_color/pop_style_color` scoped tokens (caller balances, try/finally), TextDisabled value floor in `set_palette`, connector style clamped 0..2.
- Kit 0.3.7 (ADR-011 semantic tokens / stack hygiene / skeuomorphism): `set_palette` keeps `ImGuiCol_Header*` neutral (never the interactive accent — headings must not read as clickable) and sets `ImGuiCol_Tab/TabHovered/TabSelected/TabSelectedOverline/TabDimmed/TabDimmedSelected/TabDimmedSelectedOverline`, `ImGuiCol_TextLink`, `BorderShadow`, `PlotHistogram*`, `Table*` slots; explicit TextDisabled V floor. Generic stack surface for app theme macros: `ui.push_color_slot(slot,r,g,b,a)`/`pop_style_colors(n)`, `push_id`/`pop_id`, `push_font_default`/`pop_font` (`PushFont(nullptr)` — Dear ImGui 1.91.5 has no 2-arg `PushFont(font,0.0f)`, that is 1.92+; default-font push preserves unscaled size), `content_avail_x/y`, `cursor_screen_x/y`, `set_cursor_screen`, `begin_child_bordered` (`ImGuiChildFlags_Borders`; caller ends unconditionally), `table_set_column_index`. Drawlist: `add_line_screen`/`add_rect_screen`/`add_circle_filled_screen` (screen-space, IM_COL32), `accent_rule`, `gradient_panel` (offset shadow + `AddRectFilledMultiColor` + bevel), `seal_medallion` (ChannelsSplit shadow/gradient disc under ring+label), `invisible_button` + `item_hovered`/`item_active`, `channels_split/set_current/merge`. `frame_rect`/`badge` gained drop shadows/bevels/gradient. Enum names verified against vendored Dear ImGui **1.91.5** `imgui.h` (`TabSelected`/`TabDimmed`/`TabDimmedSelected`, not the 1.90.9-renamed `TabActive`/`TabUnfocused*` aliases). GPU textures only via `:media/image` `ui.image`; not in kit: arbitrary `ImTextureID` assets, `AddCallback` shaders, FreeType rasterizer, merged icon fonts.
- Kit 0.3.13 (tabs + uniform button shading): `ui.begin_tab_bar(id)`/`ui.end_tab_bar()`, `ui.begin_tab_item(label,active)`/`ui.end_tab_item()` (End ONLY when begin returned true), `ui.tab_item_button(label)` (trailing utility) — real Dear ImGui tab bar with `DrawSelectedOverline`, `TabBarBorderSize`/`TabBarOverlineSize`/`TabRounding` styled in `set_palette` (no `TabMinWidthBase` in 1.91.5); emit a switch only on transition (selected && !active); `active` passes `SetSelected` so programmatic mode changes resync; pane renders decoupled below the bar. Every button variant (`button`, `button_width`, `button_colored`) now carries the same 1px bevel overlay (inverts while held), so skeuomorphic shading is uniform or, for non-buttons, absent.
- Kit 0.3.13 (measured layout): `ui.text_width(s)` (CalcTextSize in current font) and `ui.node_width(id)`/`ui.node_height(id)` (ImNodes::GetNodeDimensions, previous frame, 0 before first render). Layout/spacing math must measure B612 text and actual node sizes instead of fixed per-character/card guesses -- fixed guesses caused KPI overlap and overlapping draggable nodes.
- Kit 0.3.8 (border discipline): `ui.begin_child_plain(id,w,h,scrollable)` (borderless child — grouping by surface shift/whitespace, one bordered layer per zone; end unconditionally), `ui.separator_text(label)` (spanning heading + rule), `ui.begin_table_plain(id,cols)` (RowBg only, no Borders flags), `ui.indent(px)`/`ui.unindent(px)`. Additive; bordered variants unchanged.
- Kit 0.3.9 (B612 font): GUI default font is **B612 Regular 15px** (Airbus/PolarSys cockpit typeface, SIL OFL-1.1; license at `cpp/fonts/OFL.txt`, embedded compressed-base85 via `AddFontFromMemoryCompressedBase85TTF`, replacing ProggyClean; fallback to ImGui default on load failure). `ui.push_font_bold()`/`pop_font()` switches to B612 Bold. No icon-font merge.
- `ui.begin_table_ex(id,cols,h)` + `ui.table_setup_column(label,width)` (0 = stretch) + `ui.table_headers_row`: fixed numeric columns, vertical scroll body.
- Kit 0.4.3 (`ImGuiListClipper` + table scroll freeze + scroll helpers): pointer-stable `std::deque<ImGuiListClipper>` LIFO stack (orphan-drained at frame boundary in `ui.set_frame_no`): `ui.begin_clipper(items_count, item_height)` (clamps `items_count` to finite `[0, INT_MAX - 1]`; `item_height <= 0.0` passes `-1.0f` for Step-0 auto-measure, or pass `ui.text_line_height_with_spacing()` for fixed row height bypassing Step-0 measurement; `ui.table_headers_row()` MUST precede `ui.begin_clipper`), `ui.clipper_include_item(idx)` / `ui.clipper_include_range(begin, end)` (guarded before first `step`), `ui.clipper_step()`, `ui.clipper_display_start()`, `ui.clipper_display_end()`, `ui.clipper_items_height()`, `ui.end_clipper()` (idempotent; pair unconditionally via `try`/`finally`), and `ui.text_line_height_with_spacing()` (`ImGui::GetTextLineHeightWithSpacing()`). Sticky headers/columns and vertical scroll helpers: `ui.table_setup_scroll_freeze(cols, rows)`, `ui.get_scroll_y()`, `ui.get_scroll_max_y()`, `ui.set_scroll_y(y)`, `ui.set_scroll_here_y(center_y_ratio)`.
- Kit 0.4.1 `:data/json` (`(:include "json_bridge.hpp")`, opt-in on `:console` and `:gui`; zero bytes when omitted): non-throwing JSON & streaming JSONL → EDN bridge over `ibireme/yyjson` (ANSI C89, off Boehm GC, RAII `unique_ptr`, string-keyed EDN maps, full `std::to_chars` IEEE-754 precision, 64-bit ints preserved). Primitives: `json.to_edn(s)`, `json.jsonl_to_edn(s)` returning `"[:ok <edn>]"` or `"[:err {:code :json-parse :msg \"...\"}]"`.
- Kit 0.4.13/0.4.14 `:media/image` (`(:include "image_bridge.hpp")`, opt-in on `:console` and `:gui`; zero bytes when omitted): image load/sample/save over pinned public-domain `stb_image`/`stb_image_write`/`stb_image_resize2` (fetched into `vendor/image`, SHA-256 verified). Pixels stay in C++ as RGBA8 behind integer handles: `image.load(path)`/`image.create(w,h)` → handle (0 on failure, `image.last_error()`), `image.width/height(h)`, `image.sample(h,u,v)` bilinear at normalized coords returning packed RGBA long, `image.set_pixel(h,x,y,packed)`, `image.save_png(h,path)`, `image.release(h)`. GUI draw: `ui.image(handle,w,h,label)` (`plot_bridge.hpp`, requires `:media/image`) uploads an `sg_image` texture once per handle, re-uploading when the handle generation moves; null backend draws a labelled placeholder recorded for the test driver.
- Kit 0.4.15 drag-and-drop: GUI binaries enable sokol dragndrop (up to 4 files); poll `ui.dropped_file()` once per frame in `draw-frame!` — it pops the oldest dropped path or returns `""`.
- Kit 0.4.16 large-image support in `:media/image`: `image.downscale(handle,max_dim)` preview handle whose cost is independent of source size; `image.build_mip(handle)` + `image.sample_level(handle,u,v,level)` stb_image_resize2-filtered pyramid for O(1) minified sampling; streaming PNG export `image.png_writer_open(path,w,h)` / `image.png_writer_rows(writer,band)` / `image.png_writer_close(writer)` (miniz tdefl streaming DEFLATE, bounded memory independent of output height); `image.fill_synthetic(handle)` test pattern. `image.create` cap raised to 65536 per dimension.
- Kit 0.4.17 batch warp in `:media/image` (GDAL-style approximate transformer): `image.warp_create(src,dst_w,dst_h,cols,rows,step_x,step_y,mip_level,graticule_packed,grat_step_rad,grat_threshold)` → warp id; caller evaluates its exact inverse mapping only at grid nodes via `image.warp_node(warp,gx,gy,u,v,lam,phi,valid)` (node at dst pixel `gx*step_x, gy*step_y`), then `image.warp_render(warp)` → dst handle with C++ bilinear UV/lambda/phi interpolation + mip sampling per pixel, so boundary crossings are O(grid nodes) not O(pixels). Mixed-valid edge cells stay transparent for caller exact fixup. `image.diff_mean/diff_max/diff_alpha_mismatch(a,b)` validation stats.
- Kit 0.5.2-0.5.4 FOSS adoption: `:media/image` downscale/mip generation via `stb_image_resize2` v2.18 (`STBIR_NO_SIMD`, scalar for fat APE) and streaming PNG via miniz tdefl (already linked through the runtime), deleting the hand-rolled box filter and fixed-Huffman DEFLATE. New opt-in `:ui/file-dialog` capability (`kit.file-dialog`, `file_dialog_bridge.hpp`): in-app ImGuiFileDialog v0.6.8 (MIT, pinned) open/save picker rendering inside the app window on every platform including the null backend, so the test driver can click it; zero bytes when omitted.
- Kit 0.5.6 upstream pin: ClojureNative `1341afc` → `046a4a0cdb4563c480b637bd56388d1627440bee` (default object copy/move operations #1283, nREPL `-main` port #1285, Windows AOT without dynamic zstd/pthread #1281). cosmo-sokol remains `c173eec` on `macos-backend`/`cosmo51-main`; upstream master has no newer macOS-backend work. Cosmopolitan remains 5.1.0, latest release.
- Kit 0.5.5 canvas input + color: `ui.mouse_x()`/`ui.mouse_y()` (screen-space `ImGuiIO.MousePos`; `-1` with no context or pointer outside the window), `ui.mouse_down(button)`/`ui.mouse_clicked(button)` (`ImGuiMouseButton` index, 0 = left; false with no context or out-of-range button) for drawing against the already-bound ImDrawList primitives (`add_line_screen`/`add_rect_screen`/`add_circle_filled_screen`, `invisible_button` + `item_hovered`/`item_active`); test-driver queued mouse actions land in the IO before `NewFrame`, so these read queued positions under the null backend. Built-in Dear ImGui color picker: `ui.color_edit(label,r,g,b)` → packed RGB long `(r<<16)|(g<<8)|b` (`ColorEdit3`, `NoInputs`; channels 0–255) and `ui.color_button(label,r,g,b)` swatch button for layer/palette rows. Addon evaluation (awesome-dear-imgui): imgui-knobs + imgui-toggle already vendored/bound (`ui.knob`/`ui.toggle`); ImGuizmo rejected (3D transform gizmo, no 2D canvas/layer fit); imgui-node-editor rejected (ImNodes already vendored/bound for nodes); ImGuiColorTextEdit rejected (syntax-highlighting code editor, no drawing/layer/color fit). No new vendoring in 0.5.5 — drawing/layers/color are served by ImDrawList + built-in picker.
- Kit 0.5.6 opt-in `:ui/imwindow` docking/workspace manager (`kit.imwindow`, `kit.imwindow-logic`, `imwindow_bridge.hpp`): backed by forked [`gavmor/ImWindow`](https://github.com/gavmor/ImWindow) (MIT, pinned; updated for Dear ImGui 1.91.5+ and external-context single-window hosting so it runs inside `sokol_imgui` and the headless null backend on Linux/macOS/Windows with zero extra OS windows). Provides dockable/splittable/tabbed `ImwWindow` panels (`ensure-panel!`, `dock!`, `dock-with!`, `focus-panel!`, `apply-layout!`, `destroy-panel!`, `destroy-all-panels!`, `panel-open?`, `panel-focused?`, `panel-rect`), menu bar slots (`ensure-menu!`, `with-menu!`, `menu-item!`), top & left toolbars (`ensure-toolbar!`, `small-button!`), status bar columns (`ensure-status-bar!`), live tab/splitter style configuration (`set-config!`, `get-config`, `apply-tab-preset!` for `:default`/`:chrome`/`:square`), and synchronous stack-scoped frame dispatch (`run-frame!`). Zero bytes compiled when omitted.
- Plots (`:ui/plots`): `ui.named_series_clear/push`, `ui.begin_plot_ex(title,w,h,log_x)`, `ui.plot_named_line`, `ui.plot_vline`; Kit 0.4.1 adds `ui.begin_plot_axes(title,w,h,x_label,y_label,time_x,log_x)` (`ImPlotScale_Time` in UTC Unix seconds), `ui.plot_named_bars(name,label,bar_width,r,g,b,a)`, `ui.plot_named_scatter(name,label,marker_size,r,g,b,a)`, `ui.ohlc_clear/push` + `ui.plot_ohlc_candles` (custom drawlist candles with `ImPlot::FitPoint` Y-axis auto-fit), and synchronized `ImPlot`/`ImNodes` styles in `ui.set_palette`.
- Modals (Kit 0.4.1): `ui.open_popup(id)`, `ui.begin_popup_modal(title)`/`ui.end_popup()` (centered, constrained 480–820px; call `end_popup` ONLY when `begin_popup_modal` returns true), `ui.close_current_popup()`.
- Nodes: `ui.node_selected/select/clear_selection`, `ui.node_title_color/pop` for cross-highlighting and semantic accents.
- Headless & Xvfb GUI Test Driver (`:ui/test-driver`, opt-in on `:gui`; zero bytes when omitted): enables `IMGUI_ENABLE_TEST_ENGINE` item-info hooks + deterministic `ImGuiIO` frame stepping + line-delimited EDN `--test-driver` stdio server over both a renderless null backend (`--null-backend` / `KIT_GUI_NULL=1`, zero display/GPU) and full OpenGL/Xvfb (`glReadPixels` → PNG via runtime `miniz`). Exposed to jank via `kit.test-driver` (`step!`, `click!`, `type!`, `wheel!`, `drag!`, `key!`, `visible-widgets`, `screenshot!`, returning `[:ok ...]` or `[:err {:code ... :visible [...]}]`). Kit 0.4.3 gates text widget recording globally on `ImGui::IsItemVisible()` so clipped off-screen rows and Step-0 clipper probes never leak into `visible-widgets`, and adds `(td/wheel! label delta-y)` / `[:wheel "label" delta-y]` (hovering resolved widget `label` or viewport center if `""`, injecting `AddMouseWheelEvent(0, delta_y)` + 2 settle frames). Kit 0.5.5 adds `(td/drag! label dx dy)` / `[:drag "label" dx dy]`: hover the widget centre, press, four interpolated `AddMousePosEvent` moves to centre+dx/dy (one queued action per frame), release, settle — canvas code polling the mouse API below sees the pointer travel with the button held.
- Kit 0.5.7/0.5.8 Dear ImGui Test Engine (`:ui/imgui-test-engine`, opt-in on `:gui`, mutually exclusive with `:ui/test-driver`; zero bytes when omitted): fetches and links pinned `ocornut/imgui_test_engine` `v1.91.5` (Dear ImGui Test Engine License v1.04 — keep strictly on test-only builds, not release APEs) behind `cpp/imgui_te_bridge.hpp`/`.cpp` (`--test-engine` / `KIT_TEST_ENGINE=1` line-delimited EDN RPC executing `ImGuiTestContext` on the engine's C++ coroutine thread, `--te-smoke` + `--te-junit <path>` built-in smoke + JUnit XML export, `--te-ui` interactive test engine UI, works on both `--null-backend` and Sokol/Xvfb with `ImGuiCaptureContext` PNG screenshots). Exposed to host jank via `kit.imgui-te` (`set-ref!`, `click!`, `double-click!`, `check!`, `uncheck!`, `open!`, `close!`, `input!`, `read-value`, `combo-click!`, `combo-select!`, `menu-click!`, `menu-check!`, `drag!`, `wheel!`, `scroll-to-y!`, `scroll-to-item!`, `key!`, `exists?`, `item-info`, `gather-items`, `visible-texts`, `screenshot!`, `screenshot-window!`). Also expands thin `kit.imgui` with `with-root!`, `with-window!`, `with-pane!`, `with-popup-modal!`, `open-popup!`, `close-current-popup!`, `with-indent!`, `with-bold-font!`, `with-text-color!`, `text-wrapped!`, `progress-bar!`, `selectable!`, `dummy!`, `same-line-at!`, and `disclosure!`.
- `KIT_WINDOW_W`/`KIT_WINDOW_H` env override initial GUI window size.
- Versioned GUI bridge (`cpp/gui_bridge.hpp`, `KIT_GUI_BRIDGE_ABI_VERSION`): pure C++20 public header hiding Sokol and Dear ImGui structs. Exposes `check_abi(expected)`, kit-owned POD `BridgeEvent` (`Key`, `Char`, `MousePos`, `MouseButton`, `MouseWheel`, `Focus`, `Resize` with explicit `os_repeat`), bounded FIFO `EventQueue` with latched `overflowed`, frame-level `CaptureSnapshot` tagged with `CaptureTiming::BeforeNewFrame`, and `FullscreenState` reconciling `desired` vs platform-`observed` state with idempotent save/restore. `gui_main.cpp` forwards events to `simgui_handle_event` once, drains the bridge queue before `simgui_new_frame`, and reconciles fullscreen toggles against `sapp_is_fullscreen()`.

## Scenario catalogs (`kit.scenarios`, kit 0.3.14)

Generic acceptance-scenario runner, extracted from
depthcrawl-manager's ADR-006 catalog (where actual-play episodes
are translated into scenarios). A scenario is a data record:

```clojure
{:name "ap/ep2-threat-raises-difficulty"
 :context :character                 ; key into the contexts map
 :init (fn [env] state)              ; or a plain state value
 :cmds [{:type :pool/adjust ...}     ; folded in order
        {:cmd {:type :extended/advance :points -1}
         :expect-invalid? true
         :expect-code :extended/negative-points}]
 :expect (fn [state] bool)}
```

The app supplies step functions as a contexts map
`{context-kw step-fn}`; each step follows the unified contract
`(step env state cmd) -> [:valid new-state] | [:invalid {:code :kw}]`.
`env` is whatever the steps take explicitly (dataset, ruleset,
model; nil if none). A scenario may carry its own `:step` instead
of a `:context`. Wrapped `:expect-invalid?` entries must be
rejected (with `:expect-code` when given) and folding continues
on the unchanged state -- gaps recorded as assertions of current
behavior flip deliberately when closed. Any other `:invalid`
stops the fold and `:expect` receives the result.

```clojure
(require '[kit.scenarios :as scenarios])
(scenarios/run-all env contexts catalog)   ; -> [[name pass?] ...]
(scenarios/report! results)                ; ok/FAIL lines, bool
(scenarios/failures results)               ; [[name false] ...]
```

Single-source the catalog in the app and invoke `run-all` from
both the test suite and the CLI checks so they cannot drift.
`src/` is on the module path for every app build (unrequired kit
namespaces are not compiled in); in CI test-commands add
`$KIT_DIR/src` to `--module-path` (`$KIT_DIR/lib` is retained as a
backwards-compatible symlink to `src`).

## Binary size

Kit 0.3.2+: runtime compiled `-Os` with `-ffunction-sections -fdata-sections`,
linked `-s` (strip at link; post-hoc `strip` assimilates/destroys an APE).
Kit 0.4.8+ slim build defaults (20–25% smaller fat APEs with zero feature loss):
- Generated jank C++ compiles with `-Os -fno-inline` (override via `JANK_APP_OPT`; avoids GCC `-Oz` landing-pad blowup and OOMs on large namespaces).
- Pure C/C++ UI vendor units (`sokol*`, `imgui*`, `implot*`, `imnodes`, `imsearch`, `imgui-knobs`, `imgui-toggle`, `plot_bridge`, `fs_bridge`) compile with `-Oz -fno-rtti -fno-exceptions` (override via `KIT_UI_OPT`).
- `implot_items.cpp` compiles with `-DIMPLOT_CUSTOM_NUMERIC_TYPES=(double)` by default (17.5x smaller `implot_items.o`; set `KIT_IMPLOT_ALL_TYPES=1` to restore all 11 numeric templates).
- Unconditional `-Wl,--gc-sections` on all APE links, `zip -9` for `cacert.pem` and `:resource-paths`.
- Optional single-arch link via `KIT_ARCH=x86_64` or `KIT_ARCH=aarch64` (default `fat`, producing universal x86_64+aarch64 APEs).
- Static data tables/fixtures moved out of `.jank` literals into `:resource-paths` `.edn` files are DEFLATE-compressed into `/zip/` and loaded via `kit.resource`.

## Debug diagnostics (kit 0.3.19)

`KIT_DEBUG=1 ./app.com` prints startup milestones (clojure.core, entry module, init, frame 1), deduped nil-label warnings, and projection notices to stderr; `KIT_DEBUG=2` adds per-frame/per-ui-call echo. Level is max(`KIT_DEBUG`, the app alias registered with `(diag/ensure-init! "MYAPP_DEBUG" state summary-fn)` on the first frame); the alias is forwarded to the C++ bridge so milestones and the breadcrumb agree. Milestones before the first frame (clojure.core, entry load, init) honour `KIT_DEBUG` only — registration is deferred to `draw-frame!` because AOT compile-module executes top-level forms in the host JIT, where bridge symbols may not resolve. On an exception in `draw-frame!` (C++ `what()` or jank/unknown) it dumps frame number + last bridge ui call + label (`<nil>` distinct from `""`), kept in fixed 64-char buffers with no allocation on the ui path. Release APEs are linked `-s` (stripped for size), which is why runtime stack traces show empty frames; the last-ui-call breadcrumb replaces symbols for field reports. For a symbol-bearing build, set `KIT_KEEP_SYMBOLS=1` when building (omits `-s`, adds `-g`).

`kit.diag` (src, 0.3.19; alias registration 0.3.20): `(diag/ensure-init! "MYAPP_DEBUG" state summary-fn)`, `(diag/level)`, `(diag/milestone! …)`, `(diag/echo! …)`, `(diag/watch-state! atom summary-fn)` — add-watch with `not=` guard on the summary, so apps wire diagnostics in 2–3 lines.


## Immediate-Mode ImGui (`kit.imgui`, v0.5+) & Typed Facade (`kit.ui-facade` / `kit.ui-components`)

### Thin Immediate-Mode Layer (`kit.imgui` + `kit.imgui-logic`, RFC `docs/rfc-v0.5-thin-imgui.md`)
For new apps (or panes migrating off the Hiccup AST interpreter), **`kit.imgui`** wraps Dear ImGui (`plot_bridge.hpp`) directly in thin immediate-mode helpers with zero Hiccup AST, zero command opcodes, and zero per-frame schema validation (~50% fewer emitted C++ lines and ~16.6× lower per-frame overhead than the facade/tree stack):
- **`kit.imgui-logic`** (pure, zero C++ headers, headless-testable): 2-step arm-relabel destructive confirmation (`confirm-click`, `confirm-armed?`, `confirm-label`), `resolve-width`, `clamp-numeric`, `normalize-options` / `options->csv`, and `imgui-label`.
- **`kit.imgui`** (thin immediate-mode Dear ImGui helpers): `try`/`finally` stack-hygiene brackets (`with-id!`, `with-disabled!`, `with-child!`, `with-table!`, `with-tab-bar!`, `with-list-clipper!`) and immediate-mode widgets returning plain booleans/values (`button!`, `primary-button!`, `destructive-button!`, `toggle!`, `combo!`, `slider!`, `text-input!`, `nav-tabs!`, `row!`, `same-line!`, `text!`, `muted!`, `separator!`, `badge!`, `tooltip!`).

### Typed ImGui Facade (`kit.ui-facade`, `kit.ui-tree`, `kit.ui-components`)
Controls are descriptors built by smart constructors (`nav-tab`, `benign`/`state-changing`/`destructive`/`destructive-modal`, `primary`, `toggle`, `selection`, `text-input`, `bounded-numeric`, `disclosure`, `display`): tabs carry no command, destructive actions use the tagged sum type `[:destructive :arm-relabel | :modal]`, disabled/locked state uses `:disabled-reason` uniformly, and `text-commit` uses the event-tag sum type (`:editing | :committed | :escaped`). `check-descriptor`/`check-surface` return nil or structured errors (never throw) for tests and optional debug rendering; `simulate-select` never emits a bare destructive command.

- **`kit.ui-tree`:** Pure, zero-C++ Hiccup tree normalization (`tagged-node?`, `facade-map?`, `split-attrs`, `flatten-nodes`), simplified 2-arity `resolve-cmd` (plain static command values or plain Clojure `fn`/`partial`/`cmd-with`/`update-cmd` callbacks — the `default-cmd-resolvers` / `:extra-cmd-resolvers` opcode mini-language is retired), tag-directed tree interpreter (`interpret`, `interpret-seq`), and pure catamorphism folds (`fold-tree`, `collect-descriptors`, `collect-surfaces`) for display-free headless CI validation.
- **`kit.ui-components`:** Standalone descriptor renderers (`nav-tab-bar!`, `render-action!`, `render-toggle!`, `render-selection!` with `:labels`, `render-bounded-numeric!`, `render-text-input!`, `invalid-badge!`), Hiccup + `kit.ui-facade` interpreter (`render!`, `default-handlers`, `render-facade-descriptor!`, `render-surface!`, `render-node!`, `render-seq!`), and `with-list-clipper!`. Per-frame runtime validation (`check-descriptor` / `check-surface`) is **opt-in** via `set-validate-frames!` (`validate-frames?` atom, default `false`) or per-call `(:validate? ctx)`, eliminating 60Hz schema-check overhead in release builds.

### `bin/cosmo check-ui-facade`
`bin/cosmo check-ui-facade` enforces a **graduated opt-in ladder** (ignoring `;` comments and string literals):
- **Global (all `src/**/*.jank`):** Bans `TabItemButton`, raw tab widgets outside `.ui-facade-allow`, and raw `{:kind :action ...}` descriptor literals.
- **Path 2 (`.ui-facade-panes`, optional):** Allows layout/text `ui.*` primitives while banning raw interactive widgets (`ui.button`, `ui.checkbox`, `ui.combo`, `ui.input_*`, `ui.slider_*`).
- **Path 1 (`.ui-facade-views`, opt-in):** Enforces C++/header isolation — bans `(:include ...)`, `(:refer-global ...)`, `cpp/`, `kit.ui-components`, and all `ui.*` calls (standard Clojure closures and control flow like `for`/`doseq`/`case` are allowed). Unlisted shell / `app-handlers` namespaces remain unrestricted for native rendering.

## Pure-jank shared libraries (kit 0.4.4+)

All `src/kit/*` namespaces (`lib -> src` compat symlink) sit on `--module-path` automatically and are compiled into an app only when required:

- **`kit.result`:** Two-track `[:ok val] | [:err payload]` with cleanly separated algebraic effects:
  - Monadic fail-fast sequencing: `rmap`, `rmap-err`, `rbind`, `rmap2`, `or-else`, `reither`.
  - Applicative `Validated` accumulation (`TraverseA`, intentionally no `rbind`): `combine-valid`, `validate-all`, `decode-batch`, plus `partition-batch` for partial-recovery feeds.
  - Writer-style non-fatal warnings (`{:value v :warnings [...]}` vector monoid): `with-warnings`, `warn-entry`, `warn`, `merge-warnings`, `wbind`.
- **`kit.edn` (kit 0.4.9):** Safe EDN string & file I/O (`read-str`, `read-str!`, `read-file`, `read-file!`, `read-lines`, `read-lines-or-empty`, `write-file!`, `append-line!`). Always disables `*read-eval*` and catches `jank::error_ref`, `std::exception`, and `jank::runtime::object_ref` into structured `kit.result` values.
- **`kit.resource` (kit 0.4.8):** Portable resource loader for DEFLATE-compressed APE `/zip/` bundles and host-jank dev/test (`slurp-resource`, `read-edn`, `read-edn!`). Searches `/zip/<rel>` first (transparently decompressed by Cosmopolitan `zipos`), then colon-separated `KIT_RESOURCE_DIR` (automatically set by `bin/cosmo build` during out-of-CWD `compile-module`), then `resources/<rel>` and `<rel>` on disk. Delegates EDN parsing to `kit.edn`.
- **`kit.color` (kit 0.4.9):** Pure, zero-C++, host-loadable perceptual color math (`hsv->rgb`, `rgb->hsv`, `invert-neutral`, `luminance`, `contrast`, `ensure-contrast`, `value-floor`, `mix`) plus canonical Dear ImGui 1.91.5 `imgui-col` slot indices.
- **`kit.rng` (kit 0.4.9):** Pure deterministic seed-threaded 31-bit LCG (`lcg-step`, `next-unit`) and `State[RNG, A]` generator combinators (`state-unit`, `state-map`, `state-flat-map`, `run-gen`, `gen-unit`, `gen-map`, `gen-flat-map`, `gen-int`, `gen-one-of`, `gen-shuffle`, `gen-sequence`).
- **`kit.time`:** Zero-JVM Howard Hinnant UTC calendar math (`epoch-sec->iso-date`, `epoch-sec->iso-utc`, `epoch-sec->iso-utc-us`, `epoch-sec->hms-us`, `iso->epoch-sec`, `iso-date?`) and pure finite number parsing (`finite-num?`, `parse-double-str`).
- **`kit.transport-sm`:** Pure effect-returning HTTP slot state machine (`initial-state`, `step-transport` for `:dispatch` / `:started` / `:poll-result` / `:clear-errors` / `:shutdown`) handling slot supersede/cancel, ETag `If-None-Match` / `304 Not Modified`, `:optional-404?`, offline `:sample-fn` fallback, secret-scrubbed error diagnostics (`sanitize-req`, `project-error-entries`, `project-error-tooltip`), and `project-connection-badge`.
- **`kit.net`:** Imperative `:net/http` shell over `net_bridge.hpp` and `kit.transport-sm` using Functional Dependency Injection via a single leading `deps` map (`{:rewrite-url identity :decode-body ... :cache-get ... :cache-put! ... :now-sec ...}`, bound once via `client` or `partial` at the app composition root) and an atomic 1-resource `with-net-release` bracket (`client`, `start-request`, `poll-request`, `fetch-sync`, `dispatch!`, `tick!`, `await-all!`, `clear-errors!`, `shutdown!`, plus pure `decode-poll-code`, `encode-url`, `encode-headers`, `parse-headers`). Zero hardcoded env vars, JSON/EDN parser coupling, or filesystem policy.
- **`kit.gui-events`:** Pure GUI event routing and fullscreen reconciliation state machine (`initial-state`, `global-user-activity?`, `app-should-handle?`, `sync-observed-fullscreen`, `enter-fullscreen-override`, `dismiss-screensaver`, `step`) returning `[next-state effects]` with flat tagged effect vectors (`[:window/request-fullscreen {:target bool}]`), clearing app-tracked held keys on focus loss or queue overflow.

## ClojureNative project layout & tooling

- **Directory layout:** Distributable kit namespaces live under `src/kit/` (with `lib -> src` kept as a compatibility symlink for existing CI `test-command` callers), unit tests under `test/`, and sample/probe binaries under `examples/`.
- **`deps.edn`, `.clj-kondo/config.edn`, `.standard-clj.edn`:** Standard Clojure/ClojureNative project metadata so editors (`clojure-lsp`, CIDER, Calva, Conjure), `clojure -A:delete-clojure:test -Spath`, `clj-kondo`, and `standard-clj` work out of the box (and are wired into `lefthook.yml`).
- **REPL:** Run `mise run repl` or `./bin/cosmo repl` to start a host `jank` REPL with all `kit.*` and `cosmo.*` namespaces on `--module-path`.
- **Unified test runner:** Run `mise run test` or `./bin/cosmo test` (or `./bin/cosmo test kit.time-test`) to run the kit suites under `test/` and the cosmo CLI suites under `tools/` via `kit.test-runner`; `mise run test` also runs the C++ GUI bridge unit tests.
