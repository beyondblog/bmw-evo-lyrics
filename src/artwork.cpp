// SPDX-License-Identifier: MPL-2.0
#include "artwork.hpp"

#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wcast-qual"
#pragma GCC diagnostic ignored "-Wold-style-cast"
#pragma GCC diagnostic ignored "-Wshadow"
#pragma GCC diagnostic ignored "-Wtype-limits"
#endif
#include "../third_party/stb/stb_image.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace artwork {

const char* kind(const unsigned char* d, size_t n) {
  if (n >= 3 && d[0] == 0xFF && d[1] == 0xD8 && d[2] == 0xFF) return "JPEG";
  if (n >= 8 && !memcmp(d, "\x89PNG\r\n\x1a\n", 8)) return "PNG";
  if (n >= 2 && d[0] == 'B' && d[1] == 'M') return "BMP";
  if (n >= 4 && !memcmp(d, "GIF8", 4)) return "GIF";
  return "?";
}

namespace {

/* How much of a pixel at (x, y) (its centre at +0.5) lies inside a square
 * of `side` with corners of `radius`: 0..255, edges smoothed. */
int coverage(int x, int y, int side, int radius) {
  if (radius <= 0) return 255;
  const int r = radius;
  int cx, cy;
  if (x < r)
    cx = r;
  else if (x >= side - r)
    cx = side - r - 1;
  else
    return 255;
  if (y < r)
    cy = r;
  else if (y >= side - r)
    cy = side - r - 1;
  else
    return 255;
  /* Fixed point, 1/16 pixel, 4x4 samples. */
  int inside = 0;
  const long r16 = static_cast<long>(r) * 16;
  for (int sy = 0; sy < 4; ++sy)
    for (int sx = 0; sx < 4; ++sx) {
      const long dx = (x * 16 + sx * 4 + 2) - (cx * 16 + 8);
      const long dy = (y * 16 + sy * 4 + 2) - (cy * 16 + 8);
      if (dx * dx + dy * dy <= r16 * r16) ++inside;
    }
  return inside * 255 / 16;
}

}  // namespace

bool decode(const unsigned char* data, size_t size, int side, int radius, unsigned char* out, const char** why,
            int* width, int* height) {
  if (why) *why = "";
  if (side <= 0 || size == 0 || size > kMaxFile) {
    if (why) *why = "empty or too large";
    return false;
  }
  int w = 0, h = 0, comp = 0;
  unsigned char* rgba = stbi_load_from_memory(data, static_cast<int>(size), &w, &h, &comp, 4);
  if (!rgba) {
    if (why) *why = stbi_failure_reason();
    return false;
  }
  if (width) *width = w;
  if (height) *height = h;
  /* The middle square, scaled with an average of the source pixels each
   * target pixel covers (a box filter), or the nearest when enlarging. */
  const int sq = w < h ? w : h;
  const int ox = (w - sq) / 2, oy = (h - sq) / 2;
  for (int y = 0; y < side; ++y) {
    const int y0 = oy + y * sq / side;
    int y1 = oy + (y + 1) * sq / side;
    if (y1 <= y0) y1 = y0 + 1;
    for (int x = 0; x < side; ++x) {
      const int x0 = ox + x * sq / side;
      int x1 = ox + (x + 1) * sq / side;
      if (x1 <= x0) x1 = x0 + 1;
      unsigned long sum[3] = {0, 0, 0}, count = 0;
      for (int yy = y0; yy < y1 && yy < h; ++yy)
        for (int xx = x0; xx < x1 && xx < w; ++xx) {
          const unsigned char* s = rgba + (static_cast<size_t>(yy) * w + xx) * 4;
          sum[0] += s[0];
          sum[1] += s[1];
          sum[2] += s[2];
          ++count;
        }
      if (!count) count = 1;
      unsigned char* d = out + (static_cast<size_t>(y) * side + x) * 4;
      d[0] = static_cast<unsigned char>(sum[2] / count); /* B */
      d[1] = static_cast<unsigned char>(sum[1] / count); /* G */
      d[2] = static_cast<unsigned char>(sum[0] / count); /* R */
      d[3] = static_cast<unsigned char>(coverage(x, y, side, radius));
    }
  }
  stbi_image_free(rgba);
  return true;
}

bool load(const char* path, int side, int radius, unsigned char* out, const char** why, int* width, int* height) {
  if (why) *why = "";
  const int fd = open(path, O_RDONLY);
  if (fd < 0) {
    if (why) *why = "cannot open";
    return false;
  }
  struct stat st;
  if (fstat(fd, &st) != 0 || st.st_size <= 0 || static_cast<size_t>(st.st_size) > kMaxFile) {
    close(fd);
    if (why) *why = "empty or too large";
    return false;
  }
  const size_t size = static_cast<size_t>(st.st_size);
  unsigned char* data = static_cast<unsigned char*>(malloc(size));
  size_t at = 0;
  while (data && at < size) {
    const ssize_t got = read(fd, data + at, size - at);
    if (got <= 0) break;
    at += static_cast<size_t>(got);
  }
  close(fd);
  if (!data || at != size) {
    free(data);
    if (why) *why = "cannot read";
    return false;
  }
  const bool ok = decode(data, size, side, radius, out, why, width, height);
  free(data);
  return ok;
}

}  // namespace artwork
