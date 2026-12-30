// Streaming PNG writer: rows in, bounded memory out.
// Compression is miniz tdefl (already linked via the ClojureNative
// runtime's zip third-party), streaming through a put-buffer callback
// into IDAT chunks. Retained state is the tdefl compressor plus one
// output chunk buffer, independent of image height. Filter type 0
// (None) per row.
#pragma once

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#define MINIZ_HEADER_FILE_ONLY
#include "miniz.h"

namespace png_stream
{

class Writer
{
public:
  bool open(std::string const &path, int width, int height)
  {
    w_ = width;
    h_ = height;
    rows_done_ = 0;
    file_ = std::fopen(path.c_str(), "wb");
    if (!file_) return false;
    static unsigned char const sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    if (std::fwrite(sig, 1, 8, file_) != 8) return fail();
    unsigned char ihdr[13];
    put32(ihdr, static_cast<std::uint32_t>(width));
    put32(ihdr + 4, static_cast<std::uint32_t>(height));
    ihdr[8] = 8;
    ihdr[9] = 6;
    ihdr[10] = 0;
    ihdr[11] = 0;
    ihdr[12] = 0;
    if (!chunk("IHDR", ihdr, 13)) return fail();
    comp_.reset(tdefl_compressor_alloc());
    if (!comp_) return fail();
    mz_uint flags = tdefl_create_comp_flags_from_zip_params(
        MZ_DEFAULT_COMPRESSION, MZ_DEFAULT_WINDOW_BITS,
        MZ_DEFAULT_STRATEGY);
    if (tdefl_init(comp_.get(), &Writer::put_buf, this,
                   static_cast<int>(flags)) != TDEFL_STATUS_OKAY)
      return fail();
    return true;
  }

  bool write_rows(unsigned char const *rgba, int rows)
  {
    if (!file_ || !comp_ || rows_done_ + rows > h_) return false;
    size_t const row_bytes = static_cast<size_t>(w_) * 4;
    unsigned char const filter = 0;
    for (int r = 0; r < rows; ++r)
    {
      if (!compress(&filter, 1, TDEFL_NO_FLUSH)) return fail();
      if (!compress(rgba + r * row_bytes, row_bytes, TDEFL_NO_FLUSH))
        return fail();
    }
    rows_done_ += rows;
    return true;
  }

  bool close()
  {
    if (!file_) return false;
    bool ok = rows_done_ == h_ && comp_;
    if (ok) ok = compress(nullptr, 0, TDEFL_FINISH);
    if (ok) ok = flush_idat();
    if (ok) ok = chunk("IEND", nullptr, 0);
    comp_.reset();
    std::fclose(file_);
    file_ = nullptr;
    return ok;
  }

private:
  struct CompDeleter
  {
    void operator()(tdefl_compressor *p) const { tdefl_compressor_free(p); }
  };

  std::FILE *file_ = nullptr;
  int w_ = 0, h_ = 0, rows_done_ = 0;
  std::unique_ptr<tdefl_compressor, CompDeleter> comp_;
  std::vector<unsigned char> idat_;

  bool fail()
  {
    comp_.reset();
    if (file_) std::fclose(file_);
    file_ = nullptr;
    return false;
  }

  static void put32(unsigned char *p, std::uint32_t v)
  {
    p[0] = static_cast<unsigned char>(v >> 24);
    p[1] = static_cast<unsigned char>(v >> 16);
    p[2] = static_cast<unsigned char>(v >> 8);
    p[3] = static_cast<unsigned char>(v);
  }

  bool chunk(char const *type, unsigned char const *data, size_t len)
  {
    unsigned char head[8];
    put32(head, static_cast<std::uint32_t>(len));
    std::memcpy(head + 4, type, 4);
    if (std::fwrite(head, 1, 8, file_) != 8) return false;
    if (len && std::fwrite(data, 1, len, file_) != len) return false;
    mz_ulong crc = mz_crc32(MZ_CRC32_INIT, head + 4, 4);
    if (len) crc = mz_crc32(crc, data, len);
    unsigned char tail[4];
    put32(tail, static_cast<std::uint32_t>(crc));
    return std::fwrite(tail, 1, 4, file_) == 4;
  }

  bool flush_idat()
  {
    if (idat_.empty()) return true;
    bool ok = chunk("IDAT", idat_.data(), idat_.size());
    idat_.clear();
    return ok;
  }

  static mz_bool put_buf(void const *buf, int len, void *user)
  {
    auto *self = static_cast<Writer *>(user);
    auto const *p = static_cast<unsigned char const *>(buf);
    self->idat_.insert(self->idat_.end(), p, p + len);
    if (self->idat_.size() >= (1u << 20))
      return self->flush_idat() ? MZ_TRUE : MZ_FALSE;
    return MZ_TRUE;
  }

  bool compress(unsigned char const *data, size_t len, tdefl_flush flush)
  {
    tdefl_status st = tdefl_compress_buffer(comp_.get(), data, len, flush);
    return flush == TDEFL_FINISH ? st == TDEFL_STATUS_DONE
                                 : st == TDEFL_STATUS_OKAY;
  }
};

} // namespace png_stream
