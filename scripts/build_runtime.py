#!/usr/bin/env python3
"""Compile jank's static runtime (common + static) and its bundled deps
with cosmoc++, producing .cosmo-sysroot/lib/libjank-static-runtime.a.

Why not upstream CMake? At the pinned commit there is no runtime-only or
non-Clang mode: CMakeLists.txt unconditionally find_package(LLVM/Clang 22-23)
and FATAL_ERRORs unless CMAKE_CXX_COMPILER is that exact Clang. cosmoc++ is
GCC 14. So we take the source lists *from* upstream CMake (parsed, not copied,
so they track the pin) and compile the same TUs ourselves:

  libjank-static-runtime.a = jank_common_lib + jank_static_lib
                           + folly subset + nanobench + zip(miniz)
  (bdwgc and cpptrace are built by their own CMake in build-sysroot.sh;
   generated clojure.core/app C++ is compiled in build-app.sh)

Upstream's merged libjank-static-runtime.a additionally contains the
phase-2 core-lib registration and generated clojure.core/nrepl objects;
we register/load generated modules from cpp/ape_main.cpp instead, so
nrepl is not baked in.
"""
import concurrent.futures as cf
import os
import re
import subprocess
import sys
from pathlib import Path
import pathlib

ROOT = Path(__file__).resolve().parent.parent
CR = Path(os.environ.get("JANK_SRC_DIR", ROOT / "vendor/clojurenative")) / "compiler+runtime"
SYSROOT = Path(os.environ.get("SYSROOT", ROOT / ".cosmo-sysroot"))
OBJDIR = SYSROOT / "obj"
CXX = os.environ.get("COSMOCXX", "cosmoc++")
CC = os.environ.get("COSMOCC", "cosmocc")
AR = os.environ.get("COSMOAR", "cosmoar")
OPT = os.environ.get("JANK_COSMO_OPT", "-Os")
JOBS = int(os.environ.get("JOBS", os.cpu_count() or 4))

INCLUDES = [
    "include/cpp",
    "third-party/nanobench/include",
    "third-party/folly",
    "third-party/bdwgc/include",
    "third-party/immer",
    "third-party/zip/src",
    "third-party/cpptrace/include",
    "third-party/boost-preprocessor/include",
    "third-party/boost-multiprecision/include",
    "third-party/boost-process/include",
    "third-party/stduuid/include",
    "third-party/json/include",
]
# Mirrors jank_common_compiler_flags in upstream CMakeLists.txt, minus the
# LLVM/JIT defines (CPPINTEROP_USE_REPL, JANK_CLANG_*, JANK_JIT_FLAGS...).
# -femulated-tls is also dropped: GCC/cosmo TLS is native.
DEFS = [
    '-DJANK_VERSION="jank-0.1-alpha"',
    '-DJANK_RESOURCE_DIR="../lib/jank/0.1"',
    "-DGC_THREADS",
    "-DPOINTER_MASK=0x0000FFFFFFFFFFFF",
    "-DIMMER_HAS_LIBGC=1",
    "-DIMMER_TAGGED_NODE=0",
    "-DHAVE_CXX14=1",
    "-DFOLLY_HAVE_JEMALLOC=0",
    "-DFOLLY_HAVE_TCMALLOC=0",
    "-DFOLLY_ASSUME_NO_JEMALLOC=1",
    "-DFOLLY_ASSUME_NO_TCMALLOC=1",
    "-DCPPTRACE_STATIC_DEFINE",
    '-DJANK_CLANG_MAJOR_VERSION="23"',
    "-DNDEBUG",
]


def extract_list(cmake_text: str, anchor: str) -> list[str]:
    """Pull the .cpp/.c paths out of the parenthesised block after anchor."""
    i = cmake_text.index(anchor)
    j = cmake_text.index("(", i)
    depth, k = 0, j
    while True:
        if cmake_text[k] == "(":
            depth += 1
        elif cmake_text[k] == ")":
            depth -= 1
            if depth == 0:
                break
        k += 1
    block = cmake_text[j:k]
    block = re.sub(r"#.*", "", block)
    return re.findall(r"[\w./+-]+\.(?:cpp|c)\b", block)


def sources() -> list[Path]:
    cmake = (CR / "CMakeLists.txt").read_text()
    folly = (CR / "cmake/dependency/folly.cmake").read_text()
    rel = []
    rel += extract_list(cmake, "add_library(\n  jank_common_lib STATIC")
    rel += extract_list(cmake, "add_library(\n  jank_static_lib STATIC")
    rel += extract_list(folly, "set(\n  folly_sources")
    rel += ["third-party/nanobench/src/nanobench.cpp",
            "third-party/zip/src/zip.c"]
    # CacheLocality.cpp OOM-kills cc1plus under cosmoc++; see
    # cpp/cache_locality_stub.cpp for the replacement.
    rel = [r for r in rel
           if r != "third-party/folly/folly/concurrency/CacheLocality.cpp"]
    out, seen = [], set()
    for r in rel:
        p = CR / r
        if p not in seen:
            seen.add(p)
            out.append(p)
    out.append(ROOT / "cpp/cache_locality_stub.cpp")
    missing = [str(p) for p in out if not p.exists()]
    if missing:
        sys.exit("missing sources (submodules fetched?):\n" + "\n".join(missing))
    return out


# TUs whose -Os compile OOMs cc1plus (>6 GiB each, core/math.cpp
# verified) or bloats via inlining (obj/range.cpp: 7.8 MB at -Os vs
# 0.9 MB at -O0). Compile these at -O0; rest of runtime at OPT.
HEAVY = {"core.cpp", "math.cpp", "seq.cpp", "range.cpp",
         "ratio.cpp", "number.cpp"}

def compile_one(src: Path, opt: str = OPT) -> tuple[Path, bool, str]:
    try:
        rel = str(src.relative_to(CR))
    except ValueError:
        rel = str(src.relative_to(ROOT))
    obj = OBJDIR / (rel.replace("/", "__") + ".o")
    shim = ROOT / "cpp/cosmo_shim.hpp"
    # Cache on source mtime only: shim/define changes are additive, and
    # failed TUs have no object, so they always retry. Delete
    # .cosmo-sysroot/obj to force a full rebuild.
    # Fat objects are a pair: <obj> (x86_64) + .aarch64/<obj>. A killed
    # compile can leave only the first; cosmoar then refuses to archive.
    if (obj.exists() and (OBJDIR / ".aarch64" / obj.name).exists()
            and obj.stat().st_mtime >= src.stat().st_mtime):
        return obj, True, "cached"
    if src.name in HEAVY and opt != "-O0":
        opt = "-O0"
    is_c = src.suffix == ".c"
    cmd = [CC if is_c else CXX, opt, "-ffunction-sections", "-fdata-sections", "-w", "-fno-common",
           *os.environ.get("EXTRA_CXXFLAGS", "").split()]
    if not is_c:
        cmd += ["-std=gnu++20", "-frtti", "-fexceptions",
                "-include", str(shim)]
    cmd += DEFS
    cmd += [f"-I{ROOT}/cpp/stubs"]
    cmd += [f"-I{CR / inc}" for inc in INCLUDES]
    cmd += ["-c", str(src), "-o", str(obj)]
    env = dict(os.environ)
    env.setdefault("TMPDIR", str(ROOT / "target/tmp"))
    Path(env["TMPDIR"]).mkdir(parents=True, exist_ok=True)
    if os.environ.get("SEQUENTIAL"):
        # Fat cosmoc++ runs both arch compilers at once; on a
        # memory-capped builder the biggest TUs OOM. Compile the
        # concomitant pair one arch at a time with the single-arch
        # wrappers, undefining __linux__ to match the fat macro view
        # (normalize.inc undefs it there).
        bindir = pathlib.Path(CXX).parent
        logs = []
        for arch, out in [("x86_64", obj),
                          ("aarch64", OBJDIR / ".aarch64" / obj.name)]:
            out.parent.mkdir(parents=True, exist_ok=True)
            wrapper = bindir / f"{arch}-unknown-cosmo-{'cc' if is_c else 'c++'}"
            acmd = [str(wrapper), "-U__linux__"] + cmd[1:-1] + [str(out)]
            r = subprocess.run(acmd, capture_output=True, text=True, env=env)
            logs.append(r.stdout + r.stderr)
            if r.returncode != 0:
                return obj, False, "".join(logs)[-4000:]
        return obj, True, ""
    r = subprocess.run(cmd, capture_output=True, text=True, env=env)
    return obj, r.returncode == 0, (r.stdout + r.stderr)[-4000:]


def main() -> int:
    OBJDIR.mkdir(parents=True, exist_ok=True)
    (SYSROOT / "lib").mkdir(parents=True, exist_ok=True)
    srcs = sources()
    print(f"runtime: {len(srcs)} TUs, {CXX} {OPT}, -j{JOBS}")
    objs, failures = [], []
    with cf.ThreadPoolExecutor(max_workers=JOBS) as ex:
        for n, (obj, ok, log) in enumerate(ex.map(compile_one, srcs), 1):
            if ok:
                objs.append(obj)
                if log != "cached":
                    print(f"[{n}/{len(srcs)}] {obj.name}")
            else:
                failures.append((obj, log))
                print(f"[{n}/{len(srcs)}] FAILED {obj.name}\n{log}")
    # -Os OOMs cc1plus on the biggest TUs (core/math.cpp >6 GiB);
    # retry failures once at -O0, sequentially. One fat TU beats no build.
    still = []
    for obj, log in failures:
        src = next(s for s in srcs if (OBJDIR / (str(s.relative_to(CR)) if str(s).startswith(str(CR)) else str(s.relative_to(ROOT))).replace("/", "__") + ".o") == obj)
        print(f"retrying {obj.name} at -O0")
        o2, ok, log2 = compile_one(src, opt="-O0")
        if ok:
            objs.append(o2)
        else:
            still.append((obj, log2))
    if still:
        print(f"{len(still)} TU(s) failed", file=sys.stderr)
        return 1
    lib = SYSROOT / "lib/libjank-static-runtime.a"
    lib.unlink(missing_ok=True)
    (SYSROOT / "lib/.aarch64/libjank-static-runtime.a").unlink(missing_ok=True)
    subprocess.run([AR, "qc", str(lib)] + [str(o) for o in objs], check=True)
    print(f"built {lib} ({lib.stat().st_size // 1024} KiB, {len(objs)} objects)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
