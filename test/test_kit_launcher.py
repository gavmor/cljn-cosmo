#!/usr/bin/env python3
"""TDD suite for cljn-cosmo prebuilt kit launcher and release packager."""

import concurrent.futures
import hashlib
import io
import json
import os
import stat
import subprocess
import sys
import tarfile
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_ROOT / "bin"))
sys.path.insert(0, str(REPO_ROOT / "scripts"))

import kit_launcher  # noqa: E402
import package_kit  # noqa: E402


SAMPLE_APP_EDN = """\
;; Sample application manifest
{:app/name "demo-app"
 :kit/version "0.4.4"
 :source-paths ["src"]
 :binaries
 [{:name "demo-cli" :kind :console :entry demo.cli}
  {:name "demo-gui" :kind :gui :entry demo.gui
   :capabilities #{:ui/core :ui/plots}}]}
"""


class TestEdnParser(unittest.TestCase):
    def test_parses_valid_app_edn_without_jank(self):
        manifest = kit_launcher.parse_app_edn(SAMPLE_APP_EDN)
        self.assertEqual(manifest["app/name"], "demo-app")
        self.assertEqual(manifest["kit/version"], "0.4.4")
        self.assertEqual(manifest["source-paths"], ["src"])
        self.assertEqual(len(manifest["binaries"]), 2)
        self.assertEqual(manifest["binaries"][1]["capabilities"], {"ui/core", "ui/plots"})

    def test_rejects_reader_eval_injection(self):
        malicious = '{:app/name "x" :kit/version #=(+ 1 2)}'
        with self.assertRaises(kit_launcher.EdnParseError):
            kit_launcher.parse_app_edn(malicious)

    def test_rejects_unterminated_map(self):
        with self.assertRaises(kit_launcher.EdnParseError):
            kit_launcher.parse_app_edn('{:app/name "x"')


class TestPurePlanner(unittest.TestCase):
    def setUp(self):
        self.manifest = kit_launcher.parse_app_edn(SAMPLE_APP_EDN)
        self.release_meta = {
            "schema_version": 1,
            "kit_version": "0.4.4",
            "hosts": {
                "linux-x86_64": {
                    "archive": "cljn-cosmo-kit-0.4.4-linux-x86_64.tar.gz",
                    "url": "https://example.invalid/kit.tar.gz",
                    "sha256": "a" * 64,
                    "capabilities": ["ui/core", "ui/plots", "ui/nodes", "net/http", "data/json"],
                }
            },
        }

    def test_accumulates_all_independent_validation_errors(self):
        bad_manifest = {"app/name": "", "kit/version": "", "binaries": []}
        res = kit_launcher.resolve_plan(
            manifest=bad_manifest,
            release_meta=self.release_meta,
            host="darwin-arm64",
            cache_state={},
            mode="prebuilt",
        )
        self.assertEqual(res[0], "err")
        codes = {e["code"] for e in res[1]}
        self.assertIn("manifest/missing-app-name", codes)
        self.assertIn("manifest/missing-kit-version", codes)
        self.assertIn("manifest/missing-binaries", codes)
        self.assertIn("kit/unsupported-host", codes)

    def test_uses_warm_verified_cache_without_downloading(self):
        cache_key = kit_launcher.artifact_cache_key("0.4.4", "linux-x86_64", "a" * 64)
        res = kit_launcher.resolve_plan(
            manifest=self.manifest,
            release_meta=self.release_meta,
            host="linux-x86_64",
            cache_state={cache_key: {"verified": True}},
            mode="prebuilt",
        )
        self.assertEqual(res[0], "ok")
        action_types = [a["type"] for a in res[1]["actions"]]
        self.assertEqual(action_types, ["cache/use", "build/app"])

    def test_downloads_when_cache_misses_in_online_mode(self):
        res = kit_launcher.resolve_plan(
            manifest=self.manifest,
            release_meta=self.release_meta,
            host="linux-x86_64",
            cache_state={},
            mode="prebuilt",
        )
        self.assertEqual(res[0], "ok")
        action_types = [a["type"] for a in res[1]["actions"]]
        self.assertEqual(action_types, ["artifact/download-and-install", "build/app"])

    def test_offline_cache_miss_fails_without_implicit_source_fallback(self):
        res = kit_launcher.resolve_plan(
            manifest=self.manifest,
            release_meta=self.release_meta,
            host="linux-x86_64",
            cache_state={},
            mode="offline",
        )
        self.assertEqual(res[0], "err")
        self.assertEqual(res[1][0]["code"], "kit/offline-cache-miss")
        self.assertIn("source", res[1][0]["hint"].lower())

    def test_explicit_source_mode_emits_source_build_action(self):
        res = kit_launcher.resolve_plan(
            manifest=self.manifest,
            release_meta=None,
            host="darwin-arm64",
            cache_state={},
            mode="source",
        )
        self.assertEqual(res[0], "ok")
        self.assertEqual([a["type"] for a in res[1]["actions"]], ["source/build"])

    def test_unsupported_host_reports_supported_hosts_and_hint(self):
        res = kit_launcher.resolve_plan(
            manifest=self.manifest,
            release_meta=self.release_meta,
            host="darwin-arm64",
            cache_state={},
            mode="prebuilt",
        )
        self.assertEqual(res[0], "err")
        err = res[1][0]
        self.assertEqual(err["code"], "kit/unsupported-host")
        self.assertEqual(err["supported"], ["linux-x86_64"])
        self.assertIn("--source-build", err["hint"])

    def test_resolve_plan_rejects_malformed_sha256(self):
        bad_meta = {
            "schema_version": 1,
            "kit_version": "0.4.4",
            "hosts": {
                "linux-x86_64": {
                    "archive": "kit.tar.gz",
                    "url": "https://example.invalid/kit.tar.gz",
                    "sha256": "not-a-valid-hex-digest",
                }
            },
        }
        res = kit_launcher.resolve_plan(
            manifest=self.manifest,
            release_meta=bad_meta,
            host="linux-x86_64",
            cache_state={},
            mode="prebuilt",
        )
        self.assertEqual(res[0], "err")
        self.assertEqual(res[1][0]["code"], "kit/invalid-sha256")

    def test_host_dependency_diagnostics_actionable(self):
        probes = {
            "tar": "/usr/bin/tar",
            "curl": None,
            "g++": None,
        }
        diag = kit_launcher.evaluate_host_dependencies(probes, offline=False)
        self.assertFalse(diag["ok"])
        missing_names = {item["name"] for item in diag["missing"]}
        self.assertEqual(missing_names, {"curl", "g++"})
        for item in diag["missing"]:
            self.assertTrue(item["hint"])


class TestPackagingAndEndToEndLauncher(unittest.TestCase):
    def _create_mock_kit_tree(self, root: Path) -> Path:
        kit_src = root / "kit-src"
        (kit_src / "bin").mkdir(parents=True)
        (kit_src / "src" / "kit").mkdir(parents=True)
        (kit_src / "deps" / "empty").mkdir(parents=True)
        (kit_src / "cpp").mkdir(parents=True)
        (kit_src / "scripts").mkdir(parents=True)
        (kit_src / ".toolchain" / "host-jank" / "usr" / "local" / "bin").mkdir(parents=True)
        (kit_src / ".toolchain" / "cosmocc" / "bin").mkdir(parents=True)
        (kit_src / ".cosmo-sysroot" / "lib").mkdir(parents=True)
        (kit_src / "vendor" / "clojurenative" / "compiler+runtime" / "include" / "cpp").mkdir(parents=True)
        (kit_src / "vendor" / "clojurenative" / ".git").mkdir(parents=True)
        (kit_src / "vendor" / "clojurenative" / ".git" / "HEAD").write_text("ref: refs/heads/main\n")

        # Mock build-app.sh that records it ran in prebuilt mode without fetching sources
        build_script = kit_src / "bin" / "build-app.sh"
        build_script.write_text(
            "#!/usr/bin/env bash\n"
            "set -euo pipefail\n"
            'APP_DIR="$1"\n'
            'mkdir -p "$APP_DIR/target"\n'
            'printf "built-with-prebuilt=%s\\n" "${KIT_PREBUILT:-0}" > "$APP_DIR/target/demo.com"\n'
        )
        build_script.chmod(build_script.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)

        (kit_src / "deps.edn").write_text('{:paths ["src"]}\n')
        (kit_src / "deps" / "empty" / "deps.edn").write_text("{:paths []}\n")
        (kit_src / ".toolchain" / "host-jank" / "usr" / "local" / "bin" / "jank").write_text("#!/bin/sh\n")
        (kit_src / ".toolchain" / "cosmocc" / "bin" / "cosmoc++").write_text("#!/bin/sh\n")
        (kit_src / ".cosmo-sysroot" / "lib" / "libjank-static-runtime.a").write_bytes(b"!<arch>\n")
        (kit_src / "cpp" / "plot_bridge.hpp").write_text("// bridge header\n")
        (kit_src / "src" / "kit" / "result.jank").write_text("(ns kit.result)\n")
        os.symlink("src", kit_src / "lib")
        return kit_src

    def test_package_cold_cache_warm_offline_and_prune(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            kit_src = self._create_mock_kit_tree(root)
            dist_dir = root / "dist"
            cache_dir = root / "cache"
            app_dir = root / "my-app"
            (app_dir / "src").mkdir(parents=True)
            (app_dir / "app.edn").write_text(SAMPLE_APP_EDN)

            # 1. Package prebuilt kit artifact + release manifest
            manifest_path = package_kit.package_kit(
                kit_root=kit_src,
                out_dir=dist_dir,
                version="0.4.4",
                host="linux-x86_64",
                base_url=dist_dir.as_uri(),
            )
            self.assertTrue(manifest_path.exists())
            meta = json.loads(manifest_path.read_text())
            archive_path = dist_dir / meta["hosts"]["linux-x86_64"]["archive"]
            self.assertTrue(archive_path.exists())

            # Verify .git directories were stripped and src/, deps.edn, and compat lib symlink are packed
            with tarfile.open(archive_path, "r:gz") as tf:
                names = tf.getnames()
            self.assertFalse(any("/.git" in n or n.endswith(".git") for n in names))
            self.assertTrue(any(n.endswith("bin/build-app.sh") for n in names))
            self.assertTrue(any(n.endswith("src/kit/result.jank") for n in names))
            self.assertTrue(any(n.endswith("deps.edn") for n in names))
            self.assertTrue(any(n == "kit/lib" for n in names))

            # 2. Cold cache build via launcher
            rc = kit_launcher.main([
                "build", str(app_dir),
                "--cache-dir", str(cache_dir),
                "--release-manifest", str(manifest_path),
                "--host", "linux-x86_64",
            ])
            self.assertEqual(rc, 0)
            installed_dirs = [p for p in (cache_dir / "kits" / "0.4.4").iterdir() if p.is_dir()]
            self.assertEqual(len(installed_dirs), 1)
            installed_kit = installed_dirs[0]
            self.assertTrue((installed_kit / "src" / "kit" / "result.jank").is_file())
            self.assertTrue((installed_kit / "lib" / "kit" / "result.jank").is_file())
            self.assertEqual(
                (app_dir / "target" / "demo.com").read_text().strip(),
                "built-with-prebuilt=1",
            )

            # 3. Warm offline build: delete archive so any download attempt would fail
            archive_path.unlink()
            (app_dir / "target" / "demo.com").unlink()
            rc_offline = kit_launcher.main([
                "build", str(app_dir),
                "--offline",
                "--cache-dir", str(cache_dir),
                "--release-manifest", str(manifest_path),
                "--host", "linux-x86_64",
            ])
            self.assertEqual(rc_offline, 0)
            self.assertTrue((app_dir / "target" / "demo.com").exists())

            # 4. Cache prune removes entries cleanly
            rc_prune = kit_launcher.main(["cache", "prune", "--cache-dir", str(cache_dir)])
            self.assertEqual(rc_prune, 0)
            self.assertEqual(list((cache_dir / "kits").glob("*/*")), [])

    def test_corrupted_download_rejected_and_cache_not_poisoned(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            kit_src = self._create_mock_kit_tree(root)
            dist_dir = root / "dist"
            cache_dir = root / "cache"
            app_dir = root / "my-app"
            (app_dir / "src").mkdir(parents=True)
            (app_dir / "app.edn").write_text(SAMPLE_APP_EDN)

            manifest_path = package_kit.package_kit(
                kit_root=kit_src,
                out_dir=dist_dir,
                version="0.4.4",
                host="linux-x86_64",
                base_url=dist_dir.as_uri(),
            )
            meta = json.loads(manifest_path.read_text())
            archive_path = dist_dir / meta["hosts"]["linux-x86_64"]["archive"]
            archive_path.write_bytes(archive_path.read_bytes() + b"tampered")

            rc = kit_launcher.main([
                "build", str(app_dir),
                "--cache-dir", str(cache_dir),
                "--release-manifest", str(manifest_path),
                "--host", "linux-x86_64",
            ])
            self.assertNotEqual(rc, 0)
            # Cache must remain empty (no partial/corrupt entry committed)
            kits_dir = cache_dir / "kits"
            self.assertFalse(kits_dir.exists() and list(kits_dir.glob("*/*")))

    def test_path_traversal_archive_rejected(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            bad_tar = root / "evil.tar.gz"
            with tarfile.open(bad_tar, "w:gz") as tf:
                info = tarfile.TarInfo(name="kit/../../escape.txt")
                data = b"pwned"
                info.size = len(data)
                tf.addfile(info, io.BytesIO(data))

            with self.assertRaises(kit_launcher.UnsafeArchiveError):
                kit_launcher.safe_extract_tar(bad_tar, root / "dest")
            self.assertFalse((root / "escape.txt").exists())

    def test_safe_extract_tar_rejects_fifo_and_strips_setuid(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            fifo_tar = root / "fifo.tar.gz"
            with tarfile.open(fifo_tar, "w:gz") as tf:
                info = tarfile.TarInfo(name="kit/pipe")
                info.type = tarfile.FIFOTYPE
                tf.addfile(info)
            with self.assertRaises(kit_launcher.UnsafeArchiveError):
                kit_launcher.safe_extract_tar(fifo_tar, root / "dest1")

            suid_tar = root / "suid.tar.gz"
            with tarfile.open(suid_tar, "w:gz") as tf:
                info = tarfile.TarInfo(name="kit/tool")
                data = b"#!/bin/sh\n"
                info.size = len(data)
                info.mode = 0o4755
                tf.addfile(info, io.BytesIO(data))
            kit_launcher.safe_extract_tar(suid_tar, root / "dest2")
            extracted_mode = (root / "dest2" / "kit" / "tool").stat().st_mode
            self.assertEqual(extracted_mode & (stat.S_ISUID | stat.S_ISGID), 0)

    def test_recovers_from_unverified_nonempty_target_dir_and_corrupt_marker(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            kit_src = self._create_mock_kit_tree(root)
            dist_dir = root / "dist"
            cache_dir = root / "cache"
            app_dir = root / "my-app"
            (app_dir / "src").mkdir(parents=True)
            (app_dir / "app.edn").write_text(SAMPLE_APP_EDN)

            manifest_path = package_kit.package_kit(
                kit_root=kit_src,
                out_dir=dist_dir,
                version="0.4.4",
                host="linux-x86_64",
                base_url=dist_dir.as_uri(),
            )
            meta = json.loads(manifest_path.read_text())
            sha = meta["hosts"]["linux-x86_64"]["sha256"]
            cache_key = kit_launcher.artifact_cache_key("0.4.4", "linux-x86_64", sha)

            # Simulate crashed prior install: non-empty target_dir with corrupt .verified
            target_dir = cache_dir / "kits" / cache_key
            target_dir.mkdir(parents=True)
            (target_dir / "stale.txt").write_text("partial")
            (target_dir / ".verified").write_text("{corrupt-json")

            # scan_cache must NOT treat corrupt .verified as verified
            scanned = kit_launcher.scan_cache(cache_dir)
            self.assertFalse(scanned[cache_key]["verified"])

            # Launcher must recover (no ENOTEMPTY) and install cleanly
            rc = kit_launcher.main([
                "build", str(app_dir),
                "--cache-dir", str(cache_dir),
                "--release-manifest", str(manifest_path),
                "--host", "linux-x86_64",
            ])
            self.assertEqual(rc, 0)
            self.assertFalse((target_dir / "stale.txt").exists())
            self.assertTrue((app_dir / "target" / "demo.com").exists())

    def test_concurrent_cold_cache_builds_race_safely(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            kit_src = self._create_mock_kit_tree(root)
            dist_dir = root / "dist"
            cache_dir = root / "cache"
            manifest_path = package_kit.package_kit(
                kit_root=kit_src,
                out_dir=dist_dir,
                version="0.4.4",
                host="linux-x86_64",
                base_url=dist_dir.as_uri(),
            )

            app1 = root / "app1"
            app2 = root / "app2"
            for a in (app1, app2):
                (a / "src").mkdir(parents=True)
                (a / "app.edn").write_text(SAMPLE_APP_EDN)

            def run_one(app_path: Path) -> int:
                return kit_launcher.main([
                    "build", str(app_path),
                    "--cache-dir", str(cache_dir),
                    "--release-manifest", str(manifest_path),
                    "--host", "linux-x86_64",
                ])

            with concurrent.futures.ThreadPoolExecutor(max_workers=2) as pool:
                f1 = pool.submit(run_one, app1)
                f2 = pool.submit(run_one, app2)
                self.assertEqual(f1.result(), 0)
                self.assertEqual(f2.result(), 0)

            self.assertTrue((app1 / "target" / "demo.com").exists())
            self.assertTrue((app2 / "target" / "demo.com").exists())


if __name__ == "__main__":
    unittest.main()
