/* A number per game, in a file of the system card's onecart/ folder: one line per game, "<number> <ROM file name>". Play time
 * (playtime.txt) and the place each game's guide was left at (guide-places.txt). No logging and no globals, so tests/unit.c runs it on
 * the build machine. */
#pragma once

/* game's number (game: a ROM file name); 0 when the file or the game's line is missing */
long pergame_read(const char *path, const char *game);

/* sets game's number, keeping every other game's line; crash-safe like store(). 0, or -1 with errno set */
int pergame_write(const char *path, const char *game, long value);
