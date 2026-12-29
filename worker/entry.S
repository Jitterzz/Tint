/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Tint: the first instructions that run inside the other process.
 *
 * The payload stops the process, points one of its threads here with the
 * shared data in rdi, and lets it run up to the int3. All this does is start
 * the worker as its own thread. The payload then puts the borrowed thread
 * back exactly where it was.
 *
 * It runs on the borrowed thread's own stack, below everything the thread has
 * there (see trace_run), and saves the floating point registers, so nothing
 * of the thread is lost.
 */
    .intel_syntax noprefix
    .section .text.entry, "ax", @progbits
    .globl  tint_entry
    .type   tint_entry, @function
    .hidden tint_worker
tint_entry:
    mov     rbx, rdi
    cld
    xor     ebp, ebp

    mov     rcx, qword ptr [rbx + 0x08]      /* fpu_area */
    mov     eax, 7                           /* x87, SSE and AVX */
    xor     edx, edx
    xsave64 [rcx]

    lea     rdi, [rbx + 0x18]                /* &thread */
    xor     esi, esi                         /* default attributes */
    lea     rdx, [rip + tint_worker]
    mov     rcx, rbx                         /* worker argument: shared data */
    call    qword ptr [rbx + 0x10]           /* pthread_create */
    mov     dword ptr [rbx + 0x20], eax      /* create_rc */

    mov     rcx, qword ptr [rbx + 0x08]
    mov     eax, 7
    xor     edx, edx
    xrstor64 [rcx]
1:
    int3
    jmp     1b
    .size   tint_entry, . - tint_entry
    .att_syntax prefix

    .section .note.GNU-stack, "", @progbits
