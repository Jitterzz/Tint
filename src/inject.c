/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Tint: put the worker into another process and talk to it.
 *
 * Two pages are added to the process, one for the code and one for the data,
 * and the worker is started there as a thread. Nothing that belongs to the
 * process is changed: no patches, no hooks, nothing on the disk. It is all
 * gone when the process closes.
 */
#include "inject.h"

#include <errno.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <ps5/kernel.h>
#include <ps5/mdbg.h>

#include "target.h"
#include "trace.h"
#include "util.h"

__asm__(".section .rodata\n"
        ".globl worker_bin\n"
        ".globl worker_bin_end\n"
        ".p2align 4\n"
        "worker_bin:\n"
        ".incbin \"" WORKER_BIN "\"\n"
        "worker_bin_end:\n"
        ".previous\n");
extern const uint8_t worker_bin[];
extern const uint8_t worker_bin_end[];

/* entry.S ends in an int3 within this many bytes. */
#define ENTRY_SPAN 0x50

/* While there is this much patience left, wait for a better moment. Below
 * that, take the thread as it is, like other loaders do right away. */
#define BUSY_BELOW 30
#define ANY_BELOW  0

static intptr_t find_call(pid_t pid, uint32_t module, const char *name) {
  const intptr_t at = kernel_dynlib_dlsym(pid, module, name);
  return at > 0 ? at : 0;
}

/* Every process has its own copy of the system library, under one of two
 * numbers. */
static uint32_t find_kernel_library(pid_t pid) {
  if (find_call(pid, 0x2001, "pthread_create"))
    return 0x2001;
  if (find_call(pid, 0x1, "pthread_create"))
    return 0x1;
  return 0;
}

static int find_calls(pid_t pid, uint32_t role, shared_t *s, intptr_t *syscall_at) {
  const uint32_t kernel = find_kernel_library(pid);
  uint32_t pad = 0, user = 0;

  if (!kernel) {
    say("process %d: system library not found", (int)pid);
    return -1;
  }
  if (kernel_dynlib_handle(pid, "libScePad.sprx", &pad) || !pad) {
    say("process %d: controller library not loaded", (int)pid);
    return -1;
  }

  s->pthread_create = (uint64_t)find_call(pid, kernel, "pthread_create");
  s->call.usleep = (uint64_t)find_call(pid, kernel, "usleep");
  if (!s->call.usleep)
    s->call.usleep = (uint64_t)find_call(pid, kernel, "sceKernelUsleep");
  s->call.clock_gettime = (uint64_t)find_call(pid, kernel, "clock_gettime");
  if (!s->call.clock_gettime)
    s->call.clock_gettime = (uint64_t)find_call(pid, kernel, "sceKernelClockGettime");
  s->call.thread_self = (uint64_t)find_call(pid, kernel, "pthread_self");
  s->call.thread_detach = (uint64_t)find_call(pid, kernel, "pthread_detach");
  s->call.pad_get_handle = (uint64_t)find_call(pid, pad, "scePadGetHandle");
  s->call.pad_set_light = (uint64_t)find_call(pid, pad, "scePadSetLightBar");
  s->call.pad_reset_light = (uint64_t)find_call(pid, pad, "scePadResetLightBar");

  if (role == ROLE_HOME) {
    s->call.pad_open = (uint64_t)find_call(pid, pad, "scePadOpen");
    s->call.pad_close = (uint64_t)find_call(pid, pad, "scePadClose");
    if (!kernel_dynlib_handle(pid, "libSceUserService.sprx", &user) && user) {
      s->call.user_list =
          (uint64_t)find_call(pid, user, "sceUserServiceGetLoginUserIdList");
      s->call.user_foreground =
          (uint64_t)find_call(pid, user, "sceUserServiceGetForegroundUser");
      s->call.user_number =
          (uint64_t)find_call(pid, user, "sceUserServiceGetUserNumber");
    }
  }

  if (!s->pthread_create || !s->call.usleep || !s->call.clock_gettime ||
      !s->call.pad_get_handle || !s->call.pad_set_light || !s->call.pad_reset_light ||
      (role == ROLE_HOME && !s->call.user_list && !s->call.user_foreground)) {
    say("process %d: missing calls (thread %d sleep %d clock %d get %d set %d "
        "reset %d users %d/%d)",
        (int)pid, !!s->pthread_create, !!s->call.usleep, !!s->call.clock_gettime,
        !!s->call.pad_get_handle, !!s->call.pad_set_light, !!s->call.pad_reset_light,
        !!s->call.user_list, !!s->call.user_foreground);
    return -1;
  }

  /* getpid() is: mov rax, 20; mov r10, rcx; syscall. */
  const intptr_t getpid_at = find_call(pid, kernel, "getpid");
  *syscall_at = getpid_at + 0xa;
  return getpid_at ? 0 : -1;
}

static int place_worker(trace_t *t, const shared_t *s, size_t code_size, intptr_t *base) {
  const uint64_t map[6] = {0, 2 * WORKER_PAGE, PROT_READ | PROT_WRITE,
                           MAP_PRIVATE | MAP_ANONYMOUS, (uint64_t)-1, 0};
  uint64_t at = 0, ignored = 0;
  shared_t check;
  uint8_t head[64];

  if (trace_syscall(t, SYS_mmap, map, &at) || at < 0x10000 || (at & (WORKER_PAGE - 1))) {
    say("no memory for the worker (errno %d, address %llx)", errno,
        (unsigned long long)at);
    return -1;
  }

  const intptr_t code = (intptr_t)at;
  const intptr_t data = code + WORKER_PAGE;
  const uint64_t apart[6] = {at, 2 * WORKER_PAGE, PROT_READ, 0, 0, 0};
  const uint64_t writable[6] = {(uint64_t)data, WORKER_PAGE, PROT_READ | PROT_WRITE, 0, 0, 0};
  const uint64_t unmap[6] = {at, 2 * WORKER_PAGE, 0, 0, 0, 0};
  shared_t mine = *s;
  mine.fpu_area = (uint64_t)data + WORKER_FPU_AT;

  if (trace_write(t, code, worker_bin, code_size) ||
      trace_write(t, data, &mine, sizeof(mine)) ||
      trace_read(t, code, head, sizeof(head)) || memcmp(head, worker_bin, sizeof(head)) ||
      trace_read(t, data, &check, sizeof(check)) || memcmp(&check, &mine, sizeof(check))) {
    say("could not copy the worker (errno %d)", errno);
    goto fail;
  }

  /* The system may have glued the new pages to memory the process already
   * had. kernel_mprotect() works on whole blocks, so first set our pages
   * apart: a different protection makes them a block of their own. */
  if (trace_syscall(t, SYS_mprotect, apart, &ignored)) {
    say("could not set the worker's memory apart (errno %d)", errno);
    goto fail;
  }
  /* Now our block becomes read + run, and then its data half goes back to
   * plain read + write memory. */
  if (kernel_mprotect(t->pid, code, WORKER_PAGE, PROT_READ | PROT_EXEC)) {
    say("could not make the worker runnable (errno %d)", errno);
    goto fail;
  }
  if (trace_syscall(t, SYS_mprotect, writable, &ignored)) {
    say("could not set up the worker's data (errno %d)", errno);
    goto fail;
  }
  *base = code;
  return 0;

fail:
  trace_syscall(t, SYS_munmap, unmap, &ignored);
  return -1;
}

int worker_load(worker_t *w, pid_t pid, uint32_t role, const control_t *ctl, int patience) {
  const size_t code_size = (size_t)(worker_bin_end - worker_bin);
  const char *where = role == ROLE_HOME ? "home screen" : "game";
  intptr_t syscall_at = 0, base = 0;
  shared_t s;
  trace_t t;

  memset(&s, 0, sizeof(s));
  s.magic = TINT_MAGIC;
  s.role = role;
  s.create_rc = -1;
  s.seq = 2;
  s.ctl = *ctl;
  if (code_size < 64 || code_size > WORKER_PAGE)
    return LOAD_FAILED;
  if (find_calls(pid, role, &s, &syscall_at))
    return LOAD_FAILED;

  if (proc_is_stopped(pid))
    return LOAD_LATER; /* the PS5 has put it on hold */

  /* From here on the process stands still, so keep it short. */
  if (trace_attach(&t, pid, syscall_at)) {
    say("%s: could not stop process %d (errno %d)", where, (int)pid, errno);
    return LOAD_FAILED;
  }
  const int calm = trace_calm(&t);
  if (calm < CALM_YES && patience > (calm == CALM_BUSY ? BUSY_BELOW : ANY_BELOW)) {
    trace_detach(&t);
    if (patience % 20 == 1)
      say("%s: no calm moment yet (%d, call %+lld, rax %llx, flags %llx, code %s)", where,
          calm, (long long)t.saved.r_rip - (long long)syscall_at,
          (unsigned long long)t.saved.r_rax, (unsigned long long)t.saved.r_rflags,
          t.readable ? "readable" : "not readable");
    return LOAD_LATER;
  }

  int rc = LOAD_FAILED;
  if (!place_worker(&t, &s, code_size, &base)) {
    if (trace_run(&t, base, (uint64_t)base + WORKER_PAGE, ENTRY_SPAN, 3000)) {
      say("%s: the worker did not start (errno %d)", where, errno);
    } else {
      int32_t create_rc = -1;
      if (trace_read(&t, base + WORKER_PAGE + (intptr_t)offsetof(shared_t, create_rc),
                     &create_rc, sizeof(create_rc)) ||
          create_rc != 0)
        say("%s: no thread for the worker (error %d)", where, (int)create_rc);
      else
        rc = LOAD_OK;
    }
  }
  if (trace_detach(&t))
    say("%s: could not let go of process %d cleanly", where, (int)pid);
  if (rc != LOAD_OK)
    return rc;

  memset(w, 0, sizeof(*w));
  w->pid = pid;
  w->role = role;
  w->data = base + WORKER_PAGE;
  w->seq = s.seq;
  w->sent = *ctl;
  uint32_t magic = 0;
  w->direct = !mdbg_copyout(pid, w->data, &magic, sizeof(magic)) && magic == TINT_MAGIC;
  say("%s: worker running in process %d at %llx (calm %d, code %s, debug call %s)",
      where, (int)pid, (unsigned long long)base, calm,
      t.readable ? "readable" : "not readable", w->direct ? "works" : "refused");
  return LOAD_OK;
}

/* Reach into the worker's data. The debug system call checks that the process
 * is still there. The SDK's other way does not, so it is only used on consoles
 * where the first one never worked, and only right after checking. */
static int put(worker_t *w, size_t offset, const void *data, size_t size) {
  const intptr_t at = w->data + (intptr_t)offset;
  if (w->direct)
    return mdbg_copyin(w->pid, data, at, size) ? -1 : 0;
  return proc_alive(w->pid) ? kernel_proc_copyin(w->pid, data, at, size) : -1;
}

static int get(worker_t *w, size_t offset, void *data, size_t size) {
  const intptr_t at = w->data + (intptr_t)offset;
  if (w->direct)
    return mdbg_copyout(w->pid, at, data, size) ? -1 : 0;
  return proc_alive(w->pid) ? kernel_proc_copyout(w->pid, at, data, size) : -1;
}

int worker_send(worker_t *w, const control_t *ctl) {
  if (!memcmp(&w->sent, ctl, sizeof(*ctl)))
    return 0;
  const uint32_t busy = w->seq + 1, done = w->seq + 2;
  if (put(w, offsetof(shared_t, seq), &busy, sizeof(busy)) ||
      put(w, offsetof(shared_t, ctl), ctl, sizeof(*ctl)) ||
      put(w, offsetof(shared_t, seq), &done, sizeof(done)))
    return -1;
  w->seq = done;
  w->sent = *ctl;
  return 0;
}

int worker_beat(worker_t *w) {
  const uint32_t beat = w->beat + 1;
  if (put(w, offsetof(shared_t, beat), &beat, sizeof(beat)))
    return -1;
  w->beat = beat;
  return 0;
}

int worker_look(worker_t *w, worker_status_t *st) {
  uint32_t magic = 0;
  if (get(w, 0, &magic, sizeof(magic)) || magic != TINT_MAGIC)
    return -1;
  return get(w, offsetof(shared_t, st), st, sizeof(*st));
}

void worker_stop(worker_t *w) {
  const uint32_t stop = 1;
  put(w, offsetof(shared_t, stop), &stop, sizeof(stop));
}
