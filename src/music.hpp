// SPDX-License-Identifier: MPL-2.0
/* The song playing, as iAP2 (CarPlay) publishes it in its PPS object
 * "nowplaying": its name, artist, album, the app, the position and length,
 * playing or not, and its artwork's size. With a phone app's car lyrics on,
 * MediaItemTitle holds the current line of the lyrics and MediaItemArtist
 * "artist — song" (seen on a car: 波点音乐 sends "洪启 — 我想，我想").
 * Pure: host-tested. */
#ifndef LYRICS_MUSIC_HPP
#define LYRICS_MUSIC_HPP

#include <stddef.h>
#include <stdint.h>

namespace music {

const size_t kText = 200;

struct Song {
  bool present;           /* a nowplaying object was read */
  char title[kText];      /* MediaItemTitle: the lyric line, or the song's name */
  char artist_field[kText]; /* MediaItemArtist as it came */
  char album[kText];      /* MediaItemAlbumTitle */
  char app[64];           /* PlaybackAppName */
  char status[16];        /* PlaybackStatus: Playing, Paused, Stopped... */
  uint32_t elapsed_ms;    /* PlaybackElapsedTimeInMilliseconds */
  uint64_t elapsed_at_ms; /* when it was read (the monotonic clock) */
  uint32_t duration_ms;   /* MediaItemPlaybackDurationInMilliseconds */
  uint32_t artwork_id;    /* MediaItemArtworkFileTransferIdentifier */
  uint32_t artwork_size;  /* MediaItemArtworkSize, bytes */
};

void clear(Song* song);

/* One attribute of a nowplaying object. Returns true when the song's
 * texts, state or artwork changed (not for the position alone). */
bool apply(Song* song, const char* name, const char* value, uint64_t now_ms);

bool playing(const Song& song);

/* The song's name and artist: from "artist — song" in MediaItemArtist (car
 * lyrics on), else MediaItemTitle and MediaItemArtist as they are. */
void names(const Song& song, char* name, size_t name_size, char* artist, size_t artist_size);

/* True when the title holds a line of lyrics rather than the song's name. */
bool lyrics_on(const Song& song);

/* The position now: the last one read, moved on while it plays, at most the
 * length. */
uint32_t position(const Song& song, uint64_t now_ms);

/* "m:ss" (or "h:mm:ss"). */
void clock_text(uint32_t ms, char* out, size_t size);

/* A bar of the waveform drawn while music plays (made up: no sound reaches
 * an application), 0..1000, for bar `index` of `count` at `t_ms`: moving
 * smoothly, livelier in the middle, different for each song (`seed`). */
int wave(size_t index, size_t count, uint64_t t_ms, uint32_t seed);

/* A 32-bit hash of a text, for the seed. */
uint32_t hash(const char* text);

}  // namespace music

#endif  // LYRICS_MUSIC_HPP
