#pragma once
// Force-included into every runtime/generated TU compiled with cosmoc++.
// GCC 14 (cosmoc++) lacks Clang's __is_trivially_destructible trait
// intrinsic, used in jtl/trait/predicate.hpp. The other __is_* traits
// jank uses (__is_constructible, __is_convertible, ...) exist in GCC.
#include <type_traits>
#ifndef __clang__
#define __is_trivially_destructible(T) std::is_trivially_destructible_v<T>
#endif
// Cosmopolitan's dlfcn.h omits RTLD_NOLOAD; folly CacheLocality uses it
// for the linux-vdso getcpu lookup (dlopen will simply fail there).
#ifndef RTLD_NOLOAD
#define RTLD_NOLOAD 4
#endif

// Cosmopolitan has no open_memstream; cpp/open_memstream.cpp provides
// it (linked by build-app.sh with --wrap=fflush/fclose).
#include <cstdio>
#include <cstddef>
extern "C" FILE* open_memstream(char** buf, size_t* size);
