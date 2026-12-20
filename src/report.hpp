// SPDX-License-Identifier: MPL-2.0
/* The service's report as the screen reads it: tab-separated lines, "E" at
 * the end (Lyrics::report in main.cpp writes them).
 *
 *   R  stamp state layout terminal sent answered refused timeouts yields
 *      texts utf16 most pps cds sizes
 *   S  key mode piece line previous      the cluster's text and the one before
 *   M  present status elapsed elapsed_at duration artwork_id artwork_size
 *      lyrics_on artwork_path name artist album app
 *   K  presses kind result player     the last button press and what it did
 *   E
 *
 * Pure: host-tested. */
#ifndef LYRICS_REPORT_HPP
#define LYRICS_REPORT_HPP

#include <stddef.h>
#include <stdint.h>

namespace report {

const size_t kText = 200, kPath = 256;

struct Report {
  char state[24], layout[8];
  unsigned host;
  char key[160], mode[8], piece[kText], line[kText], previous[kText];
  /* The song (PPS nowplaying). */
  bool present, lyrics_on;
  char status[16];
  uint32_t elapsed_ms, duration_ms, artwork_id, artwork_size;
  uint64_t elapsed_at_ms;
  char artwork[kPath], name[kText], artist[kText], album[kText], app[64];
  /* The media controls. */
  unsigned presses;
  char control[8], result[12];
  bool player;
};

/* Parses `text` (cut in place). False when it is incomplete (being written)
 * or older than 12 s at `now_ms`. */
bool parse(char* text, uint64_t now_ms, Report* r);

bool playing(const Report& r);
bool paused(const Report& r);
/* The position now, moved on while it plays, at most the length. */
uint32_t position(const Report& r, uint64_t now_ms);

}  // namespace report

#endif  // LYRICS_REPORT_HPP
