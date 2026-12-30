// Streaming PNG writer: rows in, bounded memory out.
//
// DEFLATE (RFC 1951) fixed-Huffman blocks with greedy LZ77 over a
// 32 KiB window, wrapped as a zlib stream (RFC 1950) in IDAT
// chunks. Input is consumed row by row; retained state is the
// window, hash chains, and one output chunk buffer, independent of
// image height. Filter type 0 (None) per row; compression comes
// from LZ77 matching, which is effective on map imagery.
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace png_stream
{

inline std::uint32_t crc32_update(std::uint32_t crc,
                                  unsigned char const *data, size_t len)
{
  static std::uint32_t table[256];
  static bool ready = false;
  if (!ready)
  {
    for (std::uint32_t n = 0; n < 256; ++n)
    {
      std::uint32_t c = n;
      for (int k = 0; k < 8; ++k)
        c = (c & 1) ? (0xedb88320u ^ (c >> 1)) : (c >> 1);
      table[n] = c;
    }
    ready = true;
  }
  crc = ~crc;
  for (size_t i = 0; i < len; ++i)
    crc = table[(crc ^ data[i]) & 0xff] ^ (crc >> 8);
  return ~crc;
}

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
    ihdr[8] = 8;  // bit depth
    ihdr[9] = 6;  // RGBA
    ihdr[10] = 0; // compression
    ihdr[11] = 0; // filter
    ihdr[12] = 0; // interlace
    if (!chunk("IHDR", ihdr, 13)) return fail();
    // zlib header: 32K window, default algorithm, check bits.
    idat_.push_back(0x78);
    idat_.push_back(0x9c);
    adler_a_ = 1;
    adler_b_ = 0;
    return true;
  }

  // Append `rows` RGBA rows of width w_ (stride w_*4).
  bool write_rows(unsigned char const *rgba, int rows)
  {
    if (!file_ || rows_done_ + rows > h_) return false;
    size_t const row_bytes = static_cast<size_t>(w_) * 4;
    for (int r = 0; r < rows; ++r)
    {
      unsigned char filter = 0;
      adler(&filter, 1);
      adler(rgba + r * row_bytes, row_bytes);
      in_.push_back(filter);
      in_.insert(in_.end(), rgba + r * row_bytes,
                 rgba + (r + 1) * row_bytes);
      if (in_.size() >= kFlushAt && !deflate_some(false)) return fail();
    }
    rows_done_ += rows;
    return true;
  }

  bool close()
  {
    if (!file_) return false;
    bool ok = rows_done_ == h_;
    if (ok) ok = deflate_some(true);
    if (ok)
    {
      unsigned char tail[4];
      put32(tail, (adler_b_ << 16) | adler_a_);
      idat_.insert(idat_.end(), tail, tail + 4);
      ok = flush_idat();
    }
    if (ok) ok = chunk("IEND", nullptr, 0);
    std::fclose(file_);
    file_ = nullptr;
    return ok;
  }

private:
  static constexpr size_t kWindow = 32768;
  static constexpr size_t kFlushAt = 1 << 20;
  static constexpr int kHashBits = 15;
  static constexpr int kHashSize = 1 << kHashBits;

  std::FILE *file_ = nullptr;
  int w_ = 0, h_ = 0, rows_done_ = 0;
  std::uint32_t adler_a_ = 1, adler_b_ = 0;
  std::vector<unsigned char> in_;   // pending input (window + fresh)
  size_t pos_ = 0;                  // deflate cursor into in_
  std::vector<unsigned char> idat_; // pending compressed bytes
  std::uint32_t bitbuf_ = 0;
  int bitcnt_ = 0;
  std::array<int, kHashSize> head_{};
  std::vector<int> prev_; // chain links, indexed by absolute pos mod window

  bool fail()
  {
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
    std::uint32_t crc = crc32_update(0, head + 4, 4);
    if (len) crc = crc32_update(crc, data, len);
    unsigned char tail[4];
    put32(tail, crc);
    return std::fwrite(tail, 1, 4, file_) == 4;
  }

  bool flush_idat()
  {
    if (idat_.empty()) return true;
    bool ok = chunk("IDAT", idat_.data(), idat_.size());
    idat_.clear();
    return ok;
  }

  void adler(unsigned char const *data, size_t len)
  {
    // Modulo in blocks to keep sums in range.
    while (len > 0)
    {
      size_t block = std::min<size_t>(len, 5552);
      for (size_t i = 0; i < block; ++i)
      {
        adler_a_ += data[i];
        adler_b_ += adler_a_;
      }
      adler_a_ %= 65521;
      adler_b_ %= 65521;
      data += block;
      len -= block;
    }
  }

  void bits(std::uint32_t value, int count)
  {
    bitbuf_ |= value << bitcnt_;
    bitcnt_ += count;
    while (bitcnt_ >= 8)
    {
      idat_.push_back(static_cast<unsigned char>(bitbuf_ & 0xff));
      bitbuf_ >>= 8;
      bitcnt_ -= 8;
    }
  }

  // Huffman codes are emitted most-significant-bit first.
  void huff(std::uint32_t code, int count)
  {
    std::uint32_t rev = 0;
    for (int i = 0; i < count; ++i)
      rev = (rev << 1) | ((code >> i) & 1u);
    bits(rev, count);
  }

  void literal(int sym)
  {
    if (sym < 144) huff(0x30u + sym, 8);
    else if (sym < 256) huff(0x190u + (sym - 144), 9);
    else if (sym < 280) huff(sym - 256, 7);
    else huff(0xc0u + (sym - 280), 8);
  }

  void match(int length, int dist)
  {
    static int const base[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15,
                                 17, 19, 23, 27, 31, 35, 43, 51, 59,
                                 67, 83, 99, 115, 131, 163, 195, 227,
                                 258};
    static int const extra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1,
                                  1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4,
                                  4, 4, 5, 5, 5, 5, 0};
    int sym = 28;
    while (sym > 0 && base[sym] > length) --sym;
    literal(257 + sym);
    if (extra[sym])
      bits(static_cast<std::uint32_t>(length - base[sym]), extra[sym]);
    static int const dbase[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25,
                                  33, 49, 65, 97, 129, 193, 257, 385,
                                  513, 769, 1025, 1537, 2049, 3073,
                                  4097, 6145, 8193, 12289, 16385,
                                  24577};
    static int const dextra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3,
                                   4, 4, 5, 5, 6, 6, 7, 7, 8, 8,
                                   9, 9, 10, 10, 11, 11, 12, 12,
                                   13, 13};
    int dsym = 29;
    while (dsym > 0 && dbase[dsym] > dist) --dsym;
    huff(static_cast<std::uint32_t>(dsym), 5);
    if (dextra[dsym])
      bits(static_cast<std::uint32_t>(dist - dbase[dsym]), dextra[dsym]);
  }

  int hash3(size_t i) const
  {
    std::uint32_t v = in_[i] | (in_[i + 1] << 8) | (in_[i + 2] << 16);
    return static_cast<int>((v * 0x9e3779b1u) >> (32 - kHashBits));
  }

  // Compress pending input; when final, emit the last block and
  // byte-align. Keeps the trailing window for future matches.
  bool deflate_some(bool final)
  {
    if (prev_.size() != kWindow) prev_.assign(kWindow, -1);
    // One fixed-Huffman block per call.
    bits(final ? 1u : 0u, 1);
    bits(1u, 2); // BTYPE=01 fixed Huffman
    size_t const limit = final ? in_.size()
                               : (in_.size() > 258 ? in_.size() - 258 : 0);
    while (pos_ < limit)
    {
      int best_len = 0, best_dist = 0;
      if (pos_ + 3 <= in_.size())
      {
        int h = hash3(pos_);
        int cand = head_[h];
        int tries = 0;
        while (cand >= 0 && tries < 32)
        {
          size_t c = static_cast<size_t>(cand);
          if (c >= pos_ || pos_ - c > kWindow) break;
          int len = 0;
          int maxlen = static_cast<int>(
              std::min<size_t>(258, in_.size() - pos_));
          while (len < maxlen && in_[c + len] == in_[pos_ + len])
            ++len;
          if (len >= 3 && len > best_len)
          {
            best_len = len;
            best_dist = static_cast<int>(pos_ - c);
            if (len >= 258) break;
          }
          cand = prev_[c % kWindow];
          ++tries;
        }
        prev_[pos_ % kWindow] = head_[h];
        head_[h] = static_cast<int>(pos_);
      }
      if (best_len >= 3)
      {
        match(best_len, best_dist);
        // Index the matched span's interior positions sparsely:
        // every position keeps chains useful for map rows.
        for (int i = 1; i < best_len; ++i)
        {
          size_t p = pos_ + i;
          if (p + 3 <= in_.size())
          {
            int h = hash3(p);
            prev_[p % kWindow] = head_[h];
            head_[h] = static_cast<int>(p);
          }
        }
        pos_ += best_len;
      }
      else
      {
        literal(in_[pos_]);
        ++pos_;
      }
      if (idat_.size() >= (1u << 20) && !flush_idat()) return false;
    }
    literal(256); // end of block
    if (final)
    {
      if (bitcnt_ > 0)
      {
        idat_.push_back(static_cast<unsigned char>(bitbuf_ & 0xff));
        bitbuf_ = 0;
        bitcnt_ = 0;
      }
    }
    // Drop consumed input beyond the window; rebase hash chains.
    if (!final && pos_ > kWindow)
    {
      size_t drop = pos_ - kWindow;
      in_.erase(in_.begin(), in_.begin() + drop);
      pos_ -= drop;
      for (auto &v : head_) v = v >= static_cast<int>(drop)
                                   ? v - static_cast<int>(drop) : -1;
      for (auto &v : prev_) v = v >= static_cast<int>(drop)
                                   ? v - static_cast<int>(drop) : -1;
      // prev_ is indexed by position mod window; rebasing shifts
      // slots when drop % window != 0. Rotate to match.
      size_t rot = drop % kWindow;
      if (rot)
        std::rotate(prev_.begin(), prev_.begin() + rot, prev_.end());
    }
    return flush_idat();
  }
};

} // namespace png_stream
