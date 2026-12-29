/* SPDX-License-Identifier: GPL-3.0-or-later
 * Tint: what the main loop and the web page share. */
#pragma once

#include <pthread.h>
#include <stdint.h>

#include "config.h"
#include "target.h"

#define TINT_PORT 8855

enum side_state {
  SIDE_NONE = 0, /* nothing to light up there */
  SIDE_STARTING,
  SIDE_ON,
  SIDE_FAILED,
  SIDE_OFF /* turned off by you */
};

enum tile_state { TILE_IDLE = 0, TILE_WORKING, TILE_ADDED, TILE_REMOVED, TILE_FAILED };

typedef struct side {
  int state;
  uint32_t lit;     /* controllers showing the color */
  int32_t last_set; /* what the PS5 said to the last color, 0 is good */
} side_t;

typedef struct app {
  pthread_mutex_t lock; /* guards everything below */

  config_t cfg;
  uint32_t cfg_version; /* goes up with every change */
  int64_t cfg_changed;  /* ms, 0 when saved */

  side_t home;
  side_t game;
  char game_id[GAME_ID_SIZE];
  char game_name[GAME_NAME_SIZE];
  int tile;

  volatile int port; /* 0 until the page is up */
  volatile int quit;
} app_t;

extern app_t app;

void app_lock(void);
void app_unlock(void);
/* Call with the lock held after changing app.cfg. */
void app_cfg_changed(void);

int http_start(void);
void http_restart(void); /* new socket, after rest mode or a new address */
void http_stop(void);

/* Add or remove the home screen icon, on a thread of its own. */
void tile_start(int add);
int tile_installed(void);
