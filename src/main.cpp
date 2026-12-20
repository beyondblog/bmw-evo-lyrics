// SPDX-License-Identifier: MPL-2.0
/* Lyrics: the song's title as iDrive gets it, on the instrument cluster.
 *
 * With a phone app's "car lyrics" on (NetEase Cloud Music, QQ Music, Kugou...),
 * the phone sends the current line of the lyrics as the song's title, and
 * iDrive shows it where the title goes. This application finds that title on
 * the head unit (src/sources.hpp: MOST, PPS, iDrive's car data, all watched
 * at once and logged in full) and writes it on the cluster, in the
 * navigation's panel (src/cluster.hpp), as Compass draws there.
 *
 * The package's background service does the work, so the text stays while
 * iDrive shows something else and comes with the car (NBT Manager: Start
 * with the car on). The application's screen shows what the service sees:
 * the cluster's state, every text found (to choose the one shown) and the
 * events. Under a manager without services the screen process works itself,
 * while it is open. */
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
#include "cluster.hpp"
#include "lyrics.hpp"
#include "most_port.hpp"
#include "nbt/app/clock.hpp"
#include "nbt/app/lifecycle.hpp"
#include "nbt/app/log.hpp"
#include "nbt/ui/kit_text.hpp"
#include "nbt/ui/window.hpp"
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
const size_t kReportCandidates = 40;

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

/* Written in place, in one write: a reader checks its end line. */
bool write_in_place(const char* path, const char* text, size_t size) {
  const int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
  if (fd < 0) return false;
  const bool ok = write(fd, text, size) == static_cast<ssize_t>(size);
  close(fd);
  return ok;
}

/* A text for a report line: no tabs or line ends. */
void field(char* out, size_t size, const char* text) { lyrics::copy_text(out, size, text); }

const char* source_tag(uint8_t source) {
  switch (source) {
    case cand::kMost: return "MOST";
    case cand::kPps: return "PPS";
    case cand::kCds: return "CDS";
    case cand::kDemo: return "DEMO";
  }
  return "?";
}

/* The work: the MOST channel, the cluster, the sources. */
class Lyrics {
 public:
  Lyrics()
      : lifecycle_(NULL), have_most_(false), demo_(false), memory_(true), blank_when_empty_(true), max_cells_(18),
        filter_(cand::kAll), shown_index_(-1), fresh_(true), demo_at_(0),
        demo_line_(0), reported_at_(0), choice_at_(0) {
    chosen_[0] = value_[0] = piece_[0] = 0;
    motion_.pages = false;
    motion_.step_ms = 400;
    motion_.hold_start_ms = 1200;
    motion_.hold_end_ms = 1500;
    motion_.page_ms = 3000;
  }

  void start(nbt::app::Lifecycle* lifecycle, uint64_t now_ms) {
    lifecycle_ = lifecycle;
    notes_.begin(now_ms);
    engine_.init(&port_, &engine_log, NULL);
    have_most_ = port_.open();
    probe_.init(&table_, &notes_, &port_);
    const char* roots = getenv("LYRICS_PPS_ROOTS");
    pps_.init(&table_, &notes_, roots && *roots ? roots : "/pps:/var/pps");
    cds_.init(&table_, &notes_);
    notes_.add(now_ms, "started: MOST %s, car data %s, caps %s", have_most_ ? "granted" : "NOT granted",
               cds_.on() ? "granted" : "not granted", lifecycle->bridge_caps());
    if (!have_most_) notes_.add(now_ms, "without the MOST channel nothing reaches the cluster");
    apply_settings(now_ms);
    read_choice(now_ms, true);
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
    const char* source = s.get("source", "auto");
    filter_ = !strcmp(source, "most") ? cand::kOnlyMost
                                      : !strcmp(source, "pps") ? cand::kOnlyPps
                                                               : !strcmp(source, "cds") ? cand::kOnlyCds : cand::kAll;
    /* The field's width in Chinese characters (two cells each), at most the
     * terminal's 24 units; how a longer line moves. */
    const int width = atoi(s.get("width", "9"));
    max_cells_ = static_cast<size_t>(width >= 4 && width <= 12 ? width : 9) * 2;
    const char* longlines = s.get("long", "scroll");
    motion_.pages = !strcmp(longlines, "pages");
    motion_.step_ms = !strcmp(longlines, "fast") ? 250 : !strcmp(longlines, "slow") ? 600 : 400;
    blank_when_empty_ = strcmp(s.get("empty", "blank"), "keep") != 0;
    probe_.set_query(strcmp(s.get("most_query", "on"), "off") != 0);
    pps_.set_enabled(strcmp(s.get("pps", "on"), "off") != 0);
    demo_ = !strcmp(s.get("demo", "off"), "on");
    engine_.set_config(config, now_ms);
    fresh_ = true; /* the line set again */
    nbt::app::log_info("settings: cluster %s, layout %s, field %s, source %s, %u characters wide, long lines %s, empty %s, MOST questions %s, PPS %s, demo %s",
                       config.enabled ? "on" : "off", layout, fieldname, source, static_cast<unsigned>(max_cells_ / 2),
                       longlines, blank_when_empty_ ? "blank" : "keep",
                       s.get("most_query", "on"), s.get("pps", "on"), demo_ ? "on" : "off");
  }

  int fd() const { return port_.fd(); }

  /* The driver's choice, from the screen (a file in the data folder): a
   * candidate's key, or empty for the automatic choice. */
  void read_choice(uint64_t now_ms, bool force) {
    if (!force && now_ms - choice_at_ < 1000) return;
    choice_at_ = now_ms;
    char path[300], text[cand::kKey + 4];
    path_in(*lifecycle_, "choice", path, sizeof(path));
    if (!read_file(path, text, sizeof(text))) text[0] = 0;
    char* nl = strchr(text, '\n');
    if (nl) *nl = 0;
    if (strcmp(text, chosen_) != 0) {
      lyrics::copy_text(chosen_, sizeof(chosen_), text);
      notes_.add(now_ms, "source chosen: %s", chosen_[0] ? chosen_ : "automatic");
    }
  }

  void choose(const char* key, uint64_t now_ms) {
    char path[300];
    path_in(*lifecycle_, "choice", path, sizeof(path));
    char text[cand::kKey + 2];
    snprintf(text, sizeof(text), "%s\n", key);
    nbt::app::Lifecycle::Beat beat(*lifecycle_);
    write_file(path, text);
    read_choice(now_ms, true);
  }

  void step(uint64_t now_ms) {
    port_.pump(&engine_, &probe_, now_ms);
    probe_.tick(now_ms);
    pps_.tick(now_ms);
    cds_.tick(now_ms);
    read_choice(now_ms, false);
    /* The demo: lines that fit, and one that scrolls through once. */
    static const char* const kDemo[] = {"演示：第一句歌词", "Demo: a short line", "第三句比较长，看看仪表上的文字向左滚动",
                                        "♪ 间奏 ♪"};
    static const uint32_t kDemoMs[] = {4000, 4000, 9000, 3000};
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
    const int i = table_.choose(chosen_, filter_, now_ms);
    const char* value = i >= 0 ? table_.at(static_cast<size_t>(i)).value : "";
    if (i != shown_index_) {
      shown_index_ = i;
      if (i >= 0)
        notes_.add(now_ms, "showing source %s%s", table_.at(static_cast<size_t>(i)).key, chosen_[0] ? "" : " (automatic)");
    }
    if (!value[0] && !blank_when_empty_ && value_[0]) return; /* the last text stays */
    if (fresh_ || strcmp(value, value_) != 0) {
      fresh_ = false;
      lyrics::copy_text(value_, sizeof(value_), value);
      scroller_.set(value_, max_cells_, motion_, now_ms);
      if (value_[0])
        nbt::app::log_info("cluster text: '%s' (%u cells, %s %u steps)", value_,
                           static_cast<unsigned>(lyrics::cells(scroller_.text())),
                           !scroller_.moves() ? "fits:" : motion_.pages ? "pages:" : "scrolls:",
                           static_cast<unsigned>(scroller_.steps()));
    }
    const lyrics::Piece part = scroller_.at(now_ms);
    lyrics::copy_text(piece_, sizeof(piece_), scroller_.text() + part.at, part.len);
    engine_.set_text(piece_);
  }

  void stop() { engine_.blank(); }

  /* The report for the screen: tab-separated lines, "E" at the end. */
  size_t report(char* out, size_t size, uint64_t now_ms) const {
    size_t at = 0;
    char sizes[420];
    engine_.sizes_text(sizes, sizeof(sizes));
    const cluster::Counters& c = engine_.counters();
    at += static_cast<size_t>(snprintf(
        out + at, size - at, "R\t%llu\t%s\t%s\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%d\t%u\t%u\t%d\t%s\n",
        static_cast<unsigned long long>(now_ms), have_most_ ? cluster::state_name(engine_.state()) : "no MOST channel",
        engine_.layout() == cluster::kLayoutPlane ? "plane" : engine_.layout() == cluster::kLayoutClassic ? "classic" : "-",
        engine_.terminal(), c.sent, c.answered, c.refused, c.timeouts, c.yields, c.texts, engine_.utf16_ok() ? 1 : 0,
        probe_.messages(), static_cast<unsigned>(pps_.objects()), cds_.on() ? 1 : 0, sizes));
    char key[cand::kKey], value[cand::kValue], piece[cand::kValue];
    field(key, sizeof(key), shown_index_ >= 0 ? table_.at(static_cast<size_t>(shown_index_)).key : "");
    field(value, sizeof(value), value_);
    field(piece, sizeof(piece), engine_.state() == cluster::kShowing ? piece_ : "");
    at += static_cast<size_t>(snprintf(out + at, size - at, "S\t%s\t%s\t%s\t%s\n", key, chosen_[0] ? "chosen" : "auto", piece, value));
    size_t order[kReportCandidates];
    const size_t n = table_.ordered(order, kReportCandidates);
    for (size_t k = 0; k < n && at + 600 < size; ++k) {
      const cand::Candidate& cd = table_.at(order[k]);
      field(key, sizeof(key), cd.key);
      field(value, sizeof(value), cd.value);
      at += static_cast<size_t>(snprintf(out + at, size - at, "C\t%s\t%s\t%d\t%u\t%u\t%s\n", key, source_tag(cd.source),
                                         cd.score, cd.changes, static_cast<unsigned>((now_ms - cd.changed_ms) / 1000), value));
    }
    for (size_t k = 0; k < notes_.count() && at + 300 < size; ++k) {
      char line[sources::Notes::kLine];
      field(line, sizeof(line), notes_.line(k));
      at += static_cast<size_t>(snprintf(out + at, size - at, "N\t%s\n", line));
    }
    at += static_cast<size_t>(snprintf(out + at, size - at, "E\n"));
    return at < size ? at : size - 1;
  }

  /* The service's report for the screen, once a second (in the data folder:
   * every 5 s, with the heartbeat kept up). */
  void publish(uint64_t now_ms) {
    if (reported_at_ && now_ms - reported_at_ < (memory_ ? 1000u : 5000u)) return;
    reported_at_ = now_ms;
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
  sources::PpsWatcher pps_;
  sources::CdsWatcher cds_;
  bool have_most_, demo_, memory_, blank_when_empty_;
  size_t max_cells_;
  lyrics::Motion motion_;
  lyrics::Scroller scroller_;
  cand::Filter filter_;
  int shown_index_;
  char chosen_[cand::kKey], value_[cand::kValue], piece_[cand::kValue];
  bool fresh_;
  uint64_t demo_at_;
  unsigned demo_line_;
  uint64_t reported_at_, choice_at_;
};

/* --- The screen --- */

struct Row {
  char key[cand::kKey];
  char source[8];
  int score;
  unsigned changes, age;
  char value[cand::kValue];
};

/* The report as the screen reads it. */
struct Report {
  char state[24], layout[8], sizes[420];
  unsigned host, sent, answered, refused, timeouts, yields, texts, most, pps;
  int utf16, cds;
  char key[cand::kKey], mode[8], piece[cand::kValue], value[cand::kValue];
  Row rows[kReportCandidates];
  size_t row_count;
  char notes[sources::Notes::kLines][sources::Notes::kLine];
  size_t note_count;
};

/* Splits a line at tabs, in place; returns the count. */
size_t cut(char* line, char** fields, size_t max) {
  size_t n = 0;
  char* p = line;
  while (n < max) {
    fields[n++] = p;
    char* tab = strchr(p, '\t');
    if (!tab) break;
    *tab = 0;
    p = tab + 1;
  }
  return n;
}

bool parse_report(char* text, uint64_t now_ms, Report* r) {
  memset(r, 0, sizeof(*r));
  bool have = false, ended = false;
  char* p = text;
  while (*p) {
    char* nl = strchr(p, '\n');
    if (!nl) break; /* a line cut short: the report is being written */
    *nl = 0;
    char* f[16];
    const size_t n = cut(p, f, 16);
    if (!strcmp(f[0], "R") && n >= 16) {
      const unsigned long long stamp = strtoull(f[1], NULL, 10);
      if (stamp > now_ms + 2000 || now_ms - stamp > 12000) return false;
      snprintf(r->state, sizeof(r->state), "%s", f[2]);
      snprintf(r->layout, sizeof(r->layout), "%s", f[3]);
      r->host = static_cast<unsigned>(atoi(f[4]));
      r->sent = static_cast<unsigned>(atoi(f[5]));
      r->answered = static_cast<unsigned>(atoi(f[6]));
      r->refused = static_cast<unsigned>(atoi(f[7]));
      r->timeouts = static_cast<unsigned>(atoi(f[8]));
      r->yields = static_cast<unsigned>(atoi(f[9]));
      r->texts = static_cast<unsigned>(atoi(f[10]));
      r->utf16 = atoi(f[11]);
      r->most = static_cast<unsigned>(strtoul(f[12], NULL, 10));
      r->pps = static_cast<unsigned>(atoi(f[13]));
      r->cds = atoi(f[14]);
      snprintf(r->sizes, sizeof(r->sizes), "%s", f[15]);
      have = true;
    } else if (!strcmp(f[0], "S") && n >= 5) {
      snprintf(r->key, sizeof(r->key), "%s", f[1]);
      snprintf(r->mode, sizeof(r->mode), "%s", f[2]);
      snprintf(r->piece, sizeof(r->piece), "%s", f[3]);
      snprintf(r->value, sizeof(r->value), "%s", f[4]);
    } else if (!strcmp(f[0], "C") && n >= 7 && r->row_count < kReportCandidates) {
      Row& row = r->rows[r->row_count++];
      snprintf(row.key, sizeof(row.key), "%s", f[1]);
      snprintf(row.source, sizeof(row.source), "%s", f[2]);
      row.score = atoi(f[3]);
      row.changes = static_cast<unsigned>(atoi(f[4]));
      row.age = static_cast<unsigned>(atoi(f[5]));
      snprintf(row.value, sizeof(row.value), "%s", f[6]);
    } else if (!strcmp(f[0], "N") && n >= 2 && r->note_count < sources::Notes::kLines) {
      snprintf(r->notes[r->note_count++], sources::Notes::kLine, "%s", f[1]);
    } else if (!strcmp(f[0], "E")) {
      ended = true;
      break;
    }
    p = nl + 1;
  }
  return have && ended;
}

bool read_report(const nbt::app::Lifecycle& lifecycle, uint64_t now_ms, Report* r) {
  static char text[kReportMax];
  for (int memory = 1; memory >= 0; --memory) {
    char path[300];
    report_path(lifecycle, memory != 0, path, sizeof(path));
    if (!read_file(path, text, sizeof(text))) continue;
    if (parse_report(text, now_ms, r)) return true;
  }
  return false;
}

/* A report's state in the language shown. */
const char* state_text(const char* state) {
  static const struct {
    const char* name;
    txt::TextId id;
  } kStates[] = {{"off", txt::T_ST_OFF},
                 {"no MOST channel", txt::T_ST_NO_CHANNEL},
                 {"no MOST link", txt::T_ST_NO_LINK},
                 {"no cluster terminal", txt::T_ST_NO_TERMINAL},
                 {"measuring", txt::T_ST_MEASURING},
                 {"layout unknown", txt::T_ST_NO_LAYOUT},
                 {"navigation draws", txt::T_ST_YIELDING},
                 {"cluster silent", txt::T_ST_SILENT},
                 {"idle", txt::T_ST_IDLE},
                 {"showing", txt::T_ST_SHOWING}};
  for (size_t i = 0; i < sizeof(kStates) / sizeof(kStates[0]); ++i)
    if (!strcmp(state, kStates[i].name)) return txt::tr(kStates[i].id);
  return state;
}

/* The screen: three tabs, filled from the latest report each frame. */
class Screen {
 public:
  enum Tab { kNow = 0, kSources = 1, kLog = 2 };
  Screen() : tab_(kNow), focus_(0), toast_until_(0), toast_(NULL) {}

  void fill(const Report* r, bool service_missing, bool own, nbt::ui::Page* page, uint64_t now_ms) {
    *page = nbt::ui::Page();
    page->title = txt::tr(txt::T_TITLE);
    page->status = txt::tr(own ? txt::T_ROLE_SCREEN : txt::T_ROLE_SERVICE);
    page->header.tabs[0] = txt::tr(txt::T_TAB_NOW);
    page->header.tabs[1] = txt::tr(txt::T_TAB_SOURCES);
    page->header.tabs[2] = txt::tr(txt::T_TAB_LOG);
    page->header.tab_count = 3;
    page->header.tab = static_cast<size_t>(tab_);
    if (toast_ && now_ms < toast_until_) page->toast = toast_;
    rows_.clear();
    keys_count_ = 0;
    if (!r) {
      nbt::ui::textf(lines_[0], sizeof(lines_[0]), txt::tr(service_missing ? txt::T_NO_REPORT : txt::T_STARTING));
      page->add_line(lines_[0]);
      page->spinner = !service_missing;
      return;
    }
    if (tab_ == kNow) {
      fill_now(*r, page);
    } else if (tab_ == kSources) {
      rows_.add(txt::tr(txt::T_AUTOMATIC), nbt::ui::kItemAction, NULL, strcmp(r->mode, "auto") ? 0 : nbt::ui::kItemActive);
      keys_[keys_count_++][0] = 0;
      for (size_t i = 0; i < r->row_count && keys_count_ < kKeys; ++i) {
        const Row& row = r->rows[i];
        char value[64];
        snprintf(value, sizeof(value), "%s %u", row.source, row.changes);
        const bool picked = !strcmp(r->mode, "chosen") && !strcmp(row.key, r->key);
        const bool live = !strcmp(row.key, r->key);
        char text[nbt::ui::kTextMax];
        lyrics::copy_text(text, sizeof(text), row.value[0] ? row.value : "-");
        rows_.add(text, nbt::ui::kItemEntry, value, (picked || live ? nbt::ui::kItemActive : 0));
        /* The key under it, small. */
        rows_.set_detail(rows_.count() - 1, row.key + (strncmp(row.key, "most ", 5) && strncmp(row.key, "pps ", 4) &&
                                                               strncmp(row.key, "cds ", 4)
                                                           ? 0
                                                           : (row.key[0] == 'm' ? 5 : 4)));
        lyrics::copy_text(keys_[keys_count_++], cand::kKey, row.key);
      }
      page->items = &rows_;
      if (focus_ >= page->slots()) focus_ = 0;
      page->focus = focus_;
      page->detail_x = 560;
      if (r->row_count == 0) {
        nbt::ui::textf(lines_[0], sizeof(lines_[0]), txt::tr(txt::T_NO_CANDIDATES));
        page->add_line(lines_[0]);
      }
    } else {
      /* The newest event first. */
      for (size_t k = r->note_count; k > 0; --k) rows_.add(r->notes[k - 1], nbt::ui::kItemEntry, NULL, nbt::ui::kItemSmall);
      if (!r->note_count) {
        nbt::ui::textf(lines_[0], sizeof(lines_[0]), txt::tr(txt::T_LOG_EMPTY));
        page->add_line(lines_[0]);
      } else {
        page->items = &rows_;
        if (focus_ >= page->slots()) focus_ = 0;
        page->focus = focus_;
      }
    }
    page->hint = nbt::ui::kit::word(nbt::ui::kit::K_HOLD_BACK_HINT);
  }

  /* What the page's input did. Returns a key to choose ("" automatic), or
   * NULL. */
  const char* handle(const nbt::ui::Action& action, const nbt::ui::Page& page, uint64_t now_ms) {
    focus_ = page.focus;
    if (action.kind == nbt::ui::Action::kTab && action.index < 3) {
      tab_ = static_cast<Tab>(action.index);
      focus_ = 0;
      return NULL;
    }
    if (action.kind == nbt::ui::Action::kChoose && tab_ == kSources && action.index < keys_count_) {
      toast_ = txt::tr(action.index == 0 ? txt::T_AUTO_TOAST : txt::T_CHOSEN_TOAST);
      toast_until_ = now_ms + 2500;
      return keys_[action.index];
    }
    return NULL;
  }

  /* NBT Manager's menu line, ASCII. */
  static void status_line(const Report* r, char* out, size_t size) {
    if (!r) {
      snprintf(out, size, "Waiting");
      return;
    }
    snprintf(out, size, "%s", r->state);
  }

 private:
  void fill_now(const Report& r, nbt::ui::Page* page) {
    char a[cand::kValue + 32], b[96];
    if (r.piece[0]) {
      snprintf(a, sizeof(a), "%s", r.piece);
      nbt::ui::textf(lines_[0], sizeof(lines_[0]), txt::tr(txt::T_SHOWING), a);
    } else {
      nbt::ui::textf(lines_[0], sizeof(lines_[0]), txt::tr(txt::T_SHOWING_NONE));
    }
    page->add_line(lines_[0]);
    if (r.key[0]) {
      snprintf(a, sizeof(a), "%s", r.key);
      nbt::ui::textf(lines_[1], sizeof(lines_[1]), txt::tr(!strcmp(r.mode, "chosen") ? txt::T_SOURCE_CHOSEN : txt::T_SOURCE_AUTO), a);
    } else {
      nbt::ui::textf(lines_[1], sizeof(lines_[1]), txt::tr(txt::T_SOURCE_NONE));
    }
    page->add_line(lines_[1]);
    if (r.host) {
      snprintf(b, sizeof(b), "%04x, %s", r.host, r.layout);
      nbt::ui::textf(lines_[2], sizeof(lines_[2]), txt::tr(txt::T_CLUSTER_AT), state_text(r.state), b);
    } else {
      nbt::ui::textf(lines_[2], sizeof(lines_[2]), txt::tr(txt::T_CLUSTER), state_text(r.state));
    }
    page->add_line(lines_[2]);
    snprintf(a, sizeof(a), "%u", r.most);
    snprintf(b, sizeof(b), "%u", r.pps);
    nbt::ui::textf(lines_[3], sizeof(lines_[3]), txt::tr(txt::T_WATCHING), a, b);
    page->add_line(lines_[3]);
    snprintf(a, sizeof(a), "%u/%u", r.sent, r.answered);
    snprintf(b, sizeof(b), "%u/%u", r.refused, r.timeouts);
    nbt::ui::textf(lines_[4], sizeof(lines_[4]), txt::tr(txt::T_CALLS), a, b);
    page->add_line(lines_[4]);
    nbt::ui::textf(lines_[5], sizeof(lines_[5]), txt::tr(txt::T_CAR_DATA), txt::tr(r.cds ? txt::T_ON : txt::T_OFF));
    snprintf(a, sizeof(a), "%u", r.yields);
    char yields[128];
    nbt::ui::textf(yields, sizeof(yields), txt::tr(txt::T_YIELDS), a);
    const size_t len = strlen(lines_[5]);
    snprintf(lines_[5] + len, sizeof(lines_[5]) - len, " · %s", yields);
    page->add_line(lines_[5]);
  }

  enum { kKeys = kReportCandidates + 1 };
  Tab tab_;
  size_t focus_;
  uint64_t toast_until_;
  const char* toast_;
  char lines_[6][320];
  nbt::ui::ItemList<sources::Notes::kLines + 1> rows_;
  char keys_[kKeys][cand::kKey];
  size_t keys_count_;
};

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

  Screen& screen = *new Screen;
  nbt::ui::Page page;
  Report& latest = *new Report;
  Report& fresh = *new Report;
  static char own_report[kReportMax];
  memset(&latest, 0, sizeof(latest));
  uint64_t filled_at = 0, latest_at = 0, started_at = nbt::app::monotonic_ms();
  char status[64] = "Waiting";
  bool have = false;
  screen.fill(NULL, false, own, &page, started_at);
  while (!lifecycle.stopping()) {
    const uint64_t now = nbt::app::monotonic_ms();
    window.poll(now);
    for (nbt::ui::NavEvent event; window.next(now, &event);) {
      const nbt::ui::Action action = window.handle(page, event);
      if (action.kind == nbt::ui::Action::kQuit) {
        nbt::app::log_info("BACK held: closing");
        lifecycle.request_stop();
      }
      const char* key = screen.handle(action, page, now);
      if (key) {
        nbt::app::log_info("the driver chose the source %s", *key ? key : "automatic");
        if (own) {
          app.choose(key, now);
        } else {
          char path[300], text[cand::kKey + 2];
          path_in(lifecycle, "choice", path, sizeof(path));
          snprintf(text, sizeof(text), "%s\n", key);
          nbt::app::Lifecycle::Beat beat(lifecycle);
          write_file(path, text);
        }
        filled_at = 0; /* at once */
      }
    }
    if (own) app.step(now);

    if (!filled_at || now - filled_at >= 500) {
      filled_at = now;
      /* A report read while it is written is incomplete: the last one stays
       * for a few seconds. */
      if (own) {
        app.report(own_report, sizeof(own_report), now);
        if (parse_report(own_report, now, &fresh)) {
          memcpy(&latest, &fresh, sizeof(latest));
          latest_at = now;
        }
      } else if (lifecycle.is_user_mode() && read_report(lifecycle, now, &fresh)) {
        if (!latest_at || fresh.row_count != latest.row_count)
          nbt::app::log_info("report read: %u sources, %u events", static_cast<unsigned>(fresh.row_count),
                             static_cast<unsigned>(fresh.note_count));
        memcpy(&latest, &fresh, sizeof(latest));
        latest_at = now;
      }
      have = latest_at && now - latest_at < 4000;
      Screen::status_line(have ? &latest : NULL, status, sizeof(status));
    }
    screen.fill(have ? &latest : NULL, !have && now - started_at > 12000, own, &page, now);

    bool changed = false;
    lifecycle.tick(now, status, &changed);
    if (changed && own) app.apply_settings(now);
    if (changed) nbt::app::log_set_debug(!strcmp(lifecycle.settings().get("debug_log", "off"), "on"));
    (void)lifecycle.consume_show_requested();

    window.show(page, now);
    window.wait(own ? 20 : 100);
  }

  if (own) app.stop();
  window.close();
  lifecycle.close_fds();
  return 0;
}
