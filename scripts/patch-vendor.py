#!/usr/bin/env python3
"""Idempotent patches to the vendored clojurenative tree for the
Cosmopolitan static-runtime build. Applied by build-sysroot.sh.

1. cpptrace platform.hpp #errors on Cosmopolitan (no _WIN32/__linux/
   __APPLE__; fat cosmocc's normalize.inc undefs them). Treat COSMO as
   Linux-like (POSIX headers, dladdr path).
2. jank runtime/core.hpp uses obj::delay_ref (line ~186) without
   declaring the alias alongside atom_ref/future_ref/etc. Upstream
   builds always have the prelude PCH loaded first, which pulls in
   obj/delay.hpp and masks it. Without a PCH, TUs that include
   core.hpp before delay.hpp fail.
"""
import os
import pathlib
import sys

root = pathlib.Path(__file__).resolve().parent.parent
cr = pathlib.Path(os.environ.get(
    "JANK_SRC_DIR", root / "vendor/clojurenative")) / "compiler+runtime"

p = cr / "third-party/cpptrace/src/platform/platform.hpp"
s = p.read_text()
s2 = s if "__COSMOPOLITAN__" in s else s.replace(
    "#elif defined(__linux)",
    "#elif defined(__linux) || defined(__COSMOPOLITAN__)")
if s2 != s:
    p.write_text(s2)
    print("patched cpptrace platform.hpp")

p = cr / "include/cpp/jank/runtime/core.hpp"
s = p.read_text()
if "using delay_ref" not in s:
    s = s.replace("    using atom_ref = oref<struct atom>;",
                  "    using atom_ref = oref<struct atom>;\n"
                  "    using delay_ref = oref<struct delay>;")
    p.write_text(s)
    print("patched jank runtime/core.hpp (delay_ref)")

p = cr / "src/cpp/jank/util/environment.cpp"
s = p.read_text()
if "__COSMOPOLITAN__" not in s:
    s = s.replace("#elif defined(__linux__)",
                  "#elif defined(__linux__) || defined(__COSMOPOLITAN__)")
    p.write_text(s)
    print("patched jank util/environment.cpp (process_path)")

# folly SafeAssert: constexpr errno table; Cosmopolitan errno macros are
# not constant expressions.
p = cr / "third-party/folly/folly/lang/SafeAssert.cpp"
s = p.read_text()
if "constexpr std::pair<int, const char*> errors[]" in s:
    s = s.replace("constexpr std::pair<int, const char*> errors[]",
                  "const std::pair<int, const char*> errors[]")
    p.write_text(s)
    print("patched folly SafeAssert.cpp (constexpr errors)")

# GC_unregister_my_thread() segfaults under Cosmopolitan (threads arrive
# pre-registered; register returns GC_DUPLICATE). Skip register/unregister
# on COSMO, as upstream already does on macOS.
p = cr / "src/cpp/jank/runtime/core.cpp"
s = p.read_text()
if "__COSMOPOLITAN__" not in s:
    s = s.replace(
        """      if constexpr(jtl::current_platform != jtl::platform::macos_like)
      {
        GC_stack_base sb{};
        GC_get_stack_base(&sb);
        GC_register_my_thread(&sb);
      }""",
        """#ifndef __COSMOPOLITAN__
      if constexpr(jtl::current_platform != jtl::platform::macos_like)
      {
        GC_stack_base sb{};
        GC_get_stack_base(&sb);
        GC_register_my_thread(&sb);
      }
#endif""")
    s = s.replace(
        """        if constexpr(jtl::current_platform != jtl::platform::macos_like)
        {
          GC_unregister_my_thread();
        }""",
        """#ifndef __COSMOPOLITAN__
        if constexpr(jtl::current_platform != jtl::platform::macos_like)
        {
          GC_unregister_my_thread();
        }
#endif""")
    p.write_text(s)
    print("patched jank runtime/core.cpp (GC thread registration)")

sys.exit(0)
