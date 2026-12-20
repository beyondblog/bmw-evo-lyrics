// SPDX-License-Identifier: MPL-2.0
/* Every text the application finds that could be the song's title (and so,
 * with a phone app's "car lyrics" on, the current line of the lyrics): from
 * MOST messages, PPS objects or iDrive's car data. Each has a key ("most
 * 24.53.CE4 #1", "pps /pps/iap2/nowplaying#title", "cds
 * entertainment.md.statusMetaInfo.title"), its latest value and how often
 * it changed. The one shown on the cluster is the driver's choice, else the
 * best by a score (title-like names, the iAP2 and track functions) among
 * those that changed lately. Pure: host-tested. */
#ifndef LYRICS_CANDIDATES_HPP
#define LYRICS_CANDIDATES_HPP

#include <stddef.h>
#include <stdint.h>

namespace cand {

enum Source { kMost = 0, kPps = 1, kCds = 2, kDemo = 3 };

const size_t kMax = 96;
const size_t kKey = 96;
const size_t kValue = 200;

struct Candidate {
  char key[kKey];
  char value[kValue];
  uint8_t source;
  int score;           /* how likely the title: 0 never chosen by itself */
  uint32_t changes;    /* value changes since first seen */
  uint32_t recent;     /* changes in the last minute (recount on each change) */
  uint64_t first_ms, changed_ms, seen_ms;
  uint64_t window_ms;  /* when the minute of `recent` started */
};

/* The score of a key, by where it comes from and its name. */
int score_of(uint8_t source, const char* key);

/* Which sources the automatic choice takes. */
enum Filter { kAll = 0, kOnlyMost, kOnlyPps, kOnlyCds };

class Table {
 public:
  Table();
  void clear();
  /* A value seen now. Returns 1 when the value changed (or the key is new:
   * 2), 0 when the same. A full table makes room by dropping the candidate
   * seen longest ago with the lowest score; -1 when none can go. */
  int update(uint8_t source, const char* key, const char* value, uint64_t now_ms);

  size_t count() const { return count_; }
  const Candidate& at(size_t i) const { return items_[i]; }
  /* The index of `key`, -1 when absent. */
  int find(const char* key) const;

  /* The candidate to show: `chosen` (a key) when present, else the best of
   * those `filter` allows with a value and a score above 0, preferring a
   * recent change (in the last 10 minutes) and more changes. -1: none. */
  int choose(const char* chosen, Filter filter, uint64_t now_ms) const;

  /* Indexes ordered for a list: score, then the latest change, at most
   * `max`. Returns the count. */
  size_t ordered(size_t* out, size_t max) const;

 private:
  Candidate items_[kMax];
  size_t count_;
};

}  // namespace cand

#endif
