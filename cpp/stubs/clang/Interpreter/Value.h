#pragma once
// Stub for the Cosmopolitan static-runtime build.
// deferred_cpp_function.cpp includes <clang/Interpreter/Value.h> but uses
// no clang symbols; in the static runtime its realize() path reaches
// jit::processor_static, which throws runtime_static_feature_disabled.
