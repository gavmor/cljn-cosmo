// Image load/sample/save bridge for jank apps (opt-in :media/image).
// Backed by stb_image / stb_image_write (public domain, pinned fetch
// into vendor/image). Handles are small integers; pixels stay in C++
// (RGBA8) so bulk data never crosses the jank boundary per byte.
// Packed pixel: (r<<24)|(g<<16)|(b<<8)|a as a long.
// Never throws across the jank boundary; failures return 0/false and
// set last_error().
#pragma once

#include <string>

namespace image
{

long load(std::string const &path);          // 0 on failure
long create(long w, long h);                 // transparent black; 0 on failure
long width(long handle);
long height(long handle);
// Bilinear sample at normalized u,v in [0,1] (clamped), packed RGBA.
long sample(long handle, double u, double v);
void set_pixel(long handle, long x, long y, long packed);
bool save_png(long handle, std::string const &path);
void release(long handle);
std::string last_error();

// Internal (plot_bridge texture upload): raw RGBA + generation counter
// bumped on every mutation so the GUI side can re-upload when stale.
unsigned char const *pixels(long handle);
unsigned long long generation(long handle);

} // namespace image
