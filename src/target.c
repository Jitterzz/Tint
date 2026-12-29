/* SPDX-License-Identifier: GPL-3.0-or-later
 * Tint: find the home screen, the open game, and older copies of Tint. */
#include "target.h"

#include <ctype.h>
#include <errno.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/proc.h>
#include <sys/sysctl.h>
#include <sys/time.h>
#include <sys/user.h>
#include <unistd.h>

#include <ps5/kernel.h>

#include "util.h"

/* Offsets other payloads already rely on. A different SDK must be checked. */
_Static_assert(offsetof(struct kinfo_proc, ki_pid) == 72, "process list layout");
_Static_assert(offsetof(struct kinfo_proc, ki_comm) == 447, "process list layout");

typedef struct app_info {
  uint32_t app_id;
  uint64_t unknown1;
  char title_id[14];
  char unknown2[0x3c];
} app_info_t;

int sceKernelGetAppInfo(pid_t pid, app_info_t *info);

typedef struct proc_entry {
  pid_t pid;
  char name[COMMLEN + 1];
} proc_entry_t;

/* Every running process. The caller frees the list. -1 when it failed. */
static int proc_list(proc_entry_t **out) {
  int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0};

  *out = NULL;
  for (int tries = 0; tries < 3; tries++) {
    size_t size = 0;
    if (sysctl(mib, 4, NULL, &size, NULL, 0) || !size || size > 16u << 20)
      return -1;
    size += size / 4 + 4096; /* new ones may start in between */

    uint8_t *buf = malloc(size);
    if (!buf)
      return -1;
    if (sysctl(mib, 4, buf, &size, NULL, 0)) {
      const int again = errno == ENOMEM;
      free(buf);
      if (again)
        continue;
      return -1;
    }

    const size_t least = offsetof(struct kinfo_proc, ki_comm) + COMMLEN + 1;
    proc_entry_t *list = calloc(size / least + 1, sizeof(*list));
    int count = 0;
    for (size_t at = 0; list && at + least <= size;) {
      int step = 0;
      memcpy(&step, buf + at, sizeof(step));
      if (step < (int)least || (size_t)step > size - at)
        break;
      memcpy(&list[count].pid, buf + at + offsetof(struct kinfo_proc, ki_pid),
             sizeof(pid_t));
      memcpy(list[count].name, buf + at + offsetof(struct kinfo_proc, ki_comm), COMMLEN);
      list[count].name[COMMLEN] = '\0';
      if (buf[at + offsetof(struct kinfo_proc, ki_stat)] != SZOMB) /* already closed */
        count++;
      at += (size_t)step;
    }
    free(buf);
    if (!list)
      return -1;
    *out = list;
    return count;
  }
  return -1;
}

static int proc_info(pid_t pid, struct kinfo_proc *info) {
  int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PID, pid};
  uint8_t buf[2048];
  size_t size = sizeof(buf);

  if (pid <= 0 || sysctl(mib, 4, buf, &size, NULL, 0) || size < sizeof(*info))
    return -1;
  memcpy(info, buf, sizeof(*info));
  return info->ki_pid == pid ? 0 : -1;
}

pid_t proc_find(const char *name) {
  proc_entry_t *list = NULL;
  const int count = proc_list(&list);
  const pid_t me = getpid();
  pid_t found = 0;

  if (count < 0)
    return -1;
  for (int i = 0; i < count && !found; i++)
    if (list[i].pid != me && !strcmp(list[i].name, name))
      found = list[i].pid;
  free(list);
  return found;
}

int proc_alive(pid_t pid) {
  return pid > 0 && (kill(pid, 0) == 0 || errno != ESRCH);
}

int proc_is_stopped(pid_t pid) {
  struct kinfo_proc info;
  return proc_info(pid, &info) == 0 && info.ki_stat == SSTOP;
}

long proc_age(pid_t pid) {
  struct kinfo_proc info;
  struct timeval now;
  if (proc_info(pid, &info) || gettimeofday(&now, NULL))
    return -1;
  const long age = (long)(now.tv_sec - info.ki_start.tv_sec);
  return age < 0 ? -1 : age;
}

/* A title like PPSA01325, and not one of the console's own apps. */
static int is_game(pid_t pid, char id[GAME_ID_SIZE]) {
  app_info_t info;
  uint32_t pad = 0;

  memset(&info, 0, sizeof(info));
  if (sceKernelGetAppInfo(pid, &info) || !info.app_id)
    return 0;
  size_t n = 0;
  while (n < sizeof(info.title_id) && n < GAME_ID_SIZE - 1 &&
         isalnum((unsigned char)info.title_id[n])) {
    id[n] = info.title_id[n];
    n++;
  }
  id[n] = '\0';
  if (n < 4 || !strncmp(id, "NPXS", 4))
    return 0;
  /* Without the controller library there is nothing to light up (yet). */
  return kernel_dynlib_handle(pid, "libScePad.sprx", &pad) == 0 && pad;
}

pid_t game_find(pid_t keep, char id[GAME_ID_SIZE]) {
  proc_entry_t *list = NULL;
  const int count = proc_list(&list);
  const pid_t me = getpid();
  pid_t found = 0;

  if (count < 0)
    return -1;
  for (int i = 0; keep > 0 && i < count; i++)
    if (list[i].pid == keep)
      found = keep;
  for (int i = 0; i < count && !found; i++)
    if (list[i].pid != me && !strcmp(list[i].name, "eboot.bin") &&
        is_game(list[i].pid, id))
      found = list[i].pid;
  free(list);
  return found;
}

/* ---------------------------------------------------------------- names */

static void put_utf8(char *out, size_t size, size_t *n, unsigned c) {
  char b[3];
  size_t len;
  if (c < 0x80) {
    b[0] = (char)c;
    len = 1;
  } else if (c < 0x800) {
    b[0] = (char)(0xc0 | (c >> 6));
    b[1] = (char)(0x80 | (c & 63));
    len = 2;
  } else {
    b[0] = (char)(0xe0 | (c >> 12));
    b[1] = (char)(0x80 | ((c >> 6) & 63));
    b[2] = (char)(0x80 | (c & 63));
    len = 3;
  }
  if (*n + len < size) {
    memcpy(out + *n, b, len);
    *n += len;
  }
}

/* Copy the string that follows `"key" :`. Enough JSON for param.json. */
static int json_text(const char *from, const char *key, char *out, size_t size) {
  char quoted[48];
  size_t n = 0;

  snprintf(quoted, sizeof(quoted), "\"%s\"", key);
  const char *p = strstr(from, quoted);
  if (!p)
    return -1;
  p += strlen(quoted);
  while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == ':')
    p++;
  if (*p++ != '"')
    return -1;
  while (*p && *p != '"') {
    if (*p != '\\') {
      if (n + 1 < size)
        out[n++] = *p;
      p++;
      continue;
    }
    p++;
    if (*p == 'u') {
      unsigned c = 0;
      int i = 1;
      while (i <= 4 && isxdigit((unsigned char)p[i])) {
        const int d = tolower((unsigned char)p[i]);
        c = c * 16 + (unsigned)(d <= '9' ? d - '0' : d - 'a' + 10);
        i++;
      }
      if (i == 5 && c >= 0x20 && (c < 0xd800 || c > 0xdfff))
        put_utf8(out, size, &n, c);
      p += i;
    } else if (*p) {
      const char c = *p == 'n' || *p == 't' || *p == 'r' ? ' ' : *p;
      if (n + 1 < size)
        out[n++] = c;
      p++;
    }
  }
  out[n] = '\0';
  return n ? 0 : -1;
}

/* PS4 games keep their title in an older format. */
static int sfo_title(const char *b, size_t size, char *out, size_t out_size) {
  uint32_t keys, data, count;
  if (size < 20 || memcmp(b, "\0PSF", 4))
    return -1;
  memcpy(&keys, b + 8, 4);
  memcpy(&data, b + 12, 4);
  memcpy(&count, b + 16, 4);
  for (uint32_t i = 0; i < count && i < 256; i++) {
    const size_t at = 20 + (size_t)i * 16;
    uint16_t key;
    uint32_t len, value;
    if (at + 16 > size)
      return -1;
    memcpy(&key, b + at, 2);
    memcpy(&len, b + at + 4, 4);
    memcpy(&value, b + at + 12, 4);
    const size_t k = (size_t)keys + key, v = (size_t)data + value;
    if (k + 6 > size || memcmp(b + k, "TITLE", 6))
      continue;
    if (v >= size || len > size - v || !len)
      return -1;
    snprintf(out, out_size, "%.*s", (int)len, b + v);
    return out[0] ? 0 : -1;
  }
  return -1;
}

void game_name(const char *id, char *out, size_t size) {
  static char buf[96 * 1024];
  static const char *const places[] = {"/user/appmeta/%s/param.%s",
                                       "/system_data/priv/appmeta/%s/param.%s",
                                       "/user/app/%s/sce_sys/param.%s"};
  char path[128];

  snprintf(out, size, "%s", id);
  for (size_t i = 0; i < sizeof(places) / sizeof(places[0]); i++) {
    snprintf(path, sizeof(path), places[i], id, "json");
    if (read_file(path, buf, sizeof(buf)) > 0) {
      char lang[24], found[GAME_NAME_SIZE] = "";
      const char *from = buf;
      if (!json_text(buf, "defaultLanguage", lang, sizeof(lang))) {
        char quoted[32];
        snprintf(quoted, sizeof(quoted), "\"%s\"", lang);
        /* The first hit is the value of defaultLanguage itself or the
         * block of that language. The title comes after the block starts. */
        for (const char *p = buf; (p = strstr(p, quoted)) != NULL; p++) {
          const char *q = p + strlen(quoted);
          while (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n')
            q++;
          if (*q == ':') {
            from = p;
            break;
          }
        }
      }
      if (!json_text(from, "titleName", found, sizeof(found)) ||
          !json_text(buf, "titleName", found, sizeof(found))) {
        snprintf(out, size, "%s", found);
        return;
      }
    }
    snprintf(path, sizeof(path), places[i], id, "sfo");
    const long n = read_file(path, buf, sizeof(buf));
    if (n > 0 && !sfo_title(buf, (size_t)n, out, size))
      return;
  }
}
