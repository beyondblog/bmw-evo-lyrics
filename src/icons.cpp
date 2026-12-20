// SPDX-License-Identifier: MPL-2.0
#include "icons.hpp"

#include <string.h>

namespace icons {

namespace {

/* Shapes in 1/1000 of the icon's side. */
struct Tri {
  int x0, y0, x1, y1, x2, y2;
};
struct Bar {
  int x0, y0, x1, y1, r;
};

/* Which side of the edge a-b point p lies on (twice the signed area). */
long side(long ax, long ay, long bx, long by, long px, long py) { return (bx - ax) * (py - ay) - (by - ay) * (px - ax); }

bool in_tri(const Tri& t, long x, long y) {
  const long a = side(t.x0, t.y0, t.x1, t.y1, x, y);
  const long b = side(t.x1, t.y1, t.x2, t.y2, x, y);
  const long c = side(t.x2, t.y2, t.x0, t.y0, x, y);
  return (a >= 0 && b >= 0 && c >= 0) || (a <= 0 && b <= 0 && c <= 0);
}

bool in_bar(const Bar& b, long x, long y) {
  if (x < b.x0 || x > b.x1 || y < b.y0 || y > b.y1) return false;
  /* The corners rounded. */
  const long cx = x < b.x0 + b.r ? b.x0 + b.r : x > b.x1 - b.r ? b.x1 - b.r : x;
  const long cy = y < b.y0 + b.r ? b.y0 + b.r : y > b.y1 - b.r ? b.y1 - b.r : y;
  return (x - cx) * (x - cx) + (y - cy) * (y - cy) <= static_cast<long>(b.r) * b.r;
}

/* Each icon: up to two triangles and two bars (an unused one is empty). */
struct Shape {
  Tri tri[2];
  int tris;
  Bar bar[2];
  int bars;
};

const Shape kShapes[kIcons] = {
    /* Previous: a bar, then a triangle pointing left. */
    {{{790, 200, 790, 800, 320, 500}, {0, 0, 0, 0, 0, 0}}, 1, {{190, 200, 300, 800, 50}, {0, 0, 0, 0, 0}}, 1},
    /* Play: a triangle pointing right, a little right of the middle (it looks centred). */
    {{{330, 200, 330, 800, 800, 500}, {0, 0, 0, 0, 0, 0}}, 1, {{0, 0, 0, 0, 0}, {0, 0, 0, 0, 0}}, 0},
    /* Pause: two rounded bars. */
    {{{0, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0}}, 0, {{250, 190, 430, 810, 60}, {570, 190, 750, 810, 60}}, 2},
    /* Next: a triangle pointing right, then a bar. */
    {{{210, 200, 210, 800, 680, 500}, {0, 0, 0, 0, 0, 0}}, 1, {{700, 200, 810, 800, 50}, {0, 0, 0, 0, 0}}, 1},
};

}  // namespace

void draw(Icon icon, int size, unsigned char* out) {
  const Shape& s = kShapes[icon];
  for (int y = 0; y < size; ++y)
    for (int x = 0; x < size; ++x) {
      int hits = 0;
      for (int sy = 0; sy < 4; ++sy)
        for (int sx = 0; sx < 4; ++sx) {
          /* The sample in 1/1000 of the side. */
          const long px = (static_cast<long>(x) * 8 + sx * 2 + 1) * 1000 / (8L * size);
          const long py = (static_cast<long>(y) * 8 + sy * 2 + 1) * 1000 / (8L * size);
          bool in = false;
          for (int i = 0; i < s.tris && !in; ++i) in = in_tri(s.tri[i], px, py);
          for (int i = 0; i < s.bars && !in; ++i) in = in_bar(s.bar[i], px, py);
          hits += in ? 1 : 0;
        }
      unsigned char* d = out + (static_cast<size_t>(y) * size + x) * 4;
      d[0] = d[1] = d[2] = 255;
      d[3] = static_cast<unsigned char>(hits * 255 / 16);
    }
}

}  // namespace icons
