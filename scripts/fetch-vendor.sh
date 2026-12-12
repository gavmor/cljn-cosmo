#!/usr/bin/env bash
# Vendor ClojureNative (formerly jank) at a pinned commit, plus only the
# submodules the static runtime needs. Skipped on purpose:
#   cppinterop (Clang JIT), isocline (REPL), doctest, clojure-test-suite.
set -euo pipefail
cd "$(dirname "$0")/.."
ROOT="$PWD"
DEST="${JANK_SRC_DIR:-$ROOT/vendor/clojurenative}"
# Pinned 2026-12-12: "Fix finding libraries in Windows (#1250)".
# The rename to ClojureNative was announced 2026-12-11; code, binary and
# .jank extension are still "jank" at this commit.
PIN="${JANK_PIN:-ea349dd1b86673a90b36daf778a60e9319c2aa65}"

if [[ ! -d "$DEST/.git" ]]; then
  mkdir -p "$(dirname "$DEST")"
  git clone https://github.com/clojurenative/clojurenative.git "$DEST"
fi
git -C "$DEST" fetch --depth 1 origin "$PIN" 2>/dev/null || git -C "$DEST" fetch origin
git -C "$DEST" checkout -q "$PIN"

subs=(
  compiler+runtime/third-party/bdwgc
  compiler+runtime/third-party/folly
  compiler+runtime/third-party/immer
  compiler+runtime/third-party/cpptrace
  compiler+runtime/third-party/boost-multiprecision
  compiler+runtime/third-party/boost-preprocessor
  compiler+runtime/third-party/boost-process
  compiler+runtime/third-party/stduuid
  compiler+runtime/third-party/zip
  compiler+runtime/third-party/json
)
git -C "$DEST" submodule update --init --depth 1 "${subs[@]}"
echo "vendored clojurenative @ $PIN"
