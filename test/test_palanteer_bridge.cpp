#include "palanteer_bridge.hpp"

#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>

int main()
{
#ifdef KIT_PALANTEER
  char const *out_path = "/tmp/test_palanteer_bridge.pltraw";
  std::remove(out_path);
  setenv("KIT_PALANTEER_FILE", out_path, 1);
  pal::init_from_env("test-bridge", "unit-test");
  assert(pal::enabled());
  {
    pal::Scope s("unit/outer");
    pal::begin_scope_str("unit/inner");
    pal::data_double("frame_total##ms", 1.25);
    pal::data_i64("items##count", 42);
    pal::log_info("test", "hello from bridge");
    pal::marker("test", "checkpoint");
    pal::record_gc_stats();
    pal::end_scope_str("unit/inner");
  }
  pal::shutdown();
  std::ifstream f(out_path, std::ios::binary | std::ios::ate);
  assert(f.good());
  assert(f.tellg() > 0);
  std::remove(out_path);
  std::printf("test_palanteer_bridge (enabled): OK\n");
#else
  assert(!pal::enabled());
  {
    pal::Scope s("noop");
    pal::data_double("x", 1.0);
    pal::data_i64("y", 2);
    pal::log_info("c", "m");
    pal::marker("c", "m");
    pal::record_gc_stats();
  }
  pal::shutdown();
  std::printf("test_palanteer_bridge (disabled): OK\n");
#endif
  return 0;
}
