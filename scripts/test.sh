#!/usr/bin/env bash
# Unified host test runner for cljn-cosmo.
#
# Usage:
#   ./scripts/test.sh                      # run all jank (auto-discovered), Python, and C++ tests
#   ./scripts/test.sh kit.time-test ...    # run only specified jank clojure.test namespaces
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
JANK_BIN="${JANK_BIN:-$ROOT/.toolchain/host-jank/usr/local/bin/jank}"
TMPDIR="${TMPDIR:-$ROOT/target/tmp}"
mkdir -p "$TMPDIR"

[[ -x "$JANK_BIN" ]] || { echo "host jank not found at $JANK_BIN (run ./scripts/fetch-host-jank.sh)" >&2; exit 1; }

if [[ $# -gt 0 ]]; then
  echo "==> jank clojure.test ($*)"
  CPLUS_INCLUDE_PATH="$ROOT/cpp${CPLUS_INCLUDE_PATH:+:$CPLUS_INCLUDE_PATH}" \
    KIT_TEST_DIR="$ROOT/test" \
    "$JANK_BIN" --module-path "$ROOT/src:$ROOT/test" run-main kit.test-runner -- "$@"
  exit 0
fi

echo "==> jank clojure.test (auto-discovered under test/)"
CPLUS_INCLUDE_PATH="$ROOT/cpp${CPLUS_INCLUDE_PATH:+:$CPLUS_INCLUDE_PATH}" \
  KIT_TEST_DIR="$ROOT/test" \
  "$JANK_BIN" --module-path "$ROOT/src:$ROOT/test" run-main kit.test-runner

echo "==> Python kit launcher tests"
python3 -m unittest discover -s "$ROOT/test" -p 'test_*.py'

echo "==> C++ GUI bridge tests"
g++ -std=c++20 -Wall -Wextra -Werror -I"$ROOT/cpp" \
  "$ROOT/test/test_gui_bridge.cpp" -o "$TMPDIR/test_gui_bridge"
"$TMPDIR/test_gui_bridge"
