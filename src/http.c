/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Tint: the web page and the small API behind it.
 *
 * The page is built into the payload and loads nothing from the internet.
 * Like other payload pages it has no password: anyone on your network can
 * change your light. Requests that change something need the X-Tint header,
 * so a website you happen to visit cannot send them.
 */
#include "app.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include "util.h"

#define EMBED(name, file)               \
  __asm__(".section .rodata\n"          \
          ".globl " #name "\n"          \
          ".globl " #name "_end\n"      \
          ".p2align 4\n" #name ":\n"    \
          ".incbin \"" file "\"\n"      \
          #name "_end:\n"               \
          ".previous\n");               \
  extern const char name[];             \
  extern const char name##_end[]

EMBED(page_html, PAGE_HTML);
EMBED(icon_png, ICON_PNG);
EMBED(font_woff2, FONT_WOFF2);

#define REQUEST_MAX 4096
#define CLIENTS_MAX 24
#define STACK_SIZE  (256 * 1024)

static pthread_t server_thread;
static volatile int server_running;
static volatile int server_again;
static atomic_int clients;

/* ------------------------------------------------------------ answers */

static int send_all(int fd, const char *data, size_t size) {
  while (size) {
    const ssize_t n = send(fd, data, size, 0);
    if (n < 0 && errno == EINTR)
      continue;
    if (n <= 0)
      return -1;
    data += n;
    size -= (size_t)n;
  }
  return 0;
}

static void answer(int fd, const char *status, const char *type, const char *cache,
                   const char *body, size_t size) {
  char head[320];
  const int n = snprintf(head, sizeof(head),
                         "HTTP/1.1 %s\r\n"
                         "Content-Type: %s\r\n"
                         "Content-Length: %zu\r\n"
                         "Cache-Control: %s\r\n"
                         "X-Content-Type-Options: nosniff\r\n"
                         "Connection: close\r\n\r\n",
                         status, type, size, cache);
  if (!send_all(fd, head, (size_t)n))
    send_all(fd, body, size);
}

static void answer_text(int fd, const char *status, const char *text) {
  answer(fd, status, "text/plain; charset=utf-8", "no-store", text, strlen(text));
}

/* --------------------------------------------------------------- state */

typedef struct text {
  char *at;
  size_t size;
  size_t used;
} text_t;

static void add(text_t *t, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void add(text_t *t, const char *fmt, ...) {
  if (t->used >= t->size - 1)
    return;
  va_list ap;
  va_start(ap, fmt);
  const int n = vsnprintf(t->at + t->used, t->size - t->used, fmt, ap);
  va_end(ap);
  if (n > 0)
    t->used += (size_t)n;
  if (t->used > t->size - 1)
    t->used = t->size - 1;
}

static void add_quoted(text_t *t, const char *s) {
  add(t, "\"");
  for (; *s; s++) {
    const unsigned char c = (unsigned char)*s;
    if (c == '"' || c == '\\')
      add(t, "\\%c", c);
    else if (c < 0x20)
      add(t, " ");
    else
      add(t, "%c", c);
  }
  add(t, "\"");
}

static const char *side_name(int state) {
  switch (state) {
  case SIDE_STARTING: return "starting";
  case SIDE_ON: return "on";
  case SIDE_FAILED: return "failed";
  case SIDE_OFF: return "off";
  default: return "none";
  }
}

static const char *tile_name(int state) {
  switch (state) {
  case TILE_WORKING: return "working";
  case TILE_ADDED: return "added";
  case TILE_REMOVED: return "removed";
  case TILE_FAILED: return "failed";
  default: return "idle";
  }
}

static void answer_state(int fd) {
  char buf[4096], fw[16], ip[24] = "";
  text_t t = {buf, sizeof(buf), 0};
  const int installed = tile_installed();

  firmware_text(fw, sizeof(fw));
  local_ip(ip, sizeof(ip));

  app_lock();
  const config_t *c = &app.cfg;
  add(&t, "{\"app\":\"%s\",\"version\":\"%s\",\"fw\":\"%s\",\"ip\":\"%s\",\"port\":%d,",
      TINT_NAME, TINT_VERSION, fw, ip, app.port);
  add(&t, "\"on\":%s,\"games\":%s,\"same\":%s,\"pads\":[", c->on ? "true" : "false",
      c->games ? "true" : "false", c->same ? "true" : "false");
  for (int i = 0; i < TINT_PADS; i++) {
    const pick_t *p = &c->pad[i];
    add(&t, "%s{\"mode\":\"%s\",\"period\":%u,\"bright\":%u,\"colors\":[", i ? "," : "",
        mode_name(p->mode), (unsigned)p->period_ms, (unsigned)p->bright);
    for (uint32_t k = 0; k < p->ncolors && k < TINT_COLORS; k++)
      add(&t, "%s\"%06x\"", k ? "," : "", (unsigned)p->color[k]);
    add(&t, "]}");
  }
  add(&t, "],\"home\":{\"state\":\"%s\",\"lit\":%u,\"last\":\"%08x\"},",
      side_name(app.home.state), (unsigned)app.home.lit, (unsigned)app.home.last_set);
  add(&t, "\"game\":{\"state\":\"%s\",\"lit\":%u,\"last\":\"%08x\",\"id\":",
      side_name(app.game.state), (unsigned)app.game.lit, (unsigned)app.game.last_set);
  add_quoted(&t, app.game_id);
  add(&t, ",\"name\":");
  add_quoted(&t, app.game_name);
  add(&t, ",\"skip\":%s},", app.game_id[0] && config_skips(c, app.game_id) ? "true" : "false");
  add(&t, "\"tile\":\"%s\",\"tileThere\":%s}", tile_name(app.tile),
      installed ? "true" : "false");
  app_unlock();

  answer(fd, "200 OK", "application/json", "no-store", buf, t.used);
}

/* ------------------------------------------------------------- changes */

static int is_on(const char *form, const char *key, int now) {
  char v[8];
  return form_get(form, key, v, sizeof(v)) > 0 ? v[0] == '1' : now;
}

/* who=all or who=1..4, and the light itself. */
static void change_look(const char *form) {
  char who[8] = "all";
  form_get(form, "who", who, sizeof(who));

  app_lock();
  config_t *c = &app.cfg;
  if (who[0] >= '1' && who[0] < '1' + TINT_PADS && !who[1]) {
    /* The first time one controller goes its own way, the others keep the
     * light they were showing. */
    for (int i = 1; c->same && i < TINT_PADS; i++)
      c->pad[i] = c->pad[0];
    c->same = 0;
    pick_parse(&c->pad[who[0] - '1'], form);
  } else {
    pick_parse(&c->pad[0], form);
    c->same = 1;
  }
  app_cfg_changed();
  app_unlock();
}

static void change_switches(const char *form) {
  app_lock();
  app.cfg.on = is_on(form, "on", app.cfg.on);
  app.cfg.games = is_on(form, "games", app.cfg.games);
  app.cfg.same = is_on(form, "same", app.cfg.same);
  app_cfg_changed();
  app_unlock();
}

static void change_game(const char *form) {
  char id[GAME_ID_SIZE];
  if (form_get(form, "id", id, sizeof(id)) < 4 ||
      strspn(id, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789") != strlen(id))
    return;
  app_lock();
  config_set_skip(&app.cfg, id, !is_on(form, "use", 1));
  app_cfg_changed();
  app_unlock();
}

/* ------------------------------------------------------------ requests */

static const char *find_header(const char *head, const char *name) {
  const size_t len = strlen(name);
  for (const char *p = strstr(head, "\r\n"); p; p = strstr(p + 2, "\r\n"))
    if (!strncasecmp(p + 2, name, len) && p[2 + len] == ':')
      return p + 2 + len + 1;
  return NULL;
}

static void handle(int fd) {
  char req[REQUEST_MAX + 1];
  size_t used = 0;
  char *body = NULL;
  size_t want = 0;

  /* The browser may send the body in a packet of its own. */
  for (;;) {
    if (!body) {
      char *end = used ? strstr(req, "\r\n\r\n") : NULL;
      if (end) {
        *end = '\0';
        body = end + 4;
        const char *length = find_header(req, "Content-Length");
        const long n = length ? strtol(length, NULL, 10) : 0;
        if (n < 0 || (size_t)n > sizeof(req) - 1 - (size_t)(body - req)) {
          answer_text(fd, "413 Payload Too Large", "too big");
          return;
        }
        want = (size_t)n;
      }
    }
    if (body && used - (size_t)(body - req) >= want)
      break;
    if (used >= sizeof(req) - 1) {
      answer_text(fd, "431 Request Header Fields Too Large", "too big");
      return;
    }
    const ssize_t n = recv(fd, req + used, sizeof(req) - 1 - used, 0);
    if (n < 0 && errno == EINTR)
      continue;
    if (n <= 0)
      return;
    used += (size_t)n;
    req[used] = '\0';
  }
  body[want] = '\0';

  char method[8] = "", path[64] = "";
  if (sscanf(req, "%7s %63s", method, path) != 2) {
    answer_text(fd, "400 Bad Request", "what?");
    return;
  }
  path[strcspn(path, "?#")] = '\0';

  if (!strcmp(method, "GET")) {
    if (!strcmp(path, "/") || !strcmp(path, "/index.html")) {
      answer(fd, "200 OK", "text/html; charset=utf-8", "no-store", page_html,
             (size_t)(page_html_end - page_html));
    } else if (!strcmp(path, "/icon.png") || !strcmp(path, "/favicon.ico")) {
      answer(fd, "200 OK", "image/png", "max-age=86400", icon_png,
             (size_t)(icon_png_end - icon_png));
    } else if (!strcmp(path, "/font.woff2")) {
      answer(fd, "200 OK", "font/woff2", "max-age=86400", font_woff2,
             (size_t)(font_woff2_end - font_woff2));
    } else if (!strcmp(path, "/api/state")) {
      answer_state(fd);
    } else if (!strcmp(path, "/api/log")) {
      char *log = malloc(20 * 1024);
      if (log) {
        const size_t n = log_copy(log, 20 * 1024);
        answer(fd, "200 OK", "text/plain; charset=utf-8", "no-store", log, n);
        free(log);
      } else {
        answer_text(fd, "500 Internal Server Error", "out of memory");
      }
    } else {
      answer_text(fd, "404 Not Found", "not here");
    }
    return;
  }

  if (strcmp(method, "POST")) {
    answer_text(fd, "405 Method Not Allowed", "GET or POST");
    return;
  }
  if (!find_header(req, "X-Tint")) {
    answer_text(fd, "403 Forbidden", "use the Tint page");
    return;
  }

  if (!strcmp(path, "/api/look")) {
    change_look(body);
  } else if (!strcmp(path, "/api/set")) {
    change_switches(body);
  } else if (!strcmp(path, "/api/game")) {
    change_game(body);
  } else if (!strcmp(path, "/api/tile")) {
    tile_start(is_on(body, "add", 1));
  } else if (!strcmp(path, "/api/stop")) {
    say("page: stop");
    app.quit = 1;
  } else {
    answer_text(fd, "404 Not Found", "not here");
    return;
  }
  answer_state(fd);
}

static void *client_main(void *arg) {
  const int fd = (int)(intptr_t)arg;
  const struct timeval limit = {.tv_sec = 5};
  const int one = 1;

  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof(limit));
  setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &limit, sizeof(limit));
  setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
  handle(fd);
  shutdown(fd, SHUT_WR);
  close(fd);
  atomic_fetch_sub(&clients, 1);
  return NULL;
}

/* -------------------------------------------------------------- server */

static int listen_on(int port) {
  struct sockaddr_in at;
  const int one = 1;
  const int fd = socket(AF_INET, SOCK_STREAM, 0);

  if (fd < 0)
    return -1;
  setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
  memset(&at, 0, sizeof(at));
  at.sin_family = AF_INET;
  at.sin_addr.s_addr = htonl(INADDR_ANY);
  at.sin_port = htons((uint16_t)port);
  if (bind(fd, (struct sockaddr *)&at, sizeof(at)) || listen(fd, 16)) {
    const int why = errno;
    close(fd);
    errno = why;
    return -1;
  }
  return fd;
}

static void *server_main(void *arg) {
  pthread_attr_t attr;
  int complained = 0;
  (void)arg;

  pthread_attr_init(&attr);
  pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
  pthread_attr_setstacksize(&attr, STACK_SIZE);

  while (server_running) {
    const int fd = listen_on(TINT_PORT);
    if (fd < 0) {
      if (!complained)
        say("page: port %d is not free yet (errno %d)", TINT_PORT, errno);
      complained = 1;
      usleep(1000 * 1000);
      continue;
    }
    server_again = 0;
    complained = 0;
    app.port = TINT_PORT;
    say("page: listening on port %d", TINT_PORT);

    while (server_running && !server_again) {
      struct pollfd wait = {.fd = fd, .events = POLLIN};
      const int ready = poll(&wait, 1, 500);
      if (ready < 0 && errno != EINTR)
        break;
      if (ready <= 0)
        continue;
      if (wait.revents & (POLLERR | POLLHUP | POLLNVAL))
        break;
      const int client = accept(fd, NULL, NULL);
      if (client < 0) {
        if (errno == EINTR || errno == ECONNABORTED || errno == EAGAIN)
          continue;
        say("page: socket broke (errno %d), opening a new one", errno);
        break;
      }
      pthread_t id;
      if (atomic_fetch_add(&clients, 1) >= CLIENTS_MAX ||
          pthread_create(&id, &attr, client_main, (void *)(intptr_t)client)) {
        atomic_fetch_sub(&clients, 1);
        close(client);
      }
    }
    close(fd);
    usleep(200 * 1000);
  }
  pthread_attr_destroy(&attr);
  return NULL;
}

int http_start(void) {
  server_running = 1;
  if (pthread_create(&server_thread, NULL, server_main, NULL)) {
    server_running = 0;
    return -1;
  }
  return 0;
}

void http_restart(void) { server_again = 1; }

void http_stop(void) {
  if (!server_running)
    return;
  server_running = 0;
  pthread_join(server_thread, NULL);
  for (int i = 0; i < 20 && atomic_load(&clients) > 0; i++)
    usleep(50 * 1000);
}
