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
// Kit 0.4.16 large-image support:
// downscale: new handle fitting max_dim (bilinear), for previews
// whose cost must not scale with source resolution.
long downscale(long handle, long max_dim);
// build_mip: build a halving pyramid (box filter) inside the
// handle; returns level count (1 = base only). sample_level
// bilinear-samples a pyramid level (clamped); choose the level by
// footprint so minification is O(1) per output pixel, not aliased.
long build_mip(long handle);
long sample_level(long handle, double u, double v, long level);
// Streaming PNG export with bounded memory: open a writer for the
// full output dimensions, append horizontal bands (band handles of
// matching width, any height), close. Peak extra memory is one
// band plus the encoder window, independent of output height.
long png_writer_open(std::string const &path, long w, long h);
bool png_writer_rows(long writer, long band_handle);
bool png_writer_close(long writer);
// fill_synthetic: gradient + disc test pattern (benchmarks/fixtures
// without shipping huge assets).
void fill_synthetic(long handle);
void release(long handle);
std::string last_error();

// Internal (plot_bridge texture upload): raw RGBA + generation counter
// bumped on every mutation so the GUI side can re-upload when stale.
unsigned char const *pixels(long handle);
unsigned long long generation(long handle);

} // namespace image
