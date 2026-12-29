/* SPDX-License-Identifier: GPL-3.0-or-later
 * Tint: a note to itself, for when the whole PS5 crashes. */
#include "note.h"

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "util.h"

/* Setting the clock moves the start time a little too. */
#define SAME_START 60

/* When the PS5 was switched on, and for how many seconds it has been on. */
static void this_start(long long *at, long long *up) {
  struct timespec real = {0}, since = {0};
  clock_gettime(CLOCK_REALTIME, &real);
  clock_gettime(CLOCK_MONOTONIC, &since);
  *at = (long long)real.tv_sec - (long long)since.tv_sec;
  *up = (long long)since.tv_sec;
}

void note_write(const char *path, const char *text) {
  long long at, up;
  char line[96];

  this_start(&at, &up);
  const int n = snprintf(line, sizeof(line), "%lld %lld %s\n", at, up, text);
  const int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
  if (fd < 0)
    return;
  if (n > 0 && n < (int)sizeof(line) && write(fd, line, (size_t)n) == n)
    fsync(fd); /* a crash would take what is not on the disk yet */
  close(fd);

  const int dir = open(TINT_DIR, O_RDONLY | O_DIRECTORY);
  if (dir >= 0) {
    fsync(dir);
    close(dir);
  }
}

void note_remove(const char *path) {
  unlink(path);
}

int note_from_crash(const char *path, char *text, size_t size) {
  long long at, up, then_at = 0, then_up = 0;
  char line[96];
  int skip = 0;

  if (read_file(path, line, sizeof(line)) <= 0)
    return 0;
  unlink(path);
  if (sscanf(line, "%lld %lld %n", &then_at, &then_up, &skip) != 2 || !skip)
    return 0;

  this_start(&at, &up);
  if (up >= then_up && at - then_at < SAME_START)
    return 0; /* only Tint was closed, not the PS5 */
  line[strcspn(line, "\n")] = '\0';
  snprintf(text, size, "%s", line + skip);
  return 1;
}
