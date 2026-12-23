// SPDX-License-Identifier: MPL-2.0
/* Lyrics: the song's title as iDrive gets it, on the instrument cluster.
 *
 * With a phone app's "car lyrics" on (NetEase Cloud Music, QQ Music, Kugou...),
 * the phone sends the current line of the lyrics as the song's title, and
 * iDrive shows it where the title goes. This application finds that title on
 * the head unit (src/sources.hpp: MOST and iDrive's car data, watched at
 * once) and writes it on the cluster, in the
 * navigation's panel (src/cluster.hpp), as Compass draws there. The cluster
 * draws the text with its own characters (a character it lacks shows as
 * '?'); the package's fonts are the screen's.
 *
 * The package's background service does the work, so the text stays while
 * iDrive shows something else and comes with the car (NBT Manager: Start
 * with the car on). The application's screen is a music page (src/player.hpp):
 * the lyrics as they come, whether the player plays (MOST: src/control.hpp)
 * and a waveform, from the service's report. Under a manager without
 * services the screen process works itself, while it is open. */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "candidates.hpp"
#include "control.hpp"
#include "cluster.hpp"
#include "lyrics.hpp"
#include "most_port.hpp"
#include "nbt/app/clock.hpp"
#include "nbt/app/lifecycle.hpp"
#include "nbt/app/log.hpp"
#include "nbt/ui/kit_text.hpp"
#include "nbt/ui/surface.hpp"
#include "nbt/ui/text.hpp"
#include "nbt/ui/window.hpp"
#include "player.hpp"
#include "probe.hpp"
#include "report.hpp"
#include "sources.hpp"
#include "text.hpp"

/* src/fonts (make text): the Chinese and Japanese characters of text/ and
 * tools/lyrics_chars.txt, on the kit's Latin fonts. A song's title is
 * Chinese whatever the language shown, so every language draws with the
 * Chinese faces (which fall back to the Latin ones of the same size, on the
 * same line) and Japanese with its own; the set is constant data only. */
extern "C" {
extern const lv_font_t lyrics_fonts_sc_14, lyrics_fonts_sc_18, lyrics_fonts_sc_24, lyrics_fonts_sc_28,
    lyrics_fonts_sc_36, lyrics_fonts_sc_48;
extern const lv_font_t lyrics_fonts_jp_14, lyrics_fonts_jp_18, lyrics_fonts_jp_24, lyrics_fonts_jp_28,
    lyrics_fonts_jp_36, lyrics_fonts_jp_48;
extern const lv_font_t nbt_ui_fonts_code_96;
}

namespace {

const nbt_ui_font_set kFonts = {
    {
        {&lyrics_fonts_sc_14, &lyrics_fonts_sc_18, &lyrics_fonts_sc_24, &lyrics_fonts_sc_28, &lyrics_fonts_sc_36,
         &lyrics_fonts_sc_48},
        {&lyrics_fonts_sc_14, &lyrics_fonts_sc_18, &lyrics_fonts_sc_24, &lyrics_fonts_sc_28, &lyrics_fonts_sc_36,
         &lyrics_fonts_sc_48},
        {&lyrics_fonts_jp_14, &lyrics_fonts_jp_18, &lyrics_fonts_jp_24, &lyrics_fonts_jp_28, &lyrics_fonts_jp_36,
         &lyrics_fonts_jp_48},
    },
    {&lv_font_montserrat_48, &nbt_ui_fonts_code_96},
};

}  // namespace

namespace {

const size_t kReportMax = 32768;

void engine_log(void*, bool debug, const char* line) {
  if (debug)
    nbt::app::log_debug("cluster: %s", line);
  else
    nbt::app::log_info("cluster: %s", line);
}

void path_in(const nbt::app::Lifecycle& lifecycle, const char* name, char* out, size_t size) {
  const char* dir = lifecycle.data_dir();
  snprintf(out, size, "%s/%s", *dir ? dir : ".", name);
}

/* Up to size-1 bytes; false when absent or empty. */
bool read_file(const char* path, char* text, size_t size) {
  const int fd = open(path, O_RDONLY);
  if (fd < 0) return false;
  size_t at = 0;
  for (;;) {
    const ssize_t got = read(fd, text + at, size - 1 - at);
    if (got <= 0) break;
    at += static_cast<size_t>(got);
    if (at >= size - 1) break;
  }
  close(fd);
  text[at] = 0;
  return at > 0;
}

/* Where the service's report is: in memory on the head unit (its disk is
 * slow and wears), in the data folder elsewhere and as the fallback. */
void report_path(const nbt::app::Lifecycle& lifecycle, bool memory, char* out, size_t size) {
#ifdef __QNXNTO__
  if (memory) {
    snprintf(out, size, "/dev/shmem/nbt-lyrics-report");
    return;
  }
#else
  (void)memory;
#endif
  path_in(lifecycle, "report", out, size);
}

/* The screen's buttons for the service: "<stamp> <kind>", the stamp the
 * screen's clock (ms), in memory on the head unit. */
void command_path(const nbt::app::Lifecycle& lifecycle, char* out, size_t size) {
#ifdef __QNXNTO__
  (void)lifecycle;
  snprintf(out, size, "/dev/shmem/nbt-lyrics-command");
#else
  path_in(lifecycle, "command", out, size);
#endif
}

/* A small file written whole: a neighbour, then a rename. */
void write_file(const char* path, const char* text) {
  char next[320];
  snprintf(next, sizeof(next), "%s.next", path);
  const int fd = open(next, O_WRONLY | O_CREAT | O_TRUNC, 0600);
  if (fd < 0) return;
  const size_t size = strlen(text);
  const bool ok = write(fd, text, size) == static_cast<ssize_t>(size);
  close(fd);
  if (ok)
    (void)rename(next, path);
  else
    (void)unlink(next);
}

/* Written in place, in one write: a reader checks its end line. */
bool write_in_place(const char* path, const char* text, size_t size) {
  const int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
  if (fd < 0) return false;
  const bool ok = write(fd, text, size) == static_cast<ssize_t>(size);
  close(fd);
  return ok;
}

/* The service's latest report: in memory, else in the data folder. */
bool read_report(const nbt::app::Lifecycle& lifecycle, uint64_t now_ms, char* text, size_t size, report::Report* r) {
  for (int memory = 1; memory >= 0; --memory) {
    char path[300];
    report_path(lifecycle, memory != 0, path, sizeof(path));
    if (!read_file(path, text, size)) continue;
    if (report::parse(text, now_ms, r)) return true;
  }
  return false;
}

/* A text for a report line: no tabs or line ends. */
void field(char* out, size_t size, const char* text) { lyrics::copy_text(out, size, text); }

/* Every MOST message to the text probe, the title probe (this debug build)
 * and the media controls. */
class Taps : public MostPort::Listener {
 public:
  Taps(sources::MostProbe* probe, probe::Probe* title_probe, control::Controller* control)
      : probe_(probe), title_probe_(title_probe), control_(control) {}
  void on_most(const cluster::Message& m, uint64_t now_ms) {
    probe_->on_most(m, now_ms);
    title_probe_->most(m.fblock, m.inst, m.fkt, m.op, m.data, m.len, now_ms);
    control_->on_most(m.src, m.dst, m.fblock, m.inst, m.fkt, m.op, m.data, m.len, now_ms);
  }
  void on_registry(const uint16_t* keys, const uint16_t* addresses, size_t count, uint64_t now_ms) {
    probe_->on_registry(keys, addresses, count, now_ms);
  }

 private:
  sources::MostProbe* probe_;
  probe::Probe* title_probe_;
  control::Controller* control_;
};

/* The title probe's lines: the application's log (info). */
void probe_line(void*, const char* line) { nbt::app::log_info("%s", line); }

/* The work: the MOST channel, the cluster, the sources. */
class Lyrics {
 public:
  Lyrics()
      : lifecycle_(NULL), have_most_(false), demo_(false), memory_(true), blank_when_empty_(true), max_cells_(18),
        filter_(cand::kAll), shown_index_(-1), fresh_(true), demo_at_(0),
        demo_line_(0), reported_at_(0), command_at_(0), command_stamp_(0), taps_(&probe_, &title_probe_, &control_) {
    value_[0] = piece_[0] = previous_[0] = published_[0] = 0;
    published_song_ = published_presses_ = published_result_ = 0;
    motion_.pages = false;
    motion_.step_ms = 400;
    motion_.hold_start_ms = 1200;
    motion_.page_ms = 3000;
  }

  void start(nbt::app::Lifecycle* lifecycle, uint64_t now_ms) {
    lifecycle_ = lifecycle;
    notes_.begin(now_ms);
    engine_.init(&port_, &engine_log, NULL);
    have_most_ = port_.open();
    probe_.init(&table_, &notes_, &port_);
    title_probe_.init(&probe_line, NULL);
    cds_.init(&table_, &notes_, &title_probe_);
    control_.init(&send_command, &control_note, this);
    char path[300], text[512];
    path_in(*lifecycle, "controls", path, sizeof(path));
    if (read_file(path, text, sizeof(text))) {
      control_.load(text);
      for (char* p = text; *p; ++p)
        if (*p == '\n') *p = ';';
      notes_.add(now_ms, "controls kept: %s", text);
    }
    /* A press the screen made before this start is old. */
    command_path(*lifecycle, path, sizeof(path));
    (void)unlink(path);
    notes_.add(now_ms, "started: MOST %s, car data %s, caps %s", have_most_ ? "granted" : "NOT granted",
               cds_.on() ? "granted" : "not granted", lifecycle->bridge_caps());
    if (!have_most_) notes_.add(now_ms, "without the MOST channel nothing reaches the cluster");
    apply_settings(now_ms);
    /* 0.2's screen let the driver pin a source: that choice is gone. */
    char choice[300];
    path_in(*lifecycle, "choice", choice, sizeof(choice));
    if (unlink(choice) == 0) notes_.add(now_ms, "the source pinned by 0.2 is forgotten: automatic");
  }

  void apply_settings(uint64_t now_ms) {
    const nbt::app::Settings& s = lifecycle_->settings();
    nbt::app::log_set_debug(!strcmp(s.get("debug_log", "off"), "on"));
    cluster::Config config;
    config.enabled = strcmp(s.get("cluster", "on"), "off") != 0;
    const char* layout = s.get("layout", "auto");
    config.layout = !strcmp(layout, "classic") ? cluster::kLayoutClassic
                                               : !strcmp(layout, "plane") ? cluster::kLayoutPlane : cluster::kLayoutAuto;
    config.scan = !strcmp(s.get("scan", "off"), "on");
    const char* fieldname = s.get("field", "top");
    config.field = !strcmp(fieldname, "middle") ? cluster::kFieldMiddle
                                                : !strcmp(fieldname, "small") ? cluster::kFieldSmall : cluster::kFieldTop;
    /* "pps" (0.3.5 and before, which read PPS) and anything else: auto. */
    const char* stored = s.get("source", "auto");
    const char* source = !strcmp(stored, "most") ? "most" : !strcmp(stored, "cds") ? "cds" : "auto";
    filter_ = !strcmp(source, "most") ? cand::kOnlyMost : !strcmp(source, "cds") ? cand::kOnlyCds : cand::kAll;
    /* The field's width in Chinese characters (two cells each), at most the
     * terminal's 24 units; how a longer line moves. */
    const int width = atoi(s.get("width", "9"));
    max_cells_ = static_cast<size_t>(width >= 4 && width <= 12 ? width : 9) * 2;
    const char* longlines = s.get("long", "scroll");
    motion_.pages = !strcmp(longlines, "pages");
    motion_.step_ms = !strcmp(longlines, "fast") ? 250 : !strcmp(longlines, "slow") ? 600 : 400;
    blank_when_empty_ = strcmp(s.get("empty", "blank"), "keep") != 0;
    probe_.set_query(strcmp(s.get("most_query", "on"), "off") != 0);
    demo_ = !strcmp(s.get("demo", "off"), "on");
    /* The debug build's title probe: on unless set off. */
    const bool title_probe = strcmp(s.get("probe", "on"), "off") != 0;
    title_probe_.set_on(title_probe);
    engine_.set_config(config, now_ms);
    fresh_ = true; /* the line set again */
    nbt::app::log_info("settings: cluster %s, layout %s, field %s, source %s%s, %u characters wide, long lines %s, empty %s, MOST questions %s, demo %s, title probe %s",
                       config.enabled ? "on" : "off", layout, fieldname, source,
                       strcmp(stored, source) ? " (stored: no longer a choice)" : "", static_cast<unsigned>(max_cells_ / 2),
                       longlines, blank_when_empty_ ? "blank" : "keep", s.get("most_query", "on"), demo_ ? "on" : "off",
                       title_probe ? "on" : "off");
  }

  int fd() const { return port_.fd(); }

  void step(uint64_t now_ms) {
    port_.pump(&engine_, &taps_, now_ms);
    probe_.tick(now_ms);
    title_probe_.tick(now_ms);
    follow_controls(now_ms);
    cds_.tick(now_ms);
    /* The demo: lines that fit, and one that scrolls through once. */
    static const char* const kDemo[] = {"演示：第一句歌词", "Demo: a short line", "第三句比较长，看看仪表上的文字向左滚动",
                                        "♪ 间奏 ♪"};
    static const uint32_t kDemoMs[] = {4000, 4000, 7000, 3000};
    if (demo_ && (!demo_at_ || now_ms - demo_at_ >= kDemoMs[(demo_line_ + 3) % 4])) {
      demo_at_ = now_ms;
      (void)table_.update(cand::kDemo, "demo lyrics", kDemo[demo_line_ % 4], now_ms);
      ++demo_line_;
    } else if (!demo_ && table_.find("demo lyrics") >= 0) {
      (void)table_.update(cand::kDemo, "demo lyrics", "", now_ms);
    }
    show(now_ms);
    engine_.tick(now_ms);
  }

  /* The chosen text on the cluster: all of it when it fits the field, else
   * moving to the left a character at a time (or in pages). */
  void show(uint64_t now_ms) {
    const int i = table_.choose("", filter_, now_ms);
    const char* value = i >= 0 ? table_.at(static_cast<size_t>(i)).value : "";
    title_probe_.showing(i >= 0 ? table_.at(static_cast<size_t>(i)).key : "", now_ms);
    if (i != shown_index_) {
      shown_index_ = i;
      if (i >= 0)
        notes_.add(now_ms, "showing source %s (automatic)", table_.at(static_cast<size_t>(i)).key);
    }
    if (!value[0] && !blank_when_empty_ && value_[0]) return; /* the last text stays */
    if (fresh_ || strcmp(value, value_) != 0) {
      fresh_ = false;
      if (value_[0] && strcmp(value, value_) != 0) lyrics::copy_text(previous_, sizeof(previous_), value_);
      lyrics::copy_text(value_, sizeof(value_), value);
      scroller_.set(value_, max_cells_, motion_, now_ms);
      /* Its size in the log; the text itself in the debug log. */
      if (value_[0]) {
        const unsigned cells = static_cast<unsigned>(lyrics::cells(scroller_.text()));
        const char* how = !scroller_.moves() ? "fits:" : motion_.pages ? "pages:" : "scrolls:";
        const unsigned steps = static_cast<unsigned>(scroller_.steps());
        nbt::app::log_info("cluster text: %u cells, %s %u steps", cells, how, steps);
        nbt::app::log_debug("cluster text: '%s' (%u cells, %s %u steps)", value_, cells, how, steps);
      }
    }
    const lyrics::Piece part = scroller_.at(now_ms);
    lyrics::copy_text(piece_, sizeof(piece_), scroller_.text() + part.at, part.len);
    engine_.set_text(piece_);
  }

  void stop() { engine_.blank(); }

  /* A button pressed (on the screen; in this process when it works itself). */
  void press(control::Kind kind, uint64_t now_ms) { control_.press(kind, now_ms); }

  /* The screen's presses, what they did, what was learned. */
  void follow_controls(uint64_t now_ms) {
    if (!command_at_ || now_ms - command_at_ >= 50) {
      command_at_ = now_ms;
      char path[300], text[64];
      command_path(*lifecycle_, path, sizeof(path));
      if (read_file(path, text, sizeof(text))) {
        char name[16] = "";
        unsigned long long stamp = 0;
        control::Kind kind;
        if (sscanf(text, "%llu %15s", &stamp, name) == 2 && stamp != command_stamp_) {
          command_stamp_ = stamp;
          /* The same clock: a press older than 2 s is not done now. */
          if (!control::kind_from_name(name, &kind))
            notes_.add(now_ms, "button from the screen: '%s'?", name);
          else if (stamp + 2000 < now_ms)
            notes_.add(now_ms, "button from the screen: %s, %llu ms old: not done", name,
                       static_cast<unsigned long long>(now_ms - stamp));
          else
            control_.press(kind, now_ms);
        }
      }
    }
    /* The song as the player tells it on MOST. */
    control_.ask(now_ms);
    const control::State observed = control_.observed(now_ms);
    control_.song(observed, now_ms);
    title_probe_.song(control_.player_instance(), observed.present, observed.playing, observed.song, now_ms);
    if (control_.take_changed()) {
      char path[300], text[512];
      control_.save(text, sizeof(text));
      path_in(*lifecycle_, "controls", path, sizeof(path));
      nbt::app::Lifecycle::Beat beat(*lifecycle_);
      write_file(path, text);
    }
  }

  static bool send_command(void* context, uint8_t fblock, uint8_t inst, const control::Command& c) {
    return static_cast<Lyrics*>(context)->port_.query(fblock, inst, c.fkt, c.op, c.data, c.len);
  }
  static void control_note(void* context, bool debug, const char* line) {
    if (debug)
      nbt::app::log_debug("%s", line);
    else
      static_cast<Lyrics*>(context)->notes_.add(nbt::app::monotonic_ms(), "%s", line);
  }

  /* The player's state for the report: its words and a key that changes
   * with it. */
  static const char* status_of(const control::State& s) { return s.playing ? "Playing" : s.paused ? "Paused" : "-"; }
  static uint32_t key_of(const control::State& s) {
    return s.song * 4u + (s.present ? 1u : 0u) + (s.playing ? 2u : 0u);
  }

  /* The report for the screen: tab-separated lines, "E" at the end. */
  size_t report(char* out, size_t size, uint64_t now_ms) const {
    size_t at = 0;
    char sizes[420];
    engine_.sizes_text(sizes, sizeof(sizes));
    const cluster::Counters& c = engine_.counters();
    at += static_cast<size_t>(snprintf(
        out + at, size - at, "R\t%llu\t%s\t%s\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%d\t%u\t%d\t%s\n",
        static_cast<unsigned long long>(now_ms), have_most_ ? cluster::state_name(engine_.state()) : "no MOST channel",
        engine_.layout() == cluster::kLayoutPlane ? "plane" : engine_.layout() == cluster::kLayoutClassic ? "classic" : "-",
        engine_.terminal(), c.sent, c.answered, c.refused, c.timeouts, c.yields, c.texts, engine_.utf16_ok() ? 1 : 0,
        probe_.messages(), cds_.on() ? 1 : 0, sizes));
    char key[cand::kKey], value[cand::kValue], piece[cand::kValue], previous[cand::kValue];
    field(key, sizeof(key), shown_index_ >= 0 ? table_.at(static_cast<size_t>(shown_index_)).key : "");
    field(value, sizeof(value), value_);
    field(piece, sizeof(piece), engine_.state() == cluster::kShowing ? piece_ : "");
    field(previous, sizeof(previous), previous_);
    at += static_cast<size_t>(snprintf(out + at, size - at, "S\t%s\t%s\t%s\t%s\t%s\n", key, "auto",
                                       piece, value, previous));
    /* The player, for the screen's music page (no name, artist, position
     * or artwork: MOST does not tell them here). */
    const control::State st = control_.observed(now_ms);
    at += static_cast<size_t>(snprintf(out + at, size - at, "M\t%d\t%s\t%08x\n", st.present ? 1 : 0, status_of(st),
                                       st.song));
    at += static_cast<size_t>(snprintf(out + at, size - at, "K\t%u\t%s\t%s\t%d\n", control_.presses(),
                                       control::kind_name(control_.last_kind()),
                                       control::result_name(control_.last_result()), control_.has_player() ? 1 : 0));
    at += static_cast<size_t>(snprintf(out + at, size - at, "E\n"));
    return at < size ? at : size - 1;
  }

  /* The service's report for the screen, once a second (in the data folder:
   * every 5 s, with the heartbeat kept up). */
  void publish(uint64_t now_ms) {
    /* At once (but not more than about 7 times a second) when the line, the
     * player's state or a press changed: the screen follows the lyrics. */
    const uint32_t player = key_of(control_.observed(now_ms));
    const bool news = strcmp(published_, value_) != 0 || published_song_ != player ||
                      published_presses_ != control_.presses() ||
                      published_result_ != static_cast<uint32_t>(control_.last_result());
    const uint64_t every = news ? 150u : memory_ ? 1000u : 5000u;
    if (reported_at_ && now_ms - reported_at_ < every) return;
    reported_at_ = now_ms;
    lyrics::copy_text(published_, sizeof(published_), value_);
    published_song_ = player;
    published_presses_ = control_.presses();
    published_result_ = static_cast<uint32_t>(control_.last_result());
    static char text[kReportMax];
    const size_t size = report(text, sizeof(text), now_ms);
    char path[300];
    if (memory_) {
      report_path(*lifecycle_, true, path, sizeof(path));
      if (write_in_place(path, text, size)) return;
      memory_ = false;
      nbt::app::log_info("the report cannot be kept in memory: in the data folder, every 5 s");
    }
    nbt::app::Lifecycle::Beat beat(*lifecycle_);
    report_path(*lifecycle_, false, path, sizeof(path));
    (void)write_in_place(path, text, size);
  }

  void forget_report() {
    char path[300];
    report_path(*lifecycle_, true, path, sizeof(path));
    (void)unlink(path);
    report_path(*lifecycle_, false, path, sizeof(path));
    (void)unlink(path);
  }

  /* For the status line in NBT Manager's menu (ASCII). */
  void status(char* out, size_t size) const {
    snprintf(out, size, "%s", have_most_ ? cluster::state_name(engine_.state()) : "no MOST channel");
  }

 private:
  nbt::app::Lifecycle* lifecycle_;
  cluster::Engine engine_;
  MostPort port_;
  cand::Table table_;
  sources::Notes notes_;
  sources::MostProbe probe_;
  sources::CdsWatcher cds_;
  probe::Probe title_probe_;
  control::Controller control_;
  bool have_most_, demo_, memory_, blank_when_empty_;
  size_t max_cells_;
  lyrics::Motion motion_;
  lyrics::Scroller scroller_;
  cand::Filter filter_;
  int shown_index_;
  char value_[cand::kValue], piece_[cand::kValue], previous_[cand::kValue];
  char published_[cand::kValue];
  uint32_t published_song_;
  bool fresh_;
  uint64_t demo_at_;
  unsigned demo_line_;
  uint64_t reported_at_, command_at_;
  unsigned long long command_stamp_;
  uint32_t published_presses_, published_result_;
  Taps taps_;
};

/* The language shown: the setting's, or with "auto" NBT Manager's (iDrive's
 * when the manager's is Automatic). True when it changed. */
bool apply_language(const nbt::app::Lifecycle& lifecycle) {
  const char* chosen = lifecycle.settings().get("language", "auto");
  const bool automatic = !*chosen || !strcmp(chosen, "auto");
  const char* code = automatic ? lifecycle.language() : chosen;
  const nbt::ui::Language language = nbt::ui::language_from_code(code);
  if (language == nbt::ui::language()) return false;
  nbt::ui::set_language(language);
  nbt::app::log_info("language: %s (%s)", nbt::ui::language_code(language), automatic ? "iDrive's" : "the setting");
  return true;
}

/* The background service: no screen, no input. */
int run_service(nbt::app::Lifecycle& lifecycle) {
  Lyrics& app = *new Lyrics; /* large (its tables and queue): not on the stack */
  app.start(&lifecycle, nbt::app::monotonic_ms());
  nbt::app::log_info("ready, service, caps %s", lifecycle.bridge_caps());
  if (!lifecycle.send_ready()) return 1;
  while (!lifecycle.stopping()) {
    const uint64_t now = nbt::app::monotonic_ms();
    app.step(now);
    bool changed = false;
    lifecycle.tick(now, NULL, &changed);
    if (changed) app.apply_settings(now);
    app.publish(now);
    struct pollfd p;
    p.fd = app.fd();
    p.events = POLLIN;
    p.revents = 0;
    if (p.fd >= 0)
      (void)poll(&p, 1, 20);
    else
      usleep(50000);
  }
  app.stop();
  app.forget_report();
  lifecycle.close_fds();
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  /* 1. The bridge: NBT Manager's descriptors, the launch mode, the settings. */
  nbt::app::log_init("lyrics");
  nbt::app::Lifecycle lifecycle;
  const int started = lifecycle.init(argc, argv);
  if (started != 0) return started;
  nbt::app::log_install_crash_handlers();
  nbt::app::log_set_debug(!strcmp(lifecycle.settings().get("debug_log", "off"), "on"));

  if (lifecycle.is_service()) return run_service(lifecycle);

  /* 2. The screen: the window on a user launch; a health check draws off
   * screen. */
  nbt::ui::Window window;
  const nbt::ui::WindowConfig look = {"Lyrics", 0, 0, false, &kFonts, 0};
  if (!window.open(lifecycle, look)) return 1;

  /* Without a service (an older manager) this process does the work while
   * it is open. */
  const bool own = lifecycle.is_user_mode() && !lifecycle.has_cap("service");
  Lyrics& app = *new Lyrics;
  if (own) app.start(&lifecycle, nbt::app::monotonic_ms());

  nbt::app::log_info("ready, %dx%d, caps %s%s", window.width(), window.height(), lifecycle.bridge_caps(),
                     own ? ", working from the screen process" : "");
  if (!lifecycle.send_ready()) return 1;

  (void)apply_language(lifecycle);

  /* The music page: LVGL objects of our own, changed in place. */
  player::Player& music_page = *new player::Player;
  music_page.load_fonts(getenv("NBT_ASSETS_DIR"));
  nbt::ui::Surface surface;
  nbt::ui::Page page; /* empty: BACK held still closes */
  report::Report& latest = *new report::Report;
  report::Report& fresh = *new report::Report;
  static char text[kReportMax];
  memset(&latest, 0, sizeof(latest));
  uint64_t read_at = 0, latest_at = 0, started_at = nbt::app::monotonic_ms();
  char status[64] = "Waiting";
  char last_line[report::kText] = "";
  bool have = false, rebuild = false;
  unsigned next_ms = 100;
  while (!lifecycle.stopping()) {
    const uint64_t now = nbt::app::monotonic_ms();
    window.poll(now);
    for (nbt::ui::NavEvent event; window.next(now, &event);) {
      /* BACK leaves (tapped or held); the rest goes to the buttons. */
      if (event.key == nbt::ui::kNavBack || event.key == nbt::ui::kNavQuit) {
        nbt::app::log_info("BACK: closing");
        lifecycle.request_stop();
        continue;
      }
      control::Kind kind;
      if (music_page.input(event, have ? &latest : NULL, now, &kind)) {
        nbt::app::log_info("button: %s", control::kind_name(kind));
        if (own) {
          app.press(kind, now);
        } else {
          char path[300], text[48];
          command_path(lifecycle, path, sizeof(path));
          const int n = snprintf(text, sizeof(text), "%llu %s\n", static_cast<unsigned long long>(now),
                                 control::kind_name(kind));
          /* In place: /dev/shmem renames nothing (0.3.1 and 0.3.2's presses
           * never reached the service on a car). */
          if (!write_in_place(path, text, static_cast<size_t>(n)))
            nbt::app::log_info("button: cannot hand it to the service: %s: %s", path, strerror(errno));
        }
        read_at = 0; /* the report at once */
      }
    }
    if (own) app.step(now);

    /* The report: often, the lyrics change by the second. A report read
     * while it is written is incomplete: the last one stays a few seconds. */
    if (!read_at || now - read_at >= 150) {
      read_at = now;
      bool got = false;
      if (own) {
        app.report(text, sizeof(text), now);
        got = report::parse(text, now, &fresh);
      } else if (lifecycle.is_user_mode()) {
        got = read_report(lifecycle, now, text, sizeof(text), &fresh);
      }
      if (got) {
        if (!latest_at) nbt::app::log_info("report read: cluster %s, song %s", fresh.state, fresh.present ? "yes" : "no");
        if (strcmp(fresh.line, last_line) != 0) {
          snprintf(last_line, sizeof(last_line), "%s", fresh.line);
          nbt::app::log_debug("screen line: '%s'", fresh.line);
        }
        memcpy(&latest, &fresh, sizeof(latest));
        latest_at = now;
      }
      have = latest_at && now - latest_at < 4000;
      snprintf(status, sizeof(status), "%s", have ? latest.state : "Waiting");
    }

    bool changed = false;
    lifecycle.tick(now, status, &changed);
    if (changed && own) app.apply_settings(now);
    if (changed) {
      nbt::app::log_set_debug(!strcmp(lifecycle.settings().get("debug_log", "off"), "on"));
      if (apply_language(lifecycle)) rebuild = true;
    }
    (void)lifecycle.consume_show_requested();

    bool rebound = false;
    if (surface.bind(window.frame(), false, &rebound)) {
      if (rebound || rebuild || !music_page.built()) music_page.build(surface.screen(), window.width(), window.height());
      rebuild = false;
      next_ms = music_page.update(have ? &latest : NULL, !have && now - started_at > 12000, now);
      window.show(surface);
    }
    window.wait(own && next_ms > 20 ? 20 : next_ms);
  }

  if (own) app.stop();
  window.close();
  lifecycle.close_fds();
  return 0;
}
