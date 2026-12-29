/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Tint: change the light color of your PS5 controller.
 *
 * This is the payload itself. It serves the page, keeps the settings, and
 * makes sure a worker (worker/worker.c) runs in the home screen and in the
 * open game. The workers set the light.
 *
 * Only this thread touches other processes. The SDK's kernel functions can
 * not be used by two threads at the same time.
 */
#include "app.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <unistd.h>

#include "inject.h"
#include "trace.h"
#include "util.h"

#define LOOP_MS       40
#define SECOND_MS     1000
#define SETTLE_HOME   10 /* seconds the home screen gets after it starts */
#define SETTLE_GAME   12 /* seconds a game gets to load */
#define QUICK_END_MS  8000
#define STRIKES_MAX   2

app_t app = {.lock = PTHREAD_MUTEX_INITIALIZER};

int sceUserServiceInitialize(const int *priority);
int sceUserServiceGetLoginUserIdList(int32_t *users);
int sceUserServiceGetForegroundUser(int32_t *user);

static volatile sig_atomic_t woke_up;

/* One place a worker lives in. */
typedef struct place {
  const char *name;
  uint32_t role;
  pid_t pid;
  int loaded;
  int tries;       /* times it was too busy */
  int fails;       /* times it did not work */
  int strikes;     /* times it closed right after we came in */
  int64_t loaded_at;
  int64_t next_try;
  worker_t worker;
  worker_status_t status;
} place_t;

static place_t home = {.name = "home screen", .role = ROLE_HOME};
static place_t game = {.name = "game", .role = ROLE_GAME};

void app_lock(void) { pthread_mutex_lock(&app.lock); }
void app_unlock(void) { pthread_mutex_unlock(&app.lock); }

void app_cfg_changed(void) {
  app.cfg_version++;
  app.cfg_changed = now_ms();
}

/* --------------------------------------------------- only one at a time */

/* Ask an older copy to stop, so it can give the light back. */
static void ask_to_stop(void) {
  static const char req[] = "POST /api/stop HTTP/1.1\r\nHost: 127.0.0.1\r\n"
                            "X-Tint: 1\r\nContent-Length: 0\r\n\r\n";
  const struct timeval limit = {.tv_sec = 2};
  struct sockaddr_in at;
  char reply[256];
  const int fd = socket(AF_INET, SOCK_STREAM, 0);

  if (fd < 0)
    return;
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof(limit));
  setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &limit, sizeof(limit));
  memset(&at, 0, sizeof(at));
  at.sin_family = AF_INET;
  at.sin_port = htons(TINT_PORT);
  at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  if (!connect(fd, (struct sockaddr *)&at, sizeof(at)) &&
      send(fd, req, sizeof(req) - 1, 0) > 0)
    while (recv(fd, reply, sizeof(reply), 0) > 0)
      ;
  close(fd);
}

static void replace_older_copy(void) {
  pid_t old = proc_find(TINT_PROCESS);
  if (old <= 0)
    return;

  say("another copy is running (process %d), replacing it", (int)old);
  ask_to_stop();
  for (int i = 0; i < 40 && proc_alive(old); i++)
    usleep(100 * 1000);
  for (int i = 0; i < 5 && (old = proc_find(TINT_PROCESS)) > 0; i++) {
    if (kill(old, SIGKILL))
      break;
    sleep(1);
  }
}

/* -------------------------------------------------------------- workers */

/* Who is signed in, asked from here. The home screen's own answer is better,
 * this one is for when there is no worker in it. */
static void ask_users(int32_t user[TINT_PADS]) {
  static int64_t asked;
  static int32_t known[8] = {-1, -1, -1, -1, -1, -1, -1, -1};

  if (!asked || now_ms() - asked > 3000) {
    int32_t list[8] = {-1, -1, -1, -1, -1, -1, -1, -1};
    asked = now_ms();
    if (sceUserServiceGetLoginUserIdList(list) == 0 && list[0] > 0)
      memcpy(known, list, sizeof(known));
    else if (sceUserServiceGetForegroundUser(&list[0]) == 0 && list[0] > 0)
      known[0] = list[0];
  }
  memcpy(user, known, TINT_PADS * sizeof(*user));
}

/* What a worker should do right now, from the settings. */
static void make_control(control_t *ctl, const config_t *c, uint32_t role,
                         int game_open, int game_wanted) {
  memset(ctl, 0, sizeof(*ctl));
  for (int i = 0; i < TINT_PADS; i++) {
    pick_to_look(&c->pad[c->same ? 0 : i], &ctl->look[i]);
    ctl->user[i] = -1;
  }

  if (role == ROLE_GAME) {
    ctl->paused = !c->on || !game_wanted;
    /* The home screen knows who is signed in. */
    int known = 0;
    for (int i = 0; i < TINT_PADS; i++) {
      if (home.loaded && home.status.user[i] > 0) {
        ctl->user[i] = home.status.user[i];
        known = 1;
      }
    }
    if (!known && game.loaded && game.worker.sent.user[0] > 0)
      memcpy(ctl->user, game.worker.sent.user, sizeof(ctl->user));
    else if (!known && game_wanted)
      ask_users(ctl->user);
  } else {
    /* A game that picks its own light should not get ours from outside. */
    ctl->paused = !c->on || (game_open && !game_wanted);
  }
}

static void forget(place_t *p, pid_t pid, int64_t wait_ms) {
  p->pid = pid;
  p->loaded = 0;
  p->tries = 0;
  p->fails = 0;
  p->next_try = now_ms() + wait_ms;
  memset(&p->worker, 0, sizeof(p->worker));
  memset(&p->status, 0, sizeof(p->status));
}

/* How long to leave a process alone before going in. */
static int64_t settle_ms(pid_t pid, long seconds) {
  const long age = proc_age(pid);
  if (age < 0)
    return seconds * 1000;
  return age >= seconds ? 300 : (seconds - age) * 1000;
}

/* Returns 1 when the process we were in has ended. */
static int follow(place_t *p, pid_t pid, long settle) {
  if (pid == p->pid)
    return 0;
  const int ended = p->pid > 0;
  if (ended) {
    if (p->loaded && now_ms() - p->loaded_at < QUICK_END_MS) {
      p->strikes++;
      say("%s: closed right after the worker started (%d)", p->name, p->strikes);
      if (p->role == ROLE_HOME && p->strikes == STRIKES_MAX)
        notify("The home screen restarted twice after %s joined in, so %s stays out now",
               TINT_NAME, TINT_NAME);
    } else {
      p->strikes = 0;
    }
    say("%s: process %d ended", p->name, (int)p->pid);
  }
  forget(p, pid, pid > 0 ? settle_ms(pid, settle) : 0);
  if (pid > 0)
    say("%s: process %d found", p->name, (int)pid);
  return ended;
}

static void try_load(place_t *p, const control_t *ctl) {
  if (p->loaded || p->pid <= 0 || now_ms() < p->next_try)
    return;

  /* Wait for a calm moment, with a longer break now and then. If there never
   * is one, go in anyway after this many looks. */
  const int patience = (p->role == ROLE_HOME ? 60 : 80) - p->tries;
  const int rc = worker_load(&p->worker, p->pid, p->role, ctl, patience);
  if (rc == LOAD_OK) {
    p->loaded = 1;
    p->loaded_at = now_ms();
    p->tries = 0;
    p->fails = 0;
  } else if (rc == LOAD_LATER) {
    p->tries++;
    p->next_try = now_ms() + (p->tries % 20 ? 100 : 2500);
  } else {
    p->fails++;
    p->next_try = now_ms() + (p->fails < 3 ? 4000 : p->fails < 8 ? 15000 : 60000);
  }
}

/* Once a second: show the worker we are alive and see how it is doing. */
static void check(place_t *p) {
  if (!p->loaded)
    return;
  const uint32_t lit = p->status.lit;
  const int32_t last = p->status.last_set;

  if (worker_beat(&p->worker) || worker_look(&p->worker, &p->status)) {
    if (!proc_alive(p->pid))
      return; /* the next look at the process list takes care of it */
    say("%s: lost touch with the worker (errno %d)", p->name, errno);
    forget(p, p->pid, 25000); /* by then the old one has stopped by itself */
    return;
  }
  if (p->status.state == WORKER_FINISHED) {
    say("%s: the worker has stopped, starting a new one", p->name);
    forget(p, p->pid, 1000);
    return;
  }
  if (p->status.lit != lit || p->status.last_set != last)
    say("%s: %u lit, set %08x get %08x open %08x, users %x %x %x %x", p->name,
        (unsigned)p->status.lit, (unsigned)p->status.last_set,
        (unsigned)p->status.last_get, (unsigned)p->status.last_open,
        (unsigned)p->status.user[0], (unsigned)p->status.user[1],
        (unsigned)p->status.user[2], (unsigned)p->status.user[3]);
}

static void show(const place_t *p, side_t *side, int wanted) {
  side->lit = p->loaded ? p->status.lit : 0;
  side->last_set = p->loaded ? p->status.last_set : 0;
  if (p->pid <= 0)
    side->state = SIDE_NONE;
  else if (!wanted)
    side->state = SIDE_OFF;
  else if (p->loaded)
    side->state = SIDE_ON;
  else if (p->fails >= 2 || p->strikes >= STRIKES_MAX)
    side->state = SIDE_FAILED;
  else
    side->state = SIDE_STARTING;
}

/* ------------------------------------------------------------ main loop */

static void on_wake(int sig) {
  (void)sig;
  woke_up = 1;
}

static void on_end(int sig) {
  (void)sig;
  app.quit = 1;
}

/* Tell where the page is, once the console has an address. */
static void announce(void) {
  static int done, waited;
  char ip[24];
  if (done || !app.port)
    return;
  if (!local_ip(ip, sizeof(ip))) {
    done = 1;
    say("page: http://%s:%d", ip, app.port);
    notify("%s is on\nOn your phone open  %s:%d", TINT_NAME, ip, app.port);
  } else if (++waited == 10) {
    notify("%s is on with your last color\nConnect the PS5 to your network to change it",
           TINT_NAME);
  }
}

static void watch_address(void) {
  static char last[24];
  char ip[24];
  if (local_ip(ip, sizeof(ip)))
    return;
  if (last[0] && strcmp(last, ip)) {
    say("page: address changed to %s", ip);
    http_restart();
  }
  snprintf(last, sizeof(last), "%s", ip);
}

static void run(void) {
  int64_t next_second = 0, next_address = 0;
  uint32_t version = 0;
  config_t cfg;
  char id[GAME_ID_SIZE] = "", struck[GAME_ID_SIZE] = "";
  int game_wanted = 0;

  app_lock();
  cfg = app.cfg;
  version = app.cfg_version;
  app_unlock();

  while (!app.quit) {
    const int64_t now = now_ms();
    int save = 0;

    app_lock();
    if (version != app.cfg_version) {
      cfg = app.cfg;
      version = app.cfg_version;
    }
    if (app.cfg_changed && now - app.cfg_changed > 1200) {
      app.cfg_changed = 0;
      save = 1;
    }
    app_unlock();
    if (save && config_save(&cfg))
      say("settings: could not save (errno %d)", errno);

    trace_reap();

    if (now >= next_second) {
      next_second = now + SECOND_MS;

      check(&home);
      check(&game);

      const pid_t shell = proc_find("SceShellUI");
      if (shell >= 0)
        follow(&home, shell, SETTLE_HOME);
      const pid_t open = game_find(game.pid, id);
      if (open >= 0 && open != game.pid) {
        char old[GAME_ID_SIZE], old_name[GAME_NAME_SIZE], name[GAME_NAME_SIZE] = "";
        app_lock();
        memcpy(old, app.game_id, sizeof(old));
        memcpy(old_name, app.game_name, sizeof(old_name));
        app_unlock();
        const int ended = follow(&game, open, SETTLE_GAME);
        if (ended && game.strikes && strcmp(struck, old)) {
          snprintf(struck, sizeof(struck), "%s", old);
          game.strikes = 1; /* two in a row of the same game count */
        }
        if (ended && game.strikes >= STRIKES_MAX && old[0]) {
          /* This one does not like company. Stay out of it from now on. */
          say("game: staying out of %s", old);
          notify("%s closed twice right after %s joined in, so it is left alone from now on",
                 old_name, TINT_NAME);
          app_lock();
          config_set_skip(&app.cfg, old, 1);
          app_cfg_changed();
          app_unlock();
          game.strikes = 0;
        }
        if (open > 0) {
          game_name(id, name, sizeof(name));
          say("game: %s, %s", id, name);
        } else {
          id[0] = '\0';
        }
        app_lock();
        memcpy(app.game_id, id, sizeof(app.game_id));
        memcpy(app.game_name, name, sizeof(app.game_name));
        app_unlock();
      }
      announce();
    }

    game_wanted = game.pid > 0 && cfg.games && !config_skips(&cfg, id);

    control_t for_home, for_game;
    make_control(&for_home, &cfg, ROLE_HOME, game.pid > 0, game_wanted);
    make_control(&for_game, &cfg, ROLE_GAME, game.pid > 0, game_wanted);

    if (home.loaded)
      worker_send(&home.worker, &for_home);
    else if (cfg.on && home.strikes < STRIKES_MAX)
      try_load(&home, &for_home);

    if (game.loaded)
      worker_send(&game.worker, &for_game);
    else if (cfg.on && game_wanted)
      try_load(&game, &for_game);

    app_lock();
    show(&home, &app.home, cfg.on);
    show(&game, &app.game, cfg.on && game_wanted);
    app_unlock();

    if (woke_up) {
      woke_up = 0;
      say("the console woke up");
      http_restart();
    }
    if (now >= next_address) {
      next_address = now + 5000;
      watch_address();
    }
    usleep(LOOP_MS * 1000);
  }
}

/* Tell the workers to stop, then wait until they gave the light back. */
static void leave(void) {
  place_t *const places[] = {&home, &game};

  for (int i = 0; i < 2; i++)
    if (places[i]->loaded)
      worker_stop(&places[i]->worker);
  for (int k = 0; k < 30; k++) {
    int left = 0;
    for (int i = 0; i < 2; i++) {
      place_t *p = places[i];
      if (p->loaded && (worker_look(&p->worker, &p->status) ||
                        p->status.state == WORKER_FINISHED))
        p->loaded = 0;
      left += p->loaded;
    }
    if (!left)
      break;
    usleep(40 * 1000);
  }
}

int main(void) {
  char fw[16];

  syscall(SYS_thr_set_name, -1, TINT_PROCESS);
  signal(SIGPIPE, SIG_IGN);
  signal(SIGHUP, SIG_IGN);
  signal(SIGCONT, on_wake);
  signal(SIGTERM, on_end);
  signal(SIGINT, on_end);

  log_start();
  firmware_text(fw, sizeof(fw));
  say("%s %s on firmware %s", TINT_NAME, TINT_VERSION, fw);
  replace_older_copy();

  config_load(&app.cfg);
  app.cfg_version = 1;
  const int priority = 256;
  sceUserServiceInitialize(&priority);

  if (http_start()) {
    say("page: could not start (errno %d)", errno);
    notify("%s could not start its page", TINT_NAME);
    return 1;
  }
  run();

  say("stopping");
  leave();
  for (int i = 0; i < 3000 && trace_reap(); i++)
    usleep(20 * 1000); /* ending now would take that process with us */
  app_lock();
  const config_t last = app.cfg;
  const int unsaved = app.cfg_changed != 0;
  app_unlock();
  if (unsaved)
    config_save(&last);
  http_stop();
  notify("%s is off, your controller is back to normal", TINT_NAME);
  return 0;
}
