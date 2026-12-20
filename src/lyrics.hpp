// SPDX-License-Identifier: MPL-2.0
/* Texts for the cluster: UTF-8 helpers, a long text cut into pieces that
 * fit the cluster's text field, and the strings found in a MOST message's
 * payload or a PPS object. Pure: host-tested. */
#ifndef LYRICS_LYRICS_HPP
#define LYRICS_LYRICS_HPP

#include <stddef.h>
#include <stdint.h>

namespace lyrics {

/* Copies UTF-8 into `out` (size bytes with the end), cut at a character
 * boundary; tabs, line ends and other control characters become spaces;
 * malformed bytes are left out. */
void copy_text(char* out, size_t size, const char* text, size_t bytes = static_cast<size_t>(-1));

/* Spaces at both ends removed, in place. */
void trim(char* text);

/* UTF-16 code units of a UTF-8 text (a character beyond the basic plane
 * counts two). */
size_t utf16_units(const char* utf8);

/* True when every byte is printable ASCII (the cluster's Latin texts). */
bool is_ascii(const char* text);

/* A piece of a text, as bytes of it. */
struct Piece {
  size_t at, len;
};

/* Cuts `utf8` into pieces of at most `max_units` UTF-16 units each: at a
 * space in the piece's second half where there is one, else at a character.
 * Spaces at a cut are left out. Returns the count (0 for an empty text), at
 * most `max_pieces`; the last then ends with the text cut short. */
size_t split(const char* utf8, size_t max_units, Piece* pieces, size_t max_pieces);

/* A string found in a binary payload. */
struct Found {
  size_t at;        /* where it starts (its encoding byte, if any) */
  uint8_t encoding; /* the MOST string's encoding byte, 0xFF for a bare run */
  char text[160];   /* as UTF-8 */
};

/* The strings of a MOST payload: MOST strings (an encoding byte, 00
 * UTF-16BE, 01-05 or 0x12 single bytes, the text and its end) where they
 * read as text, else runs of at least three printable UTF-8 characters.
 * Returns the count, at most `max`. */
size_t extract_strings(const uint8_t* data, size_t len, Found* out, size_t max);

/* One attribute of a PPS object ("name:encoding:value" lines). */
struct Attr {
  char name[48];
  char encoding[8];
  char value[200];
};

/* Parses a PPS object's text: its name from the "@name" line, then up to
 * `max` attributes. Returns the count. */
size_t parse_pps(const char* text, char* object, size_t object_size, Attr* attrs, size_t max);

/* The string members of a JSON text ("key":"value"), as "key" and "value",
 * nested keys joined with dots is not attempted: only the innermost key.
 * Returns the count, at most `max`. */
struct Member {
  char key[40];
  char value[160];
};
size_t json_strings(const char* json, Member* out, size_t max);

/* Case-insensitive search for any of the '|'-separated words. */
bool contains_any(const char* text, const char* words);

}  // namespace lyrics

#endif
