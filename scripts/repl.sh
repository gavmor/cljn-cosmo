#!/usr/bin/env bash
# Start a host ClojureNative (jank) terminal + nREPL session wired to cljn-cosmo.
#
# Usage:
#   ./scripts/repl.sh [--port 7888]                  # kit REPL (src:test:examples)
#   ./scripts/repl.sh --app <app-dir> [--port 7888]  # app REPL (<app>/src:<app>/test:$KIT/src)
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
JANK_BIN="${JANK_BIN:-$ROOT/.toolchain/host-jank/usr/local/bin/jank}"

[[ -x "$JANK_BIN" ]] || { echo "host jank not found at $JANK_BIN (run ./scripts/fetch-host-jank.sh)" >&2; exit 1; }

APP_DIR=""
REPL_ARGS=()
while [[ $# -gt 0 ]]; do
  case "$1" in
    --app)
      APP_DIR="$(cd "${2:?--app requires a directory}" && pwd)"
      shift 2
      ;;
    *)
      REPL_ARGS+=("$1")
      shift
      ;;
  esac
done

if [[ -n "$APP_DIR" ]]; then
  MODULE_PATH=""
  if [[ -f "$APP_DIR/app.edn" ]]; then
    SP="$("$JANK_BIN" --module-path "$ROOT/src" run-main kit.manifest -- "$APP_DIR/app.edn" \
      | awk -F'\t' '$1=="source-paths"{print $2}')"
    IFS=: read -ra _sp <<< "${SP:-src}"
    for _d in "${_sp[@]}"; do
      MODULE_PATH="${MODULE_PATH:+$MODULE_PATH:}$APP_DIR/$_d"
    done
  else
    MODULE_PATH="$APP_DIR/src"
  fi
  if [[ -d "$APP_DIR/test" ]]; then
    MODULE_PATH="$MODULE_PATH:$APP_DIR/test"
  fi
  MODULE_PATH="$MODULE_PATH:$ROOT/src"
else
  MODULE_PATH="$ROOT/src:$ROOT/test:$ROOT/examples"
fi

export CPLUS_INCLUDE_PATH="$ROOT/cpp${CPLUS_INCLUDE_PATH:+:$CPLUS_INCLUDE_PATH}"
exec "$JANK_BIN" --module-path "$MODULE_PATH" repl "${REPL_ARGS[@]}"
