#define _GNU_SOURCE
#include "playtime.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "storage.h"

/* the game named on a line, after its seconds: the rest of the line, so names with spaces work */
static const char *line_game(const char *line, long *seconds)
{
    char *end;
    *seconds = strtol(line, &end, 10);
    if (end == line || *end != ' ') return NULL;
    return end + 1;
}

long playtime_read(const char *path, const char *game)
{
    size_t n;
    char *text = slurp(path, &n);
    if (!text) return 0;
    long found = 0;
    size_t len = strlen(game);
    for (char *line = text; line < text + n;) {
        char *nl = memchr(line, '\n', text + n - line);
        size_t ll = nl ? (size_t)(nl - line) : (size_t)(text + n - line);
        if (ll && line[ll - 1] == '\r') ll--;
        char saved = line[ll];
        line[ll] = 0;
        long s;
        const char *g = line_game(line, &s);
        if (g && strlen(g) == len && !memcmp(g, game, len) && s > 0) found = s;
        line[ll] = saved;
        line = nl ? nl + 1 : text + n;
    }
    free(text);
    return found;
}

int playtime_write(const char *path, const char *game, long seconds)
{
    size_t n = 0, len = strlen(game);
    char *text = slurp(path, &n);
    char *out = NULL;
    size_t out_n = 0;
    FILE *f = open_memstream(&out, &out_n);
    if (!f) { free(text); return -1; }
    for (char *line = text; text && line < text + n;) {
        char *nl = memchr(line, '\n', text + n - line);
        size_t ll = nl ? (size_t)(nl - line) : (size_t)(text + n - line);
        size_t cut = ll && line[ll - 1] == '\r' ? ll - 1 : ll;
        char saved = line[cut];
        line[cut] = 0;
        long s;
        const char *g = line_game(line, &s);
        int mine = g && strlen(g) == len && !memcmp(g, game, len);
        line[cut] = saved;
        if (!mine && cut) fprintf(f, "%.*s\n", (int)cut, line);
        line = nl ? nl + 1 : text + n;
    }
    fprintf(f, "%ld %s\n", seconds, game);
    fclose(f);
    free(text);
    int r = store(path, out, out_n);
    int err = errno;
    free(out);
    errno = err;
    return r;
}
