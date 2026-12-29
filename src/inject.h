/* SPDX-License-Identifier: GPL-3.0-or-later
 * Tint: put the worker into another process and talk to it. */
#pragma once

#include <stdint.h>
#include <sys/types.h>

#include "shared.h"

typedef struct worker {
  pid_t pid;
  uint32_t role;
  intptr_t data; /* the shared data, inside that process */
  uint32_t seq;
  uint32_t beat;
  int direct; /* the debug system call can reach it */
  control_t sent;
} worker_t;

enum {
  LOAD_OK = 0,
  LOAD_ON_HOLD, /* another tool is in there. The process was not touched */
  LOAD_MISSING, /* it has not loaded what we need. Not touched either */
  LOAD_BUSY,    /* stopped for a moment, but a bad one. Nothing was changed */
  LOAD_FAILED   /* stopped for a moment, and it did not work */
};

/* Start a worker in that process. `picky` waits for the best moment instead of
 * taking a good one. */
int worker_load(worker_t *w, pid_t pid, uint32_t role, const control_t *ctl, int picky);

/* Each returns 0 when it reached the worker. */
int worker_send(worker_t *w, const control_t *ctl); /* only when it changed */
int worker_beat(worker_t *w);
int worker_look(worker_t *w, worker_status_t *st);
void worker_stop(worker_t *w);
