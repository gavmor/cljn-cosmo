#!/usr/bin/env python3
"""Package a prebuilt cljn-cosmo kit archive and versioned release manifest.

Separates building the kit (kit development / release CI) from using the kit
(app development). The produced archive contains everything needed to build
console and GUI apps without fetching upstream source trees or submodules.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import tarfile
from pathlib import Path
from typing import Iterable


SCHEMA_VERSION = 1

DEFAULT_CAPABILITIES = [
    "ui/core",
    "ui/plots",
    "ui/nodes",
    "ui/test-driver",
    "net/http",
    "data/json",
]

# Paths packaged from a built kit tree into the prebuilt archive.
# Only headers/scripts/prebuilt binaries/sysroot libs are included; .git
# directories and scratch target/ dirs are always excluded.
PACKAGE_PATHS = [
    "deps.edn",
    "deps",
    "bin",
    "src",
    "lib",
    "cpp",
    "scripts",
    ".toolchain/host-jank",
    ".toolchain/cosmocc",
    ".cosmo-sysroot",
    "vendor/clojurenative/compiler+runtime/include",
    "vendor/clojurenative/compiler+runtime/third-party",
    "vendor/clojurenative/compiler+runtime/src/jank/clojure/core.jank",
    "vendor/clojurenative/compiler+runtime/src/jank/clojure/string.jank",
    "vendor/gui",
    "vendor/net",
    "vendor/json",
]


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def _should_exclude(rel_parts: Iterable[str]) -> bool:
    for part in rel_parts:
        if part in {".git", ".github", "__pycache__", ".pytest_cache"}:
            return True
    return False


def _tar_filter(tarinfo: tarfile.TarInfo) -> tarfile.TarInfo | None:
    parts = Path(tarinfo.name).parts
    if _should_exclude(parts):
        return None
    return tarinfo


def package_kit(
    kit_root: Path,
    out_dir: Path,
    version: str,
    host: str = "linux-x86_64",
    base_url: str | None = None,
    abi: dict[str, str] | None = None,
    capabilities: list[str] | None = None,
) -> Path:
    """Create a versioned prebuilt kit tarball and release metadata JSON."""
    kit_root = Path(kit_root).resolve()
    out_dir = Path(out_dir).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)

    archive_name = f"cljn-cosmo-kit-{version}-{host}.tar.gz"
    archive_path = out_dir / archive_name

    with tarfile.open(archive_path, "w:gz") as tf:
        for rel in PACKAGE_PATHS:
            src = kit_root / rel
            if not src.exists():
                continue
            arcname = f"kit/{rel}"
            tf.add(src, arcname=arcname, recursive=True, filter=_tar_filter)

    digest = sha256_file(archive_path)
    if base_url is None:
        url = f"https://github.com/gavmor/cljn-cosmo/releases/download/v{version}/{archive_name}"
    else:
        url = f"{base_url.rstrip('/')}/{archive_name}"

    manifest_path = out_dir / "kit-release.json"
    if manifest_path.exists():
        manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    else:
        manifest = {
            "schema_version": SCHEMA_VERSION,
            "kit_version": version,
            "hosts": {},
        }

    manifest["schema_version"] = SCHEMA_VERSION
    manifest["kit_version"] = version
    manifest.setdefault("hosts", {})[host] = {
        "archive": archive_name,
        "url": url,
        "sha256": digest,
        "abi": abi or {"imgui_version": "1.91.5", "cosmocc_version": "5.1.0"},
        "capabilities": capabilities or list(DEFAULT_CAPABILITIES),
    }

    tmp_manifest = manifest_path.with_suffix(".json.tmp")
    tmp_manifest.write_text(json.dumps(manifest, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    os.replace(tmp_manifest, manifest_path)
    return manifest_path


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Package prebuilt cljn-cosmo kit archive.")
    parser.add_argument("--kit-root", type=Path, default=Path(__file__).resolve().parent.parent)
    parser.add_argument("--out-dir", type=Path, required=True)
    parser.add_argument("--version", required=True)
    parser.add_argument("--host", default="linux-x86_64")
    parser.add_argument("--base-url", default=None)
    args = parser.parse_args(argv)

    manifest_path = package_kit(
        kit_root=args.kit_root,
        out_dir=args.out_dir,
        version=args.version,
        host=args.host,
        base_url=args.base_url,
    )
    print(f"Packaged kit release manifest: {manifest_path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
