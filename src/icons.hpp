// SPDX-License-Identifier: MPL-2.0
/* The playback buttons' icons, flat: triangles and rounded bars drawn at the
 * size they show, smoothed (16 samples a pixel), white with their coverage
 * as alpha, as LVGL's ARGB8888 (B, G, R, A bytes). Pure: host-tested. */
#ifndef LYRICS_ICONS_HPP
#define LYRICS_ICONS_HPP

#include <stddef.h>
#include <stdint.h>

namespace icons {

enum Icon { kPrev = 0, kPlay = 1, kPause = 2, kNext = 3, kIcons = 4 };

/* `out`: size * size * 4 bytes. */
void draw(Icon icon, int size, unsigned char* out);

}  // namespace icons

#endif  // LYRICS_ICONS_HPP
