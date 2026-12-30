// Opt-in :media/image implementation: stb_image + stb_image_write.
#include "image_bridge.hpp"
#include "png_stream.hpp"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO_REPLACEMENT
#include "stb_image.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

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
  // Mip pyramid levels 1.. (level 0 is rgba/w/h), box-filtered.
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
    for (int y = 0; y < nh; ++y)
      for (int x = 0; x < nw; ++x)
      {
        int sx = std::min(w - 1, x * 2), sy = std::min(h - 1, y * 2);
        int sx1 = std::min(w - 1, sx + 1), sy1 = std::min(h - 1, sy + 1);
        for (int c = 0; c < 4; ++c)
        {
          int sum = src[(static_cast<size_t>(sy) * w + sx) * 4 + c] +
                    src[(static_cast<size_t>(sy) * w + sx1) * 4 + c] +
                    src[(static_cast<size_t>(sy1) * w + sx) * 4 + c] +
                    src[(static_cast<size_t>(sy1) * w + sx1) * 4 + c];
          lvl.rgba[(static_cast<size_t>(y) * nw + x) * 4 + c] =
              static_cast<unsigned char>((sum + 2) / 4);
        }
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
  build_mip(handle);
  double scale = std::min(1.0, static_cast<double>(max_dim) /
                                   std::max(img->w, img->h));
  int nw = std::max(1, static_cast<int>(std::lround(img->w * scale)));
  int nh = std::max(1, static_cast<int>(std::lround(img->h * scale)));
  // Pick the mip level at or just above the target size so the
  // bilinear pass is a bounded, well-filtered resample.
  long level = 0;
  while (level < static_cast<long>(img->mips.size()) &&
         img->mips[static_cast<size_t>(level)].w >= nw &&
         img->mips[static_cast<size_t>(level)].h >= nh)
    ++level;
  Img out;
  out.w = nw; out.h = nh;
  out.rgba.assign(static_cast<size_t>(nw) * nh * 4, 0);
  for (int y = 0; y < nh; ++y)
    for (int x = 0; x < nw; ++x)
    {
      long packed = sample_level(handle, (x + 0.5) / nw,
                                 (y + 0.5) / nh, level);
      unsigned char *p = &out.rgba[(static_cast<size_t>(y) * nw + x) * 4];
      p[0] = static_cast<unsigned char>((packed >> 24) & 0xff);
      p[1] = static_cast<unsigned char>((packed >> 16) & 0xff);
      p[2] = static_cast<unsigned char>((packed >> 8) & 0xff);
      p[3] = static_cast<unsigned char>(packed & 0xff);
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
