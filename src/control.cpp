// SPDX-License-Identifier: MPL-2.0
#include "control.hpp"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace control {

namespace {

const uint8_t kStatus = 0xC;
const uint16_t kTrackTime = 0xC8E, kPlayerStatus = 0xC8F, kAudioFileInfo = 0xC9D;
const uint16_t kDeckStatus = 0x200, kNextTrack = 0xC90, kPreviousTrack = 0xC91;
const uint64_t kVerifyMs = 3000, kLearnMs = 2500, kGapMs = 300;

/* The candidates, in the order they are tried. */
struct Candidate {
  uint16_t fkt;
  uint8_t op, len, data[12];
};
/* Seen on a car (0.3.2's log): iDrive's next is an Increment of the track
 * position, 24.70 434 op 3 with 00 00 00 01, from the HMI to CarPlay's
 * player; previous, by the same, a Decrement. */
const uint16_t kTrackPosition = 0x434;
/* Play and pause: CCF "hu:play" (a string, its first byte 01), which iDrive
 * was seen sending when it went back to CarPlay, toggles on a car: each one
 * sent paused or played, whichever the phone was not; "hu:pause" did
 * nothing. So both send it, and only when the song is not already as asked
 * (press()). DeckStatus 02 went out on a car and paused nothing. */
const uint16_t kHeadUnitRequest = 0xCCF;
const Candidate kPlayTries[] = {{kHeadUnitRequest, 0, 9, {0x01, 'h', 'u', ':', 'p', 'l', 'a', 'y', 0}},
                                {kDeckStatus, 0, 1, {0x00}}};
const Candidate kPauseTries[] = {{kHeadUnitRequest, 0, 9, {0x01, 'h', 'u', ':', 'p', 'l', 'a', 'y', 0}},
                                 {kDeckStatus, 0, 1, {0x01}},
                                 {kDeckStatus, 0, 1, {0x02}}};
const Candidate kNextTries[] = {{kTrackPosition, 3, 4, {0, 0, 0, 1}},
                                {kNextTrack, 0, 0, {0}},
                                {kNextTrack, 0, 1, {0x01}},
                                {kDeckStatus, 3, 0, {0}}};
const Candidate kPrevTries[] = {{kTrackPosition, 4, 4, {0, 0, 0, 1}},
                                {kPreviousTrack, 0, 0, {0}},
                                {kPreviousTrack, 0, 1, {0x01}},
                                {kDeckStatus, 4, 0, {0}}};

struct Tries {
  const Candidate* list;
  unsigned count;
};
const Tries kTries[kKinds] = {{kPlayTries, 2}, {kPauseTries, 3}, {kNextTries, 4}, {kPrevTries, 4}};

Command make(const Candidate& c) {
  Command out;
  memset(&out, 0, sizeof(out));
  out.fkt = c.fkt;
  out.op = c.op;
  out.len = c.len;
  memcpy(out.data, c.data, c.len);
  return out;
}

bool same(const Command& a, const Command& b) {
  return a.fkt == b.fkt && a.op == b.op && a.len == b.len && !memcmp(a.data, b.data, a.len);
}

/* An operation that asks something of the player (Set, SetGet, Increment,
 * Decrement; a method's Start, StartResult, StartResultAck, StartAck). */
bool is_command(uint8_t op) { return op == 0 || op == 2 || op == 3 || op == 4 || op == 6 || op == 8; }

/* iDrive's touches on CarPlay's screen, seen on a car: CD4 every 80 ms
 * while a finger is down (where), CD3 its state. CD0 to CDF: what iDrive forwards to CarPlay from its touch screen and
 * controller (CD3, CD4, CD5, CD7 seen on a car around changes of song). */
bool carplay_input(uint16_t fkt) { return fkt >= 0xCD0 && fkt <= 0xCDF; }

/* "hu:pause": sent by 0.3.4, it did nothing on a car. */
bool dud(const Command& c) {
  static const uint8_t kPause[] = {0x01, 'h', 'u', ':', 'p', 'a', 'u', 's', 'e', 0};
  return c.fkt == 0xCCF && c.len == sizeof(kPause) && !memcmp(c.data, kPause, sizeof(kPause));
}

/* What can be learned as a press: a property set, stepped up or down. Not a
 * method's call (its first two bytes a handle that counts: iDrive's list
 * reads, CA3, CA4, C76 to C79, seen on a car around every change of song),
 * nor CCF, iDrive's request for CarPlay's own screen ("nowplaying:"). */
bool learnable(const Command& c) {
  if (c.op != 0 && c.op != 2 && c.op != 3 && c.op != 4) return false;
  return c.fkt != 0xCCF && !(c.fkt >= 0xCA0 && c.fkt <= 0xCAF) && !(c.fkt >= 0xC76 && c.fkt <= 0xC79) && !carplay_input(c.fkt);
}

}  // namespace

const char* kind_name(int kind) {
  switch (kind) {
    case kPlay: return "play";
    case kPause: return "pause";
    case kNext: return "next";
    case kPrev: return "prev";
  }
  return "?";
}

bool kind_from_name(const char* name, Kind* out) {
  for (int k = 0; k < kKinds; ++k)
    if (!strcmp(name, kind_name(k))) {
      *out = static_cast<Kind>(k);
      return true;
    }
  return false;
}

const char* result_name(int result) {
  switch (result) {
    case kIdle: return "idle";
    case kSent: return "sent";
    case kWorked: return "worked";
    case kNoEffect: return "no-effect";
    case kNoPlayer: return "no-player";
    case kNotSent: return "not-sent";
    case kBusy: return "busy";
  }
  return "?";
}

void command_text(const Command& c, char* out, size_t size) {
  int at = snprintf(out, size, "%03X %X ", c.fkt, c.op);
  if (at < 0 || static_cast<size_t>(at) >= size) return;
  if (!c.len) {
    snprintf(out + at, size - static_cast<size_t>(at), "-");
    return;
  }
  for (uint8_t i = 0; i < c.len && static_cast<size_t>(at) + 3 < size; ++i)
    at += snprintf(out + at, size - static_cast<size_t>(at), "%02x", c.data[i]);
}

bool command_parse(const char* text, Command* out) {
  memset(out, 0, sizeof(*out));
  char* end = NULL;
  const unsigned long fkt = strtoul(text, &end, 16);
  if (end == text || fkt > 0xFFF || *end != ' ') return false;
  const char* p = end + 1;
  const unsigned long op = strtoul(p, &end, 16);
  if (end == p || op > 0xF || *end != ' ') return false;
  p = end + 1;
  out->fkt = static_cast<uint16_t>(fkt);
  out->op = static_cast<uint8_t>(op);
  if (*p == '-') return p[1] == 0 || p[1] == '\n';
  while (*p && *p != '\n') {
    if (out->len >= sizeof(out->data)) return false;
    char pair[3] = {p[0], p[1], 0};
    if (!p[1]) return false;
    const unsigned long byte = strtoul(pair, &end, 16);
    if (end != pair + 2) return false;
    out->data[out->len++] = static_cast<uint8_t>(byte);
    p += 2;
  }
  return out->len > 0;
}

Controller::Controller()
    : send_(NULL), note_(NULL), context_(NULL), player_inst_(-1), player_addr_(0), seen_next_(0), heard_next_(0), changed_(false), expect_(-1), expect_at_(0),
      pending_(false), pending_kind_(kPlay), pending_guess_(false), pending_at_(0), pressed_at_(0), presses_(0),
      last_kind_(kPlay), last_result_(kIdle), have_last_(false) {
  memset(seen_, 0, sizeof(seen_));
  memset(heard_, 0, sizeof(heard_));
  memset(&pending_command_, 0, sizeof(pending_command_));
  memset(&last_, 0, sizeof(last_));
  for (int k = 0; k < kKinds; ++k) {
    commands_[k] = make(kTries[k].list[0]);
    learned_[k] = false;
    verified_[k] = false;
    tried_[k] = 0;
  }
}

void Controller::init(SendFn send, NoteFn note, void* context) {
  send_ = send;
  note_ = note;
  context_ = context;
}

void Controller::note(const char* format, ...) {
  if (!note_) return;
  char line[256];
  va_list args;
  va_start(args, format);
  vsnprintf(line, sizeof(line), format, args);
  va_end(args);
  note_(context_, line);
}

void Controller::on_most(uint16_t src, uint16_t dst, uint8_t fblock, uint8_t inst, uint16_t fkt, uint8_t op,
                         const uint8_t* data, size_t len, uint64_t now_ms) {
  if (is_command(op) && fblock != 0x82 && !(fblock == kFBlock && (fkt == 0xCD4 || fkt == 0xCD5))) {
    Heard& h = heard_[heard_next_];
    heard_next_ = (heard_next_ + 1) % kHeard;
    h.src = src;
    h.dst = dst;
    h.fblock = fblock;
    h.inst = inst;
    h.command.fkt = fkt;
    h.command.op = op;
    h.command.len = static_cast<uint8_t>(len < sizeof(h.command.data) ? len : sizeof(h.command.data));
    if (h.command.len) memcpy(h.command.data, data, h.command.len);
    h.at = now_ms ? now_ms : 1;
  }
  if (fblock != kFBlock) return;
  if (op == kStatus) {
    /* The player: the instance whose track time ticks (the source playing),
     * or the first that tells of a song. */
    const bool ticks = fkt == kTrackTime;
    if ((ticks || (player_inst_ < 0 && (fkt == kPlayerStatus || fkt == kAudioFileInfo))) &&
        (player_inst_ != inst || player_addr_ != src)) {
      if (player_inst_ != inst) note("media player: 24.%02X at %04x (%s)", inst, src, ticks ? "its track time" : "its song");
      player_inst_ = inst;
      player_addr_ = src;
    }
    return;
  }
  /* Another client's command to the player. */
  if (player_inst_ < 0 || inst != player_inst_ || dst != player_addr_ || !is_command(op) || fkt < 0x100) return;
  if (carplay_input(fkt)) return; /* many a second while a finger is down */
  Seen& s = seen_[seen_next_];
  seen_next_ = (seen_next_ + 1) % kSeen;
  memset(&s, 0, sizeof(s));
  s.command.fkt = fkt;
  s.command.op = op;
  s.command.len = static_cast<uint8_t>(len < sizeof(s.command.data) ? len : sizeof(s.command.data));
  if (s.command.len) memcpy(s.command.data, data, s.command.len);
  s.at = now_ms;
  char text[48];
  command_text(s.command, text, sizeof(text));
  note("media command seen: 24.%02X %s from %04x%s", inst, text, src,
       len > sizeof(s.command.data) ? " (cut)" : "");
}

void Controller::learn(Kind kind, const Command& command, const char* how, bool verified) {
  char text[48];
  command_text(command, text, sizeof(text));
  if (learned_[kind] && same(commands_[kind], command)) {
    if (verified && !verified_[kind]) {
      verified_[kind] = true;
      changed_ = true;
    }
    return;
  }
  if (verified_[kind] && !verified) return; /* what worked stays */
  commands_[kind] = command;
  learned_[kind] = true;
  verified_[kind] = verified;
  changed_ = true;
  note("control %s: %s (%s), kept", kind_name(kind), text, how);
}

const Command* Controller::candidate(Kind kind) const { return &commands_[kind]; }

/* What the song did: 0 paused, 1 played, 2 another song, 3 the same song
 * from its start. */
void Controller::event(int what, uint64_t now_ms) {
  static const char* const kWhat[] = {"paused", "playing", "another song", "the song from its start"};
  if (pending_) {
    const bool fits = (what == 0 && pending_kind_ == kPause) || (what == 1 && pending_kind_ == kPlay) ||
                      (what == 2 && (pending_kind_ == kNext || pending_kind_ == kPrev)) ||
                      (what == 3 && pending_kind_ == kPrev);
    if (fits) {
      pending_ = false;
      last_result_ = kWorked;
      note("control %s worked: %s after %u ms", kind_name(pending_kind_), kWhat[what],
           static_cast<unsigned>(now_ms - pending_at_));
      learn(pending_kind_, pending_command_, "it worked", true);
      return;
    }
  }
  tell_heard(kWhat[what], now_ms);
  /* Someone else's command just before: learned. */
  for (size_t i = 0; i < kSeen; ++i) {
    Seen& s = seen_[(seen_next_ + kSeen - 1 - i) % kSeen];
    if (s.used || !s.at || now_ms - s.at > kLearnMs || !learnable(s.command)) continue;
    /* Sent again and again: a stream, not a press. */
    unsigned repeats = 0;
    for (size_t j = 0; j < kSeen; ++j)
      if (seen_[j].at && now_ms - seen_[j].at <= kLearnMs && seen_[j].command.fkt == s.command.fkt) ++repeats;
    if (repeats >= 3) continue;
    Kind kind;
    if (what == 0)
      kind = kPause;
    else if (what == 1)
      kind = kPlay;
    else if (what == 3 || s.command.fkt == kPreviousTrack || s.command.op == 4)
      kind = kPrev;
    else
      kind = kNext;
    s.used = true;
    char how[64];
    snprintf(how, sizeof(how), "iDrive sent it, then %s", kWhat[what]);
    if (verified_[kind]) continue;
    learn(kind, s.command, how, false);
    return;
  }
}

void Controller::tell_heard(const char* what, uint64_t now_ms) {
  int told = 0;
  for (size_t i = 0; i < kHeard; ++i) {
    const Heard& h = heard_[(heard_next_ + i) % kHeard];
    if (!h.at || now_ms < h.at || now_ms - h.at > kLearnMs) continue;
    char text[48];
    command_text(h.command, text, sizeof(text));
    note("before %s (%u ms): %04x>%04x %02X.%02X %s", what, static_cast<unsigned>(now_ms - h.at), h.src, h.dst,
         h.fblock, h.inst, text);
    ++told;
  }
  if (!told) note("%s, with no command seen on MOST in the %u ms before", what, static_cast<unsigned>(kLearnMs));
}

void Controller::song(const State& now, uint64_t now_ms) {
  if (have_last_ && now.present && last_.present) {
    if (now.song != last_.song)
      event(2, now_ms);
    else if (last_.playing && now.paused) {
      event(0, now_ms);
      if (expect_ == 0) expect_ = -1;
    } else if (last_.paused && now.playing) {
      event(1, now_ms);
      if (expect_ == 1) expect_ = -1;
    }
    else if (now.elapsed_ms + 4000 < last_.elapsed_ms && now.elapsed_ms < 3000)
      event(3, now_ms);
  }
  last_ = now;
  have_last_ = true;
  if (pending_ && now_ms - pending_at_ > kVerifyMs) {
    pending_ = false;
    last_result_ = kNoEffect;
    char text[48];
    command_text(pending_command_, text, sizeof(text));
    if (pending_guess_) ++tried_[pending_kind_];
    if (!pending_guess_ && !verified_[pending_kind_]) {
      /* Learned by watching iDrive, never seen working: wrong. */
      learned_[pending_kind_] = false;
      changed_ = true;
      note("control %s: %s forgotten (learned by watching, no effect)", kind_name(pending_kind_), text);
    }
    const Tries& t = kTries[pending_kind_];
    if (!learned_[pending_kind_]) commands_[pending_kind_] = make(t.list[tried_[pending_kind_] % t.count]);
    note("control %s: no effect in 3 s (%s); next time %s", kind_name(pending_kind_), text,
         learned_[pending_kind_] ? "the same" : "another command");
  }
}

void Controller::press(Kind kind, uint64_t now_ms) {
  ++presses_;
  last_kind_ = kind;
  if (player_inst_ < 0) {
    last_result_ = kNoPlayer;
    note("control %s: no media player seen yet", kind_name(kind));
    return;
  }
  if (pressed_at_ && now_ms - pressed_at_ < kGapMs) {
    last_result_ = kBusy;
    return;
  }
  /* Play and pause toggle on a car: sent only when the song is not as
   * asked, by what was asked last (for 3 s, the phone takes a second to
   * tell) or else by what the phone says. */
  if (kind == kPlay || kind == kPause) {
    int playing = -1;
    if (expect_ >= 0 && now_ms - expect_at_ < kVerifyMs)
      playing = expect_;
    else if (have_last_ && last_.present && (last_.playing || last_.paused))
      playing = last_.playing ? 1 : 0;
    if (playing == (kind == kPlay ? 1 : 0)) {
      last_result_ = kIdle;
      note("control %s: already %s, nothing sent", kind_name(kind), playing ? "playing" : "paused");
      return;
    }
  }
  pressed_at_ = now_ms;
  const Command& c = *candidate(kind);
  char text[48];
  command_text(c, text, sizeof(text));
  const bool ok = send_ && send_(context_, kFBlock, static_cast<uint8_t>(player_inst_), c);
  note("control %s: 24.%02X %s (%s)%s", kind_name(kind), player_inst_, text,
       learned_[kind] ? "kept" : "trying", ok ? "" : ": NOT sent");
  if (!ok) {
    last_result_ = kNotSent;
    return;
  }
  last_result_ = kSent;
  if (kind == kPlay || kind == kPause) {
    expect_ = kind == kPlay ? 1 : 0;
    expect_at_ = now_ms;
  }
  pending_ = true;
  pending_kind_ = kind;
  pending_command_ = c;
  pending_guess_ = !learned_[kind];
  pending_at_ = now_ms;
}

size_t Controller::save(char* out, size_t size) const {
  size_t at = 0;
  out[0] = 0;
  for (int k = 0; k < kKinds; ++k) {
    if (!learned_[k]) continue;
    char text[48];
    command_text(commands_[k], text, sizeof(text));
    const int n = snprintf(out + at, size - at, "%s %s%s\n", kind_name(k), text, verified_[k] ? " ok" : "");
    if (n < 0 || at + static_cast<size_t>(n) >= size) break;
    at += static_cast<size_t>(n);
  }
  return at;
}

void Controller::load(const char* text) {
  const char* p = text;
  while (p && *p) {
    const char* nl = strchr(p, '\n');
    char line[96];
    const size_t n = nl ? static_cast<size_t>(nl - p) : strlen(p);
    if (n < sizeof(line)) {
      memcpy(line, p, n);
      line[n] = 0;
      char* space = strchr(line, ' ');
      Kind kind;
      Command c;
      /* " ok": it worked once. */
      bool ok = false;
      const size_t len = strlen(line);
      if (len > 3 && !strcmp(line + len - 3, " ok")) {
        line[len - 3] = 0;
        ok = true;
      }
      if (space) {
        *space = 0;
        if (kind_from_name(line, &kind) && command_parse(space + 1, &c)) {
          if (dud(c)) {
            note("control %s: %s forgotten (did nothing on a car; \"hu:play\" toggles)", kind_name(kind), space + 1);
            changed_ = true;
          } else if (ok || learnable(c)) {
            commands_[kind] = c;
            learned_[kind] = true;
            verified_[kind] = ok;
          } else {
            /* Learned from iDrive's list reads or touches: wrong. */
            note("control %s: %s forgotten (not a press)", kind_name(kind), space + 1);
            changed_ = true;
          }
        }
      }
    }
    p = nl ? nl + 1 : NULL;
  }
}

bool Controller::take_changed() {
  const bool was = changed_;
  changed_ = false;
  return was;
}

}  // namespace control
