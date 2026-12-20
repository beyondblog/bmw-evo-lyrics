// SPDX-License-Identifier: MPL-2.0
/* A line of text on the instrument cluster: what to send to the cluster's
 * drawing terminal (hudterm.hpp), and when. As Compass does, it finds the
 * terminal's layout by asking for its picture buffers' sizes, shows the
 * navigation panel, keeps a small window of unanswered calls and stays
 * silent while another client (the car's own navigation) draws there. It
 * writes only the panel's texts: the top line (the street's field) gets the
 * text, the two short fields stay empty, the picture buffers are cleared.
 * It knows nothing of sockets: calls leave through a Port, answers come in
 * through on_message(). Host-tested with a stand-in cluster. */
#ifndef LYRICS_CLUSTER_HPP
#define LYRICS_CLUSTER_HPP

#include <stddef.h>
#include <stdint.h>

#include "hudterm.hpp"

namespace cluster {

/* Where calls to the terminal (FBlock 0x82 instance 00) leave. */
class Port {
 public:
  /* False when the call could not be handed over. */
  virtual bool send(const hud::Cmd& cmd) = 0;

 protected:
  ~Port() {}
};

enum Layout {
  kLayoutAuto = 0,
  kLayoutClassic = 1, /* panel 1, texts 2-4, picture buffers 5 and 6 */
  kLayoutPlane = 2    /* panel 0x17, texts 0x1A-0x1C, buffers 0x1F and 0x20 */
};

/* Which of the panel's three texts carries the text. */
enum Field { kFieldTop = 0, kFieldMiddle = 1, kFieldSmall = 2 };

struct Config {
  bool enabled;
  Layout layout;
  bool scan;   /* ask every handle's size once, for the log */
  Field field; /* where the text goes */
  Config() : enabled(true), layout(kLayoutAuto), scan(true), field(kFieldTop) {}
};

enum State {
  kOff,        /* switched off in the settings */
  kNoLink,     /* MOST is not up */
  kNoTerminal, /* no cluster hosts the terminal */
  kMeasuring,  /* asking the picture buffers' sizes */
  kNoLayout,   /* no size came back: nothing is drawn */
  kYielding,   /* another client draws: silent */
  kSilent,     /* the cluster stopped answering: waiting */
  kIdle,       /* nothing to show: the panel is the navigation's */
  kShowing     /* the text is shown */
};

const char* state_name(State state);

/* A message seen on MOST, as the bridge gives it. */
struct Message {
  uint16_t src, dst;
  uint8_t fblock, inst, op;
  uint16_t fkt;
  const uint8_t* data;
  size_t len;
};

struct Counters {
  uint32_t sent, answered, refused, timeouts, failed, texts, yields;
};

typedef void (*LogFn)(void* context, bool debug, const char* line);

class Engine {
 public:
  Engine();
  void init(Port* port, LogFn log, void* context);
  void set_config(const Config& config, uint64_t now_ms);

  /* The MOST link and this client's address (0 when down). */
  void on_link(bool up, uint16_t self, uint64_t now_ms);
  /* The ring node that hosts the terminal, 0 when none. */
  void on_terminal(uint16_t host, uint64_t now_ms);
  void on_message(const Message& message, uint64_t now_ms);
  /* A call the bridge did not send. */
  void on_send_failed(uint64_t now_ms);

  /* The text to show, UTF-8; "" takes the panel off the cluster. At most
   * hud::kMaxTextUnits UTF-16 units reach it (the caller cuts it). */
  void set_text(const char* utf8);
  const char* text() const { return want_; }
  /* The text the cluster last accepted. */
  const char* shown() const { return shown_text_; }
  /* False once the cluster refused a UTF-16 text: from then on only ASCII
   * texts are sent, others as "?". */
  bool utf16_ok() const { return utf16_ok_; }

  /* Sends what is due. Call every 20 ms or so. */
  void tick(uint64_t now_ms);
  /* Takes the panel off the cluster, at once (the application ends). */
  void blank();

  State state() const { return state_; }
  const Counters& counters() const { return counters_; }
  uint16_t terminal() const { return host_; }
  Layout layout() const { return layout_; }
  uint16_t buffer_width() const { return width_; }
  uint16_t buffer_height() const { return height_; }
  /* The sizes the cluster reported, as "01:326x326 05-08:126x126" (hex
   * handles; a run of equal sizes as a range). */
  void sizes_text(char* out, size_t size) const;

 private:
  struct Handles {
    uint16_t frame, street, distance, unit, a, b;
  };
  enum { kQueue = 96, kWindow = 6, kScanFirst = 1, kScanLast = 0x40, kRecent = 16, kText = 200 };

  void log(bool debug, const char* fmt, ...)
#if defined(__GNUC__)
      __attribute__((format(printf, 3, 4)))
#endif
      ;
  void reset(State state, uint64_t now_ms);
  bool push(const hud::Cmd& cmd);
  void pump(uint64_t now_ms);
  void measure(uint64_t now_ms);
  void decide(uint64_t now_ms);
  void queue_show();
  void queue_text();
  void text_call(uint16_t handle, const char* value);
  uint16_t field_handle() const;
  bool ours(const Message& message, uint64_t now_ms) const;
  void remember(const hud::Cmd& cmd, uint64_t now_ms);

  Port* port_;
  LogFn log_;
  void* log_context_;
  Config config_;
  State state_;
  Counters counters_;

  bool up_;
  uint16_t self_, host_;

  hud::Cmd queue_[kQueue];
  hud::Cmd recent_[kRecent]; /* the last calls sent, to know them when the bridge shows them again */
  uint64_t recent_at_[kRecent];
  size_t recent_next_;
  size_t head_, count_;
  int outstanding_;
  uint64_t last_send_, last_answer_, wait_until_, yield_until_, measured_at_;
  unsigned silent_rounds_;

  uint16_t sizes_w_[kScanLast + 1], sizes_h_[kScanLast + 1];
  bool measuring_, scanned_, remeasure_, laid_out_;
  unsigned measure_tries_;

  Layout layout_;
  Handles handles_;
  uint16_t width_, height_;

  bool panel_, utf16_ok_;
  char want_[kText], sent_text_[kText], shown_text_[kText];
};

}  // namespace cluster

#endif
