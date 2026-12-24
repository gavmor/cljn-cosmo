#!/usr/bin/env bash
# Fetch pinned yyjson 0.13.0 (MIT, pure ANSI C89, 2 files) into vendor/json/ (gitignored).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
DEST="$ROOT/vendor/json"
mkdir -p "$DEST"

YYJSON_VER="0.13.0"
YYJSON_H_SHA256="ef803cda5c06b8962face6dfa39c3284b3bcf3e73f4d7317664690cc779679ca"
YYJSON_C_SHA256="d2d58ef0a3b2267862dc363832c4f3185fd375aea933d5d3419d1a940d6ece2e"

fetch_file() { # url out sha256
  local url="$1" out="$2" sha="$3"
  if [[ -f "$out" ]] && echo "${sha}  ${out}" | sha256sum -c - >/dev/null 2>&1; then
    echo "cached $(basename "$out")"
    return
  fi
  echo "fetching $(basename "$out")"
  curl -fsSL "$url" -o "$out"
  echo "${sha}  ${out}" | sha256sum -c -
}

fetch_file "https://raw.githubusercontent.com/ibireme/yyjson/${YYJSON_VER}/src/yyjson.h" \
  "$DEST/yyjson.h" "$YYJSON_H_SHA256"
fetch_file "https://raw.githubusercontent.com/ibireme/yyjson/${YYJSON_VER}/src/yyjson.c" \
  "$DEST/yyjson.c" "$YYJSON_C_SHA256"
