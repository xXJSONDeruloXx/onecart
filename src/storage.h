/* Files on the cards: whole-file reads, crash-safe writes and finding the game. No logging and no globals, so tests/unit.c runs them on
 * the build machine. */
#pragma once
#include <stddef.h>

/* the whole file in a malloc'd buffer, with a 0 after its last byte; NULL when it is missing, empty or unreadable */
void *slurp(const char *path, size_t *size);

/* Written to a temporary name, flushed to the card, then renamed over the old file: a power cut leaves either the old or the new one.
 * 0 when the data is on the card; -1 (errno set) otherwise, with the old file untouched and no temporary file left behind. */
int store(const char *path, const void *data, size_t size);

/* The game in dir: the ROM (.gba, .gb, .gbc) whose name sorts first, and its battery save and resume state paths beside it. 0, or -1
 * when dir holds no ROM. */
int find_rom(const char *dir, char *rom, size_t rom_n, char *sav, size_t sav_n, char *state, size_t state_n);
