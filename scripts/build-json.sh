#!/usr/bin/env bash
# Cross-compile opt-in :data/json static archive (libyyjson.a) into $SYSROOT/lib/.
set -euo pipefail
cd "$(dirname "$0")/.."
ROOT="$PWD"
SYSROOT="${SYSROOT:-$ROOT/.cosmo-sysroot}"
JSON_DIR="$ROOT/vendor/json"
export TMPDIR="${TMPDIR:-$ROOT/target/tmp}"
mkdir -p "$SYSROOT/lib/.aarch64" "$TMPDIR"

if ! command -v cosmocc >/dev/null && [[ -x "$ROOT/.toolchain/cosmocc/bin/cosmocc" ]]; then
  export PATH="$ROOT/.toolchain/cosmocc/bin:$PATH"
fi
COSMOCC="$(command -v cosmocc)"
COSMOAR="$(command -v cosmoar)"
BINDIR="$(dirname "$COSMOCC")"

[[ -f "$JSON_DIR/yyjson.c" ]] || "$ROOT/scripts/fetch-json.sh"

if [[ ! -f "$SYSROOT/lib/libyyjson.a" || ! -f "$SYSROOT/lib/.aarch64/libyyjson.a" || "${FORCE:-}" == "1" ]]; then
  echo "==> yyjson"
  mkdir -p "$ROOT/target/yyjson-obj/.aarch64"
  if [[ -n "${SEQUENTIAL:-}" ]]; then
    "$BINDIR/x86_64-unknown-cosmo-cc" -U__linux__ -Os -ffunction-sections -fdata-sections -w \
      -c "$JSON_DIR/yyjson.c" -o "$ROOT/target/yyjson-obj/yyjson.o"
    "$BINDIR/aarch64-unknown-cosmo-cc" -U__linux__ -Os -ffunction-sections -fdata-sections -w \
      -c "$JSON_DIR/yyjson.c" -o "$ROOT/target/yyjson-obj/.aarch64/yyjson.o"
  else
    "$COSMOCC" -Os -ffunction-sections -fdata-sections -w \
      -c "$JSON_DIR/yyjson.c" -o "$ROOT/target/yyjson-obj/yyjson.o"
  fi
  rm -f "$SYSROOT/lib/libyyjson.a" "$SYSROOT/lib/.aarch64/libyyjson.a"
  "$COSMOAR" qc "$SYSROOT/lib/libyyjson.a" "$ROOT/target/yyjson-obj/yyjson.o"
else
  echo "cached libyyjson.a in $SYSROOT/lib"
fi
