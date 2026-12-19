#!/usr/bin/env bash
# Fetch pinned GUI deps into vendor/gui/ (gitignored).
# cosmo-sokol: gavmor fork of ludoplex (real macOS backend, BSD X11 dispatch)
# sokol:       pin from cosmo-sokol's submodule
# imgui:       1.91.5, pin from cosmo-sokol's cimgui submodule (we drop
#              cimgui itself and compile upstream C++ ImGui directly)
# implot:      v0.17
# imnodes:     Nelarius/imnodes, MIT, dependency-free node editor
# imsearch:    GuusKemperman/imsearch, MIT, search/autocomplete
# imgui-knobs: altschuler/imgui-knobs, MIT
# imgui_toggle: cmdwtf/imgui_toggle, 0BSD
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
mkdir -p "$ROOT/vendor/gui"

fetch() { # name url ref
  local dir="$ROOT/vendor/gui/$1"
  if [[ ! -d "$dir/.git" ]]; then
    git clone -q --filter=blob:none "$2" "$dir"
  fi
  git -C "$dir" fetch -q origin "$3" 2>/dev/null || true
  git -C "$dir" checkout -q "$3"
  echo "$1 $(git -C "$dir" rev-parse --short HEAD)"
}

fetch cosmo-sokol https://github.com/gavmor/cosmo-sokol c173eec2b79ab9a64bb404d2404c6140003f0048
fetch sokol https://github.com/floooh/sokol eaa1ca79a4004750e58cb51e0100d27f23e3e1ff
fetch imgui https://github.com/ocornut/imgui f401021d5a5d56fe2304056c391e78f81c8d4b8f
fetch implot https://github.com/epezent/implot v0.17
fetch imnodes https://github.com/Nelarius/imnodes 2d0c280b07b2f62b120034811cc6e41251673961
fetch imsearch https://github.com/GuusKemperman/imsearch 135611511230f58e2a85eef1a21c88be305dd892
fetch imgui-knobs https://github.com/altschuler/imgui-knobs 6b4b5923129c1e8fa4cd30f8c59439643d44f22f
fetch imgui-toggle https://github.com/cmdwtf/imgui_toggle 7c8898099a7ed84946dcaefd910e2ef983494fa1
