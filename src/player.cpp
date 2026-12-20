// SPDX-License-Identifier: MPL-2.0
#include "player.hpp"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "artwork.hpp"
#include "icons.hpp"
#include "lyrics.hpp"
#include "music.hpp"
#include "nbt/app/log.hpp"
#include "nbt/ui/text.hpp"
#include "text.hpp"

extern "C" {
extern const lv_font_t lyrics_fonts_sc_18, lyrics_fonts_sc_24, lyrics_fonts_sc_28, lyrics_fonts_sc_36,
    lyrics_fonts_sc_48;
}

namespace player {

namespace {

const uint32_t kBackTop = 0x1d1236, kBackBottom = 0x07060d;
const uint32_t kWhite = 0xffffff, kMuted = 0xa99cc4, kDim = 0x8a7fa3;
const uint32_t kPurple = 0x8b5cf6, kPink = 0xd9468f, kOrange = 0xf59e0b;
const uint32_t kTrack = 0x3a2d55;

/* A whole file in memory; NULL when absent. */
unsigned char* read_all(const char* path, size_t* size) {
  const int fd = open(path, O_RDONLY);
  if (fd < 0) return NULL;
  struct stat st;
  if (fstat(fd, &st) != 0 || st.st_size <= 0 || st.st_size > (32 << 20)) {
    close(fd);
    return NULL;
  }
  *size = static_cast<size_t>(st.st_size);
  unsigned char* data = static_cast<unsigned char*>(malloc(*size));
  size_t at = 0;
  while (data && at < *size) {
    const ssize_t got = read(fd, data + at, *size - at);
    if (got <= 0) break;
    at += static_cast<size_t>(got);
  }
  close(fd);
  if (!data || at != *size) {
    free(data);
    return NULL;
  }
  return data;
}

/* `a` to `b` at k/1000. */
uint32_t mix(uint32_t a, uint32_t b, int k) {
  uint32_t out = 0;
  for (int shift = 0; shift <= 16; shift += 8) {
    const int ca = static_cast<int>((a >> shift) & 0xff), cb = static_cast<int>((b >> shift) & 0xff);
    out |= static_cast<uint32_t>(ca + (cb - ca) * k / 1000) << shift;
  }
  return out;
}

lv_obj_t* plain(lv_obj_t* parent, int x, int y, int w, int h, uint32_t color, int radius) {
  lv_obj_t* o = lv_obj_create(parent);
  lv_obj_remove_style_all(o);
  lv_obj_set_scrollable(o, false);
  lv_obj_set_clickable(o, false);
  lv_obj_set_pos(o, x, y);
  lv_obj_set_size(o, w, h);
  lv_obj_set_style_bg_color(o, lv_color_hex(color), 0);
  lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(o, radius, 0);
  return o;
}

lv_obj_t* text(lv_obj_t* parent, const lv_font_t* font, uint32_t color, int x, int y, int w, lv_label_long_mode_t mode) {
  lv_obj_t* o = lv_label_create(parent);
  lv_obj_set_style_text_font(o, font, 0);
  lv_obj_set_style_text_color(o, lv_color_hex(color), 0);
  lv_obj_set_pos(o, x, y);
  lv_obj_set_width(o, w);
  lv_label_set_long_mode(o, mode);
  /* One line, cut with dots, never wrapped onto the next row (the label's
   * height grows with its text otherwise); line_ sets two lines itself. */
  if (mode == LV_LABEL_LONG_MODE_DOTS || mode == LV_LABEL_LONG_MODE_CLIP) lv_obj_set_height(o, lv_font_get_line_height(font));
  lv_label_set_text(o, "");
  return o;
}

/* 0..1000 eased out (a cubic), for 0..1000 of the way. */
int ease_out(int k) {
  const long u = 1000 - k;
  return static_cast<int>(1000 - u * u * u / 1000000);
}

}  // namespace

Player::Player()
    : built_(false), width_(1280), height_(480), regular_data_(NULL), bold_data_(NULL), regular_size_(0),
      bold_size_(0), f_line_(NULL), f_prev_(NULL), f_name_(NULL), f_meta_(NULL), f_small_(NULL), f_note_(NULL),
      art_box_(NULL), art_image_(NULL), art_note_(NULL), focus_(1), wanted_playing_(-1), wanted_until_(0),
      presses_seen_(0), hint_until_(0), icon_playing_(false), app_(NULL), name_(NULL), meta_(NULL),
      prev_(NULL), line_(NULL), track_(NULL), fill_(NULL), knob_(NULL), elapsed_(NULL), total_(NULL), line_y_(0),
      prev_y_(0), wave_y_(0), wave_max_(0), track_x_(0), track_w_(0), fill_w_(-1), art_id_(0), art_pixels_(NULL),
      art_shown_(false), line_at_(0), animating_(false), seed_(0), wave_t_(0), wave_at_(0) {
  memset(bars_, 0, sizeof(bars_));
  memset(buttons_, 0, sizeof(buttons_));
  memset(icons_, 0, sizeof(icons_));
  memset(icon_pixels_, 0, sizeof(icon_pixels_));
  memset(icon_side_, 0, sizeof(icon_side_));
  memset(icon_dsc_, 0, sizeof(icon_dsc_));
  memset(flash_until_, 0, sizeof(flash_until_));
  hint_[0] = 0;
  memset(bar_h_, 0, sizeof(bar_h_));
  memset(&art_dsc_, 0, sizeof(art_dsc_));
  s_app_[0] = s_name_[0] = s_meta_[0] = s_prev_[0] = s_line_[0] = 0;
  s_elapsed_[0] = s_total_[0] = art_path_[0] = 0;
}

void Player::load_fonts(const char* assets) {
  if (!assets || !*assets) {
    nbt::app::log_info("fonts: no assets folder, the built-in characters only");
    return;
  }
  char path[512];
  snprintf(path, sizeof(path), "%s/fonts/NotoSansSC-Regular.otf", assets);
  regular_data_ = read_all(path, &regular_size_);
  snprintf(path, sizeof(path), "%s/fonts/NotoSansSC-Bold.otf", assets);
  bold_data_ = read_all(path, &bold_size_);
  nbt::app::log_info("fonts: %s regular %u bytes, bold %u bytes", assets, static_cast<unsigned>(regular_size_),
                     static_cast<unsigned>(bold_size_));
}

void Player::build(lv_obj_t* screen, int w, int h) {
  width_ = w > 0 ? w : 1280;
  height_ = h > 0 ? h : 480;
  /* The fonts, once (LVGL is up now). */
  if (!f_line_) {
    const unsigned char* bold = bold_data_ ? bold_data_ : regular_data_;
    const size_t bold_size = bold_data_ ? bold_size_ : regular_size_;
    lv_font_t* line = bold ? lv_tiny_ttf_create_data_ex(bold, bold_size, S(48), LV_FONT_KERNING_NONE, 96) : NULL;
    lv_font_t* name = bold ? lv_tiny_ttf_create_data_ex(bold, bold_size, S(40), LV_FONT_KERNING_NONE, 48) : NULL;
    lv_font_t* prev = regular_data_ ? lv_tiny_ttf_create_data_ex(regular_data_, regular_size_, S(30), LV_FONT_KERNING_NONE, 64) : NULL;
    lv_font_t* meta = regular_data_ ? lv_tiny_ttf_create_data_ex(regular_data_, regular_size_, S(26), LV_FONT_KERNING_NONE, 64) : NULL;
    lv_font_t* small = regular_data_ ? lv_tiny_ttf_create_data_ex(regular_data_, regular_size_, S(22), LV_FONT_KERNING_NONE, 64) : NULL;
    lv_font_t* note = regular_data_ ? lv_tiny_ttf_create_data_ex(regular_data_, regular_size_, S(150), LV_FONT_KERNING_NONE, 2) : NULL;
    if (line) line->fallback = &lyrics_fonts_sc_48;
    if (name) name->fallback = &lyrics_fonts_sc_36;
    if (prev) prev->fallback = &lyrics_fonts_sc_28;
    if (meta) meta->fallback = &lyrics_fonts_sc_24;
    if (small) small->fallback = &lyrics_fonts_sc_18;
    f_line_ = line ? line : &lyrics_fonts_sc_48;
    f_name_ = name ? name : &lyrics_fonts_sc_36;
    f_prev_ = prev ? prev : &lyrics_fonts_sc_28;
    f_meta_ = meta ? meta : &lyrics_fonts_sc_24;
    f_small_ = small ? small : &lyrics_fonts_sc_18;
    f_note_ = note;
    nbt::app::log_info("fonts: %s", line && prev ? "Noto Sans SC (any character)" : "built in (common characters)");
  }

  lv_obj_clean(screen);
  lv_obj_set_scrollable(screen, false);
  lv_obj_set_style_bg_color(screen, lv_color_hex(kBackTop), 0);
  lv_obj_set_style_bg_grad_color(screen, lv_color_hex(kBackBottom), 0);
  lv_obj_set_style_bg_grad_dir(screen, LV_GRAD_DIR_VER, 0);
  lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
  /* A soft glow behind the artwork. */
  lv_obj_t* glow = plain(screen, S(36), S(36), S(328), S(328), kPurple, S(40));
  lv_obj_set_style_bg_opa(glow, LV_OPA_20, 0);

  /* The artwork, or a gradient with a note. */
  const int art = S(kArtSide), ax = S(56), ay = S(56);
  art_box_ = plain(screen, ax, ay, art, art, kPurple, S(28));
  lv_obj_set_style_bg_grad_color(art_box_, lv_color_hex(kPink), 0);
  lv_obj_set_style_bg_grad_dir(art_box_, LV_GRAD_DIR_VER, 0);
  if (f_note_) {
    art_note_ = lv_label_create(art_box_);
    lv_obj_set_style_text_font(art_note_, f_note_, 0);
    lv_label_set_text(art_note_, "\xe2\x99\xaa"); /* ♪ */
  } else {
    art_note_ = lv_label_create(art_box_);
    lv_obj_set_style_text_font(art_note_, &lv_font_montserrat_48, 0);
    lv_label_set_text(art_note_, LV_SYMBOL_AUDIO);
  }
  lv_obj_set_style_text_color(art_note_, lv_color_hex(kWhite), 0);
  lv_obj_set_style_text_opa(art_note_, LV_OPA_80, 0);
  lv_obj_center(art_note_);
  art_image_ = lv_image_create(screen);
  lv_obj_set_pos(art_image_, ax, ay);
  lv_obj_set_hidden(art_image_, true);
  art_shown_ = false;
  if (art_pixels_ && art_dsc_.data) {
    lv_image_set_src(art_image_, &art_dsc_);
    lv_obj_set_hidden(art_image_, false);
    lv_obj_set_hidden(art_box_, true);
    art_shown_ = true;
  }

  /* The right column. */
  const int x = S(392), cw = width_ - x - S(56);
  /* The buttons, at the top right, flat: previous and next bare icons,
   * play or pause a plain disc of the accent colour. */
  const int small = S(72), big = S(84), spacing = S(14), top = S(40);
  button_size_[2] = small;
  button_x_[2] = width_ - S(48) - small;
  button_size_[1] = big;
  button_x_[1] = button_x_[2] - spacing - big;
  button_size_[0] = small;
  button_x_[0] = button_x_[1] - spacing - small;
  /* The icons, drawn once at their size. */
  const int icon_px[icons::kIcons] = {S(46), S(44), S(42), S(46)};
  for (int k = 0; k < icons::kIcons; ++k) {
    const size_t bytes = static_cast<size_t>(icon_px[k]) * icon_px[k] * 4;
    if (!icon_pixels_[k] || icon_side_[k] != icon_px[k]) {
      free(icon_pixels_[k]);
      icon_pixels_[k] = static_cast<unsigned char*>(malloc(bytes));
      icon_side_[k] = icon_px[k];
      if (!icon_pixels_[k]) continue;
      icons::draw(static_cast<icons::Icon>(k), icon_px[k], icon_pixels_[k]);
    }
    lv_image_dsc_t& d = icon_dsc_[k];
    memset(&d, 0, sizeof(d));
    d.header.magic = LV_IMAGE_HEADER_MAGIC;
    d.header.cf = LV_COLOR_FORMAT_ARGB8888;
    d.header.w = static_cast<uint32_t>(icon_px[k]);
    d.header.h = static_cast<uint32_t>(icon_px[k]);
    d.header.stride = static_cast<uint32_t>(icon_px[k] * 4);
    d.data_size = static_cast<uint32_t>(bytes);
    d.data = icon_pixels_[k];
  }
  static const icons::Icon kIconOf[kButtons] = {icons::kPrev, icons::kPlay, icons::kNext};
  for (int i = 0; i < kButtons; ++i) {
    button_y_[i] = top + (big - button_size_[i]) / 2;
    buttons_[i] = plain(screen, button_x_[i], button_y_[i], button_size_[i], button_size_[i], i == 1 ? kPurple : kWhite,
                        button_size_[i] / 2);
    if (i != 1) lv_obj_set_style_bg_opa(buttons_[i], LV_OPA_TRANSP, 0);
    /* The focus: a soft halo round the disc, a faint disc behind an icon. */
    lv_obj_set_style_outline_color(buttons_[i], lv_color_hex(kPurple), 0);
    lv_obj_set_style_outline_opa(buttons_[i], LV_OPA_30, 0);
    lv_obj_set_style_outline_width(buttons_[i], 0, 0);
    lv_obj_set_style_outline_pad(buttons_[i], S(5), 0);
    icons_[i] = lv_image_create(buttons_[i]);
    if (icon_pixels_[kIconOf[i]]) lv_image_set_src(icons_[i], &icon_dsc_[kIconOf[i]]);
    if (i != 1) lv_obj_set_style_image_opa(icons_[i], LV_OPA_90, 0);
    lv_obj_center(icons_[i]);
  }
  icon_playing_ = false;
  show_focus();
  const int text_w = button_x_[0] - x - S(24);
  app_ = text(screen, f_small_, kMuted, x, S(54), text_w, LV_LABEL_LONG_MODE_DOTS);
  name_ = text(screen, f_name_, kWhite, x, S(86), text_w, LV_LABEL_LONG_MODE_DOTS);
  meta_ = text(screen, f_meta_, kMuted, x, S(140), cw, LV_LABEL_LONG_MODE_DOTS);
  (void)cw;
  prev_y_ = S(192);
  prev_ = text(screen, f_prev_, kDim, x, prev_y_, cw, LV_LABEL_LONG_MODE_DOTS);
  lv_obj_set_style_text_opa(prev_, LV_OPA_60, 0);
  line_y_ = S(230);
  line_ = text(screen, f_line_, kWhite, x, line_y_, cw, LV_LABEL_LONG_MODE_DOTS);
  /* Two lines at most, the second cut with dots. */
  lv_obj_set_height(line_, 2 * lv_font_get_line_height(f_line_));

  /* The waveform: bars from purple to orange, centred on a line. */
  const int bar_w = S(10), gap = S(6), step = bar_w + gap;
  const int total = kBars * step - gap;
  const int x0 = (width_ - total) / 2;
  wave_y_ = S(402);
  wave_max_ = S(44);
  for (int i = 0; i < kBars; ++i) {
    const int k = i * 1000 / (kBars - 1);
    const uint32_t color = k < 500 ? mix(kPurple, kPink, k * 2) : mix(kPink, kOrange, (k - 500) * 2);
    bar_h_[i] = S(4);
    bars_[i] = plain(screen, x0 + i * step, wave_y_ - bar_h_[i] / 2, bar_w, bar_h_[i], color, S(5));
  }

  /* The progress: times at each end, the bar between. */
  const int ty = S(436);
  elapsed_ = text(screen, f_small_, kMuted, S(56), ty, S(100), LV_LABEL_LONG_MODE_CLIP);
  total_ = text(screen, f_small_, kMuted, width_ - S(56) - S(100), ty, S(100), LV_LABEL_LONG_MODE_CLIP);
  lv_obj_set_style_text_align(total_, LV_TEXT_ALIGN_RIGHT, 0);
  track_x_ = S(170);
  track_w_ = width_ - 2 * track_x_;
  track_ = plain(screen, track_x_, S(448), track_w_, S(6), kTrack, S(3));
  fill_ = plain(screen, track_x_, S(448), 0, S(6), kPurple, S(3));
  lv_obj_set_style_bg_grad_color(fill_, lv_color_hex(kOrange), 0);
  lv_obj_set_style_bg_grad_dir(fill_, LV_GRAD_DIR_HOR, 0);
  knob_ = plain(screen, track_x_ - S(8), S(443), S(16), S(16), kWhite, S(8));
  fill_w_ = -1;

  /* Everything shown again. */
  s_app_[0] = s_name_[0] = s_meta_[0] = s_prev_[0] = s_line_[0] = 0;
  s_elapsed_[0] = s_total_[0] = 0;
  animating_ = false;
  built_ = true;
}

void Player::set_text(lv_obj_t* label, char* shown, size_t size, const char* value) {
  if (!strcmp(shown, value)) return;
  lyrics::copy_text(shown, size, value);
  lv_label_set_text(label, value);
}

void Player::set_line(const char* line, const char* previous, bool hint, uint64_t now_ms) {
  if (!strcmp(s_line_, line)) return;
  snprintf(s_line_, sizeof(s_line_), "%s", line);
  lv_label_set_text(line_, line);
  lv_obj_set_style_text_font(line_, hint ? f_prev_ : f_line_, 0);
  lv_obj_set_style_text_color(line_, lv_color_hex(hint ? kDim : kWhite), 0);
  set_text(prev_, s_prev_, sizeof(s_prev_), previous);
  /* The new line slides up into place and appears. */
  line_at_ = now_ms;
  animating_ = true;
}

void Player::set_art(const report::Report* r) {
  const char* path = r ? r->artwork : "";
  const uint32_t id = r ? r->artwork_id : 0;
  if (!strcmp(path, art_path_) && id == art_id_) return;
  snprintf(art_path_, sizeof(art_path_), "%s", path);
  art_id_ = id;
  bool ok = false;
  if (*path) {
    const int side = S(kArtSide);
    if (!art_pixels_) art_pixels_ = static_cast<unsigned char*>(malloc(static_cast<size_t>(side) * side * 4));
    const char* why = "";
    int w = 0, h = 0;
    ok = art_pixels_ && artwork::load(path, side, S(28), art_pixels_, &why, &w, &h);
    if (ok) {
      nbt::app::log_info("artwork: %s, %dx%d, shown", path, w, h);
      memset(&art_dsc_, 0, sizeof(art_dsc_));
      art_dsc_.header.magic = LV_IMAGE_HEADER_MAGIC;
      art_dsc_.header.cf = LV_COLOR_FORMAT_ARGB8888;
      art_dsc_.header.w = static_cast<uint32_t>(side);
      art_dsc_.header.h = static_cast<uint32_t>(side);
      art_dsc_.header.stride = static_cast<uint32_t>(side * 4);
      art_dsc_.data_size = static_cast<uint32_t>(side * side * 4);
      art_dsc_.data = art_pixels_;
      /* The same buffer each time (LVGL's image cache keeps its address):
       * set again, drawn again. */
      lv_image_set_src(art_image_, NULL);
      lv_image_set_src(art_image_, &art_dsc_);
      lv_obj_invalidate(art_image_);
    } else {
      nbt::app::log_info("artwork: %s not shown: %s", path, why);
    }
  }
  if (!ok) lv_image_set_src(art_image_, NULL); /* the buffer stays, for the next */
  if (ok != art_shown_) {
    art_shown_ = ok;
    if (ok) {
      lv_obj_set_hidden(art_image_, false);
      lv_obj_set_hidden(art_box_, true);
    } else {
      lv_obj_set_hidden(art_image_, true);
      lv_obj_set_hidden(art_box_, false);
    }
  }
}

unsigned Player::update(const report::Report* r, bool missing, uint64_t now_ms) {
  if (!built_) return 200;
  char a[2 * report::kText + 8], b[160];
  const bool song = r && r->present && (r->name[0] || r->line[0]);
  const bool playing = r && report::playing(*r);
  const bool paused = r && report::paused(*r);

  /* The top line: the app and its state; the cluster's state. */
  if (song) {
    const char* state = playing ? txt::tr(txt::T_PLAYING) : paused ? txt::tr(txt::T_PAUSED) : r->status;
    if (r->app[0] && state[0])
      snprintf(b, sizeof(b), "%s · %s", r->app, state);
    else
      snprintf(b, sizeof(b), "%s", r->app[0] ? r->app : state);
  } else {
    snprintf(b, sizeof(b), "%s", txt::tr(txt::T_TITLE));
  }
  /* What a press did, when it did nothing: for a few seconds instead. */
  if (r && r->presses != presses_seen_) {
    presses_seen_ = r->presses;
    const char* why = !strcmp(r->result, "no-effect") ? txt::tr(txt::T_CTL_NO_EFFECT)
                      : !strcmp(r->result, "no-player") ? txt::tr(txt::T_CTL_NO_PLAYER)
                      : !strcmp(r->result, "not-sent")  ? txt::tr(txt::T_CTL_NOT_SENT)
                                                        : NULL;
    if (why) {
      snprintf(hint_, sizeof(hint_), "%s", why);
      hint_until_ = now_ms + 4000;
    }
    /* "sent" first, then the outcome: the same press, seen again. */
    if (!strcmp(r->result, "sent")) --presses_seen_;
  }
  const bool hinting = hint_until_ && now_ms < hint_until_;
  set_text(app_, s_app_, sizeof(s_app_), hinting ? hint_ : b);
  lv_obj_set_style_text_color(app_, lv_color_hex(hinting ? kOrange : kMuted), 0);

  /* The buttons: the middle one's icon, a press's flash. */
  const bool shows_playing = playing_shown(r, now_ms);
  if (shows_playing != icon_playing_) {
    icon_playing_ = shows_playing;
    const int k = shows_playing ? icons::kPause : icons::kPlay;
    if (icon_pixels_[k]) lv_image_set_src(icons_[1], &icon_dsc_[k]);
  }
  bool flashing = false;
  for (int i = 0; i < kButtons; ++i) {
    const bool on = flash_until_[i] && now_ms < flash_until_[i];
    if (flash_until_[i] && !on) {
      flash_until_[i] = 0;
      lv_obj_set_style_transform_scale(buttons_[i], 256, 0);
    }
    flashing = flashing || on;
  }

  /* The song, or what the screen waits for. */
  const char* name = "";
  const char* line = "";
  const char* previous = "";
  bool hint = false;
  a[0] = 0;
  if (!r) {
    name = txt::tr(missing ? txt::T_NO_REPORT : txt::T_STARTING);
    if (missing) snprintf(a, sizeof(a), "%s", txt::tr(txt::T_NO_REPORT_HINT));
  } else if (!song && !r->line[0]) {
    name = txt::tr(txt::T_WAITING);
    snprintf(a, sizeof(a), "%s", txt::tr(txt::T_WAITING_HINT));
  } else {
    name = r->name[0] ? r->name : "";
    if (r->artist[0] && r->album[0])
      snprintf(a, sizeof(a), "%s · %s", r->artist, r->album);
    else
      snprintf(a, sizeof(a), "%s", r->artist[0] ? r->artist : r->album);
    if (r->line[0] && (r->lyrics_on || !r->present || strcmp(r->line, r->name) != 0)) {
      line = r->line;
      previous = r->previous;
    } else if (r->present) {
      line = txt::tr(txt::T_LYRICS_OFF);
      hint = true;
    }
  }
  set_text(name_, s_name_, sizeof(s_name_), name);
  set_text(meta_, s_meta_, sizeof(s_meta_), a);
  set_line(line, previous, hint, now_ms);
  set_art(r);

  /* The line's entrance: 280 ms. */
  if (animating_) {
    const uint64_t t = now_ms - line_at_;
    const int k = t >= 280 ? 1000 : ease_out(static_cast<int>(t * 1000 / 280));
    lv_obj_set_y(line_, line_y_ + (1000 - k) * S(30) / 1000);
    lv_obj_set_style_opa(line_, static_cast<lv_opa_t>(k * 255 / 1000), 0);
    if (k >= 1000) animating_ = false;
  }

  /* The waveform: moving while it plays, settling when it does not. */
  const uint32_t seed = music::hash(r ? r->name : "");
  if (seed != seed_) seed_ = seed;
  if (wave_at_ && playing) wave_t_ += now_ms - wave_at_;
  wave_at_ = now_ms;
  bool moving = false;
  for (int i = 0; i < kBars; ++i) {
    int target = S(4);
    if (playing) target = S(4) + music::wave(static_cast<size_t>(i), kBars, wave_t_, seed_) * (wave_max_ - S(4)) / 1000;
    int h = bar_h_[i];
    if (h != target) {
      h = playing ? target : h + (target - h) / 3 + (target < h ? -1 : 1);
      if ((target - h) * (target - bar_h_[i]) < 0) h = target;
      bar_h_[i] = h;
      lv_obj_set_y(bars_[i], wave_y_ - h / 2);
      lv_obj_set_height(bars_[i], h);
      moving = true;
    }
  }

  /* The progress. */
  const uint32_t at = r && r->present ? report::position(*r, now_ms) : 0;
  const uint32_t length = r && r->present ? r->duration_ms : 0;
  if (length) {
    music::clock_text(at, b, sizeof(b));
    set_text(elapsed_, s_elapsed_, sizeof(s_elapsed_), b);
    music::clock_text(length, b, sizeof(b));
    set_text(total_, s_total_, sizeof(s_total_), b);
  } else {
    set_text(elapsed_, s_elapsed_, sizeof(s_elapsed_), song ? "0:00" : "");
    set_text(total_, s_total_, sizeof(s_total_), song ? "--:--" : "");
  }
  const int fill = length ? static_cast<int>(static_cast<uint64_t>(at) * track_w_ / length) : 0;
  if (fill != fill_w_) {
    fill_w_ = fill;
    lv_obj_set_width(fill_, fill);
    lv_obj_set_x(knob_, track_x_ + fill - S(8));
  }
  const bool show_bar = song && length;
  if (show_bar == lv_obj_is_hidden(knob_)) lv_obj_set_hidden(knob_, !show_bar);
  if (show_bar == lv_obj_is_hidden(fill_)) lv_obj_set_hidden(fill_, !show_bar);
  if (song == lv_obj_is_hidden(track_)) lv_obj_set_hidden(track_, !song);

  if (animating_ || playing || moving || flashing) return 40; /* 25 frames a second */
  return 250;
}

bool Player::playing_shown(const report::Report* r, uint64_t now_ms) const {
  const bool reported = r && report::playing(*r);
  if (wanted_playing_ >= 0 && now_ms < wanted_until_ && (wanted_playing_ == 1) != reported) return wanted_playing_ == 1;
  return reported;
}

void Player::show_focus() {
  for (int i = 0; i < kButtons; ++i)
    if (!buttons_[i]) continue;
    else if (i == 1) lv_obj_set_style_outline_width(buttons_[i], i == focus_ ? S(4) : 0, 0);
    else lv_obj_set_style_bg_opa(buttons_[i], i == focus_ ? LV_OPA_10 : LV_OPA_TRANSP, 0);
}

bool Player::input(const nbt::ui::NavEvent& e, const report::Report* r, uint64_t now_ms, control::Kind* kind) {
  if (!built_) return false;
  int pressed = -1;
  switch (e.key) {
    case nbt::ui::kNavPrev:
    case nbt::ui::kNavUp:
      focus_ = focus_ > 0 ? focus_ - 1 : 0;
      show_focus();
      return false;
    case nbt::ui::kNavNext:
    case nbt::ui::kNavDown:
      focus_ = focus_ < kButtons - 1 ? focus_ + 1 : kButtons - 1;
      show_focus();
      return false;
    case nbt::ui::kNavLeft:
      pressed = 0;
      break;
    case nbt::ui::kNavRight:
      pressed = 2;
      break;
    case nbt::ui::kNavSelect:
      pressed = focus_;
      break;
    case nbt::ui::kNavTap:
      for (int i = 0; i < kButtons; ++i) {
        const int pad = S(12);
        if (e.x >= button_x_[i] - pad && e.x < button_x_[i] + button_size_[i] + pad && e.y >= button_y_[i] - pad &&
            e.y < button_y_[i] + button_size_[i] + pad)
          pressed = i;
      }
      break;
    default:
      return false;
  }
  if (pressed < 0) return false;
  if (focus_ != pressed) {
    focus_ = pressed;
    show_focus();
  }
  flash_until_[pressed] = now_ms + 160;
  lv_obj_set_style_transform_pivot_x(buttons_[pressed], button_size_[pressed] / 2, 0);
  lv_obj_set_style_transform_pivot_y(buttons_[pressed], button_size_[pressed] / 2, 0);
  lv_obj_set_style_transform_scale(buttons_[pressed], 230, 0);
  if (pressed == 0) {
    *kind = control::kPrev;
  } else if (pressed == 2) {
    *kind = control::kNext;
  } else {
    const bool now_playing = playing_shown(r, now_ms);
    *kind = now_playing ? control::kPause : control::kPlay;
    wanted_playing_ = now_playing ? 0 : 1;
    wanted_until_ = now_ms + 3000;
  }
  return true;
}

}  // namespace player
