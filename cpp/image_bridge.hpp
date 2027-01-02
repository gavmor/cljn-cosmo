// Image load/sample/save bridge for jank apps (opt-in :media/image).
// Backed by stb_image / stb_image_write / stb_image_resize2 (public domain, pinned fetch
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
// downscale: new handle fitting max_dim (stb_image_resize2 Mitchell/sRGB), for previews
// whose cost must not scale with source resolution.
long downscale(long handle, long max_dim);
// build_mip: build a halving pyramid (stb_image_resize2) inside the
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
// Batch warp (kit 0.4.17): GDAL-style approximate transformer.
// The caller (jank) evaluates its exact inverse mapping only at a
// coarse grid of nodes over the destination band; C++ bilinearly
// interpolates source UV (and lambda/phi, for graticule overlay)
// per output pixel and samples the source mip pyramid, so the
// jank/C++ boundary is crossed O(grid nodes), not O(pixels).
// Node (gx,gy) sits at destination pixel (gx*step_x, gy*step_y).
// Pixels whose four surrounding nodes are not all valid stay
// transparent; callers exact-render mixed-valid edge cells.
// graticule_packed 0 disables the overlay; otherwise pixels within
// grat_threshold radians of a grat_step_rad lambda/phi line take
// that packed colour.
long warp_create(long src_handle, long dst_w, long dst_h,
                 long cols, long rows, double step_x, double step_y,
                 long mip_level, long graticule_packed,
                 double grat_step_rad, double grat_threshold);
bool warp_node(long warp, long gx, long gy, double u, double v,
               double lam, double phi, bool valid);
long warp_render(long warp);  // new dst handle; frees the warp
void warp_release(long warp);
// Quad-mesh barrier CSR (built by warp_render): cells where
// bilinear interpolation would smear across a cut, horizon,
// antimeridian seam, or lambda wrap render transparent and
// are packed row-major (row_ptr/col_idx internally) for the
// caller to invert and exact-render. warp_barrier_cell(i)
// returns (gy<<32)|gx, or -1 out of range.
long warp_barrier_count();
long warp_barrier_cell(long index);
// Diff stats between two same-size handles (validation/benchmarks):
// mean absolute per-channel difference, max channel difference,
// and count of pixels whose alpha presence (0 vs >0) differs.
double diff_mean(long a, long b);
long diff_max(long a, long b);
long diff_alpha_mismatch(long a, long b);
void release(long handle);
std::string last_error();

// Internal (plot_bridge texture upload): raw RGBA + generation counter
// bumped on every mutation so the GUI side can re-upload when stale.
unsigned char const *pixels(long handle);
unsigned long long generation(long handle);

} // namespace image

// Real forwarding namespace so AOT-compiled `kit.image` (`namespace kit::image`)
// emits `image_bridge::*` instead of `image::*`, which C++ would resolve to `kit::image::*`.
namespace image_bridge {
inline long load(std::string const &path) { return ::image::load(path); }
inline long create(long w, long h) { return ::image::create(w, h); }
inline long width(long handle) { return ::image::width(handle); }
inline long height(long handle) { return ::image::height(handle); }
inline long sample(long handle, double u, double v) { return ::image::sample(handle, u, v); }
inline void set_pixel(long handle, long x, long y, long packed) {
  ::image::set_pixel(handle, x, y, packed);
}
inline bool save_png(long handle, std::string const &path) {
  return ::image::save_png(handle, path);
}
inline long downscale(long handle, long max_dim) { return ::image::downscale(handle, max_dim); }
inline long build_mip(long handle) { return ::image::build_mip(handle); }
inline long sample_level(long handle, double u, double v, long level) {
  return ::image::sample_level(handle, u, v, level);
}
inline long png_writer_open(std::string const &path, long w, long h) {
  return ::image::png_writer_open(path, w, h);
}
inline bool png_writer_rows(long writer, long band_handle) {
  return ::image::png_writer_rows(writer, band_handle);
}
inline bool png_writer_close(long writer) { return ::image::png_writer_close(writer); }
inline void fill_synthetic(long handle) { ::image::fill_synthetic(handle); }
inline long warp_create(long src_handle, long dst_w, long dst_h,
                        long cols, long rows, double step_x, double step_y,
                        long mip_level, long graticule_packed,
                        double grat_step_rad, double grat_threshold) {
  return ::image::warp_create(src_handle, dst_w, dst_h, cols, rows, step_x, step_y,
                              mip_level, graticule_packed, grat_step_rad, grat_threshold);
}
inline bool warp_node(long warp, long gx, long gy, double u, double v,
                      double lam, double phi, bool valid) {
  return ::image::warp_node(warp, gx, gy, u, v, lam, phi, valid);
}
inline long warp_render(long warp) { return ::image::warp_render(warp); }
inline void warp_release(long warp) { ::image::warp_release(warp); }
inline double diff_mean(long a, long b) { return ::image::diff_mean(a, b); }
inline long diff_max(long a, long b) { return ::image::diff_max(a, b); }
inline long diff_alpha_mismatch(long a, long b) { return ::image::diff_alpha_mismatch(a, b); }
inline void release(long handle) { ::image::release(handle); }
inline std::string last_error() { return ::image::last_error(); }
} // namespace image_bridge

