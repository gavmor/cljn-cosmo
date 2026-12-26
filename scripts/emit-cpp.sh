#!/usr/bin/env bash
# Host-side codegen: lower .jank namespaces to C++ with the native jank
# compiler. The generated .cpp files are then compiled by cosmoc++ in
# build-app.sh; nothing here links against the host runtime.
#
#   jank --module-path src --target-dir <dir> --output-target cpp \
#        compile-module <ns>
#
# Output lands in <dir>/_cache/<binary-version>/<ns path>.cpp; we collect
# it into $GEN_DIR/<ns path>.cpp.
#
# clojure.core special case: the distributed host binary is a phase-2
# build with clojure.core baked in behind a managed load fn, so
# `compile-module clojure.core` just calls that fn and emits nothing
# (loader_dynamic.cpp: managed_load_fns short-circuit). Upstream gets
# core.cpp from a phase-1 binary. Instead of building phase-1 (needs an
# LLVM CMake package the .deb does not ship), we compile an unmodified
# copy of core.jank as clojure.core2 -- core.jank has no ns form, the
# loader takes the ns from the path -- and rename core2 -> core in the
# generated C++. "core2" does not occur in core.jank, so the rename is
# exact. References the analyzer resolved against the host's real
# clojure.core and definitions compiled into clojure.core2 unify under
# the rename.
set -euo pipefail
cd "$(dirname "$0")/.."
ROOT="$PWD"
MAIN_NS="${1:?Usage: emit-cpp.sh <main-namespace>}"
JANK_BIN="${JANK_BIN:-$ROOT/.toolchain/host-jank/usr/local/bin/jank}"
JANK_SRC_DIR="${JANK_SRC_DIR:-$ROOT/vendor/clojurenative}"
GEN_DIR="${GEN_DIR:-$ROOT/target/gen-cpp}"
# Kit mode: APP_DIR is the consuming app; its sources live under
# $APP_DIR/<source-paths> (SOURCE_PATHS colon-separated, default src for
# consuming apps, examples for the kit's own sample apps), build scratch
# under $APP_DIR/target.
APP_DIR="${APP_DIR:-$ROOT}"
if [[ -z "${SOURCE_PATHS:-}" ]]; then
  if [[ "$APP_DIR" == "$ROOT" ]]; then
    SOURCE_PATHS="examples"
  else
    SOURCE_PATHS="src"
  fi
fi
export TMPDIR="${TMPDIR:-$ROOT/target/tmp}"
mkdir -p "$TMPDIR"

[[ -x "$JANK_BIN" ]] || { echo "host jank not found at $JANK_BIN (mise run fetch)" >&2; exit 1; }

rm -rf "$APP_DIR/target/gen-raw" "$APP_DIR/target/core-src"
mkdir -p "$GEN_DIR/clojure" "$APP_DIR/target/core-src/clojure" "$APP_DIR/target"

# 1. clojure.core via the core2 rename.
cp "$JANK_SRC_DIR/compiler+runtime/src/jank/clojure/core.jank" \
   "$APP_DIR/target/core-src/clojure/core2.jank"
echo "==> compile-module clojure.core2 (core.jank copy) -> cpp"
"$JANK_BIN" --module-path "$APP_DIR/target/core-src" \
  --target-dir "$APP_DIR/target/gen-raw" --output-target cpp \
  compile-module clojure.core2
core2_cpp="$(find "$APP_DIR/target/gen-raw" -name 'core2.cpp' | head -1)"
[[ -n "$core2_cpp" ]] || { echo "core2.cpp was not emitted" >&2; exit 1; }
sed 's/core2/core/g' "$core2_cpp" > "$GEN_DIR/clojure/core.cpp.tmp"
# Keep mtime when unchanged so incremental builds skip the 75k-line TU.
cmp -s "$GEN_DIR/clojure/core.cpp.tmp" "$GEN_DIR/clojure/core.cpp" 2>/dev/null \
  && rm "$GEN_DIR/clojure/core.cpp.tmp" \
  || mv "$GEN_DIR/clojure/core.cpp.tmp" "$GEN_DIR/clojure/core.cpp"

# 1b. clojure.string via the string2 rename (same baked-in managed load fn).
sed 's/(ns clojure\.string/(ns clojure.string2/' \
  "$JANK_SRC_DIR/compiler+runtime/src/jank/clojure/string.jank" \
  > "$APP_DIR/target/core-src/clojure/string2.jank"
echo "==> compile-module clojure.string2 (string.jank copy) -> cpp"
"$JANK_BIN" --module-path "$APP_DIR/target/core-src" \
  --target-dir "$APP_DIR/target/gen-raw" --output-target cpp \
  compile-module clojure.string2
str2_cpp="$(find "$APP_DIR/target/gen-raw" -name 'string2.cpp' | head -1)"
[[ -n "$str2_cpp" ]] || { echo "string2.cpp was not emitted" >&2; exit 1; }
sed 's/string2/string/g' "$str2_cpp" > "$GEN_DIR/clojure/string.cpp.tmp"
cmp -s "$GEN_DIR/clojure/string.cpp.tmp" "$GEN_DIR/clojure/string.cpp" 2>/dev/null \
  && rm "$GEN_DIR/clojure/string.cpp.tmp" \
  || mv "$GEN_DIR/clojure/string.cpp.tmp" "$GEN_DIR/clojure/string.cpp"

# 2. The application module and its dependencies.
echo "==> compile-module $MAIN_NS -> cpp"
MODULE_PATH=""
IFS=: read -ra _sp <<< "$SOURCE_PATHS"
for _d in "${_sp[@]}"; do MODULE_PATH="${MODULE_PATH:+$MODULE_PATH:}$APP_DIR/$_d"; done
# Kit library namespaces (kit.scenarios, kit.result, ...) live in $ROOT/src
# and resolve for every app; unrequired ones are not compiled into the binary.
MODULE_PATH="$MODULE_PATH:$ROOT/src"
"$JANK_BIN" --module-path "$MODULE_PATH" -I "$ROOT/cpp" \
  --target-dir "$APP_DIR/target/gen-raw" \
  --output-target cpp compile-module "$MAIN_NS"
emitted_list="$(mktemp)"
printf 'clojure/core.cpp\nclojure/string.cpp\n' > "$emitted_list"
while IFS= read -r cpp; do
  rel="${cpp#*\/_cache\/}"
  rel="${rel#*\/}"
  [[ "$rel" == "clojure/core2.cpp" || "$rel" == "clojure/string2.cpp" ]] && continue
  printf '%s\n' "$rel" >> "$emitted_list"
  mkdir -p "$GEN_DIR/$(dirname "$rel")"
  dst="$GEN_DIR/$rel"
  cmp -s "$cpp" "$dst" 2>/dev/null || cp "$cpp" "$dst"
done < <(find "$APP_DIR/target/gen-raw" -name '*.cpp' | sort)
while IFS= read -r old; do
  rel="${old#"$GEN_DIR"/}"
  grep -Fxq "$rel" "$emitted_list" || rm -f "$old"
done < <(find "$GEN_DIR" -name '*.cpp')
rm -f "$emitted_list"

echo "generated:"
find "$GEN_DIR" -name '*.cpp' -exec ls -lh {} \;

# Module registry for cpp/ape_main.cpp: namespace -> load function.
# Load-function naming is jank's module_to_load_function: dots and dashes
# become underscores, prefixed jank_load_ (clojure.core -> jank_load_clojure_core).
python3 - "$GEN_DIR" <<'PY'
import pathlib, sys
gen = pathlib.Path(sys.argv[1])
lines = []
for cpp in sorted(gen.rglob("*.cpp")):
    ns = ".".join(cpp.relative_to(gen).parts)[:-4].replace("_", "-")
    load = "jank_load_" + ns.replace(".", "_").replace("-", "_")
    lines.append(f'JANK_MODULE("{ns}", {load})')
(gen / "modules.inc").write_text("\n".join(lines) + "\n")
print("\n".join(lines))
PY
