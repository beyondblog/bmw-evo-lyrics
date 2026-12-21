// SPDX-License-Identifier: MPL-2.0
#include "music.hpp"

#include <math.h>

namespace music {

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
