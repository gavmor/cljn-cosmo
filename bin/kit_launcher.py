#!/usr/bin/env python3
"""App-facing cljn-cosmo launcher (Functional Core / Imperative Shell).

Resolves the pinned :kit/version from app.edn without requiring host jank,
checks host prerequisites with actionable diagnostics, verifies and caches
prebuilt kit artifacts atomically, and builds the app without fetching source
trees unless --source-build is explicitly requested.
"""

from __future__ import annotations

import argparse
import contextlib
import fcntl
import hashlib
import json
import os
import platform
import re
import shutil
import stat
import subprocess
import sys
import tarfile
import tempfile
import urllib.request
from pathlib import Path
from typing import Any


DEFAULT_RELEASE_BASE = "https://github.com/gavmor/cljn-cosmo/releases/download"


class EdnParseError(ValueError):
    """Raised when app.edn is malformed or contains disallowed reader forms."""


class UnsafeArchiveError(ValueError):
    """Raised when a release archive contains path traversal or escaping links."""


class VerificationError(RuntimeError):
    """Raised when an artifact or manifest fails integrity verification."""


# ============================================================================
# Functional Core (pure data transformations, zero I/O)
# ============================================================================


def _tokenize_edn(text: str) -> list[tuple[str, str]]:
    tokens: list[tuple[str, str]] = []
    i = 0
    n = len(text)
    while i < n:
        ch = text[i]
        if ch in " \t\r\n,":
            i += 1
            continue
        if ch == ";":
            while i < n and text[i] != "\n":
                i += 1
            continue
        if ch == "#":
            if i + 1 < n and text[i + 1] == "{":
                tokens.append(("SET_OPEN", "#{"))
                i += 2
                continue
            if i + 1 < n and text[i + 1] == "=":
                raise EdnParseError("reader eval (#=) is forbidden in app.edn")
            raise EdnParseError(f"unsupported dispatch reader macro at offset {i}")
        if ch in "{}[]":
            tokens.append((ch, ch))
            i += 1
            continue
        if ch == '"':
            i += 1
            buf: list[str] = []
            while i < n and text[i] != '"':
                if text[i] == "\\":
                    i += 1
                    if i >= n:
                        raise EdnParseError("unterminated string escape")
                    esc = text[i]
                    buf.append({"n": "\n", "t": "\t", "r": "\r", '"': '"', "\\": "\\"}.get(esc, esc))
                else:
                    buf.append(text[i])
                i += 1
            if i >= n or text[i] != '"':
                raise EdnParseError("unterminated string literal")
            i += 1
            tokens.append(("STRING", "".join(buf)))
            continue
        # Atom: keyword, symbol, bool, nil, number
        start = i
        while i < n and text[i] not in ' \t\r\n,{}[]";':
            i += 1
        atom = text[start:i]
        if atom.startswith(":"):
            if len(atom) < 2:
                raise EdnParseError("empty keyword")
            tokens.append(("KEYWORD", atom[1:]))
        else:
            tokens.append(("ATOM", atom))
    return tokens


def parse_app_edn(text: str) -> dict[str, Any]:
    """Pure safe EDN parser for app.edn (no eval, no jank required)."""
    tokens = _tokenize_edn(text)
    pos = 0

    def parse_val() -> Any:
        nonlocal pos
        if pos >= len(tokens):
            raise EdnParseError("unexpected EOF")
        kind, val = tokens[pos]
        pos += 1
        if kind == "STRING":
            return val
        if kind == "KEYWORD":
            return val
        if kind == "ATOM":
            if val == "true":
                return True
            if val == "false":
                return False
            if val == "nil":
                return None
            return val
        if kind == "[":
            items = []
            while pos < len(tokens) and tokens[pos][0] != "]":
                items.append(parse_val())
            if pos >= len(tokens) or tokens[pos][0] != "]":
                raise EdnParseError("unterminated vector")
            pos += 1
            return items
        if kind == "SET_OPEN":
            items_set = set()
            while pos < len(tokens) and tokens[pos][0] != "}":
                items_set.add(parse_val())
            if pos >= len(tokens) or tokens[pos][0] != "}":
                raise EdnParseError("unterminated set")
            pos += 1
            return items_set
        if kind == "{":
            mapping: dict[Any, Any] = {}
            while pos < len(tokens) and tokens[pos][0] != "}":
                k = parse_val()
                if pos >= len(tokens) or tokens[pos][0] == "}":
                    raise EdnParseError("odd number of forms in map")
                v = parse_val()
                mapping[k] = v
            if pos >= len(tokens) or tokens[pos][0] != "}":
                raise EdnParseError("unterminated map")
            pos += 1
            return mapping
        raise EdnParseError(f"unexpected token {kind!r}")

    root = parse_val()
    if pos != len(tokens):
        raise EdnParseError("trailing tokens after top-level map")
    if not isinstance(root, dict):
        raise EdnParseError("top-level app.edn form must be a map")
    return root


_SHA256_RE = re.compile(r"^[0-9a-fA-F]{64}$")


def is_valid_sha256(value: Any) -> bool:
    return isinstance(value, str) and bool(_SHA256_RE.match(value))


def artifact_cache_key(kit_version: str, host: str, sha256: str) -> str:
    """Pure cache key derived from version, host, and artifact digest."""
    return f"{kit_version}/{host}-{sha256[:16]}"


def resolve_plan(
    manifest: dict[str, Any],
    release_meta: dict[str, Any] | None,
    host: str,
    cache_state: dict[str, dict[str, Any]],
    mode: str = "prebuilt",
) -> tuple[str, Any]:
    """Pure planner: validates independent errors (Validated) and returns plan data.

    Returns ("ok", plan_dict) or ("err", [error_dict, ...]).
    Never silently falls back to a source build.
    """
    errors: list[dict[str, Any]] = []

    app_name = manifest.get("app/name")
    kit_version = manifest.get("kit/version")
    binaries = manifest.get("binaries")

    if not isinstance(app_name, str) or not app_name.strip():
        errors.append({
            "code": "manifest/missing-app-name",
            "msg": ":app/name must be a non-blank string",
        })
    if not isinstance(kit_version, str) or not kit_version.strip():
        errors.append({
            "code": "manifest/missing-kit-version",
            "msg": ":kit/version must be a non-blank string",
        })
    if not isinstance(binaries, list) or len(binaries) == 0:
        errors.append({
            "code": "manifest/missing-binaries",
            "msg": ":binaries must be a non-empty vector",
        })
    if mode not in {"prebuilt", "offline", "source"}:
        errors.append({
            "code": "cli/invalid-mode",
            "msg": f"unsupported mode: {mode}",
        })

    if mode == "source":
        if errors:
            return ("err", errors)
        return ("ok", {
            "kit_version": kit_version,
            "host": host,
            "mode": "source",
            "actions": [
                {"type": "source/build", "kit_version": kit_version, "host": host},
            ],
        })

    # Prebuilt or offline mode requires matching release metadata + host entry.
    host_entry = None
    if not isinstance(release_meta, dict):
        errors.append({
            "code": "kit/missing-release-manifest",
            "msg": "release metadata manifest is required for prebuilt builds",
            "hint": "Provide --release-manifest or check network access; use --source-build for an explicit source build.",
        })
    else:
        meta_ver = release_meta.get("kit_version")
        if isinstance(kit_version, str) and kit_version.strip() and meta_ver != kit_version:
            errors.append({
                "code": "kit/version-mismatch",
                "msg": f"release manifest version {meta_ver!r} does not match app.edn :kit/version {kit_version!r}",
            })
        hosts = release_meta.get("hosts", {})
        if not isinstance(hosts, dict) or host not in hosts:
            supported = sorted(hosts.keys()) if isinstance(hosts, dict) else []
            errors.append({
                "code": "kit/unsupported-host",
                "msg": f"no prebuilt kit artifact for host {host!r} (version {kit_version!r})",
                "host": host,
                "supported": supported,
                "hint": f"Use a supported build host ({', '.join(supported) or 'none'}) or pass --source-build.",
            })
        else:
            host_entry = hosts[host]
            if not is_valid_sha256(host_entry.get("sha256")):
                errors.append({
                    "code": "kit/invalid-sha256",
                    "msg": f"release manifest sha256 for host {host!r} must be a 64-character hex digest",
                })

    if errors:
        return ("err", errors)

    assert isinstance(kit_version, str) and host_entry is not None
    sha256 = str(host_entry["sha256"]).lower()
    cache_key = artifact_cache_key(kit_version, host, sha256)
    cached = cache_state.get(cache_key)

    if cached and cached.get("verified"):
        return ("ok", {
            "kit_version": kit_version,
            "host": host,
            "mode": mode,
            "cache_key": cache_key,
            "artifact": host_entry,
            "actions": [
                {"type": "cache/use", "cache_key": cache_key},
                {"type": "build/app", "cache_key": cache_key},
            ],
        })

    if mode == "offline":
        return ("err", [{
            "code": "kit/offline-cache-miss",
            "msg": f"kit {kit_version} for {host} is not in the local cache (offline mode)",
            "cache_key": cache_key,
            "hint": "Re-run without --offline to download verified prebuilt artifacts, or use --source-build explicitly.",
        }])

    return ("ok", {
        "kit_version": kit_version,
        "host": host,
        "mode": mode,
        "cache_key": cache_key,
        "artifact": host_entry,
        "actions": [
            {
                "type": "artifact/download-and-install",
                "cache_key": cache_key,
                "url": host_entry["url"],
                "sha256": sha256,
            },
            {"type": "build/app", "cache_key": cache_key},
        ],
    })


HOST_DEP_HINTS = {
    "tar": "Install GNU tar (e.g. `sudo apt-get install tar`).",
    "curl": "Install curl for downloading release artifacts (e.g. `sudo apt-get install curl`).",
    "g++": "Install g++ / libstdc++ development headers required by host jank JIT (e.g. `sudo apt-get install g++-14 libstdc++-14-dev`).",
}


def evaluate_host_dependencies(probes: dict[str, str | None], offline: bool = False) -> dict[str, Any]:
    """Pure evaluator for host prerequisites with actionable diagnostics."""
    required = ["tar", "g++"]
    if not offline:
        required.append("curl")

    missing = []
    present = []
    for name in required:
        path = probes.get(name)
        if path:
            present.append({"name": name, "path": path})
        else:
            missing.append({
                "name": name,
                "hint": HOST_DEP_HINTS.get(name, f"Install {name} and ensure it is on PATH."),
            })
    return {"ok": len(missing) == 0, "present": present, "missing": missing}


# ============================================================================
# Imperative Shell (I/O, locking, verification, atomic install, subprocesses)
# ============================================================================


def detect_host_triple() -> str:
    sys_name = platform.system().lower()
    machine = platform.machine().lower()
    arch_map = {"amd64": "x86_64", "x86_64": "x86_64", "arm64": "aarch64", "aarch64": "aarch64"}
    return f"{sys_name}-{arch_map.get(machine, machine)}"


def default_cache_dir() -> Path:
    xdg = os.environ.get("XDG_CACHE_HOME")
    base = Path(xdg) if xdg else Path.home() / ".cache"
    return base / "cljn-cosmo"


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def safe_extract_tar(archive_path: Path, dest_dir: Path) -> None:
    """Safely extract tar archive, rejecting traversal, special files, and suid/sgid bits."""
    dest_root = dest_dir.resolve()
    dest_root.mkdir(parents=True, exist_ok=True)
    with tarfile.open(archive_path, "r:*") as tf:
        members = tf.getmembers()
        for m in members:
            if m.isdev() or m.ischr() or m.isblk() or m.isfifo():
                raise UnsafeArchiveError(f"archive contains disallowed special file: {m.name}")
            member_path = (dest_root / m.name).resolve()
            if not (member_path == dest_root or dest_root in member_path.parents):
                raise UnsafeArchiveError(f"archive member escapes destination: {m.name}")
            if m.issym() or m.islnk():
                link_target = (member_path.parent / m.linkname).resolve()
                if not (link_target == dest_root or dest_root in link_target.parents):
                    raise UnsafeArchiveError(f"archive link escapes destination: {m.name} -> {m.linkname}")
            m.mode &= ~(stat.S_ISUID | stat.S_ISGID)
        tf.extractall(path=dest_root, members=members, filter="data")


@contextlib.contextmanager
def _file_lock(lock_path: Path):
    """Single-resource bracket for a per-artifact filesystem lock."""
    lock_path.parent.mkdir(parents=True, exist_ok=True)
    fd = os.open(str(lock_path), os.O_CREAT | os.O_RDWR, 0o644)
    try:
        fcntl.flock(fd, fcntl.LOCK_EX)
        yield
    finally:
        try:
            fcntl.flock(fd, fcntl.LOCK_UN)
        finally:
            os.close(fd)


def _is_verified_marker(marker: Path, expected_sha256: str | None = None) -> bool:
    if not marker.is_file():
        return False
    try:
        data = json.loads(marker.read_text(encoding="utf-8"))
    except (OSError, ValueError, TypeError):
        return False
    if not isinstance(data, dict):
        return False
    sha = data.get("sha256")
    if not is_valid_sha256(sha):
        return False
    if expected_sha256 is not None and sha.lower() != expected_sha256.lower():
        return False
    return True


def scan_cache(cache_dir: Path) -> dict[str, dict[str, Any]]:
    state: dict[str, dict[str, Any]] = {}
    kits_dir = cache_dir / "kits"
    if not kits_dir.exists():
        return state
    for ver_dir in kits_dir.iterdir():
        if not ver_dir.is_dir():
            continue
        for entry_dir in ver_dir.iterdir():
            if not entry_dir.is_dir():
                continue
            marker = entry_dir / ".verified"
            key = f"{ver_dir.name}/{entry_dir.name}"
            state[key] = {"verified": _is_verified_marker(marker), "path": str(entry_dir)}
    return state


def load_release_manifest(source: str, expected_sha256: str | None = None) -> dict[str, Any]:
    if source.startswith(("http://", "https://", "file://")):
        with urllib.request.urlopen(source, timeout=30) as resp:
            raw = resp.read()
    else:
        raw = Path(source).read_bytes()

    if expected_sha256:
        actual = hashlib.sha256(raw).hexdigest()
        if actual != expected_sha256.lower():
            raise VerificationError(
                f"release manifest sha256 mismatch: expected {expected_sha256}, got {actual}"
            )
    return json.loads(raw.decode("utf-8"))


def _download_to(url: str, dest: Path) -> None:
    with urllib.request.urlopen(url, timeout=120) as resp, dest.open("wb") as out:
        shutil.copyfileobj(resp, out)


def install_artifact_atomically(
    cache_dir: Path,
    cache_key: str,
    url: str,
    expected_sha256: str,
) -> Path:
    """Stage, verify SHA-256, lock, double-check, and atomically commit into cache."""
    target_dir = cache_dir / "kits" / cache_key
    lock_path = cache_dir / "locks" / f"{cache_key.replace('/', '_')}.lock"

    # Stage download and verification in a private temp directory before taking the lock.
    with tempfile.TemporaryDirectory(prefix="cljn-cosmo-stage-") as stage_str:
        stage = Path(stage_str)
        archive_file = stage / "kit.tar.gz"
        _download_to(url, archive_file)

        actual_sha = sha256_file(archive_file)
        if actual_sha != expected_sha256.lower():
            raise VerificationError(
                f"artifact sha256 mismatch for {url}: expected {expected_sha256}, got {actual_sha}"
            )

        extract_dir = stage / "extracted"
        safe_extract_tar(archive_file, extract_dir)
        kit_payload = extract_dir / "kit"
        if not kit_payload.is_dir():
            raise UnsafeArchiveError("release archive missing top-level 'kit/' directory")

        (kit_payload / ".verified").write_text(
            json.dumps({"sha256": actual_sha}) + "\n", encoding="utf-8"
        )

        # Narrow per-artifact lock for double-check + atomic rename.
        with _file_lock(lock_path):
            if _is_verified_marker(target_dir / ".verified", actual_sha):
                return target_dir
            target_dir.parent.mkdir(parents=True, exist_ok=True)
            # Recover from any unverified/partial prior target_dir so os.replace
            # does not fail with ENOTEMPTY on POSIX.
            if target_dir.exists():
                stale = target_dir.parent / f".{target_dir.name}.stale.{os.getpid()}"
                if stale.exists():
                    shutil.rmtree(stale)
                os.replace(target_dir, stale)
                shutil.rmtree(stale, ignore_errors=True)
            # Move into same filesystem before atomic os.replace/rename
            sibling_tmp = target_dir.parent / f".{target_dir.name}.tmp.{os.getpid()}"
            if sibling_tmp.exists():
                shutil.rmtree(sibling_tmp)
            shutil.move(str(kit_payload), str(sibling_tmp))
            try:
                os.replace(sibling_tmp, target_dir)
            except OSError:
                if _is_verified_marker(target_dir / ".verified", actual_sha):
                    shutil.rmtree(sibling_tmp, ignore_errors=True)
                    return target_dir
                shutil.rmtree(sibling_tmp, ignore_errors=True)
                raise
    return target_dir


def probe_host_dependencies() -> dict[str, str | None]:
    return {name: shutil.which(name) for name in ("tar", "curl", "g++")}


def _print_errors(errors: list[dict[str, Any]]) -> None:
    for err in errors:
        print(f"error [{err.get('code', 'unknown')}]: {err.get('msg', '')}", file=sys.stderr)
        if err.get("hint"):
            print(f"  hint: {err['hint']}", file=sys.stderr)


def cmd_doctor(offline: bool) -> int:
    diag = evaluate_host_dependencies(probe_host_dependencies(), offline=offline)
    print(f"host: {detect_host_triple()}")
    for item in diag["present"]:
        print(f"  ok      {item['name']} ({item['path']})")
    for item in diag["missing"]:
        print(f"  MISSING {item['name']} -- {item['hint']}", file=sys.stderr)
    return 0 if diag["ok"] else 1


def cmd_cache(action: str, cache_dir: Path) -> int:
    kits_dir = cache_dir / "kits"
    if action == "list":
        entries = sorted(scan_cache(cache_dir).items())
        if not entries:
            print("(cache empty)")
            return 0
        for key, info in entries:
            status = "verified" if info["verified"] else "unverified"
            print(f"{key}\t{status}\t{info['path']}")
        return 0
    if action == "prune":
        if kits_dir.exists():
            for ver_dir in list(kits_dir.iterdir()):
                if ver_dir.is_dir():
                    shutil.rmtree(ver_dir)
        print(f"pruned cache at {cache_dir}")
        return 0
    print(f"unknown cache action: {action}", file=sys.stderr)
    return 2


def cmd_build(args: argparse.Namespace) -> int:
    app_dir = Path(args.app_dir).resolve()
    manifest_file = app_dir / "app.edn"
    if not manifest_file.is_file():
        print(f"error: app.edn not found in {app_dir}", file=sys.stderr)
        return 1

    try:
        manifest = parse_app_edn(manifest_file.read_text(encoding="utf-8"))
    except EdnParseError as exc:
        print(f"error [manifest/parse]: {exc}", file=sys.stderr)
        return 1

    mode = "source" if args.source_build else ("offline" if args.offline else "prebuilt")
    host = args.host or detect_host_triple()
    cache_dir = Path(args.cache_dir).resolve() if args.cache_dir else default_cache_dir()

    # Pre-flight host dependency check
    if mode != "source":
        diag = evaluate_host_dependencies(probe_host_dependencies(), offline=(mode == "offline"))
        if not diag["ok"]:
            for item in diag["missing"]:
                print(f"error [host/missing-dep]: {item['name']} -- {item['hint']}", file=sys.stderr)
            return 1

    release_meta = None
    if mode != "source":
        kit_ver = manifest.get("kit/version", "")
        manifest_src = args.release_manifest or f"{DEFAULT_RELEASE_BASE}/v{kit_ver}/kit-release.json"
        try:
            release_meta = load_release_manifest(manifest_src, expected_sha256=args.manifest_sha256)
        except Exception as exc:
            print(f"error [kit/release-manifest]: {exc}", file=sys.stderr)
            return 1

    cache_state = scan_cache(cache_dir)
    status, payload = resolve_plan(manifest, release_meta, host, cache_state, mode=mode)
    if status == "err":
        _print_errors(payload)
        return 1

    kit_dir: Path | None = None
    for action in payload["actions"]:
        atype = action["type"]
        if atype == "cache/use":
            kit_dir = cache_dir / "kits" / action["cache_key"]
        elif atype == "artifact/download-and-install":
            try:
                kit_dir = install_artifact_atomically(
                    cache_dir=cache_dir,
                    cache_key=action["cache_key"],
                    url=action["url"],
                    expected_sha256=action["sha256"],
                )
            except (VerificationError, UnsafeArchiveError, OSError) as exc:
                print(f"error [kit/install]: {exc}", file=sys.stderr)
                return 1
        elif atype == "build/app":
            assert kit_dir is not None
            driver = kit_dir / "bin" / "build-app.sh"
            if not driver.is_file():
                print(f"error [kit/corrupt-cache]: missing {driver}", file=sys.stderr)
                return 1
            env = os.environ.copy()
            env["KIT_PREBUILT"] = "1"
            proc = subprocess.run([str(driver), str(app_dir)], env=env)
            return proc.returncode
        elif atype == "source/build":
            local_kit = Path(__file__).resolve().parent.parent
            driver = local_kit / "bin" / "build-app.sh"
            proc = subprocess.run([str(driver), str(app_dir), "--fetch", "--sysroot"])
            return proc.returncode

    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(prog="cljn-cosmo", description="Build cljn-cosmo apps with pinned prebuilt kits.")
    sub = parser.add_subparsers(dest="cmd", required=True)

    p_build = sub.add_parser("build", help="Build app binaries from app.edn using pinned prebuilt kit.")
    p_build.add_argument("app_dir", help="Path to application directory containing app.edn")
    p_build.add_argument("--offline", action="store_true", help="Require warm local cache; never touch network")
    p_build.add_argument("--source-build", action="store_true", help="Explicitly fetch sources and build kit from source")
    p_build.add_argument("--cache-dir", default=None, help="Override shared kit cache directory")
    p_build.add_argument("--release-manifest", default=None, help="Path or URL to kit-release.json")
    p_build.add_argument("--manifest-sha256", default=None, help="Expected SHA-256 of kit-release.json")
    p_build.add_argument("--host", default=None, help="Override detected host triple (e.g. linux-x86_64)")

    p_doc = sub.add_parser("doctor", help="Check host dependencies with actionable diagnostics.")
    p_doc.add_argument("--offline", action="store_true")

    p_cache = sub.add_parser("cache", help="Inspect or prune the shared prebuilt kit cache.")
    p_cache.add_argument("action", choices=["list", "prune"])
    p_cache.add_argument("--cache-dir", default=None)

    args = parser.parse_args(argv)
    if args.cmd == "doctor":
        return cmd_doctor(offline=args.offline)
    if args.cmd == "cache":
        cdir = Path(args.cache_dir).resolve() if args.cache_dir else default_cache_dir()
        return cmd_cache(args.action, cdir)
    if args.cmd == "build":
        return cmd_build(args)
    return 2


if __name__ == "__main__":
    raise SystemExit(main())
