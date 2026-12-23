// SPDX-License-Identifier: MPL-2.0
/* The pure parts: texts cut for the cluster, strings found in MOST payloads,
 * car data's JSON read, the candidates and their choice, the report, the
 * media controls and the song's state from MOST. `make test` runs it. */
#include <stdio.h>
#include <string.h>

#include <stdlib.h>

#include "candidates.hpp"
#include "control.hpp"
#include "icons.hpp"
#include "lyrics.hpp"
#include "music.hpp"
#include "probe.hpp"
#include "report.hpp"

static int failures = 0;

#define CHECK(cond)                                               \
  do {                                                            \
    if (!(cond)) {                                                \
      fprintf(stderr, "%s:%d: FAILED %s\n", __FILE__, __LINE__, #cond); \
      ++failures;                                                 \
    }                                                             \
  } while (0)

static void piece(const char* text, const lyrics::Piece& p, char* out, size_t size) {
  snprintf(out, size, "%.*s", static_cast<int>(p.len), text + p.at);
}

static void test_split() {
  lyrics::Piece pieces[8];
  char out[128];
  CHECK(lyrics::split("", 24, pieces, 8) == 0);
  CHECK(lyrics::split("   ", 24, pieces, 8) == 0);
  CHECK(lyrics::split("short", 24, pieces, 8) == 1);
  /* At a space in the second half. */
  const char* en = "Demo: the second line of a song";
  size_t n = lyrics::split(en, 24, pieces, 8);
  CHECK(n == 2);
  piece(en, pieces[0], out, sizeof(out));
  CHECK(!strcmp(out, "Demo: the second line of"));
  piece(en, pieces[1], out, sizeof(out));
  CHECK(!strcmp(out, "a song"));
  /* Chinese: at a character, 3 bytes each. */
  const char* zh = "一二三四五六七八九十";
  n = lyrics::split(zh, 4, pieces, 8);
  CHECK(n == 3);
  piece(zh, pieces[0], out, sizeof(out));
  CHECK(!strcmp(out, "一二三四"));
  piece(zh, pieces[2], out, sizeof(out));
  CHECK(!strcmp(out, "九十"));
  /* A character beyond the basic plane counts two. */
  CHECK(lyrics::utf16_units("a\xF0\x9F\x8E\xB5") == 3);
  /* At most max_pieces. */
  CHECK(lyrics::split(zh, 2, pieces, 3) == 3);
}

static void test_copy() {
  char out[8];
  lyrics::copy_text(out, sizeof(out), "ab\tc\nd");
  CHECK(!strcmp(out, "ab c d"));
  lyrics::copy_text(out, sizeof(out), "一二三");  /* 9 bytes do not fit 7: cut at a character */
  CHECK(!strcmp(out, "一二"));
  lyrics::copy_text(out, sizeof(out), "a\xFF" "b");
  CHECK(!strcmp(out, "ab"));
  char t[16] = "  x y  ";
  lyrics::trim(t);
  CHECK(!strcmp(t, "x y"));
  CHECK(lyrics::is_ascii("Hello 1"));
  CHECK(!lyrics::is_ascii("你"));
}

static void test_extract() {
  lyrics::Found found[8];
  /* Two MOST strings in UTF-16 after a byte of something. */
  const uint8_t a[] = {0x01, 0x00, 0x4F, 0x60, 0x59, 0x7D, 0x00, 0x00, 0x00, 0x00, 0x41, 0x00, 0x42, 0x00, 0x00};
  size_t n = lyrics::extract_strings(a, sizeof(a), found, 8);
  CHECK(n == 2);
  CHECK(!strcmp(found[0].text, "你好"));
  CHECK(found[0].encoding == 0x00);
  CHECK(!strcmp(found[1].text, "AB"));
  /* A Latin string (encoding 01) and a UTF-8 one (0x12). */
  const uint8_t b[] = {0x00, 0x07, 0x01, 'C', 'a', 'f', 0xE9, 0x00, 0x12, 0xE4, 0xBD, 0xA0, 'x', 0x00};
  n = lyrics::extract_strings(b, sizeof(b), found, 8);
  CHECK(n == 2);
  CHECK(!strcmp(found[0].text, "Caf\xC3\xA9"));
  CHECK(!strcmp(found[1].text, "\xE4\xBD\xA0x"));
  /* Numbers only: nothing. */
  const uint8_t c[] = {0x00, 0x01, 0x02, 0x03, 0x04, 0xFF, 0x10};
  CHECK(lyrics::extract_strings(c, sizeof(c), found, 8) == 0);
  /* A bare UTF-8 run. */
  const uint8_t d[] = {0xFF, 'S', 'o', 'n', 'g', 0xFE};
  n = lyrics::extract_strings(d, sizeof(d), found, 8);
  CHECK(n == 1);
  CHECK(!strcmp(found[0].text, "Song"));
  CHECK(found[0].encoding == 0xFF);
}

static void test_json() {
  lyrics::Member m[4];
  CHECK(lyrics::json_strings("{\"title\":\"A \\\"q\\\"\",\"n\":3,\"artist\": \"B\"}", m, 4) == 2);
  CHECK(!strcmp(m[0].key, "title") && !strcmp(m[0].value, "A \"q\""));
  CHECK(!strcmp(m[1].key, "artist") && !strcmp(m[1].value, "B"));
  CHECK(lyrics::contains_any("entertainment.md.statusMetaInfo", "foo|metainfo"));
  CHECK(!lyrics::contains_any("entertainment.multimedia", "foo|metainfo"));
}

static void test_candidates() {
  using namespace cand;
  CHECK(score_of(kMost, "most 24.53.CE4 #1") == 95);
  CHECK(score_of(kMost, "most 24.53.CE4 #2") == 85);
  CHECK(score_of(kMost, "most 82.00.210 #1") == 0);
  CHECK(score_of(kCds, "cds entertainment.md.statusMetaInfo.title") == 70);
  CHECK(score_of(kCds, "cds entertainment.md.statusMetaInfo") == 25);
  CHECK(score_of(kDemo, "demo lyrics") == 200);
  CHECK(score_of(kMost, "most 52.00.D01 #1") == 0);
  CHECK(score_of(kMost, "most E0.00.506 #1") == 0);

  Table& t = *new Table;
  CHECK(t.update(kMost, "most 24.53.CE4 #1", "one", 1000) == 2);
  CHECK(t.update(kMost, "most 24.53.CE4 #1", "one", 1100) == 0);
  CHECK(t.update(kMost, "most 24.53.CE4 #1", "two", 1200) == 1);
  CHECK(t.at(0).changes == 1);
  CHECK(t.update(kCds, "cds entertainment.md.statusMetaInfo.title", "cds", 1300) == 2);
  /* The MOST text changed lately, the car data's not yet. */
  CHECK(t.choose("", kAll, 2000) == 0);
  CHECK(t.choose("", kOnlyCds, 2000) == 1);
  CHECK(t.choose("", kOnlyMost, 2000) == 0);
  /* Both changed lately: the score. */
  CHECK(t.update(kCds, "cds entertainment.md.statusMetaInfo.title", "cds 2", 2100) == 1);
  CHECK(t.choose("", kAll, 2200) == 0);
  CHECK(t.choose("most 24.53.CE4 #1", kAll, 2200) == 0);
  CHECK(t.choose("cds entertainment.md.statusMetaInfo.title", kAll, 2200) == 1);
  CHECK(t.choose("absent", kAll, 2200) == 0);
  /* The demo's line wins at once, while it has one; emptied (the demo
   * off), it is in nobody's way. */
  CHECK(t.update(kDemo, "demo lyrics", "demo", 2300) == 2);
  CHECK(t.choose("", kAll, 2400) == 2);
  CHECK(t.choose("", kOnlyMost, 2400) == 2);
  CHECK(t.update(kDemo, "demo lyrics", "", 2500) == 1);
  CHECK(t.choose("", kAll, 2600) == 0);
  /* Much later none is fresh: the score decides. */
  CHECK(t.choose("", kAll, 2600 + 3600000) == 0);
  size_t order[4];
  CHECK(t.ordered(order, 4) == 3);
  CHECK(order[0] == 2 && order[1] == 0 && order[2] == 1);
  /* A full table drops the lowest score seen longest ago. */
  t.clear();
  char key[32];
  for (size_t i = 0; i < kMax; ++i) {
    snprintf(key, sizeof(key), "most 50.00.%03X #1", static_cast<unsigned>(i));
    CHECK(t.update(kMost, key, "x", 10 + i) == 2);
  }
  CHECK(t.update(kMost, "most 24.53.CE4 #1", "y", 5000) == 2);
  CHECK(t.find("most 50.00.000 #1") < 0);
  CHECK(t.find("most 24.53.CE4 #1") >= 0);
  CHECK(t.update(kMost, "most 82.00.210 #1", "z", 6000) == -1); /* score 0: no room */
  /* An equal score makes no room either: full of them, the newcomers stay
   * out and the ones in stay in (seen on a car: they pushed each other out
   * and came back as new every half second). */
  CHECK(t.update(kMost, "most 50.00.FFF #1", "w", 7000) == -1);
  CHECK(t.find("most 50.00.001 #1") >= 0);
  CHECK(t.update(kMost, "most 50.00.001 #1", "v", 7100) == 1); /* those in still change */
  delete &t;
}

static void shown(const lyrics::Scroller& s, uint64_t now, char* out, size_t size) {
  piece(s.text(), s.at(now), out, size);
}

static void test_scroller() {
  char out[256];
  CHECK(lyrics::cells("") == 0);
  CHECK(lyrics::cells("abc") == 3);
  CHECK(lyrics::cells("你好 world") == 10);
  CHECK(lyrics::cells("\xEF\xBC\x8C") == 2); /* a full-width comma */
  CHECK(lyrics::cells("\xE2\x99\xAA") == 1); /* a note sign */

  lyrics::Motion m;
  m.pages = false;
  m.step_ms = 300;
  m.hold_start_ms = 1000;
  m.page_ms = 3000;
  lyrics::Scroller* sp = new lyrics::Scroller;
  lyrics::Scroller& s = *sp;

  /* A line that fits: all of it, always. */
  s.set("短句", 18, m, 0);
  CHECK(!s.moves());
  shown(s, 0, out, sizeof(out));
  CHECK(!strcmp(out, "短句"));
  shown(s, 99999, out, sizeof(out));
  CHECK(!strcmp(out, "短句"));

  /* Twelve characters in a field of nine: three steps to the left. */
  s.set("一二三四五六七八九十甲乙", 18, m, 10000);
  CHECK(s.moves());
  CHECK(s.steps() == 3);
  shown(s, 10000, out, sizeof(out));
  CHECK(!strcmp(out, "一二三四五六七八九"));
  shown(s, 10999, out, sizeof(out));
  CHECK(!strcmp(out, "一二三四五六七八九")); /* held at the start */
  shown(s, 11000, out, sizeof(out));
  CHECK(!strcmp(out, "二三四五六七八九十"));
  shown(s, 11300, out, sizeof(out));
  CHECK(!strcmp(out, "三四五六七八九十甲"));
  shown(s, 11600, out, sizeof(out));
  CHECK(!strcmp(out, "四五六七八九十甲乙")); /* the end */
  shown(s, 13000, out, sizeof(out));
  CHECK(!strcmp(out, "四五六七八九十甲乙")); /* the end stays */
  shown(s, 99999, out, sizeof(out));
  CHECK(!strcmp(out, "四五六七八九十甲乙")); /* not again from the start */

  /* Latin and Chinese mixed, a step that lands on a space skips it. */
  s.set("ab 你好世界再见朋友们", 18, m, 0);
  CHECK(s.moves());
  shown(s, 0, out, sizeof(out));
  CHECK(!strcmp(out, "ab 你好世界再见朋")); /* 3+14 cells: the next one would make 19 */
  shown(s, 1000, out, sizeof(out));
  CHECK(!strcmp(out, "b 你好世界再见朋友"));
  shown(s, 1300, out, sizeof(out));
  CHECK(!strcmp(out, "你好世界再见朋友们"));

  /* Pages: one after the other. */
  m.pages = true;
  s.set("一二三四五六七八九十甲乙", 8, m, 0);
  CHECK(s.steps() == 2);
  shown(s, 0, out, sizeof(out));
  CHECK(!strcmp(out, "一二三四"));
  shown(s, 3000, out, sizeof(out));
  CHECK(!strcmp(out, "五六七八"));
  shown(s, 6000, out, sizeof(out));
  CHECK(!strcmp(out, "九十甲乙"));
  shown(s, 9000, out, sizeof(out));
  CHECK(!strcmp(out, "九十甲乙")); /* the last page stays */
  s.set("Demo: the second line of a song", 18, m, 0);
  shown(s, 0, out, sizeof(out));
  CHECK(!strcmp(out, "Demo: the second"));
  shown(s, 3000, out, sizeof(out));
  CHECK(!strcmp(out, "line of a song"));

  /* Nothing. */
  s.set("   ", 18, m, 0);
  CHECK(!s.moves());
  shown(s, 0, out, sizeof(out));
  CHECK(!strcmp(out, ""));
  delete sp;
}

static void test_music() {
  /* The waveform: in range, moving, not the same for every bar. */
  const uint32_t seed = music::hash("我想，我想");
  CHECK(seed != music::hash("平凡之路"));
  int low = 1000, high = 0, moved = 0;
  for (uint64_t ms = 0; ms < 10000; ms += 40)
    for (size_t i = 0; i < 72; ++i) {
      const int v = music::wave(i, 72, ms, seed);
      CHECK(v >= 0 && v <= 1000);
      low = v < low ? v : low;
      high = v > high ? v : high;
      if (v != music::wave(i, 72, ms + 40, seed)) ++moved;
    }
  CHECK(high - low > 500);
  CHECK(moved > 72 * 250 / 2);
}

static void test_report() {
  char text[] =
      "R\t5000\tshowing\tplane\t257\t1\t1\t0\t0\t0\t3\t1\t42\t1\t-\n"
      "S\tmost 24.70.CE4 #1\tauto\t第二句\t第二句歌词长\t第一句\n"
      "M\t1\tPlaying\t0a1b2c3d\n"
      "K\t3\tnext\tworked\t1\n"
      "E\n";
  report::Report* r = new report::Report;
  CHECK(report::parse(text, 5500, r));
  CHECK(!strcmp(r->state, "showing") && r->host == 257);
  CHECK(!strcmp(r->line, "第二句歌词长") && !strcmp(r->previous, "第一句") && !strcmp(r->piece, "第二句"));
  CHECK(r->present && report::playing(*r) && !report::paused(*r) && r->song == 0x0a1b2c3d);
  CHECK(r->presses == 3 && !strcmp(r->control, "next") && !strcmp(r->result, "worked") && r->player);
  /* Old, or cut short while written: not taken. */
  char old[] = "R\t5000\tshowing\tplane\t257\nE\n";
  CHECK(!report::parse(old, 20000, r));
  char cut[] = "R\t5000\tshowing\tplane\t257\nS\ta\tauto\tb\tc";
  CHECK(!report::parse(cut, 5000, r));
  /* A player that does not tick: paused. */
  char paused[] = "R\t5000\tidle\t-\t0\nM\t1\tPaused\t00000000\nE\n";
  CHECK(report::parse(paused, 5000, r));
  CHECK(r->present && report::paused(*r) && !report::playing(*r) && !r->song);
  /* No player: M with nothing. */
  char none[] = "R\t5000\tidle\t-\t0\nM\t0\t-\t00000000\nE\n";
  CHECK(report::parse(none, 5000, r));
  CHECK(!r->present && !r->status[0] && !report::playing(*r) && !report::paused(*r));
  delete r;
}

struct Sent {
  int count;
  uint8_t inst;
  control::Command last;
  char notes[8192];
};

static bool fake_send(void* context, uint8_t fblock, uint8_t inst, const control::Command& c) {
  Sent* s = static_cast<Sent*>(context);
  CHECK(fblock == 0x24);
  ++s->count;
  s->inst = inst;
  s->last = c;
  return true;
}

static void fake_note(void* context, bool debug, const char* line) {
  Sent* s = static_cast<Sent*>(context);
  const size_t at = strlen(s->notes);
  snprintf(s->notes + at, sizeof(s->notes) - at, "%s%s\n", debug ? "debug: " : "", line);
}

static control::State state(bool playing, uint32_t song, uint32_t elapsed) {
  control::State st;
  st.present = true;
  st.playing = playing;
  st.paused = !playing;
  st.song = song;
  st.elapsed_ms = elapsed;
  return st;
}

static void test_control() {
  /* Commands as text. */
  control::Command c;
  char text[48];
  CHECK(control::command_parse("200 0 02", &c) && c.fkt == 0x200 && c.op == 0 && c.len == 1 && c.data[0] == 2);
  control::command_text(c, text, sizeof(text));
  CHECK(!strcmp(text, "200 0 02"));
  CHECK(control::command_parse("C90 0 -", &c) && c.fkt == 0xC90 && c.len == 0);
  control::command_text(c, text, sizeof(text));
  CHECK(!strcmp(text, "C90 0 -"));
  CHECK(control::command_parse("C91 3 0102", &c) && c.op == 3 && c.len == 2 && c.data[1] == 2);
  CHECK(!control::command_parse("C90", &c));
  CHECK(!control::command_parse("C90 0 0", &c));
  CHECK(!control::command_parse("XYZ 0 -", &c));

  Sent* sent = new Sent;
  memset(sent, 0, sizeof(*sent));
  control::Controller* k = new control::Controller;
  k->init(&fake_send, &fake_note, sent);
  /* No player: nothing sent. */
  k->press(control::kNext, 1000);
  CHECK(sent->count == 0 && k->last_result() == control::kNoPlayer);
  /* The Bluetooth instance tells of a song, then CarPlay's track time ticks. */
  const uint8_t none[1] = {0};
  k->on_most(0x2030, 0x2024, 0x24, 0x0E, 0xC9D, 0xC, none, 1, 1100);
  CHECK(k->player_instance() == 0x0E);
  k->on_most(0x202E, 0x2024, 0x24, 0x70, 0xC8E, 0xC, none, 1, 1200);
  CHECK(k->player_instance() == 0x70);
  k->on_most(0x2030, 0x2024, 0x24, 0x0E, 0xC9D, 0xC, none, 1, 1300);
  CHECK(k->player_instance() == 0x70); /* the one that ticks stays */

  k->song(state(true, 1, 10000), 2000);
  /* Learned from iDrive: its command, then the pause. */
  const uint8_t two[1] = {2};
  k->on_most(0x2024, 0x202E, 0x24, 0x70, 0x200, 0, two, 1, 3000);
  k->on_most(0x2024, 0x202E, 0x24, 0x70, 0x001, 0, two, 1, 3000); /* a notification: not a command */
  k->song(state(false, 1, 11000), 3500);
  CHECK(k->learned(control::kPause));
  CHECK(k->take_changed() && !k->take_changed());
  /* Paused already: a pause sends nothing (play and pause toggle on a car). */
  k->press(control::kPause, 3800);
  CHECK(sent->count == 0 && k->last_result() == control::kIdle);
  CHECK(strstr(sent->notes, "control pause: already paused, nothing sent"));
  k->song(state(true, 1, 11000), 4000);
  /* A press of a learned command; it works. */
  k->press(control::kPause, 5000);
  CHECK(sent->count == 1 && sent->inst == 0x70 && sent->last.fkt == 0x200 && sent->last.data[0] == 2);
  /* Asked to pause a moment ago: another pause sends nothing, though the
   * phone has not told yet (a second toggle would undo the first). */
  k->press(control::kPause, 5400);
  CHECK(sent->count == 1);
  k->song(state(false, 1, 11000), 5500);
  CHECK(k->last_result() == control::kWorked);
  /* Too soon after: busy. */
  k->press(control::kPlay, 5100);
  CHECK(k->last_result() == control::kBusy && sent->count == 1);
  /* Play: the first candidate, iDrive's "hu:play", and it works. */
  k->press(control::kPlay, 6000);
  CHECK(sent->count == 2 && sent->last.fkt == 0xCCF && sent->last.len == 9 && !memcmp(sent->last.data, "\x01hu:play", 9));
  k->song(state(true, 1, 11000), 6500);
  CHECK(k->last_result() == control::kWorked && k->learned(control::kPlay));
  /* Next: iDrive's own (the track position stepped up), no effect this
   * time, then the next candidate, which works. */
  k->press(control::kNext, 8000);
  CHECK(sent->last.fkt == 0x434 && sent->last.op == 3 && sent->last.len == 4 && sent->last.data[3] == 1);
  k->song(state(true, 1, 13000), 11500);
  CHECK(k->last_result() == control::kNoEffect && !k->learned(control::kNext));
  k->press(control::kNext, 12000);
  CHECK(sent->last.fkt == 0xC90 && sent->last.len == 0);
  k->song(state(true, 2, 500), 12600);
  CHECK(k->last_result() == control::kWorked && k->learned(control::kNext));
  /* Previous: the same song from its start counts. */
  k->press(control::kPrev, 20000);
  CHECK(sent->last.fkt == 0x434 && sent->last.op == 4 && sent->last.len == 4);
  k->song(state(true, 2, 8000), 20100);
  k->song(state(true, 2, 300), 20400);
  CHECK(k->last_result() == control::kWorked && k->learned(control::kPrev));
  /* iDrive's list reads around a change (a method's call) are not learned;
   * its step of the track position is. */
  control::Controller* car = new control::Controller;
  car->init(&fake_send, &fake_note, sent);
  car->on_most(0x2027, 0x2024, 0x24, 0x70, 0xC8E, 0xC, none, 1, 100);
  car->song(state(true, 7, 1000), 200);
  const uint8_t list[8] = {0x01, 0x02, 0, 0, 0, 0x02, 0, 0x64};
  const uint8_t step[4] = {0, 0, 0, 1};
  car->on_most(0x201D, 0x2027, 0x24, 0x70, 0xCA3, 6, list, 8, 900);
  car->on_most(0x201D, 0x2027, 0x24, 0x70, 0x434, 3, step, 4, 1000);
  car->on_most(0x201D, 0x2027, 0x24, 0x70, 0xCA3, 6, list, 8, 1800);
  car->song(state(true, 8, 0), 1900);
  CHECK(car->learned(control::kNext));
  char learned[256];
  car->save(learned, sizeof(learned));
  CHECK(strstr(learned, "next 434 3 00000001\n"));
  /* A song changed after only list reads: nothing learned. */
  car->on_most(0x201D, 0x2027, 0x24, 0x70, 0xCA4, 6, list, 8, 5000);
  car->song(state(false, 8, 0), 5100);
  CHECK(!car->learned(control::kPause));
  /* What worked is not replaced by what iDrive is seen sending: a finger
   * on CarPlay's screen (CD4, CD3) around a change of song, seen on a car. */
  const uint8_t where[7] = {0x01, 0x01, 0x52, 0x01, 0xd2, 0x32, 0x01};
  car->press(control::kPrev, 9000);
  car->song(state(true, 9, 0), 9500);
  CHECK(car->learned(control::kPrev));
  for (int i = 0; i < 10; ++i) car->on_most(0x201D, 0x2027, 0x24, 0x70, 0xCD4, 0, where, 7, 10000 + i * 80);
  car->on_most(0x201D, 0x2027, 0x24, 0x70, 0xCD3, 0, two, 1, 10500);
  car->song(state(true, 9, 0), 10900);
  car->song(state(true, 9, 9000), 11000);
  car->song(state(true, 9, 100), 11100); /* the song from its start */
  car->save(learned, sizeof(learned));
  CHECK(strstr(learned, "prev 434 4 00000001 ok\n"));
  car->song(state(false, 9, 100), 11500);
  CHECK(!car->learned(control::kPause));
  /* A command sent again and again is a stream, not a press. */
  for (int i = 0; i < 4; ++i) car->on_most(0x201D, 0x2027, 0x24, 0x70, 0xC55, 0, two, 1, 12000 + i * 100);
  car->song(state(true, 9, 100), 12500);
  CHECK(!car->learned(control::kPlay));
  /* Learned by watching, then no effect: forgotten, the candidates again. */
  car->on_most(0x201D, 0x2027, 0x24, 0x70, 0x200, 0, two, 1, 20000);
  car->song(state(false, 9, 100), 20100);
  CHECK(car->learned(control::kPause));
  car->song(state(true, 9, 100), 21000);
  car->press(control::kPause, 22000);
  CHECK(sent->last.fkt == 0x200);
  car->song(state(true, 9, 100), 25500); /* a pause may take 5.5 s to show */
  CHECK(car->learned(control::kPause));
  car->song(state(true, 9, 100), 27600);
  CHECK(!car->learned(control::kPause));
  CHECK(strstr(sent->notes, "control pause: 200 0 02 forgotten (learned by watching, no effect)"));
  CHECK(strstr(sent->notes, "control pause: no effect in 5 s (200 0 02); next time another command"));
  car->press(control::kPause, 28000);
  CHECK(sent->last.fkt == 0xCCF && sent->last.len == 9 && !memcmp(sent->last.data, "\x01hu:play", 9));
  /* 0.3.4's "hu:pause", kept as working by chance, is forgotten. */
  car->load("pause CCF 0 0168753a706175736500 ok\n");
  CHECK(strstr(sent->notes, "control pause: CCF 0 0168753a706175736500 forgotten (did nothing on a car"));
  /* What 0.3.2 kept from list reads is forgotten (not a press, nor a
   * function the package may send to). */
  car->load("next CA3 6 019c000000020064\nprev 434 4 00000001\n");
  CHECK(car->learned(control::kPrev));
  CHECK(strstr(sent->notes, "control next: CA3 6 019c000000020064 forgotten (not a function the package may send to)"));
  delete car;

  /* Kept and read back. */
  char saved[256];
  k->save(saved, sizeof(saved));
  CHECK(!strcmp(saved, "play CCF 0 0168753a706c617900 ok\npause 200 0 02 ok\nnext C90 0 - ok\nprev 434 4 00000001 ok\n"));
  control::Controller* again = new control::Controller;
  again->load(saved);
  char back[256];
  again->save(back, sizeof(back));
  CHECK(!strcmp(saved, back));
  again->load("junk\nnext nonsense\n");
  CHECK(again->learned(control::kNext));
  CHECK(strstr(sent->notes, "media player: 24.70 at 202e (its track time)"));
  CHECK(strstr(sent->notes, "control pause: 200 0 02 (iDrive sent it, then paused), kept"));
  /* What was seen before: where in the log, its bytes in the debug log. */
  CHECK(strstr(sent->notes, "\nbefore paused (500 ms): 2024>202e 24.70.200 op 0, 1 bytes\n"));
  CHECK(strstr(sent->notes, "debug: before paused (500 ms): 2024>202e 24.70 200 0 02\n"));
  CHECK(strstr(sent->notes, "\nmedia command seen: 24.70.200 op 0, 1 bytes, from 2024\n"));
  CHECK(strstr(sent->notes, "debug: media command seen: 24.70 200 0 02 from 2024\n"));
  /* A song changed by something else: every command just before, any FBlock. */
  k->on_most(0x2024, 0x2040, 0x31, 0x02, 0xC90, 0, none, 0, 29000);
  k->on_most(0x2024, 0x2040, 0x82, 0x00, 0x400, 0, none, 0, 29000); /* the cluster's drawing: not told */
  k->song(state(true, 3, 100), 30000);
  CHECK(strstr(sent->notes, "before another song (1000 ms): 2024>2040 31.02.C90 op 0, 0 bytes"));
  CHECK(strstr(sent->notes, "debug: before another song (1000 ms): 2024>2040 31.02 C90 0 -"));
  CHECK(!strstr(sent->notes, "82.00"));
  k->song(state(false, 3, 100), 40000);
  CHECK(strstr(sent->notes, "paused, with no command seen on MOST in the 5000 ms before"));
  delete again;
  delete k;
  delete sent;
}

/* The song's state as MOST tells it: the player's track time ticking or
 * not, its TrackPosition; the questions while a press waits. */
static void test_observed() {
  Sent* got = new Sent;
  memset(got, 0, sizeof(*got));
  control::Controller* m = new control::Controller;
  m->init(&fake_send, &fake_note, got);
  control::State st = m->observed(1000);
  CHECK(!st.present && !st.playing && !st.paused && !st.song && !st.elapsed_ms);
  m->ask(1000);
  CHECK(got->count == 0); /* no player to ask */
  const uint8_t t1[4] = {0, 0, 0, 1}, t2[4] = {0, 0, 0, 2}, t3[4] = {0, 0, 0, 3}, t4[4] = {0, 0, 0, 4};
  const uint8_t p1[6] = {0, 1, 0, 0, 0, 7}, p2[6] = {0, 1, 0, 0, 0, 8};
  /* A TrackPosition before the player is known: kept for its instance. */
  m->on_most(0x202E, 0xFFFF, 0x24, 0x70, 0x434, 0xC, p1, 6, 1100);
  m->on_most(0x202E, 0xFFFF, 0x24, 0x70, 0xC8E, 0xC, t1, 4, 1200);
  st = m->observed(1300);
  CHECK(st.present && st.playing && !st.paused && st.song != 0 && !st.elapsed_ms);
  const uint32_t first = st.song;
  /* A new player's song is asked for, once. */
  m->ask(1300);
  CHECK(got->count == 1 && got->inst == 0x70 && got->last.fkt == 0x434 && got->last.op == 1 && got->last.len == 0);
  m->ask(1900);
  CHECK(got->count == 1);
  /* The same track time again (a copy, or repeated while paused): no tick. */
  m->on_most(0x202E, 0xFFFF, 0x24, 0x70, 0xC8E, 0xC, t1, 4, 3000);
  CHECK(m->observed(3800).present && m->observed(3800).paused && !m->observed(3800).playing);
  m->on_most(0x202E, 0xFFFF, 0x24, 0x70, 0xC8E, 0xC, t2, 4, 3900);
  CHECK(m->observed(4000).playing);
  CHECK(m->observed(3900 + control::kTickMs - 1).playing && m->observed(3900 + control::kTickMs).paused);
  /* Another instance's TrackPosition is not the player's song. */
  m->on_most(0x2030, 0xFFFF, 0x24, 0x53, 0x434, 0xC, p2, 6, 4100);
  CHECK(m->observed(4200).song == first);
  m->song(m->observed(4200), 4200);
  /* Next: the player's TrackPosition asked twice a second until it tells
   * of another song. */
  m->press(control::kNext, 4300);
  CHECK(got->count == 2 && got->last.fkt == 0x434 && got->last.op == 3);
  m->ask(4400);
  CHECK(got->count == 3 && got->last.op == 1);
  m->ask(4600);
  CHECK(got->count == 3);
  m->ask(4900);
  CHECK(got->count == 4);
  m->song(m->observed(5000), 5000);
  CHECK(m->last_result() == control::kSent);
  m->on_most(0x202E, 0xFFFF, 0x24, 0x70, 0x434, 0xC, p2, 6, 5100);
  st = m->observed(5200);
  CHECK(st.song != first && st.song != 0);
  m->song(st, 5200);
  CHECK(m->last_result() == control::kWorked && strstr(got->notes, "control next worked: another song after 900 ms"));
  m->ask(6000);
  CHECK(got->count == 4); /* nothing waits */
  /* Pause: the track time stops; that shows kTickMs after its last tick,
   * later than 3 s after the press, and still counts. */
  m->on_most(0x202E, 0xFFFF, 0x24, 0x70, 0xC8E, 0xC, t3, 4, 7000);
  m->song(m->observed(7000), 7000);
  m->press(control::kPause, 7100);
  CHECK(got->count == 5 && got->last.fkt == 0xCCF);
  m->on_most(0x202E, 0xFFFF, 0x24, 0x70, 0xC8E, 0xC, t4, 4, 8000);
  m->song(m->observed(8000), 8000);
  /* Pressed again while the player still ticks: nothing sent (a second
   * toggle would undo the first). */
  m->press(control::kPause, 10000);
  CHECK(got->count == 5);
  m->song(m->observed(10400), 10400);
  CHECK(m->last_result() == control::kIdle);
  m->song(m->observed(10600), 10600);
  CHECK(m->last_result() == control::kWorked && strstr(got->notes, "control pause worked: paused after 3500 ms"));
  delete m;

  /* No song known before (no TrackPosition yet): the first is no change. */
  control::Controller* n = new control::Controller;
  n->init(&fake_send, &fake_note, got);
  got->notes[0] = 0;
  n->on_most(0x202E, 0xFFFF, 0x24, 0x70, 0xC8E, 0xC, t1, 4, 100);
  n->song(n->observed(200), 200);
  n->on_most(0x202E, 0xFFFF, 0x24, 0x70, 0x434, 0xC, p1, 6, 300);
  n->song(n->observed(400), 400);
  CHECK(!strstr(got->notes, "another song"));
  /* A command the package may not send (its MOST tx rules) is not learned,
   * and one kept by an older version is forgotten. */
  const uint8_t one[1] = {1};
  n->on_most(0x2024, 0x202E, 0x24, 0x70, 0xC8F, 0, one, 1, 500);
  n->on_most(0x202E, 0xFFFF, 0x24, 0x70, 0x434, 0xC, p2, 6, 600);
  n->song(n->observed(700), 700);
  CHECK(strstr(got->notes, "another song") && !n->learned(control::kNext));
  n->load("next C8F 0 01 ok\nprev C91 0 - ok\n");
  CHECK(!n->learned(control::kNext) && n->learned(control::kPrev));
  CHECK(strstr(got->notes, "control next: C8F 0 01 forgotten (not a function the package may send to)"));
  CHECK(n->take_changed());
  delete n;
  delete got;
}

static void test_icons() {
  const int n = 40;
  unsigned char* px = static_cast<unsigned char*>(malloc(n * n * 4));
  for (int i = 0; i < icons::kIcons; ++i) {
    memset(px, 0x55, n * n * 4);
    icons::draw(static_cast<icons::Icon>(i), n, px);
    int solid = 0, part = 0;
    bool white = true;
    for (int k = 0; k < n * n; ++k) {
      const unsigned char* p = px + k * 4;
      if (p[0] != 255 || p[1] != 255 || p[2] != 255) white = false;
      if (p[3] == 255) ++solid;
      else if (p[3]) ++part;
    }
    CHECK(white);
    CHECK(solid > n * n / 10);  // a real shape
    CHECK(solid < n * n * 3 / 4);
    CHECK(part > 0);            // smoothed edges
    CHECK(px[3] == 0);          // corners clear
    CHECK(px[(n * n - 1) * 4 + 3] == 0);
  }
  // Play's point is to the right, previous's to the left; pause's gap is clear.
  icons::draw(icons::kPlay, n, px);
  int mid = n / 2;
  CHECK(px[(mid * n + n * 7 / 20) * 4 + 3] == 255);
  CHECK(px[(n / 4 * n + n * 7 / 10) * 4 + 3] == 0);
  icons::draw(icons::kPause, n, px);
  CHECK(px[(mid * n + mid) * 4 + 3] == 0);
  CHECK(px[(mid * n + n * 17 / 50) * 4 + 3] == 255);
  free(px);
}

/* The title probe (the debug build's): what it logs, and its limits, with
 * a clock of our own. */
struct ProbeLines {
  char text[64][400];
  size_t count;
  size_t total;
};
static void probe_sink(void* context, const char* line) {
  ProbeLines* l = static_cast<ProbeLines*>(context);
  if (l->count < 64) snprintf(l->text[l->count++], sizeof(l->text[0]), "%s", line);
  ++l->total;
}
static bool probe_has(const ProbeLines& l, const char* line) {
  for (size_t i = 0; i < l.count; ++i)
    if (!strcmp(l.text[i], line)) return true;
  return false;
}
static size_t probe_starting(const ProbeLines& l, const char* start) {
  size_t n = 0;
  for (size_t i = 0; i < l.count; ++i)
    if (!strncmp(l.text[i], start, strlen(start))) ++n;
  return n;
}
/* A UTF-16 MOST string after a byte, as AuxiliaryInput's CE4 has it. */
static size_t probe_track(uint8_t* out, const char* ascii) {
  size_t at = 0;
  out[at++] = 0x01;
  out[at++] = 0x00;
  for (const char* p = ascii; *p; ++p) {
    out[at++] = 0;
    out[at++] = static_cast<uint8_t>(*p);
  }
  out[at++] = 0;
  out[at++] = 0;
  return at;
}

static void test_probe() {
  CHECK(probe::in_policy(0x24, 0x53, 0xCE4));
  CHECK(probe::in_policy(0x24, 0x70, 0xC9D));
  CHECK(probe::in_policy(0x82, 0x00, 0x210));
  CHECK(probe::in_policy(0x31, 0x02, 0x434));
  CHECK(!probe::in_policy(0x31, 0x02, 0xCE4));
  CHECK(!probe::in_policy(0x24, 0x70, 0xD00));
  CHECK(!probe::in_policy(0x52, 0x01, 0xCFF));
  char q[64];
  probe::quote(q, sizeof(q), "a\"b\\c\x01", 80);
  CHECK(!strcmp(q, "\"a\\\"b\\\\c\\x01\""));
  probe::quote(q, sizeof(q), "\xE4\xB8\x80\xE4\xBA\x8C\xE4\xB8\x89", 2); /* three Chinese characters */
  CHECK(!strcmp(q, "\"\xE4\xB8\x80\xE4\xBA\x8C\"..."));
  probe::quote(q, sizeof(q), "\xC2\x85x", 80);
  CHECK(!strcmp(q, "\"\\u0085x\""));

  static ProbeLines lines;
  memset(&lines, 0, sizeof(lines));
  static probe::Probe p;
  p.init(&probe_sink, &lines);
  uint64_t t = 1000;
  p.tick(t);
  uint8_t data[128];
  /* A title in policy, again unchanged, then another; one outside. */
  size_t n = probe_track(data, "First line");
  p.most(0x24, 0x53, 0xCE4, 0xC, data, n, t);
  p.most(0x24, 0x53, 0xCE4, 0xC, data, n, t + 10);
  n = probe_track(data, "Second line");
  p.most(0x24, 0x53, 0xCE4, 0xC, data, n, t + 20);
  p.most(0x40, 0x01, 0x123, 0xC, data, n, t + 30);
  CHECK(probe_has(lines, "probe text 24.53.CE4 in-policy op c \"First line\""));
  CHECK(probe_has(lines, "probe text 24.53.CE4 in-policy op c \"Second line\""));
  CHECK(probe_has(lines, "probe text 40.01.123 outside op c \"Second line\""));
  CHECK(probe_starting(lines, "probe text 24.53.CE4") == 2);
  /* Emptied by a Status without texts. */
  const uint8_t empty[] = {0x01};
  p.most(0x24, 0x53, 0xCE4, 0xC, empty, 1, t + 40);
  CHECK(probe_has(lines, "probe text 24.53.CE4 in-policy op c \"\""));
  /* C9D: its bytes, once per payload. */
  const uint8_t info[] = {0x00, 0x01, 0x02, 0xFF};
  p.most(0x24, 0x70, 0xC9D, 0xC, info, sizeof(info), t + 50);
  p.most(0x24, 0x70, 0xC9D, 0xC, info, sizeof(info), t + 60);
  CHECK(probe_has(lines, "probe hex 24.70.C9D in-policy op c 4 bytes: 00 01 02 ff"));
  CHECK(probe_starting(lines, "probe hex 24.70.C9D") == 1);
  /* A long one: its first 48 bytes. */
  uint8_t big[60];
  for (size_t i = 0; i < sizeof(big); ++i) big[i] = static_cast<uint8_t>(0x80 + i);
  p.most(0x24, 0x70, 0xC9D, 0xC, big, sizeof(big), t + 70);
  CHECK(probe_starting(lines, "probe hex 24.70.C9D in-policy op c 60 bytes: 80 81 ") == 1);
  CHECK(strstr(lines.text[lines.count - 1], " af ...") != NULL);
  /* A track function without a text: its bytes too; the cluster's terminal
   * and the track time: nothing. */
  const uint8_t position[] = {0, 0, 0, 2};
  p.most(0x24, 0x70, 0x434, 0xC, position, sizeof(position), t + 80);
  CHECK(probe_has(lines, "probe hex 24.70.434 in-policy op c 4 bytes: 00 00 00 02"));
  size_t before = lines.total;
  n = probe_track(data, "Drawn");
  p.most(0x82, 0x00, 0x210, 0xD, data, n, t + 90);
  p.most(0x24, 0x70, 0xC8E, 0xC, data, n, t + 90);
  CHECK(lines.total == before);
  /* Car data, the player, the source shown. */
  p.cds("entertainment.md.statusMetaInfo", "{\"title\":\"X\"}", t + 100);
  p.cds("entertainment.md.statusMetaInfo", "{\"title\":\"X\"}", t + 110);
  CHECK(probe_has(lines, "probe cds entertainment.md.statusMetaInfo \"{\\\"title\\\":\\\"X\\\"}\""));
  CHECK(probe_starting(lines, "probe cds ") == 1);
  p.song(0x70, true, true, 5, t + 120);
  p.song(0x70, true, true, 5, t + 130);
  p.song(0x70, true, true, 6, t + 140);
  p.song(0x70, true, false, 6, t + 150);
  CHECK(probe_has(lines, "probe song 24.70 playing"));
  CHECK(probe_has(lines, "probe song 24.70 another song"));
  CHECK(probe_has(lines, "probe song 24.70 paused"));
  CHECK(probe_starting(lines, "probe song ") == 3);
  p.showing("most 24.53.CE4 #1", t + 160);
  p.showing("most 24.53.CE4 #1", t + 170);
  CHECK(probe_has(lines, "probe showing most 24.53.CE4 #1"));
  CHECK(probe_starting(lines, "probe showing") == 1);

  /* 30 lines in 10 s: then dropped, said once the window ends; song lines
   * still go out. Lines so far in this window: 9. */
  const size_t in_window = lines.total - 3; /* the song lines are not counted */
  CHECK(in_window == 9);
  before = lines.total;
  for (int i = 0; i < 40; ++i) {
    char text[32];
    snprintf(text, sizeof(text), "Line %d", i);
    n = probe_track(data, text);
    p.most(0x24, 0x53, 0xCE4, 0xC, data, n, t + 200 + static_cast<uint64_t>(i));
  }
  CHECK(lines.total - before == 30 - in_window);
  p.song(0x70, true, true, 6, t + 300);
  CHECK(lines.total - before == 30 - in_window + 1);
  p.tick(t + 9000);
  CHECK(probe_starting(lines, "probe: ") == 0);
  p.tick(t + 10000);
  CHECK(!strcmp(lines.text[lines.count - 1], "probe: 19 lines dropped"));
  /* The 30 s summary: the keys that changed, the most first; dropped
   * changes counted. */
  p.tick(t + 30000);
  CHECK(strncmp(lines.text[lines.count - 1], "probe 30s: 24.53.CE4 x43, ", 26) == 0);
  CHECK(strstr(lines.text[lines.count - 1], "40.01.123 x1") != NULL);
  CHECK(strstr(lines.text[lines.count - 1], "cds entertainment.md.statusMetaInfo x1") != NULL);
  CHECK(strstr(lines.text[lines.count - 1], "C9D") == NULL); /* bytes are no text change */
  /* Nothing changed: no summary. */
  before = lines.total;
  p.tick(t + 60000);
  CHECK(lines.total == before);

  /* Off: silent. */
  p.set_on(false);
  n = probe_track(data, "Silent");
  p.most(0x24, 0x53, 0xCE4, 0xC, data, n, t + 61000);
  p.song(0x70, true, false, 7, t + 61000);
  p.tick(t + 100000);
  CHECK(lines.total == before);
  p.set_on(true);

  /* 3000 lines a run, the last says so; then nothing. */
  static probe::Probe q2;
  static ProbeLines many;
  memset(&many, 0, sizeof(many));
  q2.init(&probe_sink, &many);
  for (int i = 0; i < 3100; ++i) q2.song(i % 2 ? 0x70 : 0x71, true, true, 0, static_cast<uint64_t>(i));
  CHECK(many.total == 3000);
  CHECK(q2.lines() == 3000);
  CHECK(!q2.on());
}

int main() {
  test_split();
  test_scroller();
  test_copy();
  test_extract();
  test_json();
  test_candidates();
  test_music();
  test_report();
  test_control();
  test_observed();
  test_icons();
  test_probe();
  if (failures) {
    fprintf(stderr, "%d failures\n", failures);
    return 1;
  }
  printf("unit tests: OK\n");
  return 0;
}
