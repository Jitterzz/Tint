/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Tint: the memory shared between the payload and its worker.
 *
 * The payload copies the worker into the PS5 home screen (and into the open
 * game). Each copy gets one page of code and one page of data. The data page
 * starts with this structure: the payload writes the settings, the worker
 * writes how it is doing.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#define TINT_MAGIC  0x544e4954u
#define TINT_PADS   4
#define TINT_COLORS 4

/* Where the worker runs. In the home screen it may open the controller
 * itself. In a game it only ever uses the controller the game has opened. */
#define ROLE_HOME 1u
#define ROLE_GAME 2u

enum {
  LOOK_SYSTEM = 0, /* leave the light to the PS5 */
  LOOK_SOLID,
  LOOK_BREATHE,
  LOOK_FADE,
  LOOK_RAINBOW,
  LOOK_HEARTBEAT,
  LOOK_CANDLE,
  LOOK_COUNT
};

enum { WORKER_IDLE = 0, WORKER_RUNNING = 1, WORKER_FINISHED = 2 };

/* What one controller should show. Colors are 0x00RRGGBB in LED levels, which
 * means the payload has already corrected them from screen colors. */
typedef struct look {
  uint32_t mode;
  uint32_t period_ms;
  uint32_t bright; /* 0..255 */
  uint32_t ncolors;
  uint32_t color[TINT_COLORS];
} look_t;

typedef struct control {
  uint32_t paused; /* give the light back until this is 0 again */
  uint32_t reserved;
  int32_t user[TINT_PADS]; /* only read in a game: who is signed in */
  look_t look[TINT_PADS];
} control_t;

/* Addresses inside the process the worker lives in. */
typedef struct worker_calls {
  uint64_t usleep;
  uint64_t clock_gettime;
  uint64_t thread_self;
  uint64_t thread_detach;
  uint64_t pad_get_handle;
  uint64_t pad_open;
  uint64_t pad_close;
  uint64_t pad_set_light;
  uint64_t pad_reset_light;
  uint64_t user_list;
  uint64_t user_foreground;
  uint64_t user_number;
} worker_calls_t;

typedef struct worker_status {
  uint32_t state;
  uint32_t ticks;
  uint32_t lit; /* controllers that took the color */
  uint32_t reserved;
  int32_t user[TINT_PADS];
  int32_t handle[TINT_PADS];
  int32_t last_get;
  int32_t last_open;
  int32_t last_set;
  uint32_t sets_ok;
  uint32_t sets_failed;
  uint32_t reserved2;
} worker_status_t;

typedef struct shared {
  /* The first fields are used by worker/entry.S. Keep the offsets. */
  uint32_t magic;          /* 0x00 */
  uint32_t role;           /* 0x04 */
  uint64_t fpu_area;       /* 0x08 */
  uint64_t pthread_create; /* 0x10 */
  uint64_t thread;         /* 0x18 */
  int32_t create_rc;       /* 0x20 */
  uint32_t reserved;       /* 0x24 */

  worker_calls_t call;

  volatile uint32_t stop;
  volatile uint32_t beat; /* changes every second while the payload lives */
  volatile uint32_t seq;  /* odd while ctl is being written */
  uint32_t reserved2;

  control_t ctl;
  worker_status_t st;
} shared_t;

/* Layout of the two pages. */
#define WORKER_PAGE   0x4000u
#define WORKER_FPU_AT 0x0800u /* 1 KB, 64-byte aligned */

_Static_assert(offsetof(shared_t, fpu_area) == 0x08, "entry.S offsets");
_Static_assert(offsetof(shared_t, pthread_create) == 0x10, "entry.S offsets");
_Static_assert(offsetof(shared_t, thread) == 0x18, "entry.S offsets");
_Static_assert(offsetof(shared_t, create_rc) == 0x20, "entry.S offsets");
_Static_assert(sizeof(shared_t) <= WORKER_FPU_AT, "shared data too big");
_Static_assert(sizeof(look_t) == 32, "look layout");
