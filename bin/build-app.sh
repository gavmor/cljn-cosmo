#!/usr/bin/env bash
# Kit driver: build every binary declared in $APP_DIR/app.edn.
# Host jank reads/validates the manifest (src/kit/manifest.jank);
# this script only executes the emitted plan. Toolchain pins live
# in the kit (mise.toml, scripts/fetch-*.sh) -- the app states only
# :kit/version.
#
# Usage: bin/build-app.sh <app-dir> [--fetch] [--sysroot]
set -euo pipefail
KIT="$(cd "$(dirname "$0")/.." && pwd)"
APP_DIR="$(cd "${1:?Usage: build-app.sh <app-dir> [--fetch] [--sysroot]}" && pwd)"
shift
for arg in "$@"; do
  case "$arg" in
    --fetch)
      "$KIT/scripts/fetch-host-jank.sh"
      "$KIT/scripts/fetch-vendor.sh"
      "$KIT/scripts/fetch-gui.sh"
      "$KIT/scripts/fetch-net.sh"
      "$KIT/scripts/fetch-json.sh" ;;
    --sysroot)
      "$KIT/scripts/build-sysroot.sh"
      "$KIT/scripts/build-net.sh"
      "$KIT/scripts/build-json.sh" ;;
    *) echo "unknown arg: $arg" >&2; exit 2 ;;
  esac
done
export APP_DIR
export SYSROOT="${SYSROOT:-$KIT/.cosmo-sysroot}"
export JANK_SRC_DIR="${JANK_SRC_DIR:-$KIT/vendor/clojurenative}"
export JANK_BIN="${JANK_BIN:-$KIT/.toolchain/host-jank/usr/local/bin/jank}"
if [[ "${KIT_PREBUILT:-0}" == "1" ]]; then
  if [[ ! -x "$JANK_BIN" || ! -f "$SYSROOT/lib/libjank-static-runtime.a" ]]; then
    echo "prebuilt kit incomplete at $KIT (missing host jank or sysroot); re-install kit or run --source-build" >&2
    exit 1
  fi
fi
export TMPDIR="${TMPDIR:-$APP_DIR/target/tmp}"
mkdir -p "$TMPDIR" "$APP_DIR/target"

PLAN="$("$JANK_BIN" --module-path "$KIT/src" run-main kit.manifest -- "$APP_DIR/app.edn")"
echo "$PLAN"
SOURCE_PATHS="$(awk -F'\t' '$1=="source-paths"{print $2}' <<<"$PLAN")"
export SOURCE_PATHS

while IFS=$'\t' read -r tag name kind entry caps; do
  [[ "$tag" == "binary" ]] || continue
  load_fn="jank_load_$(echo "$entry" | tr '.-' '__')"
  echo "==> $name ($kind, entry $entry, capabilities ${caps:-none})"
  GEN_DIR="$APP_DIR/target/gen-$name" "$KIT/scripts/emit-cpp.sh" "$entry"
  if [[ "$kind" == "gui" ]]; then
    GEN_DIR="$APP_DIR/target/gen-$name" \
    BUILD_DIR="$APP_DIR/target/obj-$name" \
    OUT_BIN="$APP_DIR/target/$name.com" \
    GUI_ENTRY_NS="$entry" GUI_ENTRY_LOAD_FN="$load_fn" \
    KIT_CAPABILITIES="$caps" \
      "$KIT/scripts/build-gui.sh"
  else
    GEN_DIR="$APP_DIR/target/gen-$name" \
    BUILD_DIR="$APP_DIR/target/obj-$name" \
    OUT_BIN="$APP_DIR/target/$name.com" \
    ENTRY_NS="$entry" ENTRY_LOAD_FN="$load_fn" \
    KIT_CAPABILITIES="$caps" \
      "$KIT/scripts/build-app.sh"
  fi
done <<<"$PLAN"
