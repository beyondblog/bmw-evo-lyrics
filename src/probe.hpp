// SPDX-License-Identifier: MPL-2.0
/* The title probe of the debug build (branch debug-title-probe; setting
 * Title probe log): where does CarPlay's lyric line, the track title, arrive
 * now that PPS is not read? Every line goes to the application's log (info),
 * prefixed "probe":
 *
 *   probe text FB.II.FFF in-policy|outside op X "text"[...]
 *       a MOST message's texts (lyrics::extract_strings, joined by " | ")
 *       changed for that key; at most 80 characters ("..." after the quote
 *       when cut); in-policy: 0.3.6's narrowed receive rules let it in
 *   probe hex FB.II.FFF in-policy|outside op X N bytes: xx xx ...
 *       the first 48 bytes of any message on function C9D, and of a track
 *       function's message (24, 31, 32: 434, CE4) with no text, once per key
 *       and payload
 *   probe cds NAME "value"[...]      a car-data value changed (120 characters)
 *   probe song 24.II playing|paused|another song   the player, as MOST tells it
 *   probe showing KEY                the source on the cluster changed
 *   probe 30s: KEY xN, ...           the keys whose text changed in 30 s
 *   probe: N lines dropped           at most 30 lines in 10 s
 *   probe: limit reached, probe off  at most 3000 lines a run
 *
 * The 30 s summaries, the song lines and the probe's own notes are never
 * dropped by the 10 s limit; every line counts towards the run's.
 * Pure: host-tested (tests/unit.cpp). */
#ifndef LYRICS_PROBE_HPP
#define LYRICS_PROBE_HPP

#include <stddef.h>
#include <stdint.h>

namespace probe {

/* Received under 0.3.6's MOST policy (main's release/package.args: its rx
 * rules). */
bool in_policy(uint8_t fblock, uint8_t inst, uint16_t fkt);

/* `text` quoted for a log line: at most `max_chars` UTF-8 characters, `"`
 * and `\` escaped, control characters as \xNN (C1 ones as \u00NN); `...`
 * after the closing quote when cut. Cut at a character to fit `size`. */
void quote(char* out, size_t size, const char* text, size_t max_chars);

class Probe {
 public:
  typedef void (*SinkFn)(void* context, const char* line);
  enum {
    kKeys = 160,
    kWindowMs = 10000,
    kWindowLines = 30,
    kRunLines = 3000,
    kSummaryMs = 30000,
    kHexBytes = 48,
    kTextChars = 80,
    kCdsChars = 120
  };

  Probe();
  void init(SinkFn sink, void* context);
  void set_on(bool on) { on_ = on; }
  bool on() const { return on_ && !exhausted_; }

  /* Every MOST message received. */
  void most(uint8_t fblock, uint8_t inst, uint16_t fkt, uint8_t op, const uint8_t* data, size_t len,
            uint64_t now_ms);
  /* A car-data value read (changed or not). */
  void cds(const char* name, const char* value, uint64_t now_ms);
  /* The player as control::Controller observes it: its instance (-1 none),
   * whether it is there and plays, its song (0 unknown). */
  void song(int inst, bool present, bool playing, uint32_t song, uint64_t now_ms);
  /* The source shown on the cluster ("" none). */
  void showing(const char* key, uint64_t now_ms);
  /* The 10 s window's end, the 30 s summary. */
  void tick(uint64_t now_ms);

  uint32_t lines() const { return lines_; }

 private:
  struct Key {
    uint32_t id;
    char name[48];
    uint32_t text_hash, payload_hash;
    bool has_text, has_payload;
    uint16_t changes; /* this summary's */
    uint64_t used_at;
  };
  /* The key's entry; with `create` a new one (the least used goes when the
   * table is full), else NULL when there is none. */
  Key* key(uint32_t id, const char* name, bool create, uint64_t now_ms);
  /* `limited`: subject to the 10 s window's 30 lines. */
  void emit(bool limited, uint64_t now_ms, const char* format, ...)
#if defined(__GNUC__)
      __attribute__((format(printf, 4, 5)))
#endif
      ;
  /* A line out, counted towards the run's limit. */
  void write(const char* line);
  void window(uint64_t now_ms);
  void hex(const Key& k, bool policy, uint8_t op, const uint8_t* data, size_t len, uint64_t now_ms);

  SinkFn sink_;
  void* context_;
  bool on_, exhausted_;
  Key keys_[kKeys];
  size_t count_;
  uint64_t window_at_, summary_at_;
  bool window_open_, started_;
  unsigned window_lines_, dropped_;
  uint32_t lines_;
  /* The player and the source last told. */
  int player_inst_;
  bool player_present_, player_playing_;
  uint32_t player_song_;
  char showing_[100];
};

}  // namespace probe

#endif
