// SPDX-License-Identifier: MPL-2.0
#include "sources.hpp"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "lyrics.hpp"
#include "nbt/app/log.hpp"

namespace sources {
namespace {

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
  /* The whole registry in the debug log, ten to a line. */
  const bool dump = nbt::app::log_debug_enabled();
  char line[400];
  size_t at = 0;
  for (size_t i = 0; i < count; ++i) {
    if (dump) {
      at += static_cast<size_t>(snprintf(line + at, sizeof(line) - at, "%s%02X.%02X@%04x", at ? " " : "", keys[i] >> 8,
                                         keys[i] & 0xFF, addresses[i]));
      if ((i + 1) % 10 == 0 || i + 1 == count || at > sizeof(line) - 40) {
        nbt::app::log_debug("registry: %s", line);
        at = 0;
        line[0] = 0;
      }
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
  /* Where a message came from and how long it was; never its bytes. */
  if (nbt::app::log_debug_enabled() && (media_fblock(m.fblock) || m.len >= 6))
    nbt::app::log_debug("MOST %02X.%02X.%03X op %x %04x>%04x %u bytes", m.fblock, m.inst, m.fkt, m.op, m.src, m.dst,
                        static_cast<unsigned>(m.len));
  /* The player's track time and status are numbers, not texts: read by
   * control::Controller, never shown. */
  if (m.fblock == 0x24 && (m.fkt == 0xC8E || m.fkt == 0xC8F)) return;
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
      /* A new place: in the log by its key; the text in the debug log. */
      notes_->add(now_ms, "new MOST text %02X.%02X.%03X #%u (op %x, from %04x, %u bytes, encoding %02x)", m.fblock, m.inst,
                  m.fkt, static_cast<unsigned>(i + 1), m.op, m.src, static_cast<unsigned>(m.len), found[i].encoding);
      nbt::app::log_debug("new MOST text %02X.%02X.%03X #%u: '%s'", m.fblock, m.inst, m.fkt, static_cast<unsigned>(i + 1),
                          found[i].text);
    } else if (r == 1 && ++change_logs_ <= 240) {
      /* Changes: in the debug log, up to 240 a minute. */
      nbt::app::log_debug("MOST %02X.%02X.%03X #%u: '%s'", m.fblock, m.inst, m.fkt, static_cast<unsigned>(i + 1),
                          found[i].text);
    }
  }
  /* A Status with fewer texts than before: the others are gone (the song
   * ended, the title emptied), as PPS emptied them for 0.3.5. */
  if (m.op != 0xC) return;
  for (size_t i = n; i < 8; ++i) {
    char key[64];
    snprintf(key, sizeof(key), "most %02X.%02X.%03X #%u", m.fblock, m.inst, m.fkt, static_cast<unsigned>(i + 1));
    if (table_->find(key) >= 0 && table_->update(cand::kMost, key, "", now_ms) == 1)
      nbt::app::log_debug("MOST %02X.%02X.%03X #%u: emptied", m.fblock, m.inst, m.fkt, static_cast<unsigned>(i + 1));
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

/* --- Car data --- */

const char* const CdsWatcher::kNames[] = {
    "entertainment.md.statusMetaInfo",        "entertainment.rhmi.statusMetaInfo",
    "entertainment.drive.statusMetaInfo",     "entertainment.descriptionCurrentSource",
    "entertainment.multimedia",               "entertainment.md.statusCurrentSource",
};
const size_t CdsWatcher::kCount = sizeof(kNames) / sizeof(kNames[0]);

void CdsWatcher::init(cand::Table* table, Notes* notes, probe::Probe* title_probe) {
  table_ = table;
  notes_ = notes;
  probe_ = title_probe;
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
    /* The first value's length in the log, every value in the debug log. */
    if (first) notes_->add(now_ms, "car data %s: read, %u bytes", kNames[i], static_cast<unsigned>(strlen(value)));
    if (probe_) probe_->cds(kNames[i], value, now_ms);
    char key[cand::kKey];
    snprintf(key, sizeof(key), "cds %s", kNames[i]);
    if (table_->update(cand::kCds, key, value, now_ms) >= 1) nbt::app::log_debug("car data %s: %s", kNames[i], value);
    lyrics::Member members[12];
    const size_t n = lyrics::json_strings(value, members, 12);
    for (size_t k = 0; k < n; ++k) {
      if (snprintf(key, sizeof(key), "cds %s.%s", kNames[i], members[k].key) <= 0) continue;
      (void)table_->update(cand::kCds, key, members[k].value, now_ms);
    }
  }
}

}  // namespace sources
