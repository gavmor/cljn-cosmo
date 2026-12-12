#!/usr/bin/env bash
# Cross-compile the target-side static runtime into $SYSROOT with cosmoc++:
#   libgc.a / libgctba.a   vendored bdwgc (jank-lang fork, has COSMO support)
#   libcpptrace.a          vendored cpptrace, symbols=NOTHING, unwind=_Unwind
#   libjank-static-runtime.a  scripts/build_runtime.py (see its docstring)
#
# cosmocc/cosmoc++/cosmoar/cmake are expected on PATH (mise install), but
# .toolchain/cosmocc/bin is used as a fallback so the script also works
# without mise.
set -euo pipefail
cd "$(dirname "$0")/.."
ROOT="$PWD"
export SYSROOT="${SYSROOT:-$ROOT/.cosmo-sysroot}"
export JANK_SRC_DIR="${JANK_SRC_DIR:-$ROOT/vendor/clojurenative}"
export TMPDIR="${TMPDIR:-$ROOT/target/tmp}"
mkdir -p "$SYSROOT/lib" "$TMPDIR"
CR="$JANK_SRC_DIR/compiler+runtime"

if ! command -v cosmoc++ >/dev/null && [[ -x "$ROOT/.toolchain/cosmocc/bin/cosmoc++" ]]; then
  export PATH="$ROOT/.toolchain/cosmocc/bin:$PATH"
fi
COSMOCC="$(command -v cosmocc)"
COSMOCXX="$(command -v cosmoc++)"
COSMOAR="$(command -v cosmoar)"
export COSMOCC COSMOCXX COSMOAR
echo "cosmoc++: $COSMOCXX"
python3 scripts/patch-vendor.py

# CMake + fat cosmocc: CMAKE_RANLIB must be an absolute path (/bin/true works;
# the zip's cosmoranlib is not executable), and the *_COMPILER_AR/RANLIB
# variables are the ones that actually land in link.txt.
cmake_cosmo() { # src build extra...
  local src="$1" build="$2"; shift 2
  cmake -S "$src" -B "$build" \
    -DCMAKE_C_COMPILER="$COSMOCC" -DCMAKE_CXX_COMPILER="$COSMOCXX" \
    -DCMAKE_AR="$COSMOAR" -DCMAKE_RANLIB=/bin/true \
    -DCMAKE_C_COMPILER_AR="$COSMOAR" -DCMAKE_CXX_COMPILER_AR="$COSMOAR" \
    -DCMAKE_C_COMPILER_RANLIB=/bin/true -DCMAKE_CXX_COMPILER_RANLIB=/bin/true \
    -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF "$@"
}

# 1. Boehm GC. Options mirror upstream cmake/dependency/bdwgc.cmake, except:
#    threads discovery and parallel mark are OFF. gcconfig.h already undefs
#    PARALLEL_MARK on COSMO ("deadlock occurs in markers"); discovery is off
#    because jank registers future threads explicitly.
#    Known issue: GC_unregister_my_thread() segfaults under Cosmopolitan
#    (see README "GC checkpoint"); gctest also fails in its child process,
#    which upstream gcconfig.h FIXME already notes for COSMO.
if [[ ! -f "$SYSROOT/lib/libgc.a" || "${FORCE:-}" == 1 ]]; then
  echo "==> bdwgc"
  cmake_cosmo "$CR/third-party/bdwgc" "$ROOT/target/bdwgc-build" \
    -DGC_BUILD_SHARED_LIBS=OFF -Denable_cplusplus=ON -Dbuild_cord=OFF \
    -Denable_docs=OFF -Denable_threads=ON -Denable_threads_discovery=OFF \
    -Denable_parallel_mark=OFF -Denable_large_config=ON \
    -Denable_throw_bad_alloc_library=ON \
    -DCMAKE_C_FLAGS="-w -DPOINTER_MASK=0x0000FFFFFFFFFFFF" \
    -DCMAKE_CXX_FLAGS="-w -DPOINTER_MASK=0x0000FFFFFFFFFFFF" >/dev/null
  cmake --build "$ROOT/target/bdwgc-build" -j"$(nproc)" --target gc gctba
  cp "$ROOT/target/bdwgc-build/libgc.a" "$ROOT/target/bdwgc-build/libgctba.a" "$SYSROOT/lib/"
  # Fat archives are pairs: lib/<name>.a + lib/.aarch64/<name>.a.
  mkdir -p "$SYSROOT/lib/.aarch64"
  cp "$ROOT/target/bdwgc-build/.aarch64/libgc.a" "$ROOT/target/bdwgc-build/.aarch64/libgctba.a" "$SYSROOT/lib/.aarch64/"
fi

# 2. cpptrace, subset-compiled like folly. Its CMake builds every TU and
#    lets defines empty them out, but binary/elf.cpp is guarded only by
#    IS_LINUX and cosmo's elf.h has no Elf32_* types; binary/object.cpp
#    needs dladdr/Dl_info, which cosmo's dlfcn.h does not declare. With
#    symbols=NOTHING neither is reachable, so we compile only the TUs
#    that are: raw traces via _Unwind, cxxabi demangling, no symbolisation.
if [[ ! -f "$SYSROOT/lib/libcpptrace.a" || "${FORCE:-}" == 1 ]]; then
  echo "==> cpptrace (subset)"
  mkdir -p "$ROOT/target/cpptrace-obj"
  cpptrace_srcs=(
    src/cpptrace.cpp src/ctrace.cpp src/exceptions.cpp src/formatting.cpp
    src/from_current.cpp src/logging.cpp src/options.cpp src/utils.cpp
    src/prune_symbol.cpp src/demangle/demangle_with_cxxabi.cpp
    src/binary/safe_dl.cpp src/snippets/snippet.cpp
    src/symbols/symbols_core.cpp src/symbols/symbols_with_nothing.cpp
    src/unwind/unwind_with_unwind.cpp
    src/utils/io/file.cpp src/utils/io/memory_file_view.cpp
    src/utils/error.cpp src/utils/microfmt.cpp src/utils/replace_all.cpp
    src/utils/string_view.cpp src/utils/utils.cpp
    src/platform/memory_mapping.cpp
  )
  objs=()
  for src in "${cpptrace_srcs[@]}"; do
    obj="$ROOT/target/cpptrace-obj/$(echo "$src" | tr '/' '_').o"
    "$COSMOCXX" -std=c++20 -O1 -w \
      -DCPPTRACE_STATIC_DEFINE -DCPPTRACE_NO_STD_FORMAT \
      -DCPPTRACE_GET_SYMBOLS_WITH_NOTHING -DCPPTRACE_UNWIND_WITH_UNWIND \
      -DCPPTRACE_DEMANGLE_WITH_CXXABI \
      -I"$CR/third-party/cpptrace/include" -I"$CR/third-party/cpptrace/src" \
      -c "$CR/third-party/cpptrace/$src" -o "$obj"
    objs+=("$obj")
  done
  # Object-info/JIT stubs (binary/object.cpp needs dladdr; see file).
  "$COSMOCXX" -std=c++20 -O1 -w -DCPPTRACE_STATIC_DEFINE \
    -I"$CR/third-party/cpptrace/include" \
    -c "$ROOT/cpp/cpptrace_stubs.cpp" -o "$ROOT/target/cpptrace-obj/cpptrace_stubs.o"
  objs+=("$ROOT/target/cpptrace-obj/cpptrace_stubs.o")
  rm -f "$SYSROOT/lib/libcpptrace.a" "$SYSROOT/lib/.aarch64/libcpptrace.a"
  "$COSMOAR" qc "$SYSROOT/lib/libcpptrace.a" "${objs[@]}"
fi

# 3. jank common+static runtime.
echo "==> jank static runtime"
python3 scripts/build_runtime.py
ls -lh "$SYSROOT/lib/"
