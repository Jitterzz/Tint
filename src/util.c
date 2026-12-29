/* SPDX-License-Identifier: GPL-3.0-or-later
 * Tint: small helpers used everywhere. */
#include "util.h"

#include <fcntl.h>
#include <ifaddrs.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <netinet/in.h>

#include <ps5/kernel.h>
#include <ps5/klog.h>

#define LOG_PATH     TINT_DIR "/log.txt"
#define LOG_FILE_MAX (128 * 1024)

typedef struct notify_request {
  char reserved[45];
  char message[3075];
} notify_request_t;

int sceKernelSendNotificationRequest(int device, notify_request_t *request,
                                     size_t size, int blocking);

static pthread_mutex_t log_lock = PTHREAD_MUTEX_INITIALIZER;
static char log_text[16 * 1024];
static size_t log_used;
static size_t log_file_size;
static int64_t log_zero;

int64_t now_ms(void) {
  struct timespec t = {0};
  clock_gettime(CLOCK_MONOTONIC, &t);
  return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

void log_start(void) {
  mkdir(TINT_DIR, 0777);
  log_zero = now_ms();
  const int fd = open(LOG_PATH, O_WRONLY | O_CREAT | O_TRUNC, 0666);
  if (fd >= 0)
    close(fd);
}

void say(const char *fmt, ...) {
  char line[400];
  const int64_t at = now_ms() - log_zero;
  int n = snprintf(line, sizeof(line), "[%6lld.%03lld] ", (long long)(at / 1000),
                   (long long)(at % 1000));

  va_list ap;
  va_start(ap, fmt);
  const int m = vsnprintf(line + n, sizeof(line) - (size_t)n - 1, fmt, ap);
  va_end(ap);
  if (m > 0)
    n += m;
  if (n > (int)sizeof(line) - 2)
    n = (int)sizeof(line) - 2;
  line[n++] = '\n';
  line[n] = '\0';

  klog_printf("[tint] %s", line);

  pthread_mutex_lock(&log_lock);
  const size_t len = (size_t)n;
  if (log_used + len >= sizeof(log_text)) {
    /* Full: forget the older half, from the start of a line. */
    const char *from = memchr(log_text + log_used / 2, '\n', log_used - log_used / 2);
    const size_t skip = from ? (size_t)(from + 1 - log_text) : log_used;
    memmove(log_text, log_text + skip, log_used - skip);
    log_used -= skip;
  }
  memcpy(log_text + log_used, line, len);
  log_used += len;

  if (log_file_size + len < LOG_FILE_MAX) {
    const int fd = open(LOG_PATH, O_WRONLY | O_CREAT | O_APPEND, 0666);
    if (fd >= 0) {
      if (write(fd, line, len) == (ssize_t)len)
        log_file_size += len;
      close(fd);
    }
  }
  pthread_mutex_unlock(&log_lock);
}

size_t log_copy(char *out, size_t size) {
  if (!size)
    return 0;
  pthread_mutex_lock(&log_lock);
  const size_t n = log_used < size - 1 ? log_used : size - 1;
  memcpy(out, log_text + (log_used - n), n);
  pthread_mutex_unlock(&log_lock);
  out[n] = '\0';
  return n;
}

void notify(const char *fmt, ...) {
  notify_request_t req;
  memset(&req, 0, sizeof(req));

  va_list ap;
  va_start(ap, fmt);
  vsnprintf(req.message, sizeof(req.message), fmt, ap);
  va_end(ap);
  sceKernelSendNotificationRequest(0, &req, sizeof(req), 0);
}

int local_ip(char *out, size_t size) {
  struct ifaddrs *list = NULL;
  int found = -1;

  if (getifaddrs(&list) != 0)
    return -1;
  for (struct ifaddrs *i = list; i && found; i = i->ifa_next) {
    if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET)
      continue;
    if (i->ifa_name && !strncmp(i->ifa_name, "lo", 2))
      continue;
    struct sockaddr_in in;
    memcpy(&in, i->ifa_addr, sizeof(in));
    const uint32_t a = ntohl(in.sin_addr.s_addr);
    if (!a || (a >> 24) == 127)
      continue;
    snprintf(out, size, "%u.%u.%u.%u", (unsigned)(a >> 24),
             (unsigned)((a >> 16) & 255), (unsigned)((a >> 8) & 255),
             (unsigned)(a & 255));
    found = 0;
  }
  freeifaddrs(list);
  return found;
}

void firmware_text(char *out, size_t size) {
  const uint32_t v = kernel_get_fw_version();
  snprintf(out, size, "%x.%02x", (unsigned)(v >> 24), (unsigned)((v >> 16) & 255));
}

long read_file(const char *path, char *out, size_t size) {
  const int fd = open(path, O_RDONLY);
  if (fd < 0)
    return -1;
  size_t used = 0;
  while (used < size - 1) {
    const ssize_t n = read(fd, out + used, size - 1 - used);
    if (n <= 0)
      break;
    used += (size_t)n;
  }
  close(fd);
  out[used] = '\0';
  return (long)used;
}

int write_file(const char *path, const void *data, size_t size) {
  const int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
  if (fd < 0)
    return -1;
  const char *p = data;
  size_t left = size;
  while (left) {
    const ssize_t n = write(fd, p, left);
    if (n <= 0)
      break;
    p += n;
    left -= (size_t)n;
  }
  const int closed = close(fd);
  return left || closed ? -1 : 0;
}
