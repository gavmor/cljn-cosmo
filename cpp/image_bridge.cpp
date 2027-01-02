// Opt-in :media/image implementation: stb_image + stb_image_write +
// stb_image_resize2 (downscale/mip generation) + miniz tdefl (streaming PNG).
#include "image_bridge.hpp"
#include "png_stream.hpp"

#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO_REPLACEMENT
#include "stb_image.h"
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"
// Fat APE: one compiled variant must run on every CPU, so scalar only.
#define STBIR_NO_SIMD
#define STB_IMAGE_RESIZE_IMPLEMENTATION
#include "stb_image_resize2.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <vector>

namespace
{
struct Img
{
  int w = 0, h = 0;
  std::vector<unsigned char> rgba;
  unsigned long long gen = 1;
  // Mip pyramid levels 1.. (level 0 is rgba/w/h), stb_image_resize2-filtered.
  struct Level { int w, h; std::vector<unsigned char> rgba; };
  std::vector<Level> mips;
};
std::map<long, Img> images;
long next_handle = 1;
std::string error;

Img *find(long handle)
{
  auto it = images.find(handle);
  return it == images.end() ? nullptr : &it->second;
}
long pack(unsigned char const *p)
{
  return (static_cast<long>(p[0]) << 24) | (static_cast<long>(p[1]) << 16) |
         (static_cast<long>(p[2]) << 8) | static_cast<long>(p[3]);
}
} // namespace

namespace image
{

long load(std::string const &path)
{
  int w = 0, h = 0, comp = 0;
  unsigned char *data = stbi_load(path.c_str(), &w, &h, &comp, 4);
  if (!data)
  {
    error = std::string("cannot load ") + path + ": " +
            (stbi_failure_reason() ? stbi_failure_reason() : "unknown");
    return 0;
  }
  Img img;
  img.w = w;
  img.h = h;
  img.rgba.assign(data, data + static_cast<size_t>(w) * h * 4);
  stbi_image_free(data);
  long handle = next_handle++;
  images[handle] = std::move(img);
  error.clear();
  return handle;
}

long create(long w, long h)
{
  if (w <= 0 || h <= 0 || w > 65536 || h > 65536 ||
      static_cast<long long>(w) * h > (1LL << 31))
  {
    error = "image.create: dimensions out of range";
    return 0;
  }
  Img img;
  img.w = static_cast<int>(w);
  img.h = static_cast<int>(h);
  img.rgba.assign(static_cast<size_t>(w) * h * 4, 0);
  long handle = next_handle++;
  images[handle] = std::move(img);
  error.clear();
  return handle;
}

long width(long handle) { Img *i = find(handle); return i ? i->w : 0; }
long height(long handle) { Img *i = find(handle); return i ? i->h : 0; }

namespace
{
long sample_rgba(unsigned char const *rgba, int w, int h,
                 double u, double v)
{
  double x = std::clamp(u, 0.0, 1.0) * (w - 1);
  double y = std::clamp(v, 0.0, 1.0) * (h - 1);
  int x0 = static_cast<int>(std::floor(x)), y0 = static_cast<int>(std::floor(y));
  int x1 = std::min(x0 + 1, w - 1), y1 = std::min(y0 + 1, h - 1);
  double fx = x - x0, fy = y - y0;
  unsigned char out[4];
  for (int c = 0; c < 4; ++c)
  {
    auto px = [&](int xx, int yy) {
      return static_cast<double>(rgba[(static_cast<size_t>(yy) * w + xx) * 4 + c]);
    };
    double top = px(x0, y0) * (1 - fx) + px(x1, y0) * fx;
    double bot = px(x0, y1) * (1 - fx) + px(x1, y1) * fx;
    out[c] = static_cast<unsigned char>(std::lround(top * (1 - fy) + bot * fy));
  }
  return pack(out);
}
} // namespace

long sample(long handle, double u, double v)
{
  Img *img = find(handle);
  if (!img) return 0;
  return sample_rgba(img->rgba.data(), img->w, img->h, u, v);
}

long build_mip(long handle)
{
  Img *img = find(handle);
  if (!img) return 0;
  if (!img->mips.empty()) return 1 + static_cast<long>(img->mips.size());
  int w = img->w, h = img->h;
  unsigned char const *src = img->rgba.data();
  while (w > 1 || h > 1)
  {
    int nw = std::max(1, w / 2), nh = std::max(1, h / 2);
    Img::Level lvl;
    lvl.w = nw; lvl.h = nh;
    lvl.rgba.assign(static_cast<size_t>(nw) * nh * 4, 0);
    if (!stbir_resize_uint8_srgb(src, w, h, w * 4, lvl.rgba.data(), nw, nh,
                                 nw * 4, STBIR_RGBA))
    {
      error = "image.build_mip: stb_image_resize2 failed";
      img->mips.clear();
      return 0;
    }
    img->mips.push_back(std::move(lvl));
    Img::Level const &last = img->mips.back();
    w = last.w; h = last.h; src = last.rgba.data();
  }
  return 1 + static_cast<long>(img->mips.size());
}

long sample_level(long handle, double u, double v, long level)
{
  Img *img = find(handle);
  if (!img) return 0;
  if (level <= 0 || img->mips.empty())
    return sample_rgba(img->rgba.data(), img->w, img->h, u, v);
  long idx = std::min<long>(level, static_cast<long>(img->mips.size())) - 1;
  Img::Level const &lvl = img->mips[static_cast<size_t>(idx)];
  return sample_rgba(lvl.rgba.data(), lvl.w, lvl.h, u, v);
}

long downscale(long handle, long max_dim)
{
  Img *img = find(handle);
  if (!img || max_dim <= 0)
  {
    error = "image.downscale: bad handle or max_dim";
    return 0;
  }
  double scale = std::min(1.0, static_cast<double>(max_dim) /
                                   std::max(img->w, img->h));
  int nw = std::max(1, static_cast<int>(std::lround(img->w * scale)));
  int nh = std::max(1, static_cast<int>(std::lround(img->h * scale)));
  Img out;
  out.w = nw; out.h = nh;
  out.rgba.assign(static_cast<size_t>(nw) * nh * 4, 0);
  if (!stbir_resize_uint8_srgb(img->rgba.data(), img->w, img->h, img->w * 4,
                               out.rgba.data(), nw, nh, nw * 4, STBIR_RGBA))
  {
    error = "image.downscale: stb_image_resize2 failed";
    return 0;
  }
  long hnd = next_handle++;
  images[hnd] = std::move(out);
  error.clear();
  return hnd;
}

namespace
{
std::map<long, png_stream::Writer> writers;
long next_writer = 1;
} // namespace

long png_writer_open(std::string const &path, long w, long h)
{
  if (w <= 0 || h <= 0 || w > 65536 || h > 65536)
  {
    error = "image.png_writer_open: dimensions out of range";
    return 0;
  }
  long id = next_writer++;
  if (!writers[id].open(path, static_cast<int>(w), static_cast<int>(h)))
  {
    writers.erase(id);
    error = "cannot open " + path + " for writing";
    return 0;
  }
  error.clear();
  return id;
}

bool png_writer_rows(long writer, long band_handle)
{
  auto it = writers.find(writer);
  Img *band = find(band_handle);
  if (it == writers.end() || !band)
  {
    error = "image.png_writer_rows: unknown writer or band";
    return false;
  }
  if (!it->second.write_rows(band->rgba.data(), band->h))
  {
    error = "image.png_writer_rows: write failed (band width/rows?)";
    return false;
  }
  error.clear();
  return true;
}

bool png_writer_close(long writer)
{
  auto it = writers.find(writer);
  if (it == writers.end())
  {
    error = "image.png_writer_close: unknown writer";
    return false;
  }
  bool ok = it->second.close();
  writers.erase(it);
  if (!ok) error = "image.png_writer_close: incomplete or write failed";
  else error.clear();
  return ok;
}

void fill_synthetic(long handle)
{
  Img *img = find(handle);
  if (!img) return;
  for (int y = 0; y < img->h; ++y)
    for (int x = 0; x < img->w; ++x)
    {
      unsigned char *p = &img->rgba[(static_cast<size_t>(y) * img->w + x) * 4];
      p[0] = static_cast<unsigned char>(img->w > 1 ? x * 255 / (img->w - 1) : 0);
      p[1] = static_cast<unsigned char>(img->h > 1 ? y * 255 / (img->h - 1) : 0);
      p[2] = static_cast<unsigned char>(((x / 64) ^ (y / 64)) * 37 % 256);
      p[3] = 255;
      long dx = x - img->w / 2, dy = y - img->h / 2;
      long r = std::min(img->w, img->h) / 5;
      if (dx * dx + dy * dy < r * r) { p[0] = 200; p[1] = 40; p[2] = 40; }
    }
  img->mips.clear();
  ++img->gen;
}

void set_pixel(long handle, long x, long y, long packed)
{
  Img *img = find(handle);
  if (!img || x < 0 || y < 0 || x >= img->w || y >= img->h) return;
  unsigned char *p = &img->rgba[(static_cast<size_t>(y) * img->w + x) * 4];
  p[0] = static_cast<unsigned char>((packed >> 24) & 0xff);
  p[1] = static_cast<unsigned char>((packed >> 16) & 0xff);
  p[2] = static_cast<unsigned char>((packed >> 8) & 0xff);
  p[3] = static_cast<unsigned char>(packed & 0xff);
  ++img->gen;
}

bool save_png(long handle, std::string const &path)
{
  Img *img = find(handle);
  if (!img)
  {
    error = "image.save_png: unknown handle";
    return false;
  }
  if (!stbi_write_png(path.c_str(), img->w, img->h, 4, img->rgba.data(), img->w * 4))
  {
    error = "cannot write " + path;
    return false;
  }
  error.clear();
  return true;
}

namespace
{
struct Warp
{
  long src = 0;
  int dst_w = 0, dst_h = 0, cols = 0, rows = 0;
  double step_x = 1, step_y = 1;
  long level = 0;
  long grat_packed = 0;
  double grat_step = 0, grat_threshold = 0;
  struct Node { double u = 0, v = 0, lam = 0, phi = 0; bool valid = false; };
  std::vector<Node> nodes;
};
std::map<long, Warp> warps;
long next_warp = 1;
// Quad-mesh barrier CSR from the most recent warp_render:
// barrier cells (mixed validity, UV seam jump, lambda wrap)
// packed as row_ptr/col_idx over cell rows, for caller
// exact-render fixup. Invert = iterate CSR cells.
std::vector<int> barrier_row_ptr;
std::vector<int> barrier_col_idx;
int barrier_cols = 0;
} // namespace

long warp_create(long src_handle, long dst_w, long dst_h,
                 long cols, long rows, double step_x, double step_y,
                 long mip_level, long graticule_packed,
                 double grat_step_rad, double grat_threshold)
{
  if (!find(src_handle) || dst_w <= 0 || dst_h <= 0 ||
      dst_w > 65536 || dst_h > 65536 ||
      static_cast<long long>(dst_w) * dst_h > (1LL << 31) ||
      cols < 1 || rows < 1 || cols > 65536 || rows > 65536 ||
      step_x <= 0 || step_y <= 0)
  {
    error = "image.warp_create: bad handle or dimensions";
    return 0;
  }
  build_mip(src_handle);
  Warp w;
  w.src = src_handle;
  w.dst_w = static_cast<int>(dst_w);
  w.dst_h = static_cast<int>(dst_h);
  w.cols = static_cast<int>(cols);
  w.rows = static_cast<int>(rows);
  w.step_x = step_x;
  w.step_y = step_y;
  w.level = mip_level;
  w.grat_packed = graticule_packed;
  w.grat_step = grat_step_rad;
  w.grat_threshold = grat_threshold;
  w.nodes.assign(static_cast<size_t>(cols) * rows, Warp::Node{});
  long id = next_warp++;
  warps[id] = std::move(w);
  error.clear();
  return id;
}

bool warp_node(long warp, long gx, long gy, double u, double v,
               double lam, double phi, bool valid)
{
  auto it = warps.find(warp);
  if (it == warps.end() || gx < 0 || gy < 0 ||
      gx >= it->second.cols || gy >= it->second.rows)
  {
    error = "image.warp_node: unknown warp or node out of range";
    return false;
  }
  Warp::Node &n = it->second.nodes[static_cast<size_t>(gy) * it->second.cols + gx];
  n.u = u; n.v = v; n.lam = lam; n.phi = phi; n.valid = valid;
  return true;
}

long warp_render(long warp)
{
  auto it = warps.find(warp);
  if (it == warps.end() || !find(it->second.src))
  {
    error = "image.warp_render: unknown warp or source";
    warps.erase(warp);
    return 0;
  }
  Warp w = std::move(it->second);
  warps.erase(it);
  Img out;
  out.w = w.dst_w;
  out.h = w.dst_h;
  out.rgba.assign(static_cast<size_t>(w.dst_w) * w.dst_h * 4, 0);
  auto node = [&](int gx, int gy) -> Warp::Node const & {
    return w.nodes[static_cast<size_t>(gy) * w.cols + gx];
  };
  // Build barrier CSR: a quad cell is a barrier when bilinear
  // interpolation across it would smear -- mixed validity
  // (cut/horizon), source-UV jump (antimeridian seam), or
  // lambda wrap. Barrier cells render transparent; the
  // caller inverts the CSR list and exact-renders those cells.
  barrier_cols = std::max(0, w.cols - 1);
  barrier_row_ptr.assign(static_cast<size_t>(std::max(0, w.rows - 1)) + 1, 0);
  barrier_col_idx.clear();
  std::vector<char> barrier(
      static_cast<size_t>(barrier_cols) * std::max(0, w.rows - 1), 0);
  for (int gy = 0; gy + 1 < w.rows; ++gy)
  {
    for (int gx = 0; gx + 1 < w.cols; ++gx)
    {
      Warp::Node const &a = node(gx, gy), &b = node(gx + 1, gy);
      Warp::Node const &c = node(gx, gy + 1), &d = node(gx + 1, gy + 1);
      bool bad = !(a.valid && b.valid && c.valid && d.valid);
      if (!bad)
      {
        double umin = std::min(std::min(a.u, b.u), std::min(c.u, d.u));
        double umax = std::max(std::max(a.u, b.u), std::max(c.u, d.u));
        double vmin = std::min(std::min(a.v, b.v), std::min(c.v, d.v));
        double vmax = std::max(std::max(a.v, b.v), std::max(c.v, d.v));
        double lmin = std::min(std::min(a.lam, b.lam), std::min(c.lam, d.lam));
        double lmax = std::max(std::max(a.lam, b.lam), std::max(c.lam, d.lam));
        bad = (umax - umin > 0.5) || (vmax - vmin > 0.5) ||
              (lmax - lmin > 3.141592653589793);
      }
      if (bad)
      {
        barrier[static_cast<size_t>(gy) * barrier_cols + gx] = 1;
        barrier_col_idx.push_back(gx);
      }
    }
    barrier_row_ptr[static_cast<size_t>(gy) + 1] =
        static_cast<int>(barrier_col_idx.size());
  }
  for (int py = 0; py < w.dst_h; ++py)
  {
    double fy = w.rows > 1 ? std::clamp(py / w.step_y, 0.0,
                                        static_cast<double>(w.rows - 1)) : 0.0;
    int gy = w.rows > 1 ? std::min(static_cast<int>(std::floor(fy)),
                                    w.rows - 2) : 0;
    double ty = w.rows > 1 ? fy - gy : 0.0;
    int gy1 = std::min(gy + 1, w.rows - 1);
    for (int px = 0; px < w.dst_w; ++px)
    {
      double fx = w.cols > 1 ? std::clamp(px / w.step_x, 0.0,
                                          static_cast<double>(w.cols - 1)) : 0.0;
      int gx = w.cols > 1 ? std::min(static_cast<int>(std::floor(fx)),
                                      w.cols - 2) : 0;
      double tx = w.cols > 1 ? fx - gx : 0.0;
      int gx1 = std::min(gx + 1, w.cols - 1);
      Warp::Node const &n00 = node(gx, gy), &n10 = node(gx1, gy);
      Warp::Node const &n01 = node(gx, gy1), &n11 = node(gx1, gy1);
      if (!(n00.valid && n10.valid && n01.valid && n11.valid))
        continue;
      if (gx < barrier_cols && gy + 1 < w.rows &&
          barrier[static_cast<size_t>(gy) * barrier_cols + gx])
        continue;
      auto interp = [&](double Warp::Node::*f) {
        double top = n00.*f * (1 - tx) + n10.*f * tx;
        double bot = n01.*f * (1 - tx) + n11.*f * tx;
        return top * (1 - ty) + bot * ty;
      };
      double u = interp(&Warp::Node::u), v = interp(&Warp::Node::v);
      if (u < 0.0 || u > 1.0 || v < 0.0 || v > 1.0) continue;
      long packed;
      if (w.grat_packed != 0 && w.grat_step > 0)
      {
        double lam = interp(&Warp::Node::lam);
        double phi = interp(&Warp::Node::phi);
        auto dist = [&](double a) {
          double q = a / w.grat_step;
          return std::fabs(q - std::floor(q + 0.5)) * w.grat_step;
        };
        packed = std::min(dist(lam), dist(phi)) < w.grat_threshold
                     ? w.grat_packed
                     : sample_level(w.src, u, v, w.level);
      }
      else
        packed = sample_level(w.src, u, v, w.level);
      unsigned char *p = &out.rgba[(static_cast<size_t>(py) * w.dst_w + px) * 4];
      p[0] = static_cast<unsigned char>((packed >> 24) & 0xff);
      p[1] = static_cast<unsigned char>((packed >> 16) & 0xff);
      p[2] = static_cast<unsigned char>((packed >> 8) & 0xff);
      p[3] = static_cast<unsigned char>(packed & 0xff);
    }
  }
  long hnd = next_handle++;
  images[hnd] = std::move(out);
  error.clear();
  return hnd;
}

void warp_release(long warp) { warps.erase(warp); }

long warp_barrier_count()
{
  return static_cast<long>(barrier_col_idx.size());
}

long warp_barrier_cell(long index)
{
  if (index < 0 ||
      index >= static_cast<long>(barrier_col_idx.size()))
    return -1;
  int gy = 0;
  while (gy + 1 < static_cast<int>(barrier_row_ptr.size()) &&
         barrier_row_ptr[static_cast<size_t>(gy) + 1] <= index)
    ++gy;
  long gx = barrier_col_idx[static_cast<size_t>(index)];
  return (static_cast<long>(gy) << 32) | gx;
}

namespace
{
bool diff_pair(long a, long b, Img *&ia, Img *&ib)
{
  ia = find(a); ib = find(b);
  return ia && ib && ia->w == ib->w && ia->h == ib->h;
}
} // namespace

double diff_mean(long a, long b)
{
  Img *ia, *ib;
  if (!diff_pair(a, b, ia, ib)) return -1.0;
  double sum = 0;
  size_t n = ia->rgba.size();
  for (size_t i = 0; i < n; ++i)
    sum += std::abs(static_cast<int>(ia->rgba[i]) - ib->rgba[i]);
  return n ? sum / static_cast<double>(n) : 0.0;
}

long diff_max(long a, long b)
{
  Img *ia, *ib;
  if (!diff_pair(a, b, ia, ib)) return -1;
  long mx = 0;
  for (size_t i = 0; i < ia->rgba.size(); ++i)
    mx = std::max(mx, static_cast<long>(
        std::abs(static_cast<int>(ia->rgba[i]) - ib->rgba[i])));
  return mx;
}

long diff_alpha_mismatch(long a, long b)
{
  Img *ia, *ib;
  if (!diff_pair(a, b, ia, ib)) return -1;
  long count = 0;
  for (size_t i = 3; i < ia->rgba.size(); i += 4)
    if ((ia->rgba[i] > 0) != (ib->rgba[i] > 0)) ++count;
  return count;
}

void release(long handle) { images.erase(handle); }
std::string last_error() { return error; }
unsigned char const *pixels(long handle)
{
  Img *i = find(handle);
  return i ? i->rgba.data() : nullptr;
}
unsigned long long generation(long handle)
{
  Img *i = find(handle);
  return i ? i->gen : 0;
}

} // namespace image
