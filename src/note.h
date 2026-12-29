/* SPDX-License-Identifier: GPL-3.0-or-later
 * Tint: a note to itself, for when the whole PS5 crashes.
 *
 * Tint leaves a note on the disk before it joins a process, and takes it away
 * when all is well. If the note is still there after the PS5 was switched on
 * again, that was the last thing Tint did before the crash. */
#pragma once

#include <stddef.h>

void note_write(const char *path, const char *text);
void note_remove(const char *path);

/* Take the note an earlier run left. Returns 1 when the PS5 has been off since
 * then, with the text of the note in `text`. */
int note_from_crash(const char *path, char *text, size_t size);
