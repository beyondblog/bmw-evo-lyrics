// SPDX-License-Identifier: MPL-2.0
/* The application's screen: a music page of its own LVGL objects on a
 * nbt::ui::Surface (docs/ui.md, "Drawing"), filled from the service's report.
 *
 *   +-----------+  正在播放                           (|<)  (>||)  (>|)
 *   |           |
 *   |     ♪     |
 *   |           |  the line before                  (dim)
 *   |           |  THE LINE NOW, LARGE, ON TWO LINES  (slides in)
 *   +-----------+
 *   ||||||||||||||||||||||||||||||||||||||||||||||||||  (made-up waveform)
 *
 * Whether it plays comes from MOST (the player's track time); the song's
 * name, artist, album, position and artwork are not known (0.3.5 and before
 * read them from PPS), so the page shows a note in place of the artwork and
 * no progress.
 *
 * The lyrics draw with Noto Sans SC from the package's assets (Tiny TTF:
 * any character), else with the bitmap fonts built in: the screen's alone;
 * the cluster draws with its own characters. The waveform is made up
 * (music::wave): no sound reaches an application. */
#ifndef LYRICS_PLAYER_HPP
#define LYRICS_PLAYER_HPP

#include <stddef.h>
#include <stdint.h>

#include "control.hpp"
#include "lvgl.h"
#include "nbt/ui/nav.hpp"
#include "report.hpp"

namespace player {

class Player {
 public:
  Player();
  /* The font files in `assets` (NBT_ASSETS_DIR; NULL or "" for none). Call
   * before build(); logs what it found. */
  void load_fonts(const char* assets);
  /* Makes the objects on `screen`, `w` x `h` pixels. */
  void build(lv_obj_t* screen, int w, int h);
  /* Shows `r` (NULL: no report yet; `missing`: none for long). Returns how
   * many ms until it wants another frame. */
  unsigned update(const report::Report* r, bool missing, uint64_t now_ms);
  bool built() const { return built_; }

  /* A move of the controller, a finger or a key: the button it presses
   * (`*kind`, true), else false. The knob moves between the buttons, a tilt
   * left or right skips, a push or a tap presses. `r`: the latest report
   * (NULL: none), to tell play from pause. */
  bool input(const nbt::ui::NavEvent& event, const report::Report* r, uint64_t now_ms, control::Kind* kind);

 private:
  enum { kBars = 72, kArtSide = 288 };
  int S(int v) const { return v * width_ / 1280; }
  void set_text(lv_obj_t* label, char* shown, size_t size, const char* text);
  void set_line(const char* line, const char* previous, bool hint, uint64_t now_ms);
  void show_focus();
  bool playing_shown(const report::Report* r, uint64_t now_ms) const;

  bool built_;
  int width_, height_;
  /* Fonts: Tiny TTF from the assets, or the built-in bitmaps. */
  unsigned char* regular_data_;
  unsigned char* bold_data_;
  size_t regular_size_, bold_size_;
  const lv_font_t *f_line_, *f_prev_, *f_name_, *f_meta_, *f_small_, *f_note_;
  /* Objects. */
  lv_obj_t *art_box_, *art_note_;
  enum { kButtons = 3 };
  lv_obj_t* buttons_[kButtons];
  lv_obj_t* icons_[kButtons];
  enum { kIconImages = 4 }; /* icons::kIcons */
  unsigned char* icon_pixels_[kIconImages];
  int icon_side_[kIconImages];
  lv_image_dsc_t icon_dsc_[kIconImages];
  int button_x_[kButtons], button_y_[kButtons], button_size_[kButtons];
  int focus_;
  uint64_t flash_until_[kButtons];
  /* After a press: the icon the press asks for, until the report agrees. */
  int wanted_playing_; /* -1 none, 0 paused, 1 playing */
  uint64_t wanted_until_;
  unsigned presses_seen_;
  uint64_t hint_until_;
  char hint_[160];
  bool icon_playing_;
  lv_obj_t *app_, *name_, *meta_, *prev_, *line_;
  lv_obj_t* bars_[kBars];
  int bar_h_[kBars];
  int line_y_, prev_y_, wave_y_, wave_max_;
  /* What is shown. */
  char s_app_[160], s_name_[report::kText], s_meta_[2 * report::kText + 8];
  char s_prev_[report::kText], s_line_[report::kText];
  uint64_t line_at_;
  bool animating_;
  uint32_t seed_;
  uint64_t wave_t_, wave_at_;
};

}  // namespace player

#endif  // LYRICS_PLAYER_HPP
