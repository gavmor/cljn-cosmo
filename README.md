# cljn-cosmo

AOT-compile a [jank](https://jank-lang.org/) program (renamed
**ClojureNative** 2026-12-11; binary/extension are still `jank`/`.jank`
at the pinned commit) into a single
[Cosmopolitan](https://cosmo.zip/) APE binary that runs on
Linux/macOS/Windows/BSD, x86_64 + aarch64.

**Status (2026-12-11): works.** `target/portable-app.com` is a fat APE
(`MZqFpD` magic, 53 MB at `-O0` with symbols) and runs:

```
$ ./target/portable-app.com Gavin
Hello from portable jank on Gavin!
2 + 40 = 42
```

`with-out-str` works (open_memstream shim, checkpoint 7). `future`
initially segfaulted on GC thread unregister (checkpoint 1); the
macOS-style skip is now applied on Cosmopolitan too.

**GUI (2026-12-12): works on Linux.** `target/jank-implot.com`
(58 MB fat APE) is native Dear ImGui + ImPlot wired to jank from the
start: sokol_app/sokol_gfx via ludoplex/cosmo-sokol shims (Linux X11/GL
dlopen, Windows WGL, macOS stub), upstream C++ ImGui 1.91.5 + ImPlot
0.17 compiled with cosmoc++ (no cimgui), state and series computed in
`src/app/core.jank`, drawn through `cpp/plot_bridge.hpp`. Verified
headless under Xvfb: 120 frames, exit 0, screenshot shows sliders +
sine plot. Windows/macOS paths are compiled in, not run here.

```sh
mise run fetch-gui   # cosmo-sokol/sokol/imgui/implot pins -> vendor/gui
mise run gui         # sysroot -> codegen app.core -> jank-implot.com
JANK_GUI_FRAMES=120 xvfb-run -a ./target/jank-implot.com  # smoke test
```

CI (`.github/workflows/release.yml`) builds both binaries on every
push to `main`, smoke-tests them (console output; GUI 60 frames under
Xvfb), and publishes `portable-app.com` + `jank-implot.com` +
`SHA256SUMS` as a `main-<sha7>` GitHub release. Red build, no release.

![jank + Dear ImGui + ImPlot APE running under Xvfb](docs/jank-implot.png)

The whole GUI program is one jank namespace. State lives in a Clojure
atom; sliders write back into it; the series is computed in Clojure
each frame and pushed across a thin C++ bridge
(`cpp/plot_bridge.hpp`, the only TU that touches ImGui/ImPlot types):

```clojure
(ns app.core
  (:include "plot_bridge.hpp")
  ;; Destructure the C++ surface on import: std::sin and ui::* become
  ;; plain Clojure names. This is jank's intended idiom for native
  ;; symbols (book: cpp-interop/cpp-ns), the analogue of :refer.
  (:refer-global :rename {std.sin sin
                          ui.begin_window begin-window
                          ui.end_window end-window
                          ui.text text
                          ui.slider_double slider
                          ui.series_clear series-clear!
                          ui.series_push series-push!
                          ui.begin_plot begin-plot
                          ui.plot_line plot-line
                          ui.end_plot end-plot
                          gui_elapsed_seconds elapsed-seconds}))

;; State lives in Clojure; the bridge only draws. draw-frame! is called
;; from C++ once per frame; elapsed seconds come from the bridge clock.
(def state (atom {:amplitude 1.0 :frequency 1.0 :frames 0}))

(defn- series-points [{:keys [amplitude frequency]} t]
  (map (fn [i]
         (let [x (* i 0.05)]
           [x (* amplitude (sin (+ (* frequency x) t)))]))
       (range 256)))

(defn draw-frame! []
  (swap! state update :frames inc)
  (let [t (elapsed-seconds)
        {:keys [amplitude frequency frames]} @state]
    (when (begin-window "jank + ImGui + ImPlot")
      (text (str "frame " frames "  t=" (int t) "s"))
      (swap! state assoc
             :amplitude (slider "amplitude" amplitude 0.1 2.0)
             :frequency (slider "frequency" frequency 0.1 4.0))
      (series-clear!)
      (doseq [[x y] (series-points @state t)]
        (series-push! x y))
      (when (begin-plot "sin")
        (plot-line "amplitude*sin(frequency*x + t)")
        (end-plot)))
    (end-window)))

(defn -main [& args]
  (println "app.core loaded; GUI entry is cpp/gui_main.cpp"))
```

```cpp
// cpp/plot_bridge.hpp (excerpt)
namespace ui
{
bool begin_window(std::string const &title);
void end_window();
void text(std::string const &s);
double slider_double(std::string const &label, double value, double lo, double hi);
void series_clear();
void series_push(double x, double y);
bool begin_plot(std::string const &title);
void plot_line(std::string const &label);
void end_plot();
} // namespace ui
```

```cpp
// cpp/gui_main.cpp (excerpt): sokol owns the loop, jank owns the frame.
// main() runs sapp_run inside the jank_init_static callback so the
// runtime context stays alive; frame_cb calls app.core/draw-frame!.
void frame_cb()
{
  simgui_frame_desc_t frame{};
  frame.width = sapp_width();
  frame.height = sapp_height();
  frame.delta_time = sapp_frame_duration();
  frame.dpi_scale = sapp_dpi_scale();
  simgui_new_frame(&frame);

  elapsed += frame.delta_time;
  jank_call0(jank_deref(draw_frame_var));

  sg_pass pass{};
  pass.action = pass_action;
  pass.swapchain = sglue_swapchain();
  sg_begin_pass(&pass);
  simgui_render();
  sg_end_pass();
  sg_commit();
}
```

The console sample is equally small (`src/portable_app/core.jank`):

```clojure
(ns portable-app.core)

(defn greet [target]
  (str "Hello from portable jank on " target "!"))

(defn -main [& args]
  (let [host (or (first args) "APE / Cosmopolitan")]
    (println (greet host))
    (println "2 + 40 =" (+ 2 40))))
```

The split the design rests on is real, but several names in the original
scaffold were not. Corrections against upstream @ `ea349dd` (2026-12-12):

| Scaffold assumed | Reality |
|---|---|
| `libjank-standalone.a` | `libjank-static-runtime.a` (merged archive: common + static + folly + zip + cpptrace + bdwgc + generated core/nrepl) |
| CMake `-Djank_static_runtime=ON -Djank_build_compiler=OFF` | No such options. CMake unconditionally requires LLVM/Clang 22–23 and FATAL_ERRORs unless the compiler *is* that Clang. cosmoc++ is GCC 14, so the runtime is compiled TU-by-TU by `scripts/build_runtime.py`, taking source lists parsed from upstream CMake |
| bdwgc 8.2.8 tarball, patch `gcconfig.h` for `__COSMOPOLITAN__` | Vendored fork (`jank-lang/bdwgc`, 8.3.0) already has a `COSMO` platform. Use the submodule, not a tarball |
| `jank --output-dir … compile-module` | `--target-dir <dir> --output-target cpp compile-module <ns>`; output lands in `<dir>/_cache/<binary-version>/…` |
| Hand-written `ape_main.cpp` with invented C ABI (`jank_init`, `jank_apply`, `jank_list_create(count, items)`) | Real API is in `jank/c_api.h`: `jank_init_static(argc, argv, init_default_ctx, fn)`, `jank_load_clojure_core()`, `jank_module_register`, `jank_call2(apply, -main, args)`. This mirrors jank's own generated entrypoint (`aot/processor.cpp: gen_entrypoint`) |
| Host `jank` on PATH | Continuous PPA builds; we extract the noble `.deb` under `.toolchain/` (relocatable). It needs `libstdc++-14-dev` etc. installed or its PCH build dies on `stdlib.h` |
| `-ljank-standalone -lgc` | Whole-archive `libjank-static-runtime.a`, then `libcpptrace.a libgctba.a libgc.a`. No `-lzstd` (vestigial upstream), no LLVM libc++ (cosmoc++ ships libcxx) |

## Layout

```
mise.toml                  toolchain pins (cosmocc via http backend, cmake) + tasks
scripts/fetch-host-jank.sh extract host jank .deb -> .toolchain/host-jank
scripts/fetch-vendor.sh    clone clojurenative @ pin + runtime submodules
scripts/build-sysroot.sh   bdwgc (CMake) + cpptrace (subset) + runtime -> .cosmo-sysroot/lib
scripts/patch-vendor.py    idempotent vendored-tree patches (see checkpoints)
scripts/build_runtime.py   common+static+folly+nanobench+zip via cosmoc++
scripts/emit-cpp.sh        host jank: .jank -> target/gen-cpp/**/*.cpp + modules.inc
scripts/build-app.sh       cosmoc++ generated C++ + cpp/ape_main.cpp -> target/portable-app.com
cpp/cosmo_shim.hpp         GCC shim for Clang trait intrinsic + RTLD_NOLOAD
cpp/cache_locality_stub.cpp folly CacheLocality replacement (checkpoint 8)
cpp/cpptrace_stubs.cpp      cpptrace object-info/JIT stubs
cpp/open_memstream.cpp      open_memstream over tmpfile (checkpoint 7)
cpp/stubs/                  empty clang/Interpreter/Value.h
src/portable_app/core.jank sample app
```

## Workflow

```sh
mise trust
mise install        # cosmocc 4.0.2 + cmake, on PATH inside the repo
mise run fetch      # host jank + vendored clojurenative
mise run build      # sysroot -> codegen -> APE link
./target/portable-app.com
```

Without mise, put a cosmocc `bin/` on PATH (or unpack it to
`.toolchain/cosmocc`) and run the scripts directly; they fall back to
`.toolchain/cosmocc/bin`.

Notes:

- `TMPDIR` is pinned into `target/tmp` by mise.toml. Fat cosmocc builds
  both architectures and needs real temp space; a 512 MB `/tmp` fails
  the aarch64 link with a bare "ld returned 1".
- `CPATH`/`LIBRARY_PATH` sysroot injection (from the earlier mise draft)
  is deliberately not used: the fat cosmocc wrapper drives two GCCs with
  `-nostdinc`, and explicit `-I`/`-L` in the scripts is unambiguous.
- mise task `sources`/`outputs` caching is also not used: the runtime
  build is already incremental per-TU, and stale-cache correctness here
  matters more than skipping.

## Checkpoints

1. **Boehm GC OS detection** — solved upstream in the fork (`COSMO`
   platform, `DATASTART`/`DATAEND`, `USE_MMAP_ANON`, parallel mark
   undef'd with a deadlock FIXME). bdwgc compiles and links APE test
   binaries. But: `gctest` fails in its child process (nsync mutex
   panic; gcconfig.h already FIXMEs this for COSMO), and
   `GC_unregister_my_thread()` segfaults under Cosmopolitan even though
   registration reports `GC_DUPLICATE` (threads arrive pre-registered).
   Single-threaded allocation/collection and multithreaded
   allocation/collection without unregister both work. jank unregisters
   in `future` threads (`runtime/core.cpp`): confirmed by segfault in a
   probe binary. Workaround applied in `patch-vendor.py`: skip
   register/unregister on `__COSMOPOLITAN__`, as upstream already does
   on macOS.
2. **Stack unwinding / cpptrace** — subset-compiled (its CMake builds
   every TU; `binary/elf.cpp` needs `Elf32_*` types cosmo's `elf.h`
   lacks, `binary/object.cpp` needs `dladdr`/`Dl_info` cosmo's
   `dlfcn.h` doesn't declare) with symbols=NOTHING, unwind=`_Unwind`:
   raw traces, no DWARF/libdl symbolisation inside an APE. Its
   `platform.hpp` also `#error`s on Cosmopolitan and is patched to
   treat it as Linux-like. C++ exceptions themselves work
   (libcxx + libunwind in cosmocc).
3. **APE ZipFS resources** — `zip -r target/portable-app.com resources/`
   exposes files under `/zip/resources/…`. jank also has its own
   resource registry (`jank_resource_register`); AOT resource embedding
   is a TODO upstream (`gen_entrypoint`: "Embed all registered
   resources"), so ZipFS + explicit paths is the current route.
4. **Platform macros** — fat cosmocc defines `__COSMOPOLITAN__` and
   `__unix__`, but not `__linux__`/`_WIN32`/`__APPLE__`. jank's
   `jtl::current_platform` therefore lands on `other_unix_like`, which
   is mostly right and specifically wrong wherever it branches on
   macOS-vs-Linux thread registration (see checkpoint 1).
5. **Clang-isms in runtime headers** — `__is_trivially_destructible`
   (shimmed in `cpp/cosmo_shim.hpp`), and an unused
   `#include <clang/Interpreter/Value.h>` in
   `deferred_cpp_function.cpp` (empty stub in `cpp/stubs/`; in the
   static runtime that path throws `runtime_static_feature_disabled`).
6. **clojure.core codegen** — the distributed host binary is phase-2
   with core baked in behind a managed load fn, so
   `compile-module clojure.core` emits nothing. `emit-cpp.sh` compiles
   an unmodified copy of `core.jank` as `clojure.core2` and renames
   `core2` -> `core` in the generated C++ (see script header).
7. **open_memstream** — Cosmopolitan doesn't provide it (nor
   fopencookie/funopen), but `with-out-str` expands to it on
   non-Windows hosts at macroexpansion time. `cpp/open_memstream.cpp`
   implements it over `tmpfile()` with a registry; the link wraps
   `fflush`/`fclose` (`-Wl,--wrap=...`) so the buffer materialises
   with POSIX semantics.
8. **Builder memory** — fat cosmoc++ compiles x86_64 and aarch64
   simultaneously; the biggest TUs (`runtime/core.cpp`, folly
   `CacheLocality.cpp`, generated `clojure/core.cpp`) OOM a
   memory-capped builder even at `-O0`. `SEQUENTIAL=1` compiles the
   concomitant pair one arch at a time via the single-arch wrappers
   (`-U__linux__` to match the fat macro view). CacheLocality.cpp
   OOMs regardless and is replaced by `cpp/cache_locality_stub.cpp`
   (uniform topology; SharedMutex striping stays correct).
   `JANK_COSMO_OPT` sets optimisation (default `-O1`; the verified
   build used `-O0` for the runtime/app TUs), `JOBS` parallelism.
9. **PCH-masked upstream bug** — `runtime/core.hpp` uses
   `obj::delay_ref` without declaring the alias; upstream's prelude
   PCH masks it. Patched in `patch-vendor.py`, along with
   `util/environment.cpp` `process_path()` platform assertion and
   folly SafeAssert's constexpr errno table (cosmo errno macros are
   not constant expressions).
10. **va_arg evaluation order** — upstream builds map literals with
    `assoc_in_place(va_arg(args, ...), va_arg(args, ...))`. Argument
    evaluation order is unspecified; Clang goes left-to-right, GCC
    right-to-left, so under cosmoc++ every map literal had key/value
    swapped (`{:a 1}` -> `{1 :a}`). `patch-vendor.py` sequences the
    va_args into locals at all 5 sites (codegen/api.cpp, c_api.cpp).
    This also explains the reversed ex-data seen earlier.
11. **GUI notes** — cosmo-sokol's own build uses `-mtiny`; dropped
    here (GIL'd malloc vs GC/futures; sysroot built without it).
    Entry is `SOKOL_NO_ENTRY` + `main()` -> `sapp_run` inside the
    `jank_init_static` callback, `frame_cb` calls
    `app.core/draw-frame!`. All GUI/GL stays on the main thread.
    Host codegen for a namespace that `(:include ...)`s a header
    needs `-I cpp` (emit-cpp.sh passes it) and a fresh PCH, which
    needs gcc-14 headers present or clang segfaults after
    `stdlib.h not found`.
