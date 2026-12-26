#!/usr/bin/env bash
# GUI APE link: cosmo-sokol shims (C) + upstream Dear ImGui/ImPlot (C++)
# + bridge + generated jank C++ + sysroot runtime -> one fat APE.
#
# Deliberately no -mtiny (cosmo-sokol's own build uses it): the tiny
# runtime's GIL'd malloc is wrong for a GC + futures program, and the
# jank sysroot was built without it.
#
# Prereqs: scripts/fetch-gui.sh, sysroot built, GEN_DIR populated by
#   GEN_DIR=target/gen-gui scripts/emit-cpp.sh app.core
set -euo pipefail
cd "$(dirname "$0")/.."
ROOT="$PWD"
SYSROOT="${SYSROOT:-$ROOT/.cosmo-sysroot}"
GEN_DIR="${GEN_DIR:-$ROOT/target/gen-gui}"
BUILD_DIR="${BUILD_DIR:-$ROOT/target/gui-obj}"
OUT_BIN="${OUT_BIN:-$ROOT/target/jank-implot.com}"
JANK_SRC_DIR="${JANK_SRC_DIR:-$ROOT/vendor/clojurenative}"
CR="$JANK_SRC_DIR/compiler+runtime"
GUI="$ROOT/vendor/gui"
CS="$GUI/cosmo-sokol"
export TMPDIR="${TMPDIR:-$ROOT/target/tmp}"
mkdir -p "$BUILD_DIR/.aarch64" "$TMPDIR" "$(dirname "$OUT_BIN")"

if ! command -v cosmoc++ >/dev/null && [[ -x "$ROOT/.toolchain/cosmocc/bin/cosmoc++" ]]; then
  export PATH="$ROOT/.toolchain/cosmocc/bin:$PATH"
fi
COSMO_HOME="$(dirname "$(dirname "$(command -v cosmocc)")")"
BINDIR="$(dirname "$(command -v cosmoc++)")"
OPT="${JANK_APP_OPT:--O0}" # generated clojure.core at -Os: minutes + OOM; runtime carries the size win
SECTIONS="-ffunction-sections -fdata-sections"
# Capability gating (kit): KIT_CAPABILITIES=ui/core,ui/plots,ui/nodes,net/http
# (also accepts legacy unqualified core,plots,nodes for direct kit use;
# manifest driver always sets qualified tokens explicitly).
KIT_CAPABILITIES="${KIT_CAPABILITIES:-ui/core,ui/plots,ui/nodes}"
CAP_DEFS=()
has_cap() { [[ ",$KIT_CAPABILITIES," == *",$1,"* || ",$KIT_CAPABILITIES," == *",${1#*/},"* ]]; }
has_cap ui/plots && CAP_DEFS+=(-DKIT_UI_PLOTS)
has_cap ui/nodes && CAP_DEFS+=(-DKIT_UI_NODES)
IMGUI_TEST_DEFS=()
TD_SUFFIX=""
if has_cap ui/test-driver; then
  CAP_DEFS+=(-DKIT_UI_TEST_DRIVER -DIMGUI_ENABLE_TEST_ENGINE)
  IMGUI_TEST_DEFS+=(-DIMGUI_ENABLE_TEST_ENGINE)
  TD_SUFFIX="_td"
fi
NET_LIBS=()
LINK_EXTRA=()
if has_cap net/http; then
  CAP_DEFS+=(-DKIT_NET_HTTP)
  [[ -f "$SYSROOT/lib/libmbedtls.a" && -f "$SYSROOT/lib/libada.a" ]] || "$ROOT/scripts/build-net.sh"
  NET_LIBS=(
    "$SYSROOT/lib/libada.a"
    "$SYSROOT/lib/libmbedtls.a"
    "$SYSROOT/lib/libmbedx509.a"
    "$SYSROOT/lib/libmbedcrypto.a"
  )
  LINK_EXTRA=(-Wl,--gc-sections)
fi
if has_cap data/json; then
  CAP_DEFS+=(-DKIT_DATA_JSON)
  [[ -f "$SYSROOT/lib/libyyjson.a" ]] || "$ROOT/scripts/build-json.sh"
  NET_LIBS+=("$SYSROOT/lib/libyyjson.a")
  LINK_EXTRA=(-Wl,--gc-sections)
fi
echo "capabilities: $KIT_CAPABILITIES"

# Incremental: skip when object pair is newer than source. Bridge/driver
# headers (plot_bridge.hpp, kit_test_driver.hpp) and gui_main's generated
# modules.inc are tracked explicitly; for other headers, rm -rf "$BUILD_DIR".
fresh() {
  [[ -f "$2" && -f "$BUILD_DIR/.aarch64/$(basename "$2")" && "$2" -nt "$1" ]] || return 1
  case "$1" in
    "$ROOT/cpp/plot_bridge.cpp")
      [[ "$2" -nt "$ROOT/cpp/plot_bridge.hpp" ]] || return 1
      [[ "$2" -nt "$ROOT/cpp/window_activity.hpp" ]] || return 1
      [[ ! -f "$ROOT/cpp/kit_test_driver.hpp" || "$2" -nt "$ROOT/cpp/kit_test_driver.hpp" ]] || return 1
      ;;
    "$ROOT/cpp/kit_test_driver.cpp")
      [[ "$2" -nt "$ROOT/cpp/kit_test_driver.hpp" ]] || return 1
      [[ "$2" -nt "$ROOT/cpp/plot_bridge.hpp" ]] || return 1
      [[ "$2" -nt "$ROOT/cpp/window_activity.hpp" ]] || return 1
      ;;
    "$ROOT/cpp/gui_main.cpp")
      [[ "$2" -nt "$ROOT/cpp/plot_bridge.hpp" ]] || return 1
      [[ "$2" -nt "$ROOT/cpp/gui_bridge.hpp" ]] || return 1
      [[ "$2" -nt "$ROOT/cpp/window_activity.hpp" ]] || return 1
      [[ ! -f "$ROOT/cpp/kit_test_driver.hpp" || "$2" -nt "$ROOT/cpp/kit_test_driver.hpp" ]] || return 1
      if [[ -f "$GEN_DIR/modules.inc" ]]; then
        [[ "$2" -nt "$GEN_DIR/modules.inc" ]] || return 1
      fi
      ;;
  esac
}

compile_c() { # src obj extra-flags...
  local src="$1" obj="$2"; shift 2
  fresh "$src" "$obj" && { echo "  cached $src"; return; }
  echo "  $src"
  if [[ -n "${SEQUENTIAL:-}" ]]; then
    "$BINDIR/x86_64-unknown-cosmo-cc" -U__linux__ "$OPT" $SECTIONS -mcosmo -w "$@" -c "$src" -o "$obj"
    "$BINDIR/aarch64-unknown-cosmo-cc" -U__linux__ "$OPT" $SECTIONS -mcosmo -w "$@" \
      -c "$src" -o "$BUILD_DIR/.aarch64/$(basename "$obj")"
  else
    cosmocc "$OPT" $SECTIONS -mcosmo -w "$@" -c "$src" -o "$obj"
  fi
}

GUI_INCLUDES=(-I"$GUI/sokol" -I"$GUI/imgui" -I"$GUI/implot" -I"$GUI/imnodes" -I"$GUI/imsearch" -I"$GUI/imgui-knobs" -I"$GUI/imgui-toggle" -I"$ROOT/cpp" -I"$GEN_DIR")
JANK_INCLUDES=(
  -I"$CR/include/cpp" -I"$CR/third-party/nanobench/include"
  -I"$CR/third-party/folly" -I"$CR/third-party/bdwgc/include"
  -I"$CR/third-party/immer" -I"$CR/third-party/zip/src"
  -I"$CR/third-party/cpptrace/include"
  -I"$CR/third-party/boost-preprocessor/include"
  -I"$CR/third-party/boost-multiprecision/include"
  -I"$CR/third-party/boost-process/include"
  -I"$CR/third-party/stduuid/include" -I"$CR/third-party/json/include"
  -I"$ROOT/cpp/stubs"
)
JANK_DEFS=(
  -DGC_THREADS -DPOINTER_MASK=0x0000FFFFFFFFFFFF
  -DIMMER_HAS_LIBGC=1 -DIMMER_TAGGED_NODE=0 -DHAVE_CXX14=1
  -DFOLLY_HAVE_JEMALLOC=0 -DFOLLY_HAVE_TCMALLOC=0
  -DFOLLY_ASSUME_NO_JEMALLOC=1 -DFOLLY_ASSUME_NO_TCMALLOC=1
  -DCPPTRACE_STATIC_DEFINE -DJANK_CLANG_MAJOR_VERSION='"23"' -DNDEBUG
)

compile_cxx() { # src obj extra-flags...
  local src="$1" obj="$2"; shift 2
  fresh "$src" "$obj" && { echo "  cached $src"; return; }
  echo "  $src"
  if [[ -n "${SEQUENTIAL:-}" ]]; then
    "$BINDIR/x86_64-unknown-cosmo-c++" -U__linux__ -std=gnu++20 "$OPT" $SECTIONS -w \
      -frtti -fexceptions "$@" -c "$src" -o "$obj"
    "$BINDIR/aarch64-unknown-cosmo-c++" -U__linux__ -std=gnu++20 "$OPT" $SECTIONS -w \
      -frtti -fexceptions "$@" -c "$src" -o "$BUILD_DIR/.aarch64/$(basename "$obj")"
  else
    cosmoc++ -std=gnu++20 "$OPT" $SECTIONS -w -frtti -fexceptions "$@" -c "$src" -o "$obj"
  fi
}

objs=()
add() { objs+=("$1"); }

# cosmo-sokol platform shims (C). Flags mirror its build script minus -mtiny.
SOKOL_FLAGS=(-I"$GUI/sokol" -I"$GUI/imgui")
compile_c "$CS/shims/sokol/sokol_windows.c" "$BUILD_DIR/sokol_windows.o" \
  "${SOKOL_FLAGS[@]}" -I"$CS/shims/win32" -I"$COSMO_HOME/include/libc/nt" -std=gnu23 # cosmocc 5.x sid.h duplicate struct; C23 permits
add "$BUILD_DIR/sokol_windows.o"
compile_c "$CS/shims/sokol/sokol_linux.c" "$BUILD_DIR/sokol_linux.o" \
  "${SOKOL_FLAGS[@]}" -I"$CS/shims/linux"
add "$BUILD_DIR/sokol_linux.o"
compile_c "$CS/shims/sokol/sokol_macos.c" "$BUILD_DIR/sokol_macos.o" \
  "${SOKOL_FLAGS[@]}" -I"$CS/shims/macos" -I"$CS/shims/linux"
add "$BUILD_DIR/sokol_macos.o"
compile_c "$CS/shims/sokol/sokol_macos_gfx.c" "$BUILD_DIR/sokol_macos_gfx.o" \
  "${SOKOL_FLAGS[@]}" -I"$CS/shims/macos" -I"$CS/shims/linux"
add "$BUILD_DIR/sokol_macos_gfx.o"
compile_c "$CS/shims/macos/objc_runtime.c" "$BUILD_DIR/objc_runtime.o" \
  "${SOKOL_FLAGS[@]}" -I"$CS/shims/macos"
add "$BUILD_DIR/objc_runtime.o"
compile_c "$CS/shims/sokol/sokol_shared.c" "$BUILD_DIR/sokol_shared.o" "${SOKOL_FLAGS[@]}"
add "$BUILD_DIR/sokol_shared.o"
compile_c "$CS/shims/sokol/sokol_cosmo.c" "$BUILD_DIR/sokol_cosmo.o" "${SOKOL_FLAGS[@]}"
add "$BUILD_DIR/sokol_cosmo.o"
compile_c "$CS/shims/linux/gl.c" "$BUILD_DIR/gl.o" "${SOKOL_FLAGS[@]}" -I"$CS/shims/linux"
add "$BUILD_DIR/gl.o"
compile_c "$CS/shims/linux/x11.c" "$BUILD_DIR/x11.o" "${SOKOL_FLAGS[@]}" -I"$CS/shims/linux"
add "$BUILD_DIR/x11.o"
compile_c "$CS/nvapi/nvapi.c" "$BUILD_DIR/nvapi.o" \
  "${SOKOL_FLAGS[@]}" -I"$CS/shims/win32" -I"$COSMO_HOME/include/libc/nt" -std=gnu23 # cosmocc 5.x sid.h duplicate struct; C23 permits -I"$CS/nvapi"
add "$BUILD_DIR/nvapi.o"
compile_c "$CS/win32_tweaks.c" "$BUILD_DIR/win32_tweaks.o" \
  "${SOKOL_FLAGS[@]}" -I"$CS/shims/win32" -I"$COSMO_HOME/include/libc/nt" -std=gnu23 # cosmocc 5.x sid.h duplicate struct; C23 permits
add "$BUILD_DIR/win32_tweaks.o"

# Upstream Dear ImGui + ImPlot (C++, no cimgui).
GUI_SRCS=("$GUI/imgui/imgui.cpp" "$GUI/imgui/imgui_draw.cpp"
           "$GUI/imgui/imgui_tables.cpp" "$GUI/imgui/imgui_widgets.cpp"
           "$GUI/imsearch/imsearch.cpp" "$GUI/imgui-knobs/imgui-knobs.cpp" "$GUI/imgui-toggle/imgui_toggle.cpp" "$GUI/imgui-toggle/imgui_toggle_palette.cpp" "$GUI/imgui-toggle/imgui_toggle_presets.cpp" "$GUI/imgui-toggle/imgui_toggle_renderer.cpp")
has_cap ui/plots && GUI_SRCS+=("$GUI/implot/implot.cpp" "$GUI/implot/implot_items.cpp")
has_cap ui/nodes && GUI_SRCS+=("$GUI/imnodes/imnodes.cpp")
for src in "${GUI_SRCS[@]}"; do
  obj="$BUILD_DIR/$(basename "${src%.cpp}")${TD_SUFFIX}.o"
  compile_cxx "$src" "$obj" "${GUI_INCLUDES[@]}" "${IMGUI_TEST_DEFS[@]}"
  add "$obj"
done

# Bridge + GUI main + open_memstream shim.
GUI_ENTRY_NS="${GUI_ENTRY_NS:-app.core}"
GUI_ENTRY_LOAD_FN="${GUI_ENTRY_LOAD_FN:-jank_load_app_core}"
CAP_SLUG="$(echo "$KIT_CAPABILITIES" | tr ',/' '__')"
compile_cxx "$ROOT/cpp/plot_bridge.cpp" "$BUILD_DIR/plot_bridge_${CAP_SLUG}.o" "${GUI_INCLUDES[@]}" "${CAP_DEFS[@]}"
add "$BUILD_DIR/plot_bridge_${CAP_SLUG}.o"
if has_cap ui/test-driver; then
  compile_cxx "$ROOT/cpp/kit_test_driver.cpp" "$BUILD_DIR/kit_test_driver.o" \
    "${GUI_INCLUDES[@]}" "${CAP_DEFS[@]}" -I"$CR/third-party/zip/src"
  add "$BUILD_DIR/kit_test_driver.o"
fi
compile_cxx "$ROOT/cpp/gui_main.cpp" "$BUILD_DIR/gui_main_${GUI_ENTRY_LOAD_FN}${TD_SUFFIX}.o" \
  "${GUI_INCLUDES[@]}" "${JANK_INCLUDES[@]}" "${JANK_DEFS[@]}" "${CAP_DEFS[@]}" \
  -DJANK_GUI_ENTRY_NS="\"$GUI_ENTRY_NS\"" \
  -DJANK_GUI_ENTRY_LOAD_FN="$GUI_ENTRY_LOAD_FN" \
  -include "$ROOT/cpp/cosmo_shim.hpp"
add "$BUILD_DIR/gui_main_${GUI_ENTRY_LOAD_FN}${TD_SUFFIX}.o"
compile_cxx "$ROOT/cpp/open_memstream.cpp" "$BUILD_DIR/open_memstream.o" \
  "${JANK_INCLUDES[@]}" "${JANK_DEFS[@]}" -include "$ROOT/cpp/cosmo_shim.hpp"
add "$BUILD_DIR/open_memstream.o"
compile_cxx "$ROOT/cpp/fs_bridge.cpp" "$BUILD_DIR/fs_bridge.o" "${GUI_INCLUDES[@]}"
add "$BUILD_DIR/fs_bridge.o"
if has_cap net/http; then
  compile_cxx "$ROOT/cpp/net_bridge.cpp" "$BUILD_DIR/net_bridge.o" -Os \
    -I"$ROOT/cpp" -I"$ROOT/vendor/net" -I"$ROOT/vendor/net/mbedtls/include" \
    -I"$CR/third-party/zip/src" \
    -DMBEDTLS_USER_CONFIG_FILE="\"$SYSROOT/include/mbedtls_user_config.h\""
  add "$BUILD_DIR/net_bridge.o"
fi
if has_cap data/json; then
  compile_cxx "$ROOT/cpp/json_bridge.cpp" "$BUILD_DIR/json_bridge.o" -Os \
    -I"$ROOT/cpp" -I"$ROOT/vendor/json"
  add "$BUILD_DIR/json_bridge.o"
fi

# Generated jank C++ (clojure.core + app.core).
while IFS= read -r src; do
  obj="$BUILD_DIR/gen_$(echo "${src#"$GEN_DIR"/}" | tr '/' '_').o"
  compile_cxx "$src" "$obj" \
    "${GUI_INCLUDES[@]}" "${JANK_INCLUDES[@]}" "${JANK_DEFS[@]}" \
    -include "$ROOT/cpp/cosmo_shim.hpp"
  add "$obj"
done < <(find "$GEN_DIR" -name '*.cpp' | sort)

cosmoc++ "${objs[@]}" ${KIT_KEEP_SYMBOLS:+-g} $([ -n "${KIT_KEEP_SYMBOLS:-}" ] || echo -s) "${LINK_EXTRA[@]}" -Wl,--wrap=fflush -Wl,--wrap=fclose \
  -Wl,--whole-archive "$SYSROOT/lib/libjank-static-runtime.a" -Wl,--no-whole-archive \
  "${NET_LIBS[@]}" \
  "$SYSROOT/lib/libcpptrace.a" "$SYSROOT/lib/libgctba.a" "$SYSROOT/lib/libgc.a" \
  -lpthread -lm -o "$OUT_BIN"
if has_cap net/http; then
  [[ -s "$ROOT/vendor/net/cacert.pem" ]] || "$ROOT/scripts/fetch-net.sh"
  zip -qj "$OUT_BIN" "$ROOT/vendor/net/cacert.pem"
fi
echo "Built APE binary: $OUT_BIN ($(du -h "$OUT_BIN" | cut -f1))"
