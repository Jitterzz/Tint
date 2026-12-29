/* SPDX-License-Identifier: GPL-3.0-or-later
 * Tint: stop another process for a moment, and run a little code in it. */
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#include <machine/reg.h>

typedef struct trace {
  pid_t pid;
  int thread;        /* the borrowed thread, 0 when the PS5 would not say */
  int attached;
  int arrived;       /* the stop that comes with attaching has been seen */
  int running;       /* it is not standing still right now */
  int gone;          /* it closed */
  int sig;           /* the signal of the last stop */
  int dirty;         /* the borrowed thread is not back in its place yet */
  int readable;      /* we can look at the code of the system library */
  struct reg saved;  /* where the borrowed thread was */
  intptr_t syscall_at;
  uint64_t old_authid;
  uint8_t old_caps[16];
  int raised;
} trace_t;

/* Stop the process. The thread that stops first becomes the borrowed one.
 * syscall_at: address of a `syscall` instruction in its libkernel. */
int trace_attach(trace_t *t, pid_t pid, intptr_t syscall_at);

/* What the borrowed thread was doing when it was stopped. */
enum {
  CALM_NO = -1,  /* maybe still inside the system: the worst moment */
  CALM_BUSY = 0, /* running its own code: only if there is no better one */
  CALM_YES = 1   /* waiting in the system: the best moment */
};
int trace_calm(const trace_t *t);

/* Put the borrowed thread back and let the process go on. */
int trace_detach(trace_t *t);

/* Call this regularly. It finishes a detach that could not be done at once.
 * Returns 1 while one is still waiting. */
int trace_reap(void);

int trace_write(trace_t *t, intptr_t at, const void *data, size_t size);
int trace_read(trace_t *t, intptr_t at, void *data, size_t size);

/* Make one system call as that process. */
int trace_syscall(trace_t *t, long number, const uint64_t args[6], uint64_t *result);

/* Run code at `entry` with one argument until it reaches an int3 that lies
 * inside [entry, entry + span). It runs on the borrowed thread's own stack. */
int trace_run(trace_t *t, intptr_t entry, uint64_t arg, size_t span, int timeout_ms);
