// SPDX-License-Identifier: MPL-2.0
#include "hudterm.hpp"

#include <string.h>

namespace hud {
namespace {

void put16(Cmd* c, uint16_t v) {
  c->data[c->len++] = static_cast<uint8_t>(v >> 8);
  c->data[c->len++] = static_cast<uint8_t>(v);
}

void start(Cmd* c, uint16_t fkt, uint16_t handle) {
  c->fkt = fkt;
  c->len = 0;
  put16(c, handle);
}

}  // namespace

void set_visibility(Cmd* c, uint16_t handle, bool on) {
  start(c, kSetVisibility, handle);
  c->data[c->len++] = on ? 1 : 0;
}

void switch_visibility(Cmd* c, uint16_t hide, uint16_t show) {
  start(c, kSwitchVisibility, hide);
  put16(c, show);
}

void remove_all(Cmd* c, uint16_t handle) { start(c, kRemoveAll, handle); }

void set_fill_color(Cmd* c, uint16_t handle, uint8_t colour) {
  start(c, kSetFillColor, handle);
  c->data[c->len++] = colour;
}

void set_line_width(Cmd* c, uint16_t handle, uint8_t width) {
  start(c, kSetLineWidth, handle);
  c->data[c->len++] = width;
}

void get_size(Cmd* c, uint16_t handle) { start(c, kGetSize, handle); }

bool add_polygon(Cmd* c, uint16_t handle, uint16_t index, const Point* points, size_t count, bool line) {
  if (!count || count > kMaxPoints) return false;
  start(c, kAddPolygon, handle);
  put16(c, index);
  c->data[c->len++] = line ? 2 : 3; /* a line, or filled */
  c->data[c->len++] = static_cast<uint8_t>(count);
  for (size_t i = 0; i < count; ++i) {
    put16(c, static_cast<uint16_t>(points[i].x));
    put16(c, static_cast<uint16_t>(points[i].y));
  }
  return true;
}

bool set_text_utf16(Cmd* c, uint16_t handle, const char* utf8) {
  start(c, kSetText, handle);
  c->data[c->len++] = 0x00;
  const size_t n = strlen(utf8);
  size_t units = 0;
  for (size_t i = 0; i < n;) {
    const unsigned char b = static_cast<unsigned char>(utf8[i]);
    const size_t k = b < 0x80 ? 1 : (b & 0xE0) == 0xC0 ? 2 : (b & 0xF0) == 0xE0 ? 3 : 0;
    if (!k || i + k > n) return false;
    uint32_t cp = k == 1 ? b : k == 2 ? (b & 0x1Fu) : (b & 0x0Fu);
    for (size_t j = 1; j < k; ++j) {
      const unsigned char cc = static_cast<unsigned char>(utf8[i + j]);
      if ((cc & 0xC0) != 0x80) return false;
      cp = (cp << 6) | (cc & 0x3Fu);
    }
    if (cp < 0x20 || ++units > kMaxTextUnits) return false;
    put16(c, static_cast<uint16_t>(cp));
    i += k;
  }
  put16(c, 0);
  return true;
}

bool set_text_latin(Cmd* c, uint16_t handle, const char* ascii) {
  start(c, kSetText, handle);
  c->data[c->len++] = 0x01;
  const size_t n = strlen(ascii);
  if (n > kMaxTextUnits) return false;
  for (size_t i = 0; i < n; ++i) {
    const unsigned char b = static_cast<unsigned char>(ascii[i]);
    if (b < 0x20 || b > 0x7E) return false;
    c->data[c->len++] = b;
  }
  c->data[c->len++] = 0;
  return true;
}

bool parse_size(const uint8_t* data, size_t len, uint16_t* handle, uint16_t* width, uint16_t* height) {
  if (len != 6 && len != 7) return false;
  const uint8_t* size = data + (len == 7 ? 3 : 2);
  *handle = be16(data);
  *width = be16(size);
  *height = be16(size + 2);
  return true;
}

}  // namespace hud
