// SPDX-License-Identifier: MPL-2.0
#include "sources.hpp"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "lyrics.hpp"
#include "nbt/app/clock.hpp"
#include "nbt/app/log.hpp"

namespace sources {
namespace {

/* The objects and paths worth reading: media, iAP2 (CarPlay), players. */
const char* const kMediaWords =
    "iap|ipod|nowplay|carplay|media|mm-|mmrender|renderer|track|player|music|audio|metadata|song|title|playback|bluetooth|avrcp|a2dp";
/* Of those, the ones that never hold a title (seen on a car: iAP2's
 * protocol list, the phone's position and calls): listed, not read. */
const char* const kNotMedia = "/config/|/location|/communications|/protocols";

/* A short hex dump for the log. */
void hex(const uint8_t* data, size_t len, char* out, size_t size) {
  static const char kDigits[] = "0123456789abcdef";
  size_t at = 0;
  for (size_t i = 0; i < len && at + 4 < size; ++i) {
    out[at++] = kDigits[data[i] >> 4];
    out[at++] = kDigits[data[i] & 15];
    out[at++] = ' ';
  }
  if (len && at + 4 >= size && size > 4) {
    out[at - 1] = '.';
    out[at++] = '.';
  }
  out[at] = 0;
}

bool media_fblock(uint8_t fb) { return fb == 0x24 || fb == 0x31 || fb == 0x32; }

}  // namespace

/* --- Notes --- */

void Notes::add(uint64_t now_ms, const char* fmt, ...) {
  char text[kLine - 16];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(text, sizeof(text), fmt, ap);
  va_end(ap);
  nbt::app::log_info("%s", text);
  const uint64_t s = (now_ms - start_ms_) / 1000;
  char* line = lines_[next_];
  snprintf(line, kLine, "%02u:%02u %s", static_cast<unsigned>(s / 60 % 100), static_cast<unsigned>(s % 60), text);
  /* The line cut at a character: copy_text drops a broken one. */
  char clean[kLine];
  lyrics::copy_text(clean, sizeof(clean), line);
  memcpy(line, clean, sizeof(clean));
  next_ = (next_ + 1) % kLines;
  if (count_ < kLines) ++count_;
  ++total_;
}

/* --- MOST --- */

void MostProbe::on_registry(const uint16_t* keys, const uint16_t* addresses, size_t count, uint64_t now_ms) {
  uint32_t hash = 2166136261u;
  for (size_t i = 0; i < count; ++i) {
    hash = (hash ^ keys[i]) * 16777619u;
    hash = (hash ^ addresses[i]) * 16777619u;
  }
  if (hash == registry_hash_) return;
  registry_hash_ = hash;
  instances_ = 0;
  notes_->add(now_ms, "MOST registry: %u FBlocks", static_cast<unsigned>(count));
  /* The whole registry in the log, ten to a line. */
  char line[400];
  size_t at = 0;
  for (size_t i = 0; i < count; ++i) {
    at += static_cast<size_t>(snprintf(line + at, sizeof(line) - at, "%s%02X.%02X@%04x", at ? " " : "", keys[i] >> 8,
                                       keys[i] & 0xFF, addresses[i]));
    if ((i + 1) % 10 == 0 || i + 1 == count || at > sizeof(line) - 40) {
      nbt::app::log_info("registry: %s", line);
      at = 0;
      line[0] = 0;
    }
    if (media_fblock(static_cast<uint8_t>(keys[i] >> 8)) && instances_ < kInstances) {
      bool have = false;
      for (size_t k = 0; k < instances_; ++k)
        if (media_[k] == keys[i]) have = true;
      if (!have) media_[instances_++] = keys[i];
    }
  }
  for (size_t k = 0; k < instances_; ++k)
    notes_->add(now_ms, "media FBlock in the registry: %02X.%02X", media_[k] >> 8, media_[k] & 0xFF);
  if (!instances_) notes_->add(now_ms, "no AuxiliaryInput (24) or player (31, 32) in the registry");
  asked_at_ = 0; /* ask them now */
}

void MostProbe::on_most(const cluster::Message& m, uint64_t now_ms) {
  ++messages_;
  ++traffic_[m.fblock];
  if (m.fblock == hud::kFBlock) return; /* the cluster's terminal: the engine's */
  if (nbt::app::log_debug_enabled() && (media_fblock(m.fblock) || m.len >= 6)) {
    char dump[3 * 96 + 8];
    hex(m.data, m.len < 96 ? m.len : 96, dump, sizeof(dump));
    nbt::app::log_debug("MOST %02X.%02X.%03X op %x %04x>%04x %u bytes: %s", m.fblock, m.inst, m.fkt, m.op, m.src, m.dst,
                        static_cast<unsigned>(m.len), dump);
  }
  lyrics::Found found[8];
  const size_t n = lyrics::extract_strings(m.data, m.len, found, 8);
  if (now_ms - change_window_ > 60000) {
    change_window_ = now_ms;
    change_logs_ = 0;
  }
  for (size_t i = 0; i < n; ++i) {
    char key[64];
    snprintf(key, sizeof(key), "most %02X.%02X.%03X #%u", m.fblock, m.inst, m.fkt, static_cast<unsigned>(i + 1));
    const int r = table_->update(cand::kMost, key, found[i].text, now_ms);
    if (r == 2) {
      char dump[3 * 64 + 8];
      hex(m.data, m.len < 64 ? m.len : 64, dump, sizeof(dump));
      notes_->add(now_ms, "new MOST text %02X.%02X.%03X #%u (op %x, from %04x, encoding %02x): '%s'", m.fblock, m.inst,
                  m.fkt, static_cast<unsigned>(i + 1), m.op, m.src, found[i].encoding, found[i].text);
      nbt::app::log_info("  its message, %u bytes: %s", static_cast<unsigned>(m.len), dump);
    } else if (r == 1) {
      /* Changes: logged in full up to 240 a minute, then in the debug log. */
      if (++change_logs_ <= 240)
        notes_->add(now_ms, "MOST %02X.%02X.%03X #%u: '%s'", m.fblock, m.inst, m.fkt, static_cast<unsigned>(i + 1), found[i].text);
      else
        nbt::app::log_debug("MOST %02X.%02X.%03X #%u: '%s'", m.fblock, m.inst, m.fkt, static_cast<unsigned>(i + 1),
                            found[i].text);
    }
  }
}

void MostProbe::tick(uint64_t now_ms) {
  if (!summary_at_) summary_at_ = now_ms;
  if (now_ms - summary_at_ >= 60000) {
    char line[400];
    size_t at = 0;
    for (unsigned fb = 0; fb < 256; ++fb) {
      if (!traffic_[fb] || at > sizeof(line) - 16) continue;
      at += static_cast<size_t>(snprintf(line + at, sizeof(line) - at, "%s%02X:%u", at ? " " : "", fb, traffic_[fb]));
    }
    nbt::app::log_info("MOST messages in the last minute by FBlock: %s", at ? line : "none");
    memset(traffic_, 0, sizeof(traffic_));
    summary_at_ = now_ms;
  }
  if (!query_ || !port_ || !port_->up() || !instances_) return;
  if (asked_at_ && now_ms - asked_at_ < 20000) return;
  asked_at_ = now_ms;
  /* Get of the track information functions; the answers come back as
   * Status and are read like any other message. */
  static const uint16_t kAux[] = {0x434, 0xCE4, 0x200};
  static const uint16_t kPlayer[] = {0x434, 0x200};
  for (size_t k = 0; k < instances_; ++k) {
    const uint8_t fb = static_cast<uint8_t>(media_[k] >> 8), inst = static_cast<uint8_t>(media_[k] & 0xFF);
    const uint16_t* f = fb == 0x24 ? kAux : kPlayer;
    const size_t nf = fb == 0x24 ? 3 : 2;
    for (size_t i = 0; i < nf; ++i) (void)port_->query(fb, inst, f[i], 0x1, NULL, 0);
  }
}

/* --- PPS --- */

PpsWatcher::PpsWatcher()
    : table_(NULL), notes_(NULL), enabled_(true), scanned_(false), scanned_at_(0), read_at_(0), count_(0), watched_count_(0),
      listed_(0), read_failures_(0), song_version_(0) {
  roots_[0] = 0;
  song_path_[0] = 0;
  music::clear(&song_);
}

/* iAP2's song. Two nowplaying objects (wired and wireless CarPlay): the one
 * that plays is followed. */
void PpsWatcher::read_song(const char* path, const lyrics::Attr* attrs, size_t n, uint64_t now_ms) {
  const bool same = !strcmp(path, song_path_);
  static music::Song next;
  if (same)
    next = song_;
  else
    music::clear(&next);
  bool changed = false;
  for (size_t i = 0; i < n; ++i) changed = music::apply(&next, attrs[i].name, attrs[i].value, now_ms) || changed;
  if (!same && song_path_[0] && !music::playing(next)) return;
  if (!same) {
    lyrics::copy_text(song_path_, sizeof(song_path_), path);
    notes_->add(now_ms, "the song is read from %s", path);
    changed = true;
  }
  const bool was = song_.present;
  song_ = next;
  if (!changed) return;
  ++song_version_;
  char name[music::kText], artist[music::kText], at[16], length[16];
  music::names(song_, name, sizeof(name), artist, sizeof(artist));
  /* Logged when more than the lyric line changed. */
  static char logged[2 * music::kText + 300];
  char now[sizeof(logged)];
  snprintf(now, sizeof(now), "%s|%s|%s|%s|%u|%u|%u|%d", name, artist, song_.album, song_.status, song_.duration_ms,
           song_.artwork_id, song_.artwork_size, music::lyrics_on(song_) ? 1 : 0);
  if (!strcmp(now, logged) || !strcmp(now, "|||||0|0|0|0")) return; /* the same, or nothing of iAP2's */
  memcpy(logged, now, sizeof(logged));
  music::clock_text(song_.elapsed_ms, at, sizeof(at));
  music::clock_text(song_.duration_ms, length, sizeof(length));
  nbt::app::log_info("song%s: '%s' by '%s', album '%s', %s, %s of %s, app '%s', artwork %u (%u bytes), lyrics %s: '%s'",
                     was ? "" : " (first)", name, artist, song_.album, song_.status[0] ? song_.status : "-", at, length,
                     song_.app, song_.artwork_id, song_.artwork_size, music::lyrics_on(song_) ? "on" : "off",
                     song_.title);
}

void PpsWatcher::init(cand::Table* table, Notes* notes, const char* roots) {
  table_ = table;
  notes_ = notes;
  snprintf(roots_, sizeof(roots_), "%s", roots);
}

void PpsWatcher::walk(const char* dir, int depth, uint64_t now_ms) {
  if (depth > 6 || count_ >= kObjects) return;
  DIR* d = opendir(dir);
  if (!d) {
    if (depth == 0 && !scanned_) notes_->add(now_ms, "PPS: %s cannot be listed (%s)", dir, strerror(errno));
    return;
  }
  for (struct dirent* e = readdir(d); e && count_ < kObjects; e = readdir(d)) {
    if (e->d_name[0] == '.') continue; /* ., .., .all, .notify: PPS's own */
    char path[kPath];
    const int n = snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
    if (n <= 0 || static_cast<size_t>(n) >= sizeof(path)) continue;
    struct stat st;
    if (stat(path, &st) != 0) continue;
    if (S_ISDIR(st.st_mode)) {
      walk(path, depth + 1, now_ms);
      continue;
    }
    bool known = false;
    for (size_t i = 0; i < count_ && !known; ++i)
      if (!strcmp(paths_[i], path)) known = true;
    if (known) continue;
    memcpy(paths_[count_], path, static_cast<size_t>(n) + 1);
    const bool media = lyrics::contains_any(path, kMediaWords) && !lyrics::contains_any(path, kNotMedia);
    /* Every object in the log; the first scan's in one list. */
    nbt::app::log_info("PPS object %s%s (%ld bytes)", path, media ? " [media]" : "", static_cast<long>(st.st_size));
    ++listed_;
    if (media && watched_count_ < kWatched) {
      watched_[watched_count_++] = count_;
      if (scanned_) notes_->add(now_ms, "PPS: a new media object %s", path);
      read_object(count_, now_ms, true);
    }
    ++count_;
  }
  closedir(d);
}

void PpsWatcher::scan(uint64_t now_ms) {
  const size_t before = count_;
  const char* p = roots_;
  while (*p) {
    const char* colon = strchr(p, ':');
    const size_t n = colon ? static_cast<size_t>(colon - p) : strlen(p);
    if (n && n < 200) {
      char root[200];
      memcpy(root, p, n);
      root[n] = 0;
      walk(root, 0, now_ms);
    }
    if (!colon) break;
    p = colon + 1;
  }
  if (!scanned_)
    notes_->add(now_ms, "PPS: %u objects under %s, %u of them media-like and read twice a second",
                static_cast<unsigned>(count_), roots_, static_cast<unsigned>(watched_count_));
  else if (count_ != before)
    notes_->add(now_ms, "PPS: %u new objects", static_cast<unsigned>(count_ - before));
  scanned_ = true;
  scanned_at_ = now_ms;
}

void PpsWatcher::read_object(size_t index, uint64_t now_ms, bool first) {
  const char* path = paths_[index];
  const int fd = open(path, O_RDONLY | O_NONBLOCK);
  if (fd < 0) {
    if (first || ++read_failures_ <= 20) notes_->add(now_ms, "PPS: %s cannot be read (%s)", path, strerror(errno));
    return;
  }
  static char text[8192];
  ssize_t got = read(fd, text, sizeof(text) - 1);
  close(fd);
  if (got < 0) {
    if (first || ++read_failures_ <= 20) notes_->add(now_ms, "PPS: reading %s failed (%s)", path, strerror(errno));
    return;
  }
  text[got] = 0;
  if (first) {
    /* The object as it is, in the log, line by line. */
    nbt::app::log_info("PPS %s, %ld bytes:", path, static_cast<long>(got));
    const char* p = text;
    unsigned lines = 0;
    while (*p && lines < 80) {
      const char* end = strchr(p, '\n');
      const int n = end ? static_cast<int>(end - p) : static_cast<int>(strlen(p));
      nbt::app::log_info("  | %.*s", n > 300 ? 300 : n, p);
      ++lines;
      if (!end) break;
      p = end + 1;
    }
  }
  static lyrics::Attr attrs[48];
  char object[64];
  const size_t n = lyrics::parse_pps(text, object, sizeof(object), attrs, 48);
  const size_t len = strlen(path);
  if (len >= 11 && !strcmp(path + len - 11, "/nowplaying")) read_song(path, attrs, n, now_ms);
  for (size_t i = 0; i < n; ++i) {
    const lyrics::Attr& a = attrs[i];
    char key[cand::kKey];
    if (!a.value[0]) {
      /* Emptied: what it held is gone (a song ended). Never seen: nothing. */
      if (snprintf(key, sizeof(key), "pps %s#%s", path, a.name) > 0 && table_->find(key) >= 0 &&
          table_->update(cand::kPps, key, "", now_ms) == 1)
        notes_->add(now_ms, "PPS %s#%s: emptied", path, a.name);
      continue;
    }
    if (!strcmp(a.encoding, "json")) {
      lyrics::Member members[12];
      const size_t nm = lyrics::json_strings(a.value, members, 12);
      for (size_t k = 0; k < nm; ++k) {
        if (snprintf(key, sizeof(key), "pps %s#%s.%s", path, a.name, members[k].key) <= 0) continue;
        const int r = table_->update(cand::kPps, key, members[k].value, now_ms);
        if (r == 2 && !first)
          notes_->add(now_ms, "new PPS text %s#%s.%s: '%s'", path, a.name, members[k].key, members[k].value);
        else if (r == 1)
          notes_->add(now_ms, "PPS %s#%s.%s: '%s'", path, a.name, members[k].key, members[k].value);
      }
      continue;
    }
    if (!strcmp(a.encoding, "n") || !strcmp(a.encoding, "b")) continue; /* numbers and booleans */
    if (snprintf(key, sizeof(key), "pps %s#%s", path, a.name) <= 0) continue;
    /* Numbers as text (a position, a count, a flag) under a name that is
     * no title's: never lyrics. */
    if (lyrics::numeric(a.value) && cand::score_of(cand::kPps, key) == 0) continue;
    const int r = table_->update(cand::kPps, key, a.value, now_ms);
    if (r == 2 && !first)
      notes_->add(now_ms, "new PPS text %s#%s: '%s'", path, a.name, a.value);
    else if (r == 1)
      notes_->add(now_ms, "PPS %s#%s: '%s'", path, a.name, a.value);
  }
}

ArtworkFinder::ArtworkFinder()
    : notes_(NULL), id_(0), size_(0), tries_(0), tried_at_(0), listed_(false), entries_(0), images_(0), newest_(0) {
  roots_[0] = path_[0] = found_dir_[0] = best_[0] = 0;
}

void ArtworkFinder::init(Notes* notes, const char* roots) {
  notes_ = notes;
  snprintf(roots_, sizeof(roots_), "%s", roots);
}

void ArtworkFinder::walk(const char* dir, int depth, uint32_t size, uint64_t now_ms) {
  if (depth > 5 || entries_ >= 6000) return;
  DIR* d = opendir(dir);
  if (!d) {
    if (depth == 0 && !listed_) notes_->add(now_ms, "artwork: %s cannot be listed (%s)", dir, strerror(errno));
    return;
  }
  for (struct dirent* e = readdir(d); e && entries_ < 6000; e = readdir(d)) {
    if (e->d_name[0] == '.') continue;
    char path[kPath];
    const int n = snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
    if (n <= 0 || static_cast<size_t>(n) >= sizeof(path)) continue;
    if (!strcmp(path, "/var/pps") || !strncmp(path, "/dev/shmem/nbt-", 15)) continue;
    struct stat st;
    if (lstat(path, &st) != 0) continue;
    ++entries_;
    if (S_ISDIR(st.st_mode)) {
      walk(path, depth + 1, size, now_ms);
      continue;
    }
    if (!S_ISREG(st.st_mode)) continue;
    /* The first search also lists the image files it passes. */
    if (!listed_ && images_ < 16 &&
        lyrics::contains_any(e->d_name, ".jpg|.jpeg|.png|.bmp|.JPG|.PNG|artwork|cover|album|Artwork|Cover")) {
      ++images_;
      nbt::app::log_info("artwork: an image file %s, %ld bytes", path, static_cast<long>(st.st_size));
    }
    if (static_cast<uint32_t>(st.st_size) != size) continue;
    nbt::app::log_info("artwork: %s has the size, %ld bytes", path, static_cast<long>(st.st_size));
    const uint64_t when = static_cast<uint64_t>(st.st_mtime);
    if (!best_[0] || when >= newest_) {
      newest_ = when;
      lyrics::copy_text(best_, sizeof(best_), path);
    }
  }
  closedir(d);
}

void ArtworkFinder::search(uint32_t size, bool everywhere, uint64_t now_ms) {
  const uint64_t started = nbt::app::monotonic_ms();
  entries_ = images_ = 0;
  newest_ = 0;
  best_[0] = 0;
  if (found_dir_[0]) walk(found_dir_, 4, size, now_ms); /* that folder alone first */
  if (!best_[0] && everywhere) {
    const char* p = roots_;
    while (*p) {
      const char* colon = strchr(p, ':');
      const size_t n = colon ? static_cast<size_t>(colon - p) : strlen(p);
      if (n && n < 200) {
        char root[200];
        memcpy(root, p, n);
        root[n] = 0;
        walk(root, 0, size, now_ms);
      }
      if (!colon) break;
      p = colon + 1;
    }
  }
  listed_ = true;
  const unsigned ms = static_cast<unsigned>(nbt::app::monotonic_ms() - started);
  if (!best_[0]) {
    path_[0] = 0;
    notes_->add(now_ms, "artwork %u (%u bytes): no file of that size (%u entries, %u ms)", id_, size, entries_, ms);
    return;
  }
  /* What it is: its first bytes. */
  unsigned char head[4] = {0, 0, 0, 0};
  const int fd = open(best_, O_RDONLY);
  if (fd >= 0) {
    if (read(fd, head, sizeof(head)) < 2) head[0] = 0;
    close(fd);
  }
  const char* kind = head[0] == 0xFF && head[1] == 0xD8 ? "JPEG"
                     : head[0] == 0x89 && head[1] == 'P' ? "PNG"
                     : head[0] == 'B' && head[1] == 'M' ? "BMP"
                                                        : "unknown";
  lyrics::copy_text(path_, sizeof(path_), best_);
  char* slash = strrchr(best_, '/');
  if (slash) {
    *slash = 0;
    lyrics::copy_text(found_dir_, sizeof(found_dir_), best_);
  }
  notes_->add(now_ms, "artwork %u: %s (%s, %02x %02x %02x %02x; %u entries, %u ms)", id_, path_, kind, head[0], head[1],
              head[2], head[3], entries_, ms);
}

void ArtworkFinder::tick(const music::Song& song, uint64_t now_ms) {
  if (!song.artwork_size) return;
  if (song.artwork_id != id_ || song.artwork_size != size_) {
    id_ = song.artwork_id;
    size_ = song.artwork_size;
    tries_ = 0;
    tried_at_ = 0;
    path_[0] = 0;
  }
  if (path_[0] || tries_ >= 3) return;
  /* The file may come after its number: again after 2 s and 10 s. */
  static const unsigned kAfterMs[] = {0, 2000, 10000};
  if (tries_ && now_ms - tried_at_ < kAfterMs[tries_]) return;
  tried_at_ = now_ms;
  ++tries_;
  search(size_, true, now_ms);
}

void PpsWatcher::tick(uint64_t now_ms) {
  if (!enabled_ || !table_) return;
  if (!scanned_ || now_ms - scanned_at_ >= 30000) scan(now_ms);
  if (now_ms - read_at_ < 500) return;
  read_at_ = now_ms;
  for (size_t i = 0; i < watched_count_; ++i) read_object(watched_[i], now_ms, false);
}

/* --- Car data --- */

const char* const CdsWatcher::kNames[] = {
    "entertainment.md.statusMetaInfo",        "entertainment.rhmi.statusMetaInfo",
    "entertainment.drive.statusMetaInfo",     "entertainment.descriptionCurrentSource",
    "entertainment.multimedia",               "entertainment.md.statusCurrentSource",
};
const size_t CdsWatcher::kCount = sizeof(kNames) / sizeof(kNames[0]);

void CdsWatcher::init(cand::Table* table, Notes* notes) {
  table_ = table;
  notes_ = notes;
  on_ = cds_.init();
}

void CdsWatcher::tick(uint64_t now_ms) {
  if (!on_ || now_ms - read_at_ < 500) return;
  read_at_ = now_ms;
  for (size_t i = 0; i < kCount && i < 16; ++i) {
    char value[256];
    uint64_t seq = 0;
    if (!cds_.read(kNames[i], value, sizeof(value), &seq) || seq == seq_[i]) continue;
    const bool first = !seq_[i];
    seq_[i] = seq;
    if (first) notes_->add(now_ms, "car data %s: %s", kNames[i], value);
    char key[cand::kKey];
    snprintf(key, sizeof(key), "cds %s", kNames[i]);
    if (table_->update(cand::kCds, key, value, now_ms) == 1) nbt::app::log_info("car data %s: %s", kNames[i], value);
    lyrics::Member members[12];
    const size_t n = lyrics::json_strings(value, members, 12);
    for (size_t k = 0; k < n; ++k) {
      if (snprintf(key, sizeof(key), "cds %s.%s", kNames[i], members[k].key) <= 0) continue;
      (void)table_->update(cand::kCds, key, members[k].value, now_ms);
    }
  }
}

}  // namespace sources
