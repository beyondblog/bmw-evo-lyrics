// SPDX-License-Identifier: MPL-2.0
/* The music page's made-up waveform. (0.3.5 and before also read the song
 * from iAP2's PPS object "nowplaying"; the song's state now comes from MOST,
 * src/control.hpp.) Pure: host-tested. */
#ifndef LYRICS_MUSIC_HPP
#define LYRICS_MUSIC_HPP

#include <stddef.h>
#include <stdint.h>

namespace music {

/* A bar of the waveform drawn while music plays (made up: no sound reaches
 * an application), 0..1000, for bar `index` of `count` at `t_ms`: moving
 * smoothly, livelier in the middle, different for each song (`seed`). */
int wave(size_t index, size_t count, uint64_t t_ms, uint32_t seed);

/* A 32-bit hash of a text, for the seed. */
uint32_t hash(const char* text);

}  // namespace music

#endif  // LYRICS_MUSIC_HPP
