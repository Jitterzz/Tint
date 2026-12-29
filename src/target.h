/* SPDX-License-Identifier: GPL-3.0-or-later
 * Tint: find the home screen, the open game, and older copies of Tint. */
#pragma once

#include <stddef.h>
#include <sys/types.h>

#define GAME_ID_SIZE   16
#define GAME_NAME_SIZE 128

/* A running process by name. 0 when there is none, -1 when the PS5 could not
 * be asked. */
pid_t proc_find(const char *name);

/* The game or app that is open. 0 when there is none, -1 when the PS5 could
 * not be asked. `keep` is the one found last time: it is returned again as
 * long as it is still running. */
pid_t game_find(pid_t keep, char id[GAME_ID_SIZE]);

int proc_alive(pid_t pid);
int proc_is_stopped(pid_t pid);
/* Seconds since the process started, or -1. */
long proc_age(pid_t pid);

/* "Astro Bot" for "PPSA01325". Falls back to the ID. */
void game_name(const char *id, char *out, size_t size);
