// SPDX-License-Identifier: MPL-2.0
/* Where the song's title may be on the head unit, all watched at once:
 *
 * - MOST: every message the package may receive (the whole bus), its
 *   strings; the media FBlocks (AuxiliaryInput 0x24, the players 0x31 and
 *   0x32) are also asked (Get) for their track information now and then.
 * - PPS: QNX's persistent publish/subscribe objects (/pps, /var/pps), where
 *   the head unit keeps its iAP2 (CarPlay) and media renderer objects; the
 *   tree is listed and the media-looking objects are read twice a second.
 * - Car data: iDrive's own entertainment properties (capability car-data;
 *   NBT Manager turns their text into ASCII).
 *
 * Every text found goes into the candidate table; what is new or changed is
 * logged, so a drive with the phone's car lyrics on shows where the lines
 * arrive. */
#ifndef LYRICS_SOURCES_HPP
#define LYRICS_SOURCES_HPP

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "candidates.hpp"
#include "lyrics.hpp"
#include "music.hpp"
#include "most_port.hpp"
#include "nbt/app/car_data.hpp"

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

/* PPS: the tree under the roots, the media-looking objects read. */
class PpsWatcher {
 public:
  enum { kObjects = 600, kWatched = 32, kPath = 200 };
  PpsWatcher();
  /* `roots`: colon-separated directories ("/pps:/var/pps"). */
  void init(cand::Table* table, Notes* notes, const char* roots);
  void set_enabled(bool on) { enabled_ = on; }
  void tick(uint64_t now_ms);
  size_t objects() const { return count_; }
  size_t watched() const { return watched_count_; }
  /* The song of iAP2's "nowplaying" (the one playing, when there are two);
   * its version counts the changes of its texts, state and artwork. */
  const music::Song& song() const { return song_; }
  uint32_t song_version() const { return song_version_; }

 private:
  void read_song(const char* path, const lyrics::Attr* attrs, size_t n, uint64_t now_ms);

  void scan(uint64_t now_ms);
  void walk(const char* dir, int depth, uint64_t now_ms);
  void read_object(size_t index, uint64_t now_ms, bool first);

  cand::Table* table_;
  Notes* notes_;
  char roots_[256];
  bool enabled_, scanned_;
  uint64_t scanned_at_, read_at_;
  char paths_[kObjects][kPath];
  size_t count_;
  size_t watched_[kWatched];
  size_t watched_count_;
  unsigned listed_;
  uint32_t read_failures_;
  music::Song song_;
  char song_path_[kPath];
  uint32_t song_version_;
};

/* The song's artwork: iAP2 publishes only its transfer's number and size,
 * not where it put the file. Each time those change, the folders where a
 * program keeps such files (LYRICS_ART_ROOTS, else /dev/shmem, /tmp,
 * /var/tmp, /fs/tmpfs, /var) are searched for a file of exactly that size;
 * where one was found is searched first the next time. All of it logged. */
class ArtworkFinder {
 public:
  enum { kPath = 256 };
  ArtworkFinder();
  void init(Notes* notes, const char* roots);
  void tick(const music::Song& song, uint64_t now_ms);
  /* The file found for the song's artwork; "" when none. */
  const char* path() const { return path_; }

 private:
  void search(uint32_t size, bool everywhere, uint64_t now_ms);
  void walk(const char* dir, int depth, uint32_t size, uint64_t now_ms);

  Notes* notes_;
  char roots_[256];
  char path_[kPath], found_dir_[kPath];
  uint32_t id_, size_;     /* the artwork searched for */
  unsigned tries_;
  uint64_t tried_at_;
  bool listed_;            /* the first search lists image files too */
  /* One search's state. */
  unsigned entries_, images_;
  uint64_t newest_;
  char best_[kPath];
};

/* Car data: the entertainment properties the package names. */
class CdsWatcher {
 public:
  CdsWatcher() : table_(NULL), notes_(NULL), on_(false), read_at_(0) { memset(seq_, 0, sizeof(seq_)); }
  void init(cand::Table* table, Notes* notes);
  void tick(uint64_t now_ms);
  bool on() const { return on_; }
  /* The names the package declares (release/package.args, --bridge-cds). */
  static const char* const kNames[];
  static const size_t kCount;

 private:
  cand::Table* table_;
  Notes* notes_;
  nbt::app::CarData cds_;
  bool on_;
  uint64_t read_at_;
  uint64_t seq_[16];
};

}  // namespace sources

#endif
