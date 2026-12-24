#!/usr/bin/env bash
# Fetch pinned networking dependencies into vendor/net/ (gitignored):
#   mbedTLS 3.6.8 LTS (Apache-2.0) — TLS 1.2/1.3, pure C99
#   cpp-httplib v0.72.0 (MIT)      — single-header HTTP/1.1 + mbedTLS client
#   ada-url v4.1.1 (Apache-2.0/MIT)— WHATWG URL parser amalgamation
#   Mozilla cacert.pem             — portable CA trust bundle packed into /zip/cacert.pem
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
DEST="$ROOT/vendor/net"
TMP="$ROOT/target/tmp"
mkdir -p "$DEST" "$TMP"

MBEDTLS_VER="3.6.8"
HTTPLIB_VER="v0.72.0"
HTTPLIB_SHA256="f80415b523826eba32ce12cbcea998e90b0af70074216335baa1b61c677e5ed6"
ADA_VER="v4.1.1"
ADA_H_SHA256="99fa32a2e31a61e17598775d9166d7e5b7e648b31e5f4b3b27de59dfb2951bf3"
ADA_CPP_SHA256="e693ea65504493eda3a8bbdd0453819256dcace6a50a0f46a8ab1db330f2e98a"

fetch_file() { # url out expected_sha256
  local url="$1" out="$2" sha="$3"
  if [[ -f "$out" ]] && { [[ -z "$sha" ]] || echo "${sha}  ${out}" | sha256sum -c - >/dev/null 2>&1; }; then
    echo "cached $(basename "$out")"
    return
  fi
  echo "fetching $(basename "$out")"
  curl -fsSL "$url" -o "$out"
  if [[ -n "$sha" ]]; then
    echo "${sha}  ${out}" | sha256sum -c -
  fi
}

if [[ ! -f "$DEST/mbedtls/include/mbedtls/ssl.h" ]]; then
  echo "fetching mbedtls-${MBEDTLS_VER}"
  tbz="$TMP/mbedtls-${MBEDTLS_VER}.tar.bz2"
  curl -fsSL "https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-${MBEDTLS_VER}/mbedtls-${MBEDTLS_VER}.tar.bz2" -o "$tbz"
  rm -rf "$DEST/mbedtls" "$DEST/mbedtls-${MBEDTLS_VER}"
  tar -xjf "$tbz" -C "$DEST"
  mv "$DEST/mbedtls-${MBEDTLS_VER}" "$DEST/mbedtls"
  rm -f "$tbz"
else
  echo "cached mbedtls-${MBEDTLS_VER}"
fi

fetch_file "https://raw.githubusercontent.com/yhirose/cpp-httplib/${HTTPLIB_VER}/httplib.h" \
  "$DEST/httplib.h" "$HTTPLIB_SHA256"
fetch_file "https://github.com/ada-url/ada/releases/download/${ADA_VER}/ada.h" \
  "$DEST/ada.h" "$ADA_H_SHA256"
fetch_file "https://github.com/ada-url/ada/releases/download/${ADA_VER}/ada.cpp" \
  "$DEST/ada.cpp" "$ADA_CPP_SHA256"

# Mozilla CA bundle (updated periodically upstream; refresh if absent or FORCE_CA=1).
if [[ ! -s "$DEST/cacert.pem" || "${FORCE_CA:-}" == "1" ]]; then
  echo "fetching cacert.pem"
  curl -fsSL "https://curl.se/ca/cacert.pem" -o "$DEST/cacert.pem"
else
  echo "cached cacert.pem"
fi
