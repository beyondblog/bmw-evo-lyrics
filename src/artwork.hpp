// SPDX-License-Identifier: MPL-2.0
/* A song's artwork for the screen: a JPEG or PNG file decoded
 * (third_party/stb), cut to a square from its middle, scaled to `side` and
 * its corners rounded, as LVGL's ARGB8888 (B, G, R, A bytes). */
#ifndef LYRICS_ARTWORK_HPP
#define LYRICS_ARTWORK_HPP

#include <stddef.h>
#include <stdint.h>

namespace artwork {

/* Files larger than this are not read. */
const size_t kMaxFile = 4u << 20;

/* Decodes `data` into `out` (side * side * 4 bytes). False when it is not
 * an image stb_image reads; `why` (may be NULL) then says why. `width` and
 * `height` (may be NULL) receive the picture's own size. */
bool decode(const unsigned char* data, size_t size, int side, int radius, unsigned char* out, const char** why,
            int* width, int* height);

/* The same from a file. */
bool load(const char* path, int side, int radius, unsigned char* out, const char** why, int* width, int* height);

/* "JPEG", "PNG", "BMP", "GIF" or "?" from the first bytes. */
const char* kind(const unsigned char* data, size_t size);

}  // namespace artwork

#endif  // LYRICS_ARTWORK_HPP
