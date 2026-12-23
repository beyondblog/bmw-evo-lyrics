// SPDX-License-Identifier: MPL-2.0
#include "probe.hpp"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "lyrics.hpp"

namespace probe {

namespace {

/* 0.3.6's receive rules (main's release/package.args, --bridge-most). */
const uint16_t kAny = 0xFFFF;
struct Rule {
  uint8_t fblock;
  uint16_t inst, fkt; /* kAny: any */
};
const Rule kRules[] = {
    {0x52, 0x00, 0xCFF}, {0x82, 0x00, kAny},  {0x24, kAny, 0x200}, {0x24, kAny, 0x434},
    {0x24, kAny, 0xC8E}, {0x24, kAny, 0xC8F}, {0x24, kAny, 0xC90}, {0x24, kAny, 0xC91},
    {0x24, kAny, 0xC9D}, {0x24, kAny, 0xCCF}, {0x24, kAny, 0xCE4}, {0x31, kAny, 0x200},
    {0x31, kAny, 0x434}, {0x32, kAny, 0x200}, {0x32, kAny, 0x434},
};

const uint16_t kAudioFileInfo = 0xC9D, kTrackTime = 0xC8E;
const uint32_t kEmpty = 2166136261u; /* fnv() of "" */

uint32_t fnv(const void* data, size_t len) {
  const uint8_t* p = static_cast<const uint8_t*>(data);
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < len; ++i) h = (h ^ p[i]) * 16777619u;
  return h;
}

bool media_fblock(uint8_t fb) {
  return fb == 0x24 || fb == 0x31 || fb == 0x32;
}

/* The bytes of the UTF-8 character at p (1 for a broken one). */
size_t char_len(const unsigned char* p, bool* ok) {
  const unsigned char c = p[0];
  size_t n = c < 0x80             ? 1
             : (c & 0xE0) == 0xC0 ? 2
             : (c & 0xF0) == 0xE0 ? 3
             : (c & 0xF8) == 0xF0 ? 4
                                  : 0;
  *ok = n != 0;
  if (!n) return 1;
  for (size_t i = 1; i < n; ++i)
    if ((p[i] & 0xC0) != 0x80) {
      *ok = false;
      return 1;
    }
  return n;
}

}  // namespace

bool in_policy(uint8_t fblock, uint8_t inst, uint16_t fkt) {
  for (size_t i = 0; i < sizeof(kRules) / sizeof(kRules[0]); ++i) {
    const Rule& r = kRules[i];
    if (r.fblock == fblock && (r.inst == kAny || r.inst == inst) && (r.fkt == kAny || r.fkt == fkt))
      return true;
  }
  return false;
}

void quote(char* out, size_t size, const char* text, size_t max_chars) {
  if (size < 8) {
    if (size) out[0] = 0;
    return;
  }
  size_t at = 0, chars = 0;
  out[at++] = '"';
  bool cut = false;
  const unsigned char* p = reinterpret_cast<const unsigned char*>(text);
  while (*p) {
    if (chars >= max_chars) {
      cut = true;
      break;
    }
    bool ok = true;
    const size_t n = char_len(p, &ok);
    char piece[8];
    size_t len = 0;
    if (!ok || *p < 0x20 || *p == 0x7F) {
      len = static_cast<size_t>(snprintf(piece, sizeof(piece), "\\x%02x", *p));
    } else if (n == 2 && p[0] == 0xC2 && p[1] < 0xA0) {
      len = static_cast<size_t>(snprintf(piece, sizeof(piece), "\\u00%02x", p[1]));
    } else if (*p == '"' || *p == '\\') {
      piece[0] = '\\';
      piece[1] = static_cast<char>(*p);
      len = 2;
    } else {
      memcpy(piece, p, n);
      len = n;
    }
    /* Room for it, the closing quote, "..." and the end. */
    if (at + len + 5 > size) {
      cut = true;
      break;
    }
    memcpy(out + at, piece, len);
    at += len;
    p += ok ? n : 1;
    ++chars;
  }
  out[at++] = '"';
  if (cut) {
    memcpy(out + at, "...", 3);
    at += 3;
  }
  out[at] = 0;
}

Probe::Probe()
    : sink_(NULL),
      context_(NULL),
      on_(true),
      exhausted_(false),
      count_(0),
      window_at_(0),
      summary_at_(0),
      window_open_(false),
      started_(false),
      window_lines_(0),
      dropped_(0),
      lines_(0),
      player_inst_(-1),
      player_present_(false),
      player_playing_(false),
      player_song_(0) {
  memset(keys_, 0, sizeof(keys_));
  showing_[0] = 0;
}

void Probe::init(SinkFn sink, void* context) {
  sink_ = sink;
  context_ = context;
}

void Probe::write(const char* line) {
  if (exhausted_) return;
  if (sink_) sink_(context_, line);
  ++lines_;
  if (lines_ + 1 >= static_cast<uint32_t>(kRunLines)) {
    if (sink_) sink_(context_, "probe: limit reached, probe off");
    ++lines_;
    exhausted_ = true;
  }
}

void Probe::window(uint64_t now_ms) {
  if (!window_open_ || now_ms - window_at_ < static_cast<uint64_t>(kWindowMs)) return;
  window_open_ = false;
  window_lines_ = 0;
  if (dropped_) {
    char line[64];
    snprintf(line, sizeof(line), "probe: %u lines dropped", dropped_);
    dropped_ = 0;
    write(line);
  }
}

void Probe::emit(bool limited, uint64_t now_ms, const char* format, ...) {
  if (!on()) return;
  window(now_ms);
  if (limited) {
    if (!window_open_) {
      window_open_ = true;
      window_at_ = now_ms;
      window_lines_ = 0;
    }
    if (window_lines_ >= static_cast<unsigned>(kWindowLines)) {
      ++dropped_;
      return;
    }
    ++window_lines_;
  }
  char line[384];
  va_list ap;
  va_start(ap, format);
  vsnprintf(line, sizeof(line), format, ap);
  va_end(ap);
  write(line);
}

Probe::Key* Probe::key(uint32_t id, const char* name, bool create, uint64_t now_ms) {
  for (size_t i = 0; i < count_; ++i)
    if (keys_[i].id == id) {
      keys_[i].used_at = now_ms;
      return &keys_[i];
    }
  if (!create) return NULL;
  size_t i = count_;
  if (count_ < static_cast<size_t>(kKeys)) {
    ++count_;
  } else {
    i = 0;
    for (size_t k = 1; k < count_; ++k)
      if (keys_[k].used_at < keys_[i].used_at) i = k;
  }
  Key& k = keys_[i];
  memset(&k, 0, sizeof(k));
  k.id = id;
  snprintf(k.name, sizeof(k.name), "%s", name);
  k.used_at = now_ms;
  return &k;
}

void Probe::hex(const Key& k, bool policy, uint8_t op, const uint8_t* data, size_t len,
                uint64_t now_ms) {
  char bytes[kHexBytes * 3 + 8];
  size_t at = 0;
  for (size_t i = 0; i < len && i < static_cast<size_t>(kHexBytes); ++i)
    at += static_cast<size_t>(
        snprintf(bytes + at, sizeof(bytes) - at, "%s%02x", i ? " " : "", data[i]));
  bytes[at] = 0;
  emit(true, now_ms, "probe hex %s %s op %x %u bytes:%s%s%s", k.name,
       policy ? "in-policy" : "outside", op, static_cast<unsigned>(len), at ? " " : "", bytes,
       len > static_cast<size_t>(kHexBytes) ? " ..." : "");
}

void Probe::most(uint8_t fblock, uint8_t inst, uint16_t fkt, uint8_t op, const uint8_t* data,
                 size_t len, uint64_t now_ms) {
  if (!on()) return;
  /* The cluster's terminal (our own drawing, its answers) and the player's
   * ticking track time: never the title. */
  if (fblock == 0x82 || (fblock == 0x24 && fkt == kTrackTime)) return;
  const uint32_t id =
      (static_cast<uint32_t>(fblock) << 20) | (static_cast<uint32_t>(inst) << 12) | (fkt & 0xFFFu);
  char name[16];
  snprintf(name, sizeof(name), "%02X.%02X.%03X", fblock, inst, fkt & 0xFFFu);
  const bool policy = in_policy(fblock, inst, fkt);
  lyrics::Found found[8];
  const size_t n = lyrics::extract_strings(data, len, found, 8);
  if (n) {
    char text[8 * sizeof(found[0].text) + 32];
    size_t at = 0;
    text[0] = 0;
    for (size_t i = 0; i < n; ++i)
      at += static_cast<size_t>(
          snprintf(text + at, sizeof(text) - at, "%s%s", i ? " | " : "", found[i].text));
    const uint32_t h = fnv(text, strlen(text));
    Key* k = key(id, name, true, now_ms);
    if (!k->has_text || k->text_hash != h) {
      k->has_text = true;
      k->text_hash = h;
      ++k->changes;
      char quoted[320];
      quote(quoted, sizeof(quoted), text, kTextChars);
      emit(true, now_ms, "probe text %s %s op %x %s", name, policy ? "in-policy" : "outside", op,
           quoted);
    }
  } else if (op == 0xC) {
    /* A Status without the texts it had: emptied. */
    Key* k = key(id, name, false, now_ms);
    if (k && k->has_text && k->text_hash != kEmpty) {
      k->text_hash = kEmpty;
      ++k->changes;
      emit(true, now_ms, "probe text %s %s op %x \"\"", name, policy ? "in-policy" : "outside", op);
    }
  }
  /* The bytes: AuxIn_CurrentAudioFileInfo (C9D) always, a track function's
   * message without a text. */
  const bool track = media_fblock(fblock) && (fkt == 0x434 || fkt == 0xCE4);
  if (fkt == kAudioFileInfo || (!n && track && len >= 4)) {
    const uint32_t h = fnv(data, len);
    Key* k = key(id, name, true, now_ms);
    if (!k->has_payload || k->payload_hash != h) {
      k->has_payload = true;
      k->payload_hash = h;
      hex(*k, policy, op, data, len, now_ms);
    }
  }
}

void Probe::cds(const char* name, const char* value, uint64_t now_ms) {
  if (!on()) return;
  char label[48];
  snprintf(label, sizeof(label), "cds %s", name);
  const uint32_t id = 0x80000000u | (fnv(name, strlen(name)) & 0x7FFFFFFFu);
  const uint32_t h = fnv(value, strlen(value));
  Key* k = key(id, label, true, now_ms);
  if (k->has_text && k->text_hash == h) return;
  k->has_text = true;
  k->text_hash = h;
  ++k->changes;
  char quoted[320];
  quote(quoted, sizeof(quoted), value, kCdsChars);
  emit(true, now_ms, "probe cds %s %s", name, quoted);
}

void Probe::song(int inst, bool present, bool playing, uint32_t song, uint64_t now_ms) {
  if (!on()) return;
  if (!present || inst < 0) {
    player_present_ = false;
    return;
  }
  const bool fresh = !player_present_ || inst != player_inst_;
  if (!fresh && song && player_song_ && song != player_song_)
    emit(false, now_ms, "probe song 24.%02X another song", inst);
  if (fresh || playing != player_playing_)
    emit(false, now_ms, "probe song 24.%02X %s", inst, playing ? "playing" : "paused");
  player_present_ = true;
  player_inst_ = inst;
  player_playing_ = playing;
  if (song) player_song_ = song;
}

void Probe::showing(const char* key_name, uint64_t now_ms) {
  if (!on() || !strcmp(key_name, showing_)) return;
  snprintf(showing_, sizeof(showing_), "%s", key_name);
  emit(true, now_ms, "probe showing %s", key_name[0] ? key_name : "-");
}

void Probe::tick(uint64_t now_ms) {
  if (!on()) return;
  window(now_ms);
  if (!started_) {
    started_ = true;
    summary_at_ = now_ms;
  }
  if (now_ms - summary_at_ < static_cast<uint64_t>(kSummaryMs)) return;
  summary_at_ = now_ms;
  /* The keys that changed, the most first. */
  size_t order[kKeys];
  size_t n = 0;
  for (size_t i = 0; i < count_; ++i)
    if (keys_[i].changes) order[n++] = i;
  for (size_t i = 0; i < n; ++i)
    for (size_t j = i + 1; j < n; ++j)
      if (keys_[order[j]].changes > keys_[order[i]].changes) {
        const size_t t = order[i];
        order[i] = order[j];
        order[j] = t;
      }
  if (n) {
    char line[384];
    size_t at = static_cast<size_t>(snprintf(line, sizeof(line), "probe 30s:"));
    size_t listed = 0;
    for (; listed < n; ++listed) {
      const Key& k = keys_[order[listed]];
      char item[80];
      const int len =
          snprintf(item, sizeof(item), "%s %s x%u", listed ? "," : "", k.name, k.changes);
      if (len <= 0 || at + static_cast<size_t>(len) + 24 >= sizeof(line)) break;
      memcpy(line + at, item, static_cast<size_t>(len) + 1);
      at += static_cast<size_t>(len);
    }
    if (listed < n)
      snprintf(line + at, sizeof(line) - at, " and %u more", static_cast<unsigned>(n - listed));
    emit(false, now_ms, "%s", line);
  }
  for (size_t i = 0; i < count_; ++i) keys_[i].changes = 0;
}

}  // namespace probe
