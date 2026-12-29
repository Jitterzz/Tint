/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Tint: the worker. A small thread that lives in the PS5 home screen, and in
 * the open game, and keeps the controller light at the color you picked.
 *
 * Why it has to live there: a payload on its own is not allowed to open the
 * controller. The home screen and the game are.
 *
 * This file is copied into another process as raw code, so it cannot use any
 * library. Every call goes through an address in the shared data, there are no
 * global variables, and all the math is done with whole numbers.
 */
#include <stddef.h>
#include <stdint.h>

#include "../src/shared.h"

#define CLOCK_MONOTONIC_ID 4

#define TICK_ANIMATED_MS 40u  /* 25 color steps a second */
#define TICK_HOME_MS     200u
#define TICK_GAME_MS     100u
#define REFRESH_HOME_MS  400u
#define REFRESH_GAME_MS  350u /* against a game that keeps setting its own color,
                               * more often than this would only flicker */
#define SCAN_MS          1000u
#define RETRY_MS         500u
#define LIVELY_MS        3000u  /* stay quick for a moment after a change */
#define SILENCE_MS       20000u /* the payload is gone after this long */

/* The PS5 may refuse a light that is almost off. This is the dimmest level
 * it is known to take. */
#define DARK_FLOOR 13u

#define PAD_INVALID_HANDLE ((int)0x80920003)

struct time_spec {
  int64_t sec;
  int64_t nsec;
};

typedef int (*usleep_fn)(uint32_t);
typedef void *(*self_fn)(void);
typedef int (*detach_fn)(void *);
typedef int (*clock_fn)(int, struct time_spec *);
typedef int (*pad_get_fn)(int, int, int);
typedef int (*pad_open_fn)(int, int, int, const void *);
typedef int (*pad_one_fn)(int);
typedef int (*pad_light_fn)(int, const uint8_t *);
typedef int (*user_list_fn)(int32_t *);
typedef int (*user_one_fn)(int32_t *);
typedef int (*user_number_fn)(int32_t, int32_t *);

typedef struct slot {
  int32_t user;
  int32_t handle;
  uint32_t ours;   /* we opened it, so we close it */
  uint32_t held;   /* our color is on it */
  uint32_t failed; /* the last try did not work */
  uint32_t color;  /* the last color sent */
  uint32_t at;     /* when that was, in ms */
} slot_t;

/* The compiler may turn plain loops and copies into these two. */
void *memset(void *dst, int value, size_t len) {
  volatile uint8_t *d = dst;
  while (len--)
    *d++ = (uint8_t)value;
  return dst;
}

void *memcpy(void *dst, const void *src, size_t len) {
  volatile uint8_t *d = dst;
  const uint8_t *s = src;
  while (len--)
    *d++ = *s++;
  return dst;
}

/* ------------------------------------------------------------- colors */

/* 0..1024 in, 0..1024 out, slow at both ends. */
static uint32_t smooth(uint32_t x) {
  if (x > 1024)
    x = 1024;
  return (x * x * (3072 - 2 * x)) >> 20;
}

static uint32_t scale(uint32_t c, uint32_t level) {
  const uint32_t r = (((c >> 16) & 255) * level) >> 10;
  const uint32_t g = (((c >> 8) & 255) * level) >> 10;
  const uint32_t b = ((c & 255) * level) >> 10;
  return (r << 16) | (g << 8) | b;
}

static uint32_t blend(uint32_t a, uint32_t b, uint32_t t) {
  const uint32_t s = 1024 - t;
  const uint32_t r = (((a >> 16) & 255) * s + ((b >> 16) & 255) * t) >> 10;
  const uint32_t g = (((a >> 8) & 255) * s + ((b >> 8) & 255) * t) >> 10;
  const uint32_t l = ((a & 255) * s + (b & 255) * t) >> 10;
  return (r << 16) | (g << 8) | l;
}

/* The color circle in 1536 steps. The rising and falling channel is squared
 * so the in-between colors get as much room as the pure ones on an LED. */
static uint32_t wheel(uint32_t h) {
  const uint32_t part = (h % 1536) >> 8;
  const uint32_t f = h & 255;
  const uint32_t up = (f * f) / 255;
  const uint32_t down = ((255 - f) * (255 - f)) / 255;

  if (part == 0)
    return (255u << 16) | (up << 8);
  if (part == 1)
    return (down << 16) | (255u << 8);
  if (part == 2)
    return (255u << 8) | up;
  if (part == 3)
    return (down << 8) | 255u;
  if (part == 4)
    return (up << 16) | 255u;
  return (255u << 16) | down;
}

/* One beat: a quick rise and a slower fall inside [from, from + len). */
static uint32_t beat_level(uint32_t phase, uint32_t from, uint32_t len) {
  if (phase < from || phase >= from + len)
    return 0;
  const uint32_t x = ((phase - from) * 1024) / len;
  return smooth(x < 341 ? x * 3 : ((1024 - x) * 3) / 2);
}

static uint32_t noise(uint32_t k) {
  k *= 2654435761u;
  k ^= k >> 15;
  k *= 739982445u;
  k ^= k >> 12;
  return k & 1023;
}

/* The color for this moment. *hue gets the same color at full strength. */
static uint32_t render(const look_t *look, uint64_t now, uint32_t *hue) {
  const uint32_t period = look->period_ms < 500 ? 500 : look->period_ms;
  const uint32_t pos = (uint32_t)(now % period);
  const uint32_t first = look->color[0];
  uint32_t color = first;

  if (look->mode == LOOK_BREATHE) {
    const uint32_t half = period / 2;
    const uint32_t up = pos < half ? pos : period - pos;
    uint32_t level = smooth((uint32_t)(((uint64_t)up * 1024) / half));
    level = (level * level) >> 10; /* linger at the dim end, like a breath */
    color = scale(first, 40 + ((level * 984) >> 10));
  } else if (look->mode == LOOK_FADE) {
    const uint32_t n = look->ncolors > TINT_COLORS ? TINT_COLORS : look->ncolors;
    if (n > 1) {
      const uint32_t part = period / n;
      uint32_t i = pos / part;
      if (i >= n)
        i = n - 1;
      const uint32_t t = (uint32_t)(((uint64_t)(pos - i * part) * 1024) / part);
      color = blend(look->color[i], look->color[(i + 1) % n], smooth(t));
    }
  } else if (look->mode == LOOK_RAINBOW) {
    color = wheel((uint32_t)(((uint64_t)pos * 1536) / period));
  } else if (look->mode == LOOK_HEARTBEAT) {
    const uint32_t phase = (uint32_t)(((uint64_t)pos * 1024) / period);
    const uint32_t one = beat_level(phase, 40, 240);
    const uint32_t two = (beat_level(phase, 290, 300) * 700) >> 10;
    color = scale(first, 90 + (((one > two ? one : two) * 934) >> 10));
  } else if (look->mode == LOOK_CANDLE) {
    const uint32_t k = (uint32_t)(now / 120);
    const uint32_t t = (uint32_t)(((now % 120) * 1024) / 120);
    const uint32_t a = noise(k), b = noise(k + 1);
    const uint32_t level = (a * (1024 - t) + b * t) >> 10;
    color = scale(first, 420 + ((level * 604) >> 10));
  }

  *hue = look->mode == LOOK_FADE || look->mode == LOOK_RAINBOW ? color : first;
  const uint32_t bright = look->bright > 255 ? 255 : look->bright;
  return scale(color, (bright * 1024) / 255);
}

/* -------------------------------------------------------- controllers */

static uint32_t strongest(uint32_t c) {
  const uint32_t r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
  const uint32_t rg = r > g ? r : g;
  return rg > b ? rg : b;
}

static int send_light(shared_t *s, int32_t handle, uint32_t color) {
  uint8_t rgb[4];
  rgb[0] = (uint8_t)(color >> 16);
  rgb[1] = (uint8_t)(color >> 8);
  rgb[2] = (uint8_t)color;
  rgb[3] = 0;
  return ((pad_light_fn)s->call.pad_set_light)(handle, rgb);
}

static int set_light(shared_t *s, int32_t handle, uint32_t color, uint32_t hue) {
  int rc = send_light(s, handle, color);

  if (rc != 0 && strongest(color) < DARK_FLOOR) {
    /* Too dark for the PS5? Then send the same color as dim as it goes. */
    const uint32_t top = strongest(hue);
    uint32_t dim = DARK_FLOOR; /* black comes out as the dimmest blue */
    if (top) {
      dim = ((((hue >> 16) & 255) * DARK_FLOOR + top / 2) / top) << 16;
      dim |= ((((hue >> 8) & 255) * DARK_FLOOR + top / 2) / top) << 8;
      dim |= ((hue & 255) * DARK_FLOOR + top / 2) / top;
    }
    rc = send_light(s, handle, dim);
  }

  s->st.last_set = rc;
  if (rc == 0)
    s->st.sets_ok++;
  else
    s->st.sets_failed++;
  return rc;
}

static void drop(shared_t *s, slot_t *slot) {
  if (slot->handle >= 0) {
    if (slot->held)
      ((pad_one_fn)s->call.pad_reset_light)(slot->handle);
    if (slot->ours && s->call.pad_close)
      ((pad_one_fn)s->call.pad_close)(slot->handle);
  }
  slot->handle = -1;
  slot->ours = 0;
  slot->held = 0;
  slot->failed = 0;
}

/* Who is signed in, sorted by player number when the PS5 tells us. */
static void find_users(shared_t *s, int32_t out[TINT_PADS]) {
  int32_t ids[8]; /* four are used, the rest is room to spare */
  uint32_t found = 0;

  for (uint32_t i = 0; i < 8; i++)
    ids[i] = -1;
  for (uint32_t i = 0; i < TINT_PADS; i++)
    out[i] = -1;

  if (s->call.user_list && ((user_list_fn)s->call.user_list)(ids) == 0) {
    for (uint32_t i = 0; i < TINT_PADS; i++) {
      if (ids[i] <= 0)
        continue;
      uint32_t place = TINT_PADS;
      int32_t number = 0;
      if (s->call.user_number &&
          ((user_number_fn)s->call.user_number)(ids[i], &number) == 0 &&
          number >= 1 && number <= TINT_PADS && out[number - 1] < 0)
        place = (uint32_t)number - 1;
      for (uint32_t k = 0; place == TINT_PADS && k < TINT_PADS; k++)
        if (out[k] < 0)
          place = k;
      if (place < TINT_PADS) {
        out[place] = ids[i];
        found++;
      }
    }
  }

  if (!found && s->call.user_foreground) {
    int32_t id = -1;
    if (((user_one_fn)s->call.user_foreground)(&id) == 0 && id > 0)
      out[0] = id;
  }
}

static void find_controllers(shared_t *s, const control_t *ctl, slot_t *slot) {
  const pad_get_fn get = (pad_get_fn)s->call.pad_get_handle;
  int32_t users[TINT_PADS];

  if (s->role == ROLE_HOME) {
    find_users(s, users);
  } else {
    for (uint32_t i = 0; i < TINT_PADS; i++)
      users[i] = ctl->user[i];
  }

  for (uint32_t i = 0; i < TINT_PADS; i++) {
    slot_t *p = &slot[i];

    if (p->user != users[i]) {
      drop(s, p);
      p->user = users[i];
    }
    s->st.user[i] = p->user;
    if (p->user <= 0) {
      s->st.handle[i] = -1;
      continue;
    }

    if (p->ours && p->handle >= 0)
      continue; /* ours stays good until the PS5 says otherwise */

    int32_t handle = get(p->user, 0, 0);
    s->st.last_get = handle;
    if (handle < 0 && s->role == ROLE_HOME && s->call.pad_open) {
      handle = ((pad_open_fn)s->call.pad_open)(p->user, 0, 0, 0);
      s->st.last_open = handle;
      if (handle >= 0) {
        p->ours = 1;
        p->held = 0;
        p->failed = 0;
        p->handle = handle;
      } else {
        handle = get(p->user, 0, 0); /* someone opened it just now */
      }
    }
    if (handle != p->handle) {
      p->handle = handle < 0 ? -1 : handle;
      p->ours = 0;
      p->held = 0;
      p->failed = 0;
    }
    s->st.handle[i] = p->handle;
  }
}

/* ------------------------------------------------------------- thread */

static uint64_t clock_ms(shared_t *s) {
  struct time_spec t;
  t.sec = 0;
  t.nsec = 0;
  ((clock_fn)s->call.clock_gettime)(CLOCK_MONOTONIC_ID, &t);
  return (uint64_t)t.sec * 1000 + (uint64_t)t.nsec / 1000000;
}

/* Take over new settings, but never half written ones. */
static int read_control(shared_t *s, control_t *ctl, uint32_t *seen) {
  const uint32_t before = s->seq;
  control_t fresh;

  if (before == *seen || (before & 1))
    return 0;
  __asm__ volatile("" ::: "memory");
  memcpy(&fresh, &s->ctl, sizeof(fresh));
  __asm__ volatile("" ::: "memory");
  if (s->seq != before)
    return 0;
  memcpy(ctl, &fresh, sizeof(fresh));
  *seen = before;
  return 1;
}

__attribute__((used, visibility("hidden"))) void *tint_worker(void *arg) {
  shared_t *s = arg;
  const uint32_t refresh = s->role == ROLE_GAME ? REFRESH_GAME_MS : REFRESH_HOME_MS;
  const uint32_t idle_tick = s->role == ROLE_GAME ? TICK_GAME_MS : TICK_HOME_MS;
  slot_t slot[TINT_PADS];
  control_t ctl;
  uint32_t seen_seq = 1; /* odd: never a finished write */
  uint32_t seen_beat = s->beat;
  uint32_t silent = 0, next_scan = 0, lively = 0;

  memset(&ctl, 0, sizeof(ctl));
  ctl.paused = 1;
  for (uint32_t i = 0; i < TINT_PADS; i++) {
    memset(&slot[i], 0, sizeof(slot[i]));
    slot[i].user = -1;
    slot[i].handle = -1;
  }
  if (s->call.thread_self && s->call.thread_detach) /* clean up after itself */
    ((detach_fn)s->call.thread_detach)(((self_fn)s->call.thread_self)());
  s->st.state = WORKER_RUNNING;

  while (!s->stop) {
    uint32_t moving = 0, lit = 0;

    if (read_control(s, &ctl, &seen_seq))
      lively = LIVELY_MS;

    if (next_scan == 0) {
      find_controllers(s, &ctl, slot);
      next_scan = SCAN_MS;
    }

    const uint64_t now = clock_ms(s);
    for (uint32_t i = 0; i < TINT_PADS; i++) {
      slot_t *p = &slot[i];
      const look_t *look = &ctl.look[i];

      if (p->handle < 0)
        continue;
      if (ctl.paused || look->mode == LOOK_SYSTEM || look->mode >= LOOK_COUNT) {
        if (p->held)
          ((pad_one_fn)s->call.pad_reset_light)(p->handle);
        p->held = 0;
        continue;
      }

      if (p->failed && (uint32_t)now - p->at < RETRY_MS)
        continue;

      uint32_t hue = 0;
      const uint32_t color = render(look, now, &hue);
      if (look->mode != LOOK_SOLID)
        moving = 1;
      if (!p->held || color != p->color || (uint32_t)now - p->at >= refresh) {
        const int rc = set_light(s, p->handle, color, hue);
        p->held = rc == 0;
        p->failed = rc != 0;
        p->at = (uint32_t)now;
        if (rc == 0) {
          p->color = color;
        } else {
          if (rc == PAD_INVALID_HANDLE) {
            p->handle = -1; /* closed behind our back */
            p->ours = 0;
          }
          if (next_scan > 400)
            next_scan = 400; /* it may just be turned off, look again soon */
        }
      }
      if (p->held)
        lit++;
    }
    s->st.lit = lit;
    s->st.ticks++;

    const uint32_t tick = (moving || lively) ? TICK_ANIMATED_MS : idle_tick;

    /* Counted in our own steps and not by the clock, so waking up from rest
     * mode does not look like a long silence. */
    if (s->beat != seen_beat) {
      seen_beat = s->beat;
      silent = 0;
    } else {
      silent += tick;
      if (silent >= SILENCE_MS)
        break;
    }

    next_scan = next_scan > tick ? next_scan - tick : 0;
    lively = lively > tick ? lively - tick : 0;
    ((usleep_fn)s->call.usleep)(tick * 1000);
  }

  for (uint32_t i = 0; i < TINT_PADS; i++)
    drop(s, &slot[i]);
  s->st.lit = 0;
  s->st.state = WORKER_FINISHED;
  return NULL;
}
