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

# assoc_in_place(va_arg(args, ...), va_arg(args, ...)): argument
# evaluation order is unspecified; Clang evaluates left-to-right, GCC
# right-to-left, swapping every map literal's key/value under cosmoc++.
# Sequence the va_args into locals. (5 sites: codegen/api.cpp x4,
# c_api.cpp x1.)
for rel, old, new in [
    ("src/cpp/jank/codegen/api.cpp",
     """    trans.assoc_in_place(va_arg(args, jank::runtime::object *),
                         /* NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg) */
                         va_arg(args, jank::runtime::object *));""",
     """    auto *const k{ va_arg(args, jank::runtime::object *) };
    auto *const v{ va_arg(args, jank::runtime::object *) };
    trans.assoc_in_place(k, v);"""),
    ("src/cpp/jank/c_api.cpp",
     """      trans.assoc_in_place(reinterpret_cast<object *>(va_arg(args, jank_object_ref)),
                           /* NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg) */
                           reinterpret_cast<object *>(va_arg(args, jank_object_ref)));""",
     """      auto *const k{ reinterpret_cast<object *>(va_arg(args, jank_object_ref)) };
      auto *const v{ reinterpret_cast<object *>(va_arg(args, jank_object_ref)) };
      trans.assoc_in_place(k, v);"""),
]:
    p = cr / rel
    s = p.read_text()
    if old in s:
        p.write_text(s.replace(old, new))
        print(f"patched {rel} (va_arg evaluation order)")

# cosmocc 5.x: SIGRTMIN no longer declared, so bdwgc gc_priv.h cannot
# derive SIG_SUSPEND (SIGRTMIN+6=40, invalid on macOS/Windows: "Cannot
# set SIG_SUSPEND handler"). Pin SIG_SUSPEND to SIGUSR1 instead.
p = cr / "third-party/bdwgc/include/private/gc_priv.h"
if p.exists():
    s = p.read_text()
    s = s.replace("#ifndef SIGRTMIN\n#define SIGRTMIN 34 /* COSMO_SIGRTMIN_FALLBACK */\n#endif\n", "")
    if "COSMO_SIG_SUSPEND_FALLBACK" not in s:
        s = "#define SIG_SUSPEND SIGUSR1 /* COSMO_SIG_SUSPEND_FALLBACK */\n" + s
        print("patched bdwgc gc_priv.h (SIG_SUSPEND=SIGUSR1)")
    p.write_text(s)

# reparse.hpp (new at 1341afc) uses persistent_array_map_ref /
# persistent_hash_map_ref without declaring the aliases; upstream PCH
# masks it, same as delay_ref above.
p = cr / "include/cpp/jank/read/reparse.hpp"
if p.exists():
    s = p.read_text()
    if "using persistent_hash_map_ref" not in s:
        s = s.replace(
            "  using persistent_vector_sequence_ref = oref<struct persistent_vector_sequence>;",
            "  using persistent_vector_sequence_ref = oref<struct persistent_vector_sequence>;\n"
            "  using persistent_array_map_ref = oref<struct persistent_array_map>;\n"
            "  using persistent_hash_map_ref = oref<struct persistent_hash_map>;")
        p.write_text(s)
        print("patched jank read/reparse.hpp (map ref aliases)")

sys.exit(0)
