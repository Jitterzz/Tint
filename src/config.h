/* SPDX-License-Identifier: GPL-3.0-or-later
 * Tint: the settings, and the file they are saved in. */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "shared.h"
#include "target.h"

#define SKIP_MAX 64

/* One controller's light, in the terms of the page. */
typedef struct pick {
  uint32_t mode; /* LOOK_* */
  uint32_t period_ms;
  uint32_t bright; /* 1..100 percent */
  uint32_t ncolors;
  uint32_t color[TINT_COLORS]; /* 0xRRGGBB as on a screen */
} pick_t;

typedef struct config {
  int on;    /* off gives the light back to the PS5 */
  int games; /* keep the color in games */
  int same;  /* every controller looks like the first */
  pick_t pad[TINT_PADS];
  int skips;
  char skip[SKIP_MAX][GAME_ID_SIZE]; /* games to stay out of */
} config_t;

void config_defaults(config_t *c);
void config_load(config_t *c);
int config_save(const config_t *c);

const char *mode_name(uint32_t mode);
int mode_from_name(const char *name); /* -1 when unknown */

/* Read "mode=breathe&period=4000&bright=80&colors=ff2d55,0a84ff" over the
 * values already in `p`. Bad values are ignored or pulled into range. */
void pick_parse(pick_t *p, const char *form);

/* What the worker should show for this controller. */
void pick_to_look(const pick_t *p, look_t *look);

int config_skips(const config_t *c, const char *id);
void config_set_skip(config_t *c, const char *id, int skip);

/* Get one value out of a form. Returns its length, or -1. */
int form_get(const char *form, const char *key, char *out, size_t size);
