#!/usr/bin/env bash
# Fetch the host jank compiler (native Linux, embeds Clang/LLVM).
# It only ever runs on the build machine, to lower .jank -> .cpp.
#
# We extract the Ubuntu PPA .deb under .toolchain/ instead of apt-installing:
# the binary is relocatable (rpath is $ORIGIN-relative, resource dir is
# ../lib/jank/0.1 relative to bin/), and extraction survives environments
# where /usr is ephemeral. Its declared Depends still apply at runtime:
#   gcc, libbz2-dev, libzstd-dev, libxml2-dev, libstdc++-14-dev,
#   zlib1g-dev, libboost-all-dev
# In practice the PCH build needs the libstdc++-14 headers (the baked-in
# JIT include paths point at gcc-14); without them clang dies with
# "'stdlib.h' file not found" and then segfaults.
set -euo pipefail
cd "$(dirname "$0")/.."
ROOT="$PWD"
DEST="$ROOT/.toolchain/host-jank"
CODENAME="${JANK_PPA_CODENAME:-noble}"
mkdir -p "$ROOT/target/tmp"
export TMPDIR="${TMPDIR:-$ROOT/target/tmp}"

if [[ -x "$DEST/usr/local/bin/jank" ]]; then
  echo "host jank already present: $DEST/usr/local/bin/jank"
  exit 0
fi

# Resolve the current .deb from the PPA index (filename is unversioned:
# jank_0.1-<codename>_amd64.deb, rebuilt continuously).
index="$(curl -fsSL "https://ppa.jank-lang.org/dists/${CODENAME}/main/binary-amd64/Packages")"
filename="$(awk '/^Filename:/{print $2}' <<<"$index" | head -1)"
sha256="$(awk '/^SHA256:/{print $2}' <<<"$index" | head -1)"
[[ -n "$filename" && -n "$sha256" ]] || { echo "could not parse PPA index" >&2; exit 1; }

deb="$TMPDIR/jank-host.deb"
curl -fsSL "https://ppa.jank-lang.org/${filename}" -o "$deb"
echo "${sha256}  ${deb}" | sha256sum -c -
mkdir -p "$DEST"
dpkg-deb -x "$deb" "$DEST"
rm -f "$deb"
if ! "$DEST/usr/local/bin/jank" print-binary-version >/dev/null; then
  echo "host jank failed to run; missing shared libraries:" >&2
  ldd "$DEST/usr/local/bin/jank" 2>&1 | grep "not found" >&2 || true
  exit 1
fi
echo "host jank ready: $DEST/usr/local/bin/jank"
echo "note: needs libstdc++-14-dev et al. installed (see header of this script)"
