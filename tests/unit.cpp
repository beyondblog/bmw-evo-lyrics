// SPDX-License-Identifier: MPL-2.0
/* The pure parts: texts cut for the cluster, strings found in MOST payloads,
 * PPS objects and JSON read, the candidates and their choice. `make test`
 * runs it. */
#include <stdio.h>
#include <string.h>

#include "candidates.hpp"
#include "lyrics.hpp"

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

static void test_pps_json() {
  lyrics::Attr attrs[8];
  char object[32];
  const size_t n = lyrics::parse_pps("@nowplaying\ntitle::Hi: there\nduration:n:200\nmeta:json:{\"a\":\"b\"}\n", object,
                                     sizeof(object), attrs, 8);
  CHECK(n == 3);
  CHECK(!strcmp(object, "nowplaying"));
  CHECK(!strcmp(attrs[0].name, "title") && !strcmp(attrs[0].encoding, "") && !strcmp(attrs[0].value, "Hi: there"));
  CHECK(!strcmp(attrs[1].encoding, "n"));
  lyrics::Member m[4];
  CHECK(lyrics::json_strings("{\"title\":\"A \\\"q\\\"\",\"n\":3,\"artist\": \"B\"}", m, 4) == 2);
  CHECK(!strcmp(m[0].key, "title") && !strcmp(m[0].value, "A \"q\""));
  CHECK(!strcmp(m[1].key, "artist") && !strcmp(m[1].value, "B"));
  CHECK(lyrics::contains_any("/pps/services/IAP2/x", "foo|iap2"));
  CHECK(!lyrics::contains_any("/pps/system", "foo|iap2"));
}

static void test_candidates() {
  using namespace cand;
  CHECK(score_of(kMost, "most 24.53.CE4 #1") == 95);
  CHECK(score_of(kMost, "most 24.53.CE4 #2") == 85);
  CHECK(score_of(kMost, "most 82.00.210 #1") == 0);
  CHECK(score_of(kPps, "pps /pps/services/iap2/nowplaying#title") == 130);
  CHECK(score_of(kPps, "pps /pps/services/iap2/nowplaying#artist") == 0);
  CHECK(score_of(kPps, "pps /pps/x/metadata#md_title") == 110);
  CHECK(score_of(kCds, "cds entertainment.md.statusMetaInfo.title") == 70);
  CHECK(score_of(kCds, "cds entertainment.md.statusMetaInfo") == 25);

  Table& t = *new Table;
  CHECK(t.update(kMost, "most 24.53.CE4 #1", "one", 1000) == 2);
  CHECK(t.update(kMost, "most 24.53.CE4 #1", "one", 1100) == 0);
  CHECK(t.update(kMost, "most 24.53.CE4 #1", "two", 1200) == 1);
  CHECK(t.at(0).changes == 1);
  CHECK(t.update(kPps, "pps /p/nowplaying#title", "pps", 1300) == 2);
  /* The PPS title scores higher, but the MOST text changed lately. */
  CHECK(t.choose("", kAll, 2000) == 0);
  CHECK(t.update(kPps, "pps /p/nowplaying#title", "pps 2", 2100) == 1);
  CHECK(t.choose("", kAll, 2200) == 1);
  CHECK(t.choose("", kOnlyMost, 2200) == 0);
  CHECK(t.choose("most 24.53.CE4 #1", kAll, 2200) == 0);
  CHECK(t.choose("absent", kAll, 2200) == 1);
  /* Much later neither is fresh: the score decides. */
  CHECK(t.choose("", kAll, 2200 + 3600000) == 1);
  size_t order[4];
  CHECK(t.ordered(order, 4) == 2);
  CHECK(order[0] == 1 && order[1] == 0);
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
  delete &t;
}

int main() {
  test_split();
  test_copy();
  test_extract();
  test_pps_json();
  test_candidates();
  if (failures) {
    fprintf(stderr, "%d failures\n", failures);
    return 1;
  }
  printf("unit tests: OK\n");
  return 0;
}
