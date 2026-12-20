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

/* True for a number written as text: digits with at most signs, points,
 * colons, commas, spaces and an 'x' ("185136", "1.00x", "-3", "0:42"). */
bool numeric(const char* text);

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

/* The width of a text in the cluster's field, in cells: two for a Chinese,
 * Japanese, Korean or full-width character, one for any other. */
size_t cells(const char* utf8);

/* How a line longer than the field moves: to the left a character at a
 * time (held at its start first), or in pages that follow one another;
 * either way once, its end then staying until the next line. */
struct Motion {
  bool pages;
  uint32_t step_ms;       /* scrolling: from one character to the next */
  uint32_t hold_start_ms; /* scrolling: the start shown before it moves */
  uint32_t page_ms;       /* pages: each one shown */
};

/* The part of a line shown at a given time in a field `max_cells` wide. */
class Scroller {
 public:
  static const size_t kMaxChars = 200;

  Scroller() : chars_(0), max_cells_(0), last_(0), pages_(0), start_ms_(0) {
    text_[0] = 0;
    motion_.pages = false;
    motion_.step_ms = motion_.hold_start_ms = motion_.page_ms = 1000;
  }

  /* A new line (or field or motion), shown from its start at `now_ms`. */
  void set(const char* utf8, size_t max_cells, const Motion& motion, uint64_t now_ms);
  /* The part shown at `now_ms`, as bytes of text(). */
  Piece at(uint64_t now_ms) const;
  const char* text() const { return text_; }
  /* True when the line is wider than the field. */
  bool moves() const { return last_ > 0; }
  /* The positions it scrolls through after the first, or its pages after the first. */
  size_t steps() const { return motion_.pages ? (pages_ ? pages_ - 1 : 0) : last_; }

 private:
  Piece window(size_t first) const; /* from character `first`, as many as fit */

  char text_[kMaxChars * 4 + 1];
  uint16_t start_[kMaxChars + 1]; /* each character's first byte; the end last */
  uint8_t cells_[kMaxChars];
  size_t chars_, max_cells_;
  size_t last_;                     /* scrolling: the first character of the last position */
  uint16_t page_first_[kMaxChars];  /* pages: each one's first character */
  uint16_t page_end_[kMaxChars];    /* and the character after its last */
  size_t pages_;
  Motion motion_;
  uint64_t start_ms_;
};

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
