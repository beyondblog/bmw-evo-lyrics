// SPDX-License-Identifier: MPL-2.0
#include "music.hpp"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lyrics.hpp"

namespace music {
namespace {

/* Copies when it differs; true when it did. */
bool set(char* field, size_t size, const char* value) {
  char text[kText];
  lyrics::copy_text(text, sizeof(text) < size ? sizeof(text) : size, value);
  lyrics::trim(text);
  if (!strcmp(field, text)) return false;
  memcpy(field, text, strlen(text) + 1);
  return true;
}

uint32_t number(const char* value) {
  char* end = NULL;
  const unsigned long n = strtoul(value, &end, 10);
  return end != value ? static_cast<uint32_t>(n) : 0;
}

/* "artist — song": the em dash (or a long dash) between spaces. */
const char* const kDashes[] = {" \xE2\x80\x94 ", " \xE2\x80\x93 ", " \xE2\x80\x95 "};

const char* dash(const char* text, size_t* len) {
  for (size_t i = 0; i < sizeof(kDashes) / sizeof(kDashes[0]); ++i) {
    const char* at = strstr(text, kDashes[i]);
    if (at) {
      *len = strlen(kDashes[i]);
      return at;
    }
  }
  return NULL;
}

}  // namespace

void clear(Song* song) { memset(song, 0, sizeof(*song)); }

bool apply(Song* song, const char* name, const char* value, uint64_t now_ms) {
  song->present = true;
  if (!strcmp(name, "MediaItemTitle")) return set(song->title, sizeof(song->title), value);
  if (!strcmp(name, "MediaItemArtist")) return set(song->artist_field, sizeof(song->artist_field), value);
  if (!strcmp(name, "MediaItemAlbumTitle")) return set(song->album, sizeof(song->album), value);
  if (!strcmp(name, "PlaybackAppName")) return set(song->app, sizeof(song->app), value);
  if (!strcmp(name, "PlaybackStatus")) {
    if (!set(song->status, sizeof(song->status), value)) return false;
    song->elapsed_at_ms = now_ms; /* it moves on (or stops) from here */
    return true;
  }
  if (!strcmp(name, "PlaybackElapsedTimeInMilliseconds")) {
    /* Stamped when it changes: read again unchanged, it is as old as before. */
    const uint32_t n = number(value);
    if (n != song->elapsed_ms || !song->elapsed_at_ms) {
      song->elapsed_ms = n;
      song->elapsed_at_ms = now_ms;
    }
    return false;
  }
  if (!strcmp(name, "MediaItemPlaybackDurationInMilliseconds")) {
    const uint32_t n = number(value);
    if (n == song->duration_ms) return false;
    song->duration_ms = n;
    return true;
  }
  if (!strcmp(name, "MediaItemArtworkFileTransferIdentifier")) {
    const uint32_t n = number(value);
    if (n == song->artwork_id) return false;
    song->artwork_id = n;
    return true;
  }
  if (!strcmp(name, "MediaItemArtworkSize")) {
    const uint32_t n = number(value);
    if (n == song->artwork_size) return false;
    song->artwork_size = n;
    return true;
  }
  return false;
}

bool playing(const Song& song) { return !strcmp(song.status, "Playing"); }

bool lyrics_on(const Song& song) {
  size_t len = 0;
  return dash(song.artist_field, &len) != NULL;
}

void names(const Song& song, char* name, size_t name_size, char* artist, size_t artist_size) {
  size_t len = 0;
  const char* at = dash(song.artist_field, &len);
  if (at) {
    lyrics::copy_text(artist, artist_size, song.artist_field, static_cast<size_t>(at - song.artist_field));
    lyrics::copy_text(name, name_size, at + len);
  } else {
    lyrics::copy_text(name, name_size, song.title);
    lyrics::copy_text(artist, artist_size, song.artist_field);
  }
  lyrics::trim(name);
  lyrics::trim(artist);
}

uint32_t position(const Song& song, uint64_t now_ms) {
  uint64_t at = song.elapsed_ms;
  if (playing(song) && song.elapsed_at_ms && now_ms > song.elapsed_at_ms) at += now_ms - song.elapsed_at_ms;
  if (song.duration_ms && at > song.duration_ms) at = song.duration_ms;
  return static_cast<uint32_t>(at);
}

void clock_text(uint32_t ms, char* out, size_t size) {
  const uint32_t s = ms / 1000;
  if (s >= 3600)
    snprintf(out, size, "%u:%02u:%02u", s / 3600, (s / 60) % 60, s % 60);
  else
    snprintf(out, size, "%u:%02u", s / 60, s % 60);
}

uint32_t hash(const char* text) {
  uint32_t h = 2166136261u;
  for (const unsigned char* p = reinterpret_cast<const unsigned char*>(text); *p; ++p) h = (h ^ *p) * 16777619u;
  return h;
}

int wave(size_t index, size_t count, uint64_t t_ms, uint32_t seed) {
  if (!count) return 0;
  /* Each bar its own speeds and phases, from the seed. */
  uint32_t h = seed ^ (static_cast<uint32_t>(index) * 2654435761u);
  h ^= h >> 15;
  h *= 2246822519u;
  h ^= h >> 13;
  const float r1 = static_cast<float>(h & 1023) / 1023.0f;
  const float r2 = static_cast<float>((h >> 10) & 1023) / 1023.0f;
  const float r3 = static_cast<float>((h >> 20) & 1023) / 1023.0f;
  const float t = static_cast<float>(t_ms % 3600000u) / 1000.0f;
  const float pi = 3.14159265f;
  const float x = (static_cast<float>(index) + 0.5f) / static_cast<float>(count);
  /* Livelier in the middle; neighbours alike (a travelling wave). */
  const float envelope = 0.35f + 0.65f * sinf(pi * x);
  float v = 0.5f + 0.22f * sinf(t * (3.1f + 2.0f * r1) + 6.0f * x + 6.28f * r2) +
            0.16f * sinf(t * (7.3f + 3.0f * r2) - 9.0f * x + 6.28f * r3) +
            0.12f * sinf(t * (12.7f + 4.0f * r3) + 6.28f * r1);
  /* A beat, about 112 a minute, felt most in the low (left) bars. */
  const float beat_phase = fmodf(t * 112.0f / 60.0f, 1.0f);
  const float beat = expf(-6.0f * beat_phase);
  v += 0.28f * beat * (1.0f - 0.6f * x);
  v *= envelope;
  if (v < 0.04f) v = 0.04f;
  if (v > 1.0f) v = 1.0f;
  return static_cast<int>(v * 1000.0f + 0.5f);
}

}  // namespace music
