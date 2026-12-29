/* SPDX-License-Identifier: GPL-3.0-or-later
 * Tint: the settings, and the file they are saved in. */
#include "config.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "util.h"

#define CONFIG_PATH TINT_DIR "/config.txt"

static const char *const mode_names[LOOK_COUNT] = {
    [LOOK_SYSTEM] = "system", [LOOK_SOLID] = "solid",
    [LOOK_BREATHE] = "breathe", [LOOK_FADE] = "fade",
    [LOOK_RAINBOW] = "rainbow", [LOOK_HEARTBEAT] = "heartbeat",
    [LOOK_CANDLE] = "candle",
};

const char *mode_name(uint32_t mode) {
  return mode < LOOK_COUNT ? mode_names[mode] : mode_names[LOOK_SOLID];
}

int mode_from_name(const char *name) {
  for (int i = 0; i < LOOK_COUNT; i++)
    if (!strcmp(mode_names[i], name))
      return i;
  return -1;
}

int form_get(const char *form, const char *key, char *out, size_t size) {
  const size_t len = strlen(key);

  for (const char *p = form; *p;) {
    const char *end = p + strcspn(p, "&\r\n");
    if (!strncmp(p, key, len) && p[len] == '=') {
      const char *v = p + len + 1;
      size_t n = (size_t)(end - v);
      if (n >= size)
        n = size - 1;
      memcpy(out, v, n);
      out[n] = '\0';
      return (int)n;
    }
    p = *end ? end + 1 : end;
  }
  return -1;
}

static uint32_t clamp(long v, long low, long high) {
  return (uint32_t)(v < low ? low : v > high ? high : v);
}

void pick_parse(pick_t *p, const char *form) {
  char v[64];

  if (form_get(form, "mode", v, sizeof(v)) > 0) {
    const int mode = mode_from_name(v);
    if (mode >= 0)
      p->mode = (uint32_t)mode;
  }
  /* Never faster than this, so no effect turns into a strobe light. */
  if (form_get(form, "period", v, sizeof(v)) > 0)
    p->period_ms = clamp(strtol(v, NULL, 10), 900, 60000);
  if (form_get(form, "bright", v, sizeof(v)) > 0)
    p->bright = clamp(strtol(v, NULL, 10), 1, 100);
  if (form_get(form, "colors", v, sizeof(v)) >= 6) {
    uint32_t color[TINT_COLORS] = {0}, n = 0;
    for (const char *c = v; n < TINT_COLORS;) {
      int digits = 0;
      while (isxdigit((unsigned char)c[digits]))
        digits++;
      if (digits != 6)
        break;
      color[n++] = (uint32_t)strtoul(c, NULL, 16) & 0xffffff;
      if (c[6] != ',')
        break;
      c += 7;
    }
    if (n) {
      memcpy(p->color, color, sizeof(color));
      p->ncolors = n;
    }
  }
}

/* A screen color is not an LED level: half as bright on a screen is about a
 * fifth of the power on an LED. Without this, orange comes out yellow and
 * every soft color comes out white. This is x to the power of 2.2. */
static uint32_t to_led(uint32_t v) {
  static uint8_t table[256];
  static int ready;
  if (!ready) {
    /* x^2.2 = x^2 * x^0.2, with the fifth root found by halving. */
    for (uint32_t i = 0; i < 256; i++) {
      const double x = i / 255.0;
      double low = 0, high = 1;
      for (int k = 0; k < 40; k++) {
        const double m = (low + high) / 2;
        if (m * m * m * m * m < x)
          low = m;
        else
          high = m;
      }
      table[i] = (uint8_t)(x * x * low * 255.0 + 0.5);
    }
    ready = 1;
  }
  return table[v & 255];
}

void pick_to_look(const pick_t *p, look_t *look) {
  memset(look, 0, sizeof(*look));
  look->mode = p->mode;
  look->period_ms = p->period_ms;
  look->bright = to_led((p->bright * 255 + 50) / 100);
  if (!look->bright)
    look->bright = 1;
  look->ncolors = p->ncolors;
  for (uint32_t i = 0; i < p->ncolors && i < TINT_COLORS; i++)
    look->color[i] = (to_led(p->color[i] >> 16) << 16) |
                     (to_led(p->color[i] >> 8) << 8) | to_led(p->color[i]);
}

int config_skips(const config_t *c, const char *id) {
  for (int i = 0; i < c->skips; i++)
    if (!strcmp(c->skip[i], id))
      return 1;
  return 0;
}

void config_set_skip(config_t *c, const char *id, int skip) {
  int at = 0;
  while (at < c->skips && strcmp(c->skip[at], id))
    at++;
  if (skip && at == c->skips) {
    if (c->skips == SKIP_MAX) { /* full: forget the oldest */
      memmove(c->skip[0], c->skip[1], sizeof(c->skip) - sizeof(c->skip[0]));
      at = --c->skips;
    }
    snprintf(c->skip[at], GAME_ID_SIZE, "%s", id);
    c->skips++;
  } else if (!skip && at < c->skips) {
    memmove(c->skip[at], c->skip[at + 1],
            (size_t)(c->skips - at - 1) * sizeof(c->skip[0]));
    c->skips--;
  }
}

void config_defaults(config_t *c) {
  memset(c, 0, sizeof(*c));
  c->on = 1;
  c->games = 1;
  c->same = 1;
  for (int i = 0; i < TINT_PADS; i++) {
    c->pad[i].mode = LOOK_SOLID;
    c->pad[i].period_ms = 4000;
    c->pad[i].bright = 100;
    c->pad[i].ncolors = 1;
    c->pad[i].color[0] = 0x7a3cff; /* clearly not the PS5's own blue */
  }
}

void config_load(config_t *c) {
  static char text[8 * 1024];
  char v[128];

  config_defaults(c);
  if (read_file(CONFIG_PATH, text, sizeof(text)) <= 0)
    return;

  /* One setting per line: name=value. The controllers have the same form the
   * page sends. */
  for (char *line = text; line && *line;) {
    char *next = strchr(line, '\n');
    if (next)
      *next++ = '\0';
    if (form_get(line, "on", v, sizeof(v)) > 0) {
      c->on = v[0] == '1';
    } else if (form_get(line, "games", v, sizeof(v)) > 0) {
      c->games = v[0] == '1';
    } else if (form_get(line, "same", v, sizeof(v)) > 0) {
      c->same = v[0] == '1';
    } else if (form_get(line, "skip", v, sizeof(v)) >= 4) {
      v[GAME_ID_SIZE - 1] = '\0';
      config_set_skip(c, v, 1);
    } else if (form_get(line, "pad", v, sizeof(v)) == 1 && v[0] >= '1' &&
               v[0] < '1' + TINT_PADS) {
      pick_parse(&c->pad[v[0] - '1'], line);
    }
    line = next;
  }
}

int config_save(const config_t *c) {
  static char text[8 * 1024];
  size_t n = 0;

#define ADD(...)                                                        \
  do {                                                                  \
    const int m = snprintf(text + n, sizeof(text) - n, __VA_ARGS__);    \
    if (m < 0 || (size_t)m >= sizeof(text) - n)                         \
      return -1;                                                        \
    n += (size_t)m;                                                     \
  } while (0)

  ADD("on=%d\ngames=%d\nsame=%d\n", !!c->on, !!c->games, !!c->same);
  for (int i = 0; i < TINT_PADS; i++) {
    const pick_t *p = &c->pad[i];
    ADD("pad=%d&mode=%s&period=%u&bright=%u&colors=", i + 1, mode_name(p->mode),
        (unsigned)p->period_ms, (unsigned)p->bright);
    for (uint32_t k = 0; k < p->ncolors && k < TINT_COLORS; k++)
      ADD("%s%06x", k ? "," : "", (unsigned)p->color[k]);
    ADD("\n");
  }
  for (int i = 0; i < c->skips; i++)
    ADD("skip=%s\n", c->skip[i]);
#undef ADD

  /* Write a new file and swap it in, so a power cut cannot break it. */
  if (write_file(CONFIG_PATH ".new", text, n))
    return -1;
  return rename(CONFIG_PATH ".new", CONFIG_PATH);
}
