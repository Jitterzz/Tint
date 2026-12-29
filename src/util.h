/* SPDX-License-Identifier: GPL-3.0-or-later
 * Tint: small helpers used everywhere. */
#pragma once

#include <stddef.h>
#include <stdint.h>

#define TINT_NAME    "Tint"
#define TINT_VERSION "1.0.1"
#define TINT_PROCESS "tint.elf"
#define TINT_DIR     "/data/tint"

/* For a system function that some firmware may not have. Without this the ELF
 * loader would refuse to start Tint there. Check it before calling it. */
#define OPTIONAL __attribute__((weak))

int64_t now_ms(void);

/* Everything logged goes to the kernel log, to /data/tint/log.txt and to a
 * buffer the page can show. */
void log_start(void);
void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
size_t log_copy(char *out, size_t size);

/* A pop-up on the TV. */
void notify(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/* The console's address on your network. Returns 0 when it has one. */
int local_ip(char *out, size_t size);

/* "14.42" */
void firmware_text(char *out, size_t size);

/* Read a whole small file and end it with a 0. Returns its size or -1. */
long read_file(const char *path, char *out, size_t size);
int write_file(const char *path, const void *data, size_t size);
