// SPDX-License-Identifier: MPL-2.0
#include "report.hpp"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace report {

namespace {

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

void put(char* out, size_t size, const char* text) { snprintf(out, size, "%s", text); }

uint32_t number(const char* text) { return static_cast<uint32_t>(strtoul(text, NULL, 10)); }

}  // namespace

bool parse(char* text, uint64_t now_ms, Report* r) {
  memset(r, 0, sizeof(*r));
  bool have = false, ended = false;
  char* p = text;
  while (*p) {
    char* nl = strchr(p, '\n');
    if (!nl) break; /* a line cut short: the report is being written */
    *nl = 0;
    char* f[16];
    const size_t n = cut(p, f, 16);
    if (!strcmp(f[0], "R") && n >= 5) {
      const unsigned long long stamp = strtoull(f[1], NULL, 10);
      if (stamp > now_ms + 2000 || now_ms - stamp > 12000) return false;
      put(r->state, sizeof(r->state), f[2]);
      put(r->layout, sizeof(r->layout), f[3]);
      r->host = number(f[4]);
      have = true;
    } else if (!strcmp(f[0], "S") && n >= 6) {
      put(r->key, sizeof(r->key), f[1]);
      put(r->mode, sizeof(r->mode), f[2]);
      put(r->piece, sizeof(r->piece), f[3]);
      put(r->line, sizeof(r->line), f[4]);
      put(r->previous, sizeof(r->previous), f[5]);
    } else if (!strcmp(f[0], "M") && n >= 4) {
      r->present = atoi(f[1]) != 0;
      put(r->status, sizeof(r->status), strcmp(f[2], "-") ? f[2] : "");
      r->song = static_cast<uint32_t>(strtoul(f[3], NULL, 16));
    } else if (!strcmp(f[0], "K") && n >= 5) {
      r->presses = number(f[1]);
      put(r->control, sizeof(r->control), f[2]);
      put(r->result, sizeof(r->result), f[3]);
      r->player = atoi(f[4]) != 0;
    } else if (!strcmp(f[0], "E")) {
      ended = true;
      break;
    }
    p = nl + 1;
  }
  return have && ended;
}

bool playing(const Report& r) { return r.present && !strcmp(r.status, "Playing"); }

bool paused(const Report& r) { return r.present && !strcmp(r.status, "Paused"); }

}  // namespace report
