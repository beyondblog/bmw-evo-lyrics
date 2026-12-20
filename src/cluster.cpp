// SPDX-License-Identifier: MPL-2.0
#include "cluster.hpp"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "lyrics.hpp"

namespace cluster {
namespace {

const uint64_t kSendGapMs = 11;        /* between two calls: under the bridge's 100 a second */
const uint64_t kAnswerMs = 1500;       /* an unanswered call is given up after this */
const uint64_t kMeasureAnswerMs = 400; /* a size question about a handle the cluster may not have */
const uint64_t kYieldMs = 12000;       /* silent this long after another client's last call */
const uint64_t kSilentMs = 10000;
const uint64_t kRemeasureMs = 60000;
const unsigned kSilentRounds = 3;

bool is_ring_node(uint16_t address) { return address >= 0x0100 && address <= 0x0FFF; }

}  // namespace

const char* state_name(State state) {
  switch (state) {
    case kOff: return "off";
    case kNoLink: return "no MOST link";
    case kNoTerminal: return "no cluster terminal";
    case kMeasuring: return "measuring";
    case kNoLayout: return "layout unknown";
    case kYielding: return "navigation draws";
    case kSilent: return "cluster silent";
    case kIdle: return "idle";
    case kShowing: return "showing";
  }
  return "?";
}

Engine::Engine() { memset(static_cast<void*>(this), 0, sizeof(*this)); }

void Engine::init(Port* port, LogFn log, void* context) {
  memset(static_cast<void*>(this), 0, sizeof(*this));
  port_ = port;
  log_ = log;
  log_context_ = context;
  config_ = Config();
  state_ = kNoLink;
  utf16_ok_ = true;
}

void Engine::log(bool debug, const char* fmt, ...) {
  if (!log_) return;
  char line[300];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(line, sizeof(line), fmt, ap);
  va_end(ap);
  log_(log_context_, debug, line);
}

void Engine::reset(State state, uint64_t now_ms) {
  head_ = count_ = 0;
  outstanding_ = 0;
  panel_ = false;
  measuring_ = false;
  silent_rounds_ = 0;
  sent_text_[0] = 0;
  last_answer_ = now_ms;
  state_ = state;
}

void Engine::set_config(const Config& config, uint64_t now_ms) {
  const bool was = config_.enabled;
  const bool relayout = config.layout != config_.layout;
  const bool refield = config.field != config_.field;
  if (was && (relayout || refield || !config.enabled)) blank();
  config_ = config;
  if (!config.enabled) {
    reset(kOff, now_ms);
    return;
  }
  if (!was || relayout) {
    laid_out_ = false;
    reset(up_ ? (host_ ? kMeasuring : kNoTerminal) : kNoLink, now_ms);
    if (up_ && host_) measure(now_ms);
  } else if (refield) {
    panel_ = false;
    sent_text_[0] = 0;
  }
}

void Engine::on_link(bool up, uint16_t self, uint64_t now_ms) {
  if (up == up_ && self == self_) return;
  up_ = up;
  self_ = up ? self : 0;
  log(false, "MOST link %s, our address %04x", up ? "up" : "down", self_);
  if (!config_.enabled) return;
  reset(up ? (host_ ? kMeasuring : kNoTerminal) : kNoLink, now_ms);
  if (up && host_) measure(now_ms);
}

void Engine::on_terminal(uint16_t host, uint64_t now_ms) {
  if (host && !is_ring_node(host)) host = 0;
  if (host == host_) return;
  host_ = host;
  if (host)
    log(false, "cluster terminal 82/00 at device %04x", host);
  else
    log(false, "no device hosts the cluster terminal 82/00");
  if (!config_.enabled || !up_) return;
  reset(host ? kMeasuring : kNoTerminal, now_ms);
  if (host) measure(now_ms);
}

void Engine::on_send_failed(uint64_t now_ms) {
  (void)now_ms;
  ++counters_.failed;
  if (outstanding_ > 0) --outstanding_;
  sent_text_[0] = 0; /* sent again */
}

void Engine::set_text(const char* utf8) { lyrics::copy_text(want_, sizeof(want_), utf8); }

bool Engine::push(const hud::Cmd& cmd) {
  if (count_ == kQueue) return false;
  queue_[(head_ + count_) % kQueue] = cmd;
  ++count_;
  return true;
}

void Engine::pump(uint64_t now_ms) {
  if (!count_ || outstanding_ >= kWindow) return;
  if (last_send_ && now_ms - last_send_ < kSendGapMs) return;
  const hud::Cmd& cmd = queue_[head_];
  const bool sent = port_ && port_->send(cmd);
  head_ = (head_ + 1) % kQueue;
  --count_;
  last_send_ = now_ms;
  if (!sent) {
    ++counters_.failed;
    return;
  }
  remember(cmd, now_ms);
  ++counters_.sent;
  ++outstanding_;
}

void Engine::measure(uint64_t now_ms) {
  head_ = count_ = 0;
  outstanding_ = 0;
  measuring_ = true;
  state_ = kMeasuring;
  measured_at_ = now_ms;
  last_answer_ = now_ms;
  static const uint16_t kKey[4] = {5, 6, 0x1F, 0x20};
  hud::Cmd cmd;
  for (size_t i = 0; i < 4; ++i) {
    sizes_w_[kKey[i]] = sizes_h_[kKey[i]] = 0;
    hud::get_size(&cmd, kKey[i]);
    push(cmd);
  }
  if (config_.scan && !scanned_) {
    log(false, "asking the size of handles %02x-%02x (setting Scan handles)", kScanFirst, kScanLast);
    for (uint16_t h = kScanFirst; h <= kScanLast; ++h) {
      if (h == 5 || h == 6 || h == 0x1F || h == 0x20) continue;
      hud::get_size(&cmd, h);
      push(cmd);
    }
  }
}

void Engine::decide(uint64_t now_ms) {
  measuring_ = false;
  if (config_.scan && !scanned_) {
    scanned_ = true;
    unsigned found = 0;
    for (unsigned h = kScanFirst; h <= kScanLast; ++h)
      if (sizes_w_[h] && sizes_h_[h]) ++found;
    char sizes[420];
    sizes_text(sizes, sizeof(sizes));
    log(false, "scan done: %u handles have a size: %s", found, sizes);
  }
  const bool classic = (sizes_w_[5] && sizes_h_[5]) || (sizes_w_[6] && sizes_h_[6]);
  const bool plane = sizes_w_[0x1F] && sizes_h_[0x1F];
  Layout layout = config_.layout;
  if (layout == kLayoutAuto) {
    if (sizes_w_[0x1F] == 221 && sizes_h_[0x1F] == 158)
      layout = kLayoutPlane;
    else if (classic)
      layout = kLayoutClassic;
    else if (plane)
      layout = kLayoutPlane;
  }
  if (layout == kLayoutAuto) {
    ++measure_tries_;
    wait_until_ = now_ms + (measure_tries_ < 6 ? 5000u * measure_tries_ : 30000u);
    if (measure_tries_ == 1)
      log(false, "the cluster gave no picture size: nothing is shown (setting Cluster layout chooses one)");
    state_ = kNoLayout;
    return;
  }
  measure_tries_ = 0;
  const bool changed = !laid_out_ || layout != layout_;
  layout_ = layout;
  laid_out_ = true;
  static const Handles kClassic = {1, 2, 3, 4, 5, 6};
  static const Handles kPlane = {0x17, 0x1A, 0x1B, 0x1C, 0x1F, 0x20};
  handles_ = layout == kLayoutPlane ? kPlane : kClassic;
  width_ = sizes_w_[handles_.a] ? sizes_w_[handles_.a] : sizes_w_[handles_.b];
  height_ = sizes_h_[handles_.a] ? sizes_h_[handles_.a] : sizes_h_[handles_.b];
  if (changed)
    log(false, "layout %s: panel %02x, text %02x, picture buffer %ux%u", layout == kLayoutPlane ? "plane" : "classic",
        handles_.frame, field_handle(), width_, height_);
  panel_ = false;
  sent_text_[0] = 0;
  state_ = kIdle;
}

uint16_t Engine::field_handle() const {
  switch (config_.field) {
    case kFieldMiddle: return handles_.distance;
    case kFieldSmall: return handles_.unit;
    default: return handles_.street;
  }
}

void Engine::text_call(uint16_t handle, const char* value) {
  hud::Cmd cmd;
  bool ok;
  if (layout_ == kLayoutPlane && lyrics::is_ascii(value))
    ok = hud::set_text_latin(&cmd, handle, value);
  else
    ok = hud::set_text_utf16(&cmd, handle, value);
  if (ok)
    push(cmd);
  else
    log(false, "a text the terminal cannot take (%u units): '%s'", static_cast<unsigned>(lyrics::utf16_units(value)), value);
}

/* The text into its field, as the cluster can take it. */
void Engine::queue_text() {
  char value[kText];
  if (utf16_ok_ || lyrics::is_ascii(want_)) {
    lyrics::copy_text(value, sizeof(value), want_);
  } else {
    /* Only the ASCII characters, the others as '?'. */
    size_t at = 0;
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(want_); *p && at + 1 < sizeof(value); ++p) {
      if ((*p & 0xC0) == 0x80) continue;
      value[at++] = *p >= 0x20 && *p < 0x7F ? static_cast<char>(*p) : '?';
    }
    value[at] = 0;
  }
  /* At most the terminal's units, cut at a character. */
  lyrics::Piece piece;
  if (lyrics::split(value, hud::kMaxTextUnits, &piece, 1) == 1) {
    value[piece.at + piece.len] = 0;
    memmove(value, value + piece.at, piece.len + 1);
  }
  text_call(field_handle(), value);
  lyrics::copy_text(sent_text_, sizeof(sent_text_), want_);
  ++counters_.texts;
  log(true, "text to %02x: '%s'", field_handle(), value);
}

/* The panel from nothing: on, its texts on and empty but ours, both picture
 * buffers cleared, then the text. */
void Engine::queue_show() {
  hud::Cmd cmd;
  hud::set_visibility(&cmd, handles_.frame, true);
  push(cmd);
  const uint16_t texts[3] = {handles_.street, handles_.distance, handles_.unit};
  for (size_t i = 0; i < 3; ++i) {
    hud::set_visibility(&cmd, texts[i], true);
    push(cmd);
    if (texts[i] != field_handle()) text_call(texts[i], "");
  }
  hud::remove_all(&cmd, handles_.a);
  push(cmd);
  hud::remove_all(&cmd, handles_.b);
  push(cmd);
  queue_text();
  panel_ = true;
  log(false, "the panel is shown (layout %s, text %02x)", layout_ == kLayoutPlane ? "plane" : "classic", field_handle());
}

void Engine::blank() {
  if (!port_ || !up_ || !host_ || !laid_out_ || state_ == kYielding) return;
  if (!panel_) return;
  head_ = count_ = 0;
  hud::Cmd cmd;
  const uint16_t texts[3] = {handles_.street, handles_.distance, handles_.unit};
  for (size_t i = 0; i < 3; ++i) {
    const bool ok = layout_ == kLayoutPlane ? hud::set_text_latin(&cmd, texts[i], "") : hud::set_text_utf16(&cmd, texts[i], "");
    if (ok && port_->send(cmd)) ++counters_.sent;
  }
  hud::set_visibility(&cmd, handles_.a, false);
  if (port_->send(cmd)) ++counters_.sent;
  hud::set_visibility(&cmd, handles_.b, true); /* as the car's navigation leaves them */
  if (port_->send(cmd)) ++counters_.sent;
  hud::set_visibility(&cmd, handles_.frame, false);
  if (port_->send(cmd)) ++counters_.sent;
  panel_ = false;
  sent_text_[0] = 0;
  shown_text_[0] = 0;
  log(false, "the panel is taken off the cluster");
}

void Engine::sizes_text(char* out, size_t size) const {
  size_t at = 0;
  if (size) out[0] = 0;
  for (unsigned h = kScanFirst; h <= kScanLast;) {
    if (!sizes_w_[h] || !sizes_h_[h]) {
      ++h;
      continue;
    }
    unsigned last = h;
    while (last < kScanLast && sizes_w_[last + 1] == sizes_w_[h] && sizes_h_[last + 1] == sizes_h_[h]) ++last;
    char one[32];
    int n;
    if (last > h)
      n = snprintf(one, sizeof(one), "%s%02x-%02x:%ux%u", at ? " " : "", h, last, static_cast<unsigned>(sizes_w_[h]),
                   static_cast<unsigned>(sizes_h_[h]));
    else
      n = snprintf(one, sizeof(one), "%s%02x:%ux%u", at ? " " : "", h, static_cast<unsigned>(sizes_w_[h]),
                   static_cast<unsigned>(sizes_h_[h]));
    if (n <= 0 || at + static_cast<size_t>(n) >= size) break;
    memcpy(out + at, one, static_cast<size_t>(n) + 1);
    at += static_cast<size_t>(n);
    h = last + 1;
  }
}

void Engine::remember(const hud::Cmd& cmd, uint64_t now_ms) {
  recent_[recent_next_] = cmd;
  recent_at_[recent_next_] = now_ms ? now_ms : 1;
  recent_next_ = (recent_next_ + 1) % kRecent;
}

/* A call of ours as the bridge shows it again: from this client's address,
 * or the same bytes as one sent in the last seconds. */
bool Engine::ours(const Message& m, uint64_t now_ms) const {
  if (self_ && m.src == self_) return true;
  for (size_t i = 0; i < kRecent; ++i) {
    if (!recent_at_[i] || now_ms - recent_at_[i] > 3000) continue;
    if (recent_[i].fkt == m.fkt && recent_[i].len == m.len && !memcmp(recent_[i].data, m.data, m.len)) return true;
  }
  return false;
}

void Engine::on_message(const Message& m, uint64_t now_ms) {
  if (m.fblock == 0x52 && m.fkt == 0xCFF) {
    remeasure_ = true; /* the guidance moved between the cluster and the windscreen display */
    return;
  }
  if (m.fblock != hud::kFBlock || m.inst != 0) return;
  const uint16_t handle = m.len >= 2 ? hud::be16(m.data) : 0;
  const bool answer = m.op == hud::kOpResultAck || m.op == hud::kOpErrorAck || m.op == hud::kOpError;
  if (answer && self_ && m.dst == self_ && m.src == host_) {
    last_answer_ = now_ms;
    silent_rounds_ = 0;
    if (outstanding_ > 0) --outstanding_;
    ++counters_.answered;
    if (m.op != hud::kOpResultAck) {
      ++counters_.refused;
      if (m.fkt == hud::kGetSize) {
        log(true, "no size for a handle (function %03x, op %x)", m.fkt, m.op);
        return;
      }
      if (counters_.refused <= 40)
        log(false, "the cluster refused function %03x (op %x, %u bytes, first %04x)", m.fkt, m.op, static_cast<unsigned>(m.len),
            handle);
      if (m.fkt == hud::kSetText && handle == field_handle() && utf16_ok_ && !lyrics::is_ascii(sent_text_)) {
        utf16_ok_ = false;
        sent_text_[0] = 0;
        log(false, "a UTF-16 text was refused: only ASCII from now on, other characters as '?'");
      }
      return;
    }
    if (m.fkt == hud::kSetText && handle == field_handle()) lyrics::copy_text(shown_text_, sizeof(shown_text_), sent_text_);
    if (m.fkt == hud::kGetSize) {
      uint16_t h = 0, w = 0, ht = 0;
      if (!hud::parse_size(m.data, m.len, &h, &w, &ht)) {
        log(false, "a size answer of %u bytes", static_cast<unsigned>(m.len));
        return;
      }
      if (h <= kScanLast) {
        sizes_w_[h] = w;
        sizes_h_[h] = ht;
      }
      if (w && ht && (measuring_ || w != width_ || ht != height_)) log(false, "handle %02x: %ux%u", h, w, ht);
    }
    return;
  }
  /* A call to the terminal that is not ours: the car's navigation (or
   * another application) draws. It has the cluster. */
  if (m.op <= 8 && self_ && !ours(m, now_ms) && m.fkt >= 0x200 && m.fkt != hud::kGetSize) {
    if (state_ != kYielding) {
      ++counters_.yields;
      log(false, "another client draws on the cluster (function %03x from %04x): waiting", m.fkt, m.src);
    }
    if (config_.enabled && up_ && host_) {
      head_ = count_ = 0;
      outstanding_ = 0;
      panel_ = false;
      sent_text_[0] = 0;
      shown_text_[0] = 0;
      state_ = kYielding;
    }
    yield_until_ = now_ms + kYieldMs;
  }
}

void Engine::tick(uint64_t now_ms) {
  if (!config_.enabled) {
    state_ = kOff;
    return;
  }
  if (!up_) {
    state_ = kNoLink;
    return;
  }
  if (!host_) {
    state_ = kNoTerminal;
    return;
  }
  if (state_ == kYielding) {
    if (now_ms < yield_until_) return;
    log(false, "the cluster is free again");
    measure(now_ms);
  }
  if (state_ == kSilent || state_ == kNoLayout) {
    if (now_ms < wait_until_) return;
    measure(now_ms);
  }

  /* Calls the cluster did not answer. */
  if (outstanding_ > 0) {
    const uint64_t since = last_answer_ > last_send_ ? last_answer_ : last_send_;
    if (now_ms - since > (measuring_ ? kMeasureAnswerMs : kAnswerMs)) {
      counters_.timeouts += static_cast<uint32_t>(outstanding_);
      outstanding_ = 0;
      if (!measuring_ && ++silent_rounds_ >= kSilentRounds) {
        log(false, "the cluster does not answer: waiting %u s", static_cast<unsigned>(kSilentMs / 1000));
        reset(kSilent, now_ms);
        wait_until_ = now_ms + kSilentMs;
        return;
      }
    }
  }
  pump(now_ms);
  if (count_ || outstanding_) return;

  if (state_ == kMeasuring) {
    decide(now_ms);
    return;
  }
  if (state_ != kIdle && state_ != kShowing) return;
  if (remeasure_ || now_ms - measured_at_ > kRemeasureMs) {
    remeasure_ = false;
    measured_at_ = now_ms;
    hud::Cmd cmd;
    hud::get_size(&cmd, handles_.a);
    push(cmd);
    return;
  }
  if (!want_[0]) {
    if (panel_) blank();
    state_ = kIdle;
    return;
  }
  state_ = kShowing;
  if (!panel_)
    queue_show();
  else if (strcmp(want_, sent_text_) != 0)
    queue_text();
}

}  // namespace cluster
