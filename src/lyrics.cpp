// SPDX-License-Identifier: MPL-2.0
#include "lyrics.hpp"

#include <ctype.h>
#include <string.h>

namespace lyrics {
namespace {

/* The length of the UTF-8 character at `p` (at most `left` bytes), with its
 * code point; 0 when malformed. */
size_t decode(const unsigned char* p, size_t left, uint32_t* cp) {
  if (!left) return 0;
  const unsigned char b = p[0];
  size_t k;
  uint32_t c;
  if (b < 0x80) {
    *cp = b;
    return 1;
  } else if ((b & 0xE0) == 0xC0) {
    k = 2;
    c = b & 0x1Fu;
  } else if ((b & 0xF0) == 0xE0) {
    k = 3;
    c = b & 0x0Fu;
  } else if ((b & 0xF8) == 0xF0) {
    k = 4;
    c = b & 0x07u;
  } else {
    return 0;
  }
  if (k > left) return 0;
  for (size_t i = 1; i < k; ++i) {
    if ((p[i] & 0xC0) != 0x80) return 0;
    c = (c << 6) | (p[i] & 0x3Fu);
  }
  if ((k == 2 && c < 0x80) || (k == 3 && c < 0x800) || (k == 4 && (c < 0x10000 || c > 0x10FFFF)) ||
      (c >= 0xD800 && c <= 0xDFFF))
    return 0;
  *cp = c;
  return k;
}

size_t encode(uint32_t cp, char* out) {
  if (cp < 0x80) {
    out[0] = static_cast<char>(cp);
    return 1;
  }
  if (cp < 0x800) {
    out[0] = static_cast<char>(0xC0 | (cp >> 6));
    out[1] = static_cast<char>(0x80 | (cp & 0x3F));
    return 2;
  }
  if (cp < 0x10000) {
    out[0] = static_cast<char>(0xE0 | (cp >> 12));
    out[1] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
    out[2] = static_cast<char>(0x80 | (cp & 0x3F));
    return 3;
  }
  out[0] = static_cast<char>(0xF0 | (cp >> 18));
  out[1] = static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
  out[2] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
  out[3] = static_cast<char>(0x80 | (cp & 0x3F));
  return 4;
}

/* Appends a code point if it fits; false when full. */
bool append(char* out, size_t size, size_t* at, uint32_t cp) {
  char buf[4];
  const size_t n = encode(cp, buf);
  if (*at + n + 1 > size) return false;
  memcpy(out + *at, buf, n);
  *at += n;
  out[*at] = 0;
  return true;
}

bool printable(uint32_t cp) { return cp >= 0x20 && cp != 0x7F && !(cp >= 0x80 && cp < 0xA0) && cp != 0xFFFD && cp != 0xFEFF; }

/* A MOST string at data[i] (its encoding byte); false when it does not read
 * as text. `*next` is the byte after its end. */
bool most_string(const uint8_t* data, size_t len, size_t i, Found* f, size_t* next) {
  const uint8_t enc = data[i];
  size_t at = 0;
  f->text[0] = 0;
  f->at = i;
  f->encoding = enc;
  size_t chars = 0, letters = 0;
  if (enc == 0x00) {
    size_t j = i + 1;
    for (;; j += 2) {
      if (j + 1 >= len) return false;
      uint32_t u = static_cast<uint32_t>((data[j] << 8) | data[j + 1]);
      if (!u) break;
      if (u >= 0xD800 && u <= 0xDBFF) {
        if (j + 3 >= len) return false;
        const uint32_t lo = static_cast<uint32_t>((data[j + 2] << 8) | data[j + 3]);
        if (lo < 0xDC00 || lo > 0xDFFF) return false;
        u = 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00);
        j += 2;
      } else if (u >= 0xDC00 && u <= 0xDFFF) {
        return false;
      }
      if (!printable(u)) return false;
      ++chars;
      if (u > 0x40) ++letters;
      (void)append(f->text, sizeof(f->text), &at, u);
    }
    *next = j + 2;
    return chars >= 1 && letters >= 1;
  }
  if (enc > 0x05 && enc != 0x12) return false;
  size_t j = i + 1;
  while (j < len && data[j]) ++j;
  if (j >= len) return false; /* no end */
  const unsigned char* p = data + i + 1;
  const size_t n = j - (i + 1);
  if (n < 2) return false;
  /* UTF-8 when it reads as UTF-8, else Latin-1. */
  bool utf8 = true;
  for (size_t k = 0; k < n;) {
    uint32_t cp;
    const size_t step = decode(p + k, n - k, &cp);
    if (!step) {
      utf8 = false;
      break;
    }
    k += step;
  }
  for (size_t k = 0; k < n;) {
    uint32_t cp;
    size_t step = 1;
    if (utf8)
      step = decode(p + k, n - k, &cp);
    else
      cp = p[k];
    if (!printable(cp)) return false;
    ++chars;
    if (cp > 0x40) ++letters;
    (void)append(f->text, sizeof(f->text), &at, cp);
    k += step;
  }
  *next = j + 1;
  return chars >= 2 && letters >= 1;
}

}  // namespace

void copy_text(char* out, size_t size, const char* text, size_t bytes) {
  if (!size) return;
  out[0] = 0;
  if (!text) return;
  const size_t n = bytes == static_cast<size_t>(-1) ? strlen(text) : bytes;
  const unsigned char* p = reinterpret_cast<const unsigned char*>(text);
  size_t at = 0;
  for (size_t i = 0; i < n && p[i];) {
    uint32_t cp;
    const size_t k = decode(p + i, n - i, &cp);
    if (!k) {
      ++i;
      continue;
    }
    if (cp < 0x20 || cp == 0x7F) cp = ' ';
    if (!append(out, size, &at, cp)) break;
    i += k;
  }
}

void trim(char* text) {
  size_t n = strlen(text), start = 0;
  while (start < n && text[start] == ' ') ++start;
  while (n > start && text[n - 1] == ' ') --n;
  memmove(text, text + start, n - start);
  text[n - start] = 0;
}

size_t utf16_units(const char* utf8) {
  const unsigned char* p = reinterpret_cast<const unsigned char*>(utf8);
  const size_t n = strlen(utf8);
  size_t units = 0;
  for (size_t i = 0; i < n;) {
    uint32_t cp;
    const size_t k = decode(p + i, n - i, &cp);
    if (!k) {
      ++i;
      ++units;
      continue;
    }
    units += cp >= 0x10000 ? 2 : 1;
    i += k;
  }
  return units;
}

bool is_ascii(const char* text) {
  for (const unsigned char* p = reinterpret_cast<const unsigned char*>(text); *p; ++p)
    if (*p < 0x20 || *p > 0x7E) return false;
  return true;
}

size_t split(const char* utf8, size_t max_units, Piece* pieces, size_t max_pieces) {
  if (!max_units || !max_pieces) return 0;
  const unsigned char* p = reinterpret_cast<const unsigned char*>(utf8);
  const size_t n = strlen(utf8);
  size_t count = 0, i = 0;
  while (i < n && count < max_pieces) {
    while (i < n && p[i] == ' ') ++i;
    if (i >= n) break;
    const size_t start = i;
    size_t units = 0, end = i, last_space = 0, space_units = 0;
    while (end < n) {
      uint32_t cp;
      size_t k = decode(p + end, n - end, &cp);
      if (!k) {
        k = 1;
        cp = '?';
      }
      const size_t u = cp >= 0x10000 ? 2 : 1;
      if (units + u > max_units) break;
      if (cp == ' ') {
        last_space = end;
        space_units = units;
      }
      units += u;
      end += k;
    }
    if (end < n && last_space > start && space_units * 2 >= max_units && p[end] != ' ') end = last_space;
    size_t stop = end;
    while (stop > start && p[stop - 1] == ' ') --stop;
    pieces[count].at = start;
    pieces[count].len = stop - start;
    ++count;
    i = end;
  }
  return count;
}

size_t extract_strings(const uint8_t* data, size_t len, Found* out, size_t max) {
  size_t count = 0;
  /* MOST strings first. */
  for (size_t i = 0; i < len && count < max;) {
    size_t next = 0;
    if (most_string(data, len, i, &out[count], &next)) {
      trim(out[count].text);
      if (out[count].text[0]) ++count;
      i = next;
    } else {
      ++i;
    }
  }
  if (count) return count;
  /* Else runs of printable UTF-8. */
  for (size_t i = 0; i < len && count < max;) {
    size_t j = i, chars = 0, letters = 0;
    while (j < len) {
      uint32_t cp;
      const size_t k = decode(data + j, len - j, &cp);
      if (!k || !printable(cp)) break;
      ++chars;
      if (cp > 0x40) ++letters;
      j += k;
    }
    if (chars >= 3 && letters >= 2) {
      Found& f = out[count];
      f.at = i;
      f.encoding = 0xFF;
      copy_text(f.text, sizeof(f.text), reinterpret_cast<const char*>(data + i), j - i);
      trim(f.text);
      if (f.text[0]) ++count;
      i = j;
    } else {
      i = j > i ? j : i + 1;
    }
  }
  return count;
}

size_t parse_pps(const char* text, char* object, size_t object_size, Attr* attrs, size_t max) {
  if (object_size) object[0] = 0;
  size_t count = 0;
  const char* p = text;
  while (*p && count < max) {
    const char* end = strchr(p, '\n');
    const size_t n = end ? static_cast<size_t>(end - p) : strlen(p);
    if (n && p[0] == '@') {
      copy_text(object, object_size, p + 1, n - 1);
    } else if (n && p[0] != '-' && p[0] != '#') {
      /* name:encoding:value; the name has no colon. */
      const char* c1 = static_cast<const char*>(memchr(p, ':', n));
      const char* c2 = c1 ? static_cast<const char*>(memchr(c1 + 1, ':', n - static_cast<size_t>(c1 + 1 - p))) : NULL;
      if (c1 && c2 && c1 > p) {
        Attr& a = attrs[count];
        copy_text(a.name, sizeof(a.name), p, static_cast<size_t>(c1 - p));
        copy_text(a.encoding, sizeof(a.encoding), c1 + 1, static_cast<size_t>(c2 - c1 - 1));
        copy_text(a.value, sizeof(a.value), c2 + 1, n - static_cast<size_t>(c2 + 1 - p));
        ++count;
      }
    }
    if (!end) break;
    p = end + 1;
  }
  return count;
}

size_t json_strings(const char* json, Member* out, size_t max) {
  size_t count = 0;
  const char* p = json;
  while (*p && count < max) {
    const char* q = strchr(p, '"');
    if (!q) break;
    const char* k_end = strchr(q + 1, '"');
    if (!k_end) break;
    const char* r = k_end + 1;
    while (*r == ' ') ++r;
    if (*r != ':') {
      p = k_end + 1;
      continue;
    }
    ++r;
    while (*r == ' ') ++r;
    if (*r != '"') {
      p = r;
      continue;
    }
    /* The value, with its escapes read simply. */
    Member& m = out[count];
    copy_text(m.key, sizeof(m.key), q + 1, static_cast<size_t>(k_end - q - 1));
    size_t at = 0;
    m.value[0] = 0;
    const char* v = r + 1;
    while (*v && *v != '"') {
      char c = *v;
      if (c == '\\' && v[1]) {
        ++v;
        c = *v == 'n' || *v == 't' ? ' ' : *v;
      }
      if (at + 1 < sizeof(m.value)) {
        m.value[at++] = c;
        m.value[at] = 0;
      }
      ++v;
    }
    ++count;
    p = *v ? v + 1 : v;
  }
  return count;
}

bool contains_any(const char* text, const char* words) {
  const size_t n = strlen(text);
  const char* w = words;
  while (*w) {
    const char* bar = strchr(w, '|');
    const size_t wl = bar ? static_cast<size_t>(bar - w) : strlen(w);
    if (wl && wl <= n) {
      for (size_t i = 0; i + wl <= n; ++i) {
        size_t k = 0;
        while (k < wl && tolower(static_cast<unsigned char>(text[i + k])) == tolower(static_cast<unsigned char>(w[k]))) ++k;
        if (k == wl) return true;
      }
    }
    if (!bar) break;
    w = bar + 1;
  }
  return false;
}

}  // namespace lyrics
