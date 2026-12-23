// SPDX-License-Identifier: MPL-2.0
/* Where the song's title may be on the head unit, both watched at once:
 *
 * - MOST: the messages the package may receive (release/package.args,
 *   --bridge-most: the media FBlocks' track and player functions, the
 *   cluster's terminal), their strings; the media FBlocks (AuxiliaryInput
 *   0x24, the players 0x31 and 0x32) are also asked (Get) for their track
 *   information now and then.
 * - Car data: iDrive's own entertainment properties (capability car-data;
 *   NBT Manager turns their text into ASCII).
 *
 * Every text found goes into the candidate table. The log tells where a
 * text arrived (its key, its length); the texts themselves, and the car
 * data's values, only in the debug log (setting Debug log), never a
 * message's bytes. The debug build's title probe (src/probe.hpp, setting
 * Title probe log) is the exception: it logs both, on purpose. */
#ifndef LYRICS_SOURCES_HPP
#define LYRICS_SOURCES_HPP

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "candidates.hpp"
#include "lyrics.hpp"
#include "most_port.hpp"
#include "nbt/app/car_data.hpp"
#include "probe.hpp"

namespace sources {

/* Notable events for the screen's log page and the application's log. */
class Notes {
 public:
  enum { kLines = 48, kLine = 220 };
  Notes() : start_ms_(0), next_(0), count_(0), total_(0) {}
  void begin(uint64_t now_ms) { start_ms_ = now_ms; }
  /* Logged (info), and kept for the screen. */
  void add(uint64_t now_ms, const char* fmt, ...)
#if defined(__GNUC__)
      __attribute__((format(printf, 3, 4)))
#endif
      ;
  size_t count() const { return count_; }
  /* Oldest first. */
  const char* line(size_t i) const { return lines_[(next_ + kLines - count_ + i) % kLines]; }
  uint32_t total() const { return total_; }

 private:
  uint64_t start_ms_;
  char lines_[kLines][kLine];
  size_t next_, count_;
  uint32_t total_;
};

/* MOST: the probe of every message. */
class MostProbe : public MostPort::Listener {
 public:
  MostProbe() : table_(NULL), notes_(NULL), port_(NULL), query_(true), asked_at_(0), summary_at_(0), registry_hash_(0),
                instances_(0), change_logs_(0), change_window_(0), messages_(0) {
    memset(traffic_, 0, sizeof(traffic_));
  }
  void init(cand::Table* table, Notes* notes, MostPort* port) {
    table_ = table;
    notes_ = notes;
    port_ = port;
  }
  void set_query(bool on) { query_ = on; }
  void on_most(const cluster::Message& message, uint64_t now_ms);
  void on_registry(const uint16_t* keys, const uint16_t* addresses, size_t count, uint64_t now_ms);
  /* The questions to the media FBlocks, the minute's summary. */
  void tick(uint64_t now_ms);
  uint32_t messages() const { return messages_; }

 private:
  enum { kInstances = 16 };
  cand::Table* table_;
  Notes* notes_;
  MostPort* port_;
  bool query_;
  uint64_t asked_at_, summary_at_;
  uint32_t registry_hash_;
  uint16_t media_[kInstances]; /* fblock << 8 | instance of the media FBlocks in the registry */
  size_t instances_;
  unsigned change_logs_;
  uint64_t change_window_;
  uint32_t messages_;
  uint32_t traffic_[256]; /* messages per FBlock this minute */
};

/* Car data: the entertainment properties the package names. */
class CdsWatcher {
 public:
  CdsWatcher() : table_(NULL), notes_(NULL), probe_(NULL), on_(false), read_at_(0) { memset(seq_, 0, sizeof(seq_)); }
  /* `title_probe`: told every value read (the debug build's title probe). */
  void init(cand::Table* table, Notes* notes, probe::Probe* title_probe);
  void tick(uint64_t now_ms);
  bool on() const { return on_; }
  /* The names the package declares (release/package.args, --bridge-cds). */
  static const char* const kNames[];
  static const size_t kCount;

 private:
  cand::Table* table_;
  Notes* notes_;
  probe::Probe* probe_;
  nbt::app::CarData cds_;
  bool on_;
  uint64_t read_at_;
  uint64_t seq_[16];
};

}  // namespace sources

#endif
