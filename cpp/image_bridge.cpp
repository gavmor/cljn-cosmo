// Opt-in :media/image implementation: stb_image + stb_image_write.
#include "image_bridge.hpp"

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
  if (w <= 0 || h <= 0 || w > 16384 || h > 16384)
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

long sample(long handle, double u, double v)
{
  Img *img = find(handle);
  if (!img) return 0;
  double x = std::clamp(u, 0.0, 1.0) * (img->w - 1);
  double y = std::clamp(v, 0.0, 1.0) * (img->h - 1);
  int x0 = static_cast<int>(std::floor(x)), y0 = static_cast<int>(std::floor(y));
  int x1 = std::min(x0 + 1, img->w - 1), y1 = std::min(y0 + 1, img->h - 1);
  double fx = x - x0, fy = y - y0;
  unsigned char out[4];
  for (int c = 0; c < 4; ++c)
  {
    auto px = [&](int xx, int yy) {
      return static_cast<double>(img->rgba[(static_cast<size_t>(yy) * img->w + xx) * 4 + c]);
    };
    double top = px(x0, y0) * (1 - fx) + px(x1, y0) * fx;
    double bot = px(x0, y1) * (1 - fx) + px(x1, y1) * fx;
    out[c] = static_cast<unsigned char>(std::lround(top * (1 - fy) + bot * fy));
  }
  return pack(out);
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
