// SPDX-License-Identifier: MPL-2.0
#include "candidates.hpp"

#include <stdio.h>
#include <string.h>

#include "lyrics.hpp"

namespace cand {
namespace {

/* The name after the last '#' or '.' (a PPS attribute, a JSON member). */
const char* tail(const char* key) {
  const char* hash = strrchr(key, '#');
  if (hash) return hash + 1;
  const char* dot = strrchr(key, '.');
  return dot ? dot + 1 : key;
}

bool allowed(Filter filter, uint8_t source) {
  switch (filter) {
    case kOnlyMost: return source == kMost || source == kDemo;
    case kOnlyPps: return source == kPps || source == kDemo;
    case kOnlyCds: return source == kCds || source == kDemo;
    default: return true;
  }
}

}  // namespace

int score_of(uint8_t source, const char* key) {
  const char* name = tail(key);
  const bool titled = lyrics::contains_any(name, "title|song|trackname|track_name|songname");
  switch (source) {
    case kDemo:
      return 200;
    case kPps: {
      if (!titled) return lyrics::contains_any(name, "name|track") && lyrics::contains_any(key, "nowplay|iap2|carplay") ? 40 : 0;
      int s = 100;
      if (lyrics::contains_any(key, "nowplay|iap2|carplay|ipod")) s += 30;
      if (lyrics::contains_any(key, "metadata|renderer|mm")) s += 10;
      if (lyrics::contains_any(name, "album|artist|genre|composer|sub")) s = 20;
      return s;
    }
    case kMost: {
      /* "most 24.53.CE4 #1": the FBlock and the function. */
      unsigned fb = 0, inst = 0, fkt = 0, index = 0;
      if (sscanf(key, "most %2x.%2x.%3x #%u", &fb, &inst, &fkt, &index) != 4) return 0;
      if (fb == 0x82) return 0; /* the cluster's terminal: our own texts and the navigation's */
      const int first = index == 1 ? 0 : -10;
      if (fb == 0x24 && fkt == 0xCE4) return 95 + first;
      if (fb == 0x24 && fkt == 0x434) return 90 + first;
      if (fb == 0x24) return 60 + first;
      if (fb == 0x31 || fb == 0x32) return 55 + first;
      /* Seen on a car: the navigation's (52) and others' texts, paths and
       * settings, changing more often than the song. Listed, never chosen. */
      return 0;
    }
    case kCds:
      if (titled) return 70;
      return lyrics::contains_any(key, "metainfo") ? 25 : 0;
  }
  return 0;
}

Table::Table() : count_(0) {}

void Table::clear() { count_ = 0; }

int Table::find(const char* key) const {
  for (size_t i = 0; i < count_; ++i)
    if (!strcmp(items_[i].key, key)) return static_cast<int>(i);
  return -1;
}

int Table::update(uint8_t source, const char* key, const char* value, uint64_t now_ms) {
  int i = find(key);
  if (i >= 0) {
    Candidate& c = items_[i];
    c.seen_ms = now_ms;
    char v[kValue];
    lyrics::copy_text(v, sizeof(v), value);
    if (!strcmp(v, c.value)) return 0;
    memcpy(c.value, v, sizeof(v));
    ++c.changes;
    if (now_ms - c.window_ms > 60000) {
      c.window_ms = now_ms;
      c.recent = 0;
    }
    ++c.recent;
    c.changed_ms = now_ms;
    return 1;
  }
  size_t slot = count_;
  const int score = score_of(source, key);
  if (count_ == kMax) {
    /* The lowest score, then the one seen longest ago. */
    int worst = -1;
    for (size_t k = 0; k < count_; ++k) {
      if (worst < 0 || items_[k].score < items_[worst].score ||
          (items_[k].score == items_[worst].score && items_[k].seen_ms < items_[worst].seen_ms))
        worst = static_cast<int>(k);
    }
    /* Only a lower score makes room: equals would push each other out and
     * come back as new for ever. */
    if (worst < 0 || items_[worst].score >= score) return -1;
    slot = static_cast<size_t>(worst);
  } else {
    ++count_;
  }
  Candidate& c = items_[slot];
  memset(&c, 0, sizeof(c));
  lyrics::copy_text(c.key, sizeof(c.key), key);
  lyrics::copy_text(c.value, sizeof(c.value), value);
  c.source = source;
  c.score = score;
  c.first_ms = c.changed_ms = c.seen_ms = c.window_ms = now_ms;
  return 2;
}

int Table::choose(const char* chosen, Filter filter, uint64_t now_ms) const {
  if (chosen && *chosen) {
    const int i = find(chosen);
    if (i >= 0) return i;
  }
  /* While the phone's title (iAP2, 100 and more) is there, it alone: empty
   * for a moment between songs, it let a car show the player's binary
   * fields in its place. */
  bool phone = false;
  for (size_t k = 0; k < count_; ++k)
    if (items_[k].score >= 100 && allowed(filter, items_[k].source)) phone = true;
  int best = -1;
  for (size_t k = 0; k < count_; ++k) {
    const Candidate& c = items_[k];
    if (c.score <= 0 || !c.value[0] || !allowed(filter, c.source)) continue;
    if (phone && c.score < 100) continue;
    if (best < 0) {
      best = static_cast<int>(k);
      continue;
    }
    const Candidate& b = items_[best];
    /* The phone's title (iAP2, 100 and more) wins over any lower score,
     * changed or not: a car showed the navigation's texts, which changed,
     * in place of the lyrics line, which had not yet. */
    if ((c.score >= 100 || b.score >= 100) && c.score != b.score) {
      if (c.score > b.score) best = static_cast<int>(k);
      continue;
    }
    const bool c_fresh = now_ms - c.changed_ms < 600000 && c.changes > 0;
    const bool b_fresh = now_ms - b.changed_ms < 600000 && b.changes > 0;
    if (c_fresh != b_fresh) {
      if (c_fresh) best = static_cast<int>(k);
      continue;
    }
    if (c.score != b.score) {
      if (c.score > b.score) best = static_cast<int>(k);
      continue;
    }
    if (c.changed_ms > b.changed_ms) best = static_cast<int>(k);
  }
  return best;
}

size_t Table::ordered(size_t* out, size_t max) const {
  size_t n = 0;
  for (size_t k = 0; k < count_; ++k) {
    /* Insertion by score, then the latest change. */
    size_t at = n < max ? n : max;
    while (at > 0) {
      const Candidate& p = items_[out[at - 1]];
      const Candidate& c = items_[k];
      if (p.score > c.score || (p.score == c.score && p.changed_ms >= c.changed_ms)) break;
      --at;
    }
    if (at >= max) continue;
    const size_t last = n < max ? n : max - 1;
    for (size_t j = last; j > at; --j) out[j] = out[j - 1];
    out[at] = k;
    if (n < max) ++n;
  }
  return n;
}

}  // namespace cand
