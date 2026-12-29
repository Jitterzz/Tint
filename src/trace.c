/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Tint: stop another process for a moment, and run a little code in it.
 *
 * The method is the one the PS5 ELF loader uses for every payload it starts
 * (ps5-payload-dev/elfldr, pt.c, by John Törnblom), with a few additions:
 *
 *  - nothing here waits forever,
 *  - signals meant for the process are passed on to it,
 *  - the thread is only borrowed at a calm moment, and only that thread is
 *    ever put back,
 *  - if our code goes wrong in there, the process carries on as if nothing
 *    happened.
 */
#include "trace.h"

#include <errno.h>
#include <sched.h>
#include <signal.h>
#include <string.h>
#include <sys/ptrace.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#include <ps5/kernel.h>

#include "target.h"
#include "util.h"

#define DEBUGGER_AUTHID 0x4800000000010003ull
#define FLAG_CARRY      0x001
#define FLAG_TRAP       0x100
#define FLAG_DIRECTION  0x400

/* A function may keep things this far below its stack pointer (128 bytes),
 * and a little room to spare. */
#define RED_ZONE 256

/* Code this close to a `syscall` of the system library belongs to it. */
#define SYSTEM_SPAN 0x80000

/* A process that could not be let go right away. */
static trace_t stuck;

static int raise_rights(trace_t *t) {
  static const uint8_t all[16] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
                                  0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
  const pid_t me = getpid();

  t->old_authid = kernel_get_ucred_authid(me);
  if (!t->old_authid || kernel_get_ucred_caps(me, t->old_caps))
    return -1;
  if (kernel_set_ucred_authid(me, DEBUGGER_AUTHID))
    return -1;
  if (kernel_set_ucred_caps(me, all)) {
    kernel_set_ucred_authid(me, t->old_authid);
    return -1;
  }
  t->raised = 1;
  return 0;
}

static void lower_rights(trace_t *t) {
  if (!t->raised)
    return;
  const pid_t me = getpid();
  kernel_set_ucred_caps(me, t->old_caps);
  kernel_set_ucred_authid(me, t->old_authid);
  t->raised = 0;
}

static int pt(int request, pid_t pid, void *addr, int data) {
  return (int)syscall(SYS_ptrace, request, pid, addr, data);
}

/* The thread that made the process stop, or 0. While the process is stopped,
 * reading and writing registers is about this thread. */
static int stopped_thread(pid_t pid) {
  struct ptrace_lwpinfo info;
  memset(&info, 0, sizeof(info));
  if (pt(PT_LWPINFO, pid, &info, sizeof(info)) == -1 || info.pl_lwpid <= 0)
    return 0;
  return info.pl_lwpid;
}

static int is_borrowed(const trace_t *t) {
  const int thread = stopped_thread(t->pid);
  return !thread || !t->thread || thread == t->thread;
}

static int is_crash(int sig) {
  return sig == SIGSEGV || sig == SIGBUS || sig == SIGILL || sig == SIGFPE ||
         sig == SIGSYS;
}

/* Wait until the process stops, and remember which signal did it. */
static int wait_stop(trace_t *t, int64_t timeout_ms) {
  const int64_t end = now_ms() + timeout_ms;

  for (unsigned spin = 0;; spin++) {
    int status = 0;
    const pid_t got = waitpid(t->pid, &status, WNOHANG);
    if (got == t->pid) {
      if (WIFSTOPPED(status)) {
        t->running = 0;
        t->sig = WSTOPSIG(status);
        return 0;
      }
      t->gone = 1;
      errno = ESRCH;
      return -1;
    }
    if (got < 0 && errno != EINTR) {
      t->gone = 1;
      return -1;
    }
    if (now_ms() >= end) {
      errno = ETIMEDOUT;
      return -1;
    }
    if (spin < 400)
      sched_yield();
    else
      usleep(500);
  }
}

/* Go on, handing over a signal that was meant for the process. */
static int resume(trace_t *t, int sig) {
  if (pt(PT_CONTINUE, t->pid, (void *)1, sig == SIGSTOP ? 0 : sig) == -1)
    return -1;
  t->running = 1;
  return 0;
}

/* Wait until the borrowed thread reaches its trap. */
static int wait_trap(trace_t *t, int timeout_ms) {
  const int64_t end = now_ms() + timeout_ms;

  for (;;) {
    const int64_t left = end - now_ms();
    if (wait_stop(t, left > 0 ? left : 0))
      return -1;
    if ((t->sig == SIGTRAP || is_crash(t->sig)) && is_borrowed(t)) {
      if (t->sig == SIGTRAP)
        return 0;
      errno = EFAULT; /* our doing: it will be put back, not passed on */
      return -1;
    }
    if (resume(t, t->sig))
      return -1;
  }
}

int trace_write(trace_t *t, intptr_t at, const void *data, size_t size) {
  struct ptrace_io_desc io = {.piod_op = PIOD_WRITE_D,
                              .piod_offs = (void *)at,
                              .piod_addr = (void *)(uintptr_t)data,
                              .piod_len = size};
  if (pt(PT_IO, t->pid, &io, 0) == -1)
    return -1;
  return io.piod_len == size ? 0 : -1;
}

int trace_read(trace_t *t, intptr_t at, void *data, size_t size) {
  struct ptrace_io_desc io = {.piod_op = PIOD_READ_D,
                              .piod_offs = (void *)at,
                              .piod_addr = data,
                              .piod_len = size};
  if (pt(PT_IO, t->pid, &io, 0) == -1)
    return -1;
  return io.piod_len == size ? 0 : -1;
}

/* The code of the system libraries can be run but not read by everyone, and a
 * failed read can look like a good one. So this only counts for something
 * after it has found the `syscall` we know about. */
static int is_syscall(pid_t pid, intptr_t at) {
  uint8_t op[2] = {0};
  return !kernel_proc_copyout(pid, at, op, sizeof(op)) && op[0] == 0x0f && op[1] == 0x05;
}

int trace_attach(trace_t *t, pid_t pid, intptr_t syscall_at) {
  memset(t, 0, sizeof(*t));
  t->pid = pid;
  t->syscall_at = syscall_at;

  if (trace_reap()) {
    errno = EBUSY;
    return -1;
  }
  if (raise_rights(t))
    return -1;
  if (pt(PT_ATTACH, pid, NULL, 0) == -1) {
    const int why = errno;
    lower_rights(t);
    errno = why;
    return -1;
  }
  t->attached = 1;
  t->running = 1;

  int rc = wait_stop(t, 3000);
  while (!rc && t->sig != SIGSTOP) {
    rc = resume(t, t->sig);
    if (!rc)
      rc = wait_stop(t, 3000);
  }
  if (!rc) {
    t->arrived = 1;
    t->thread = stopped_thread(pid);
    t->readable = is_syscall(pid, syscall_at);
    if (pt(PT_GETREGS, pid, &t->saved, 0) == -1)
      rc = -1;
  }
  if (rc) {
    const int why = errno;
    trace_detach(t);
    errno = why;
  }
  return rc;
}

int trace_calm(const trace_t *t) {
  const struct reg *r = &t->saved;
  const int64_t away = (int64_t)r->r_rip - (int64_t)t->syscall_at;
  const int in_system = away > -SYSTEM_SPAN && away < SYSTEM_SPAN;
  int at_call, after_call;

  if (t->readable) {
    at_call = is_syscall(t->pid, r->r_rip);
    after_call = is_syscall(t->pid, r->r_rip - 2);
  } else {
    /* Every system call of the library has the same shape and alignment, so
     * the address and the registers tell it too. */
    at_call = in_system && (away & 15) == 0 && r->r_rax > 0 && r->r_rax < 1024 &&
              r->r_r10 == r->r_rcx;
    after_call = in_system && (away & 15) == 2;
  }

  /* About to make a system call again that our stop interrupted. */
  if (at_call)
    return CALM_YES;
  /* Just told that its wait was interrupted or over: carry flag plus one of
   * these errors. Without that it may still be on its way out of the system,
   * which would write over the registers we want to borrow. */
  if (after_call)
    return (r->r_rflags & FLAG_CARRY) &&
                   (r->r_rax == EINTR || r->r_rax == ETIMEDOUT || r->r_rax == EAGAIN)
               ? CALM_YES
               : CALM_NO;
  /* In the middle of the system library it may hold a lock that starting a
   * thread needs too. */
  return in_system ? CALM_NO : CALM_BUSY;
}

/* Put the thread back and let go. The process has to be standing still, with
 * the borrowed thread as the one that stopped it if we used that. */
static int let_go(trace_t *t) {
  if (t->dirty) {
    if (pt(PT_SETREGS, t->pid, &t->saved, 0) == -1)
      return -1;
    t->dirty = 0;
  }
  return pt(PT_DETACH, t->pid, NULL, 0) == -1 ? -1 : 0;
}

int trace_detach(trace_t *t) {
  int rc = 0;

  if (t->attached) {
    if (t->gone) {
      pt(PT_DETACH, t->pid, NULL, 0); /* in case there is anything left */
      rc = -1;
    } else if (t->running || !t->arrived || let_go(t)) {
      /* It is still on its way to the point where we can let go. Leave it
       * running, trace_reap() finishes this. */
      rc = -1;
      stuck = *t;
      stuck.raised = 0;
      say("process %d needs a moment more", (int)t->pid);
    }
    t->attached = 0;
  }
  lower_rights(t);
  return rc;
}

int trace_reap(void) {
  trace_t *const t = &stuck;
  int done = 0;

  if (t->pid <= 0)
    return 0;
  if (t->running && wait_stop(t, 0)) {
    if (t->gone)
      t->pid = 0;
    return t->pid > 0;
  }
  if (raise_rights(t))
    return 1;

  int here = 1;
  if (!t->arrived)
    here = t->sig == SIGSTOP;
  else if (t->dirty)
    here = (t->sig == SIGTRAP || is_crash(t->sig)) && is_borrowed(t);
  if (here)
    done = !let_go(t);
  else
    resume(t, t->sig);
  lower_rights(t);

  if (done)
    say("process %d let go", (int)t->pid);
  else if (!proc_alive(t->pid))
    done = 1;
  if (done)
    t->pid = 0;
  return !done;
}

int trace_syscall(trace_t *t, long number, const uint64_t args[6], uint64_t *result) {
  struct reg r = t->saved;

  r.r_rip = t->syscall_at;
  r.r_rax = number;
  r.r_rdi = (int64_t)args[0];
  r.r_rsi = (int64_t)args[1];
  r.r_rdx = (int64_t)args[2];
  r.r_r10 = (int64_t)args[3];
  r.r_r8 = (int64_t)args[4];
  r.r_r9 = (int64_t)args[5];
  r.r_rflags &= ~(int64_t)(FLAG_CARRY | FLAG_TRAP | FLAG_DIRECTION);

  if (pt(PT_SETREGS, t->pid, &r, 0) == -1)
    return -1;
  t->dirty = 1;

  /* One step is the whole system call. */
  for (int tries = 0; tries < 8; tries++) {
    if (pt(PT_STEP, t->pid, (void *)1, 0) == -1)
      return -1;
    t->running = 1;
    if (wait_trap(t, 3000) || pt(PT_GETREGS, t->pid, &r, 0) == -1)
      return -1;
    if (r.r_rip != t->syscall_at)
      break;
  }

  if (r.r_rip == t->syscall_at || r.r_rsp != t->saved.r_rsp) {
    errno = EPROTO;
    return -1;
  }
  if (r.r_rflags & FLAG_CARRY) {
    errno = (int)r.r_rax;
    return -1;
  }
  *result = (uint64_t)r.r_rax;
  return 0;
}

int trace_run(trace_t *t, intptr_t entry, uint64_t arg, size_t span, int timeout_ms) {
  struct reg r = t->saved;

  r.r_rip = entry;
  r.r_rdi = (int64_t)arg;
  r.r_rsp = (int64_t)(((uint64_t)t->saved.r_rsp - RED_ZONE) & ~(uint64_t)63);
  r.r_rflags &= ~(int64_t)(FLAG_CARRY | FLAG_TRAP | FLAG_DIRECTION);

  if (pt(PT_SETREGS, t->pid, &r, 0) == -1)
    return -1;
  t->dirty = 1;
  if (resume(t, 0) || wait_trap(t, timeout_ms) ||
      pt(PT_GETREGS, t->pid, &r, 0) == -1)
    return -1;
  if (r.r_rip <= entry || r.r_rip > entry + (intptr_t)span) {
    errno = EPROTO;
    return -1;
  }
  return 0;
}
