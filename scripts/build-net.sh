#!/usr/bin/env bash
# Cross-compile opt-in :net/http static dependencies into $SYSROOT/lib/:
#   libmbedtls.a, libmbedx509.a, libmbedcrypto.a  (mbedTLS 3.6.8, MBEDTLS_THREADING_C)
#   libada.a                                      (ada-url v4.1.1 WHATWG URL parser)
#
# Only linked into binaries that declare :net/http in app.edn :capabilities.
set -euo pipefail
cd "$(dirname "$0")/.."
ROOT="$PWD"
SYSROOT="${SYSROOT:-$ROOT/.cosmo-sysroot}"
NET_DIR="$ROOT/vendor/net"
export TMPDIR="${TMPDIR:-$ROOT/target/tmp}"
mkdir -p "$SYSROOT/lib/.aarch64" "$SYSROOT/include" "$TMPDIR"

if ! command -v cosmoc++ >/dev/null && [[ -x "$ROOT/.toolchain/cosmocc/bin/cosmoc++" ]]; then
  export PATH="$ROOT/.toolchain/cosmocc/bin:$PATH"
fi
COSMOCC="$(command -v cosmocc)"
COSMOCXX="$(command -v cosmoc++)"
COSMOAR="$(command -v cosmoar)"
BINDIR="$(dirname "$COSMOCXX")"

[[ -f "$NET_DIR/mbedtls/include/mbedtls/ssl.h" ]] || "$ROOT/scripts/fetch-net.sh"

# Enable thread-safe mbedTLS (required by cpp-httplib when used from worker threads).
cat > "$SYSROOT/include/mbedtls_user_config.h" <<'EOF'
#pragma once
#define MBEDTLS_THREADING_C
#define MBEDTLS_THREADING_PTHREAD
EOF

if [[ ! -f "$SYSROOT/lib/libmbedtls.a" || ! -f "$SYSROOT/lib/.aarch64/libmbedtls.a" || "${FORCE:-}" == "1" ]]; then
  echo "==> mbedtls (MBEDTLS_THREADING_C)"
  cmake -S "$NET_DIR/mbedtls" -B "$ROOT/target/mbedtls-build" \
    -DCMAKE_C_COMPILER="$COSMOCC" \
    -DCMAKE_AR="$COSMOAR" -DCMAKE_RANLIB=/bin/true \
    -DCMAKE_C_COMPILER_AR="$COSMOAR" -DCMAKE_C_COMPILER_RANLIB=/bin/true \
    -DCMAKE_BUILD_TYPE=Release \
    -DENABLE_TESTING=OFF -DENABLE_PROGRAMS=OFF -DUSE_SHARED_MBEDTLS_LIBRARY=OFF \
    -DCMAKE_C_FLAGS="-Os -ffunction-sections -fdata-sections -w -DMBEDTLS_USER_CONFIG_FILE='\"$SYSROOT/include/mbedtls_user_config.h\"'" >/dev/null
  cmake --build "$ROOT/target/mbedtls-build" -j"$(nproc)" --target mbedtls mbedx509 mbedcrypto
  for lib in libmbedtls.a libmbedx509.a libmbedcrypto.a; do
    cp "$ROOT/target/mbedtls-build/library/$lib" "$SYSROOT/lib/$lib"
    cp "$ROOT/target/mbedtls-build/library/.aarch64/$lib" "$SYSROOT/lib/.aarch64/$lib"
  done
else
  echo "cached mbedtls in $SYSROOT/lib"
fi

if [[ ! -f "$SYSROOT/lib/libada.a" || ! -f "$SYSROOT/lib/.aarch64/libada.a" || "${FORCE:-}" == "1" ]]; then
  echo "==> ada-url"
  mkdir -p "$ROOT/target/ada-obj/.aarch64"
  if [[ -n "${SEQUENTIAL:-}" ]]; then
    "$BINDIR/x86_64-unknown-cosmo-c++" -U__linux__ -std=gnu++20 -Os -ffunction-sections -fdata-sections -w \
      -c "$NET_DIR/ada.cpp" -o "$ROOT/target/ada-obj/ada.o"
    "$BINDIR/aarch64-unknown-cosmo-c++" -U__linux__ -std=gnu++20 -Os -ffunction-sections -fdata-sections -w \
      -c "$NET_DIR/ada.cpp" -o "$ROOT/target/ada-obj/.aarch64/ada.o"
  else
    "$COSMOCXX" -std=gnu++20 -Os -ffunction-sections -fdata-sections -w \
      -c "$NET_DIR/ada.cpp" -o "$ROOT/target/ada-obj/ada.o"
  fi
  rm -f "$SYSROOT/lib/libada.a" "$SYSROOT/lib/.aarch64/libada.a"
  "$COSMOAR" qc "$SYSROOT/lib/libada.a" "$ROOT/target/ada-obj/ada.o"
else
  echo "cached libada.a in $SYSROOT/lib"
fi
