// SPDX-License-Identifier: MPL-2.0
/* The cluster's drawing terminal on MOST (FBlock 0x82, "HUDTerminal"): the
 * payloads of the few calls the compass uses. Every call is a method sent as
 * StartResultAck (op 6); its payload starts with a u16 handle (the instance
 * drawn on), the rest is big-endian. The cluster answers ResultAck (op 0xD)
 * or ErrorAck (op 0xF). Protocol facts as published by the NBT-AAD,
 * carplay-advanced and nbt-android-auto projects (README, "Credits"); the
 * code is this application's own. Pure: host-tested. */
#ifndef COMPASS_HUDTERM_HPP
#define COMPASS_HUDTERM_HPP

#include <stddef.h>
#include <stdint.h>

namespace hud {

const uint8_t kFBlock = 0x82;
const uint8_t kOpStartResultAck = 0x6;
const uint8_t kOpError = 0x9;
const uint8_t kOpStatus = 0xC;
const uint8_t kOpResultAck = 0xD;
const uint8_t kOpErrorAck = 0xF;

enum Fkt {
  kSetVisibility = 0x204,
  kSwitchVisibility = 0x20E,
  kSetText = 0x210,
  kSetLineWidth = 0x219,
  kSetFillColor = 0x21B,
  kAddPolygon = 0x21D,
  kRemoveAll = 0x220,
  kGetSize = 0xC04
};

struct Point {
  int16_t x, y;
};

const size_t kMaxPoints = 99; /* the cluster refuses more */
const size_t kMaxTextUnits = 24;

/* One call: the function and its payload. */
struct Cmd {
  uint16_t fkt;
  uint16_t len;
  uint8_t data[6 + 4 * 99 + 2];
};

void set_visibility(Cmd* c, uint16_t handle, bool on);
void switch_visibility(Cmd* c, uint16_t hide, uint16_t show);
void remove_all(Cmd* c, uint16_t handle);
void set_fill_color(Cmd* c, uint16_t handle, uint8_t colour);
void set_line_width(Cmd* c, uint16_t handle, uint8_t width);
void get_size(Cmd* c, uint16_t handle);
/* Item `index` of the picture: a filled polygon, or with `line` a line
 * through the points in the picture's line width; false with no point or
 * more than kMaxPoints. */
bool add_polygon(Cmd* c, uint16_t handle, uint16_t index, const Point* points, size_t count, bool line = false);
/* Text as UTF-16BE (encoding byte 00), from UTF-8 of the basic plane; ""
 * clears. False when malformed or longer than kMaxTextUnits. */
bool set_text_utf16(Cmd* c, uint16_t handle, const char* utf8);
/* Text in ISO-8859-15 (encoding byte 01), from ASCII. */
bool set_text_latin(Cmd* c, uint16_t handle, const char* ascii);

/* An ImageGetSize answer: [handle][w][h] or [handle][01][w][h], u16
 * big-endian. False for another shape. */
bool parse_size(const uint8_t* data, size_t len, uint16_t* handle, uint16_t* width, uint16_t* height);

inline uint16_t be16(const uint8_t* p) { return static_cast<uint16_t>((p[0] << 8) | p[1]); }

}  // namespace hud

#endif
