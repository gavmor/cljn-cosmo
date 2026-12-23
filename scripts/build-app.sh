#!/usr/bin/env bash
# Target-side link: compile generated C++ + ape_main.cpp with cosmoc++ and
# link against the sysroot static runtime into one APE binary.
set -euo pipefail
cd "$(dirname "$0")/.."
ROOT="$PWD"
SYSROOT="${SYSROOT:-$ROOT/.cosmo-sysroot}"
GEN_DIR="${GEN_DIR:-$ROOT/target/gen-cpp}"
BUILD_DIR="${BUILD_DIR:-$ROOT/target/cosmo-obj}"
OUT_BIN="${OUT_BIN:-$ROOT/target/portable-app.com}"
JANK_SRC_DIR="${JANK_SRC_DIR:-$ROOT/vendor/clojurenative}"
CR="$JANK_SRC_DIR/compiler+runtime"
export TMPDIR="${TMPDIR:-$ROOT/target/tmp}"
mkdir -p "$BUILD_DIR" "$TMPDIR" "$(dirname "$OUT_BIN")"

if ! command -v cosmoc++ >/dev/null && [[ -x "$ROOT/.toolchain/cosmocc/bin/cosmoc++" ]]; then
  export PATH="$ROOT/.toolchain/cosmocc/bin:$PATH"
fi

# Same include/define surface as scripts/build_runtime.py: generated code
# includes jank runtime headers directly.
INCLUDES=(
  -I"$CR/include/cpp" -I"$CR/third-party/nanobench/include"
  -I"$CR/third-party/folly" -I"$CR/third-party/bdwgc/include"
  -I"$CR/third-party/immer" -I"$CR/third-party/zip/src"
  -I"$CR/third-party/cpptrace/include"
  -I"$CR/third-party/boost-preprocessor/include"
  -I"$CR/third-party/boost-multiprecision/include"
  -I"$CR/third-party/boost-process/include"
  -I"$CR/third-party/stduuid/include" -I"$CR/third-party/json/include"
  -I"$GEN_DIR" -I"$ROOT/cpp" -I"$ROOT/cpp/stubs"
)
DEFS=(
  -DGC_THREADS -DPOINTER_MASK=0x0000FFFFFFFFFFFF
  -DIMMER_HAS_LIBGC=1 -DIMMER_TAGGED_NODE=0 -DHAVE_CXX14=1
  -DFOLLY_HAVE_JEMALLOC=0 -DFOLLY_HAVE_TCMALLOC=0
  -DFOLLY_ASSUME_NO_JEMALLOC=1 -DFOLLY_ASSUME_NO_TCMALLOC=1
  -DCPPTRACE_STATIC_DEFINE -DJANK_CLANG_MAJOR_VERSION='"23"' -DNDEBUG
)
OPT="${JANK_APP_OPT:--O0}" # generated clojure.core at -Os: minutes + OOM; runtime carries the size win
SECTIONS="-ffunction-sections -fdata-sections"

compile() { # src obj
  echo "  $1"
  if [[ -n "${SEQUENTIAL:-}" ]]; then
    # One arch at a time (memory-capped builders); -U__linux__ matches
    # the fat macro view. See build_runtime.py.
    local bindir; bindir="$(dirname "$(command -v cosmoc++)")"
    mkdir -p "$BUILD_DIR/.aarch64"
    "$bindir/x86_64-unknown-cosmo-c++" -U__linux__ -std=gnu++20 "$OPT" $SECTIONS -w -frtti -fexceptions \
      -include "$ROOT/cpp/cosmo_shim.hpp" "${DEFS[@]}" "${INCLUDES[@]}" \
      -c "$1" -o "$2"
    "$bindir/aarch64-unknown-cosmo-c++" -U__linux__ -std=gnu++20 "$OPT" $SECTIONS -w -frtti -fexceptions \
      -include "$ROOT/cpp/cosmo_shim.hpp" "${DEFS[@]}" "${INCLUDES[@]}" \
      -c "$1" -o "$BUILD_DIR/.aarch64/$(basename "$2")"
  else
    cosmoc++ -std=gnu++20 "$OPT" $SECTIONS -w -frtti -fexceptions \
      -include "$ROOT/cpp/cosmo_shim.hpp" "${DEFS[@]}" "${INCLUDES[@]}" \
      -c "$1" -o "$2"
  fi
}

# Entry namespace via env, like build-gui.sh GUI_ENTRY_*; ape_main.cpp
# already takes JANK_ENTRY_NS / JANK_ENTRY_LOAD_FN defines.
ENTRY_NS="${ENTRY_NS:-portable-app.core}"
ENTRY_LOAD_FN="${ENTRY_LOAD_FN:-jank_load_portable_app_core}"
DEFS+=(-DJANK_ENTRY_NS="\"$ENTRY_NS\"" -DJANK_ENTRY_LOAD_FN="$ENTRY_LOAD_FN")

objs=()
compile cpp/ape_main.cpp "$BUILD_DIR/ape_main_${ENTRY_LOAD_FN}.o"
objs+=("$BUILD_DIR/ape_main_${ENTRY_LOAD_FN}.o")
compile cpp/open_memstream.cpp "$BUILD_DIR/open_memstream.o"
objs+=("$BUILD_DIR/open_memstream.o")
compile cpp/fs_bridge.cpp "$BUILD_DIR/fs_bridge.o"
objs+=("$BUILD_DIR/fs_bridge.o")
while IFS= read -r src; do
  obj="$BUILD_DIR/$(echo "${src#"$GEN_DIR"/}" | tr '/' '_').o"
  compile "$src" "$obj"
  objs+=("$obj")
done < <(find "$GEN_DIR" -name '*.cpp' | sort)

# Whole-archive the jank runtime: generated code and the runtime reference
# each other, and module load functions must not be GC'd by the linker.
# (Upstream AOT link does the equivalent via --whole-archive on Linux.)
cosmoc++ "${objs[@]}" ${KIT_KEEP_SYMBOLS:+-g} $([ -n "$KIT_KEEP_SYMBOLS" ] || echo -s) -Wl,--wrap=fflush -Wl,--wrap=fclose \
  -Wl,--whole-archive "$SYSROOT/lib/libjank-static-runtime.a" -Wl,--no-whole-archive \
  "$SYSROOT/lib/libcpptrace.a" "$SYSROOT/lib/libgctba.a" "$SYSROOT/lib/libgc.a" \
  -lpthread -lm -o "$OUT_BIN"
echo "Built APE binary: $OUT_BIN ($(du -h "$OUT_BIN" | cut -f1))"
