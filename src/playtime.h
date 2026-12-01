/* Play time per game, in onecart/playtime.txt on the system card: one line per game, "<seconds> <ROM file name>". No logging and no
 * globals, so tests/unit.c runs it on the build machine. */
#pragma once

/* the seconds played so far of game (a ROM file name); 0 when the file or the game's line is missing */
long playtime_read(const char *path, const char *game);

/* sets game's seconds, keeping every other game's line; crash-safe like store(). 0, or -1 with errno set */
int playtime_write(const char *path, const char *game, long seconds);
