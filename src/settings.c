#define _GNU_SOURCE
#include "settings.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "storage.h"

static const struct key {
    const char *name;
    size_t offset;
    int min, max;
    int player;   /* changed on the handheld and written back */
} keys[] = {
    { "rotate", offsetof(struct settings, rotate), -1, 270, 0 },
    { "scale_fill", offsetof(struct settings, scale_fill), 0, 3, 1 },
    { "volume", offsetof(struct settings, volume), 0, 20, 1 },
    { "brightness", offsetof(struct settings, brightness), 1, 20, 1 },
    { "ff_speed", offsetof(struct settings, ff_speed), 2, 16, 1 },
    { "rewind_seconds", offsetof(struct settings, rewind_seconds), 0, 600, 0 },
    { "rewind_every", offsetof(struct settings, rewind_every), 0, 60, 0 },
    { "autosave_minutes", offsetof(struct settings, autosave_minutes), 0, 1440, 0 },
    { "debug_seconds", offsetof(struct settings, debug_seconds), 0, 86400, 0 },
    { "screen_filter", offsetof(struct settings, screen_filter), 0, 2, 1 },
    { "colors", offsetof(struct settings, colors), 0, 1, 1 },
    { "ghosting", offsetof(struct settings, ghosting), 0, 3, 1 },
    { "start_muted", offsetof(struct settings, start_muted), 0, 1, 1 },
    { "usb_shell", offsetof(struct settings, usb_shell), 0, 1, 0 },
    { "menu_page", offsetof(struct settings, menu_page), 0, 2, 1 },
    { "menu_row", offsetof(struct settings, menu_row), 0, 12, 1 },
};
#define NKEYS (sizeof keys / sizeof keys[0])

static int *field(struct settings *s, const struct key *k) { return (int *)((char *)s + k->offset); }
static int value(const struct settings *s, const struct key *k) { return *(const int *)((const char *)s + k->offset); }

void settings_clamp(struct settings *s)
{
    for (size_t i = 0; i < NKEYS; i++) {
        int *v = field(s, &keys[i]);
        if (*v < keys[i].min) *v = keys[i].min;
        if (*v > keys[i].max) *v = keys[i].max;
    }
    if (s->rotate != 0 && s->rotate != 90 && s->rotate != 180 && s->rotate != 270) s->rotate = -1;
}

void settings_read(const char *path, struct settings *s)
{
    FILE *f = fopen(path, "r");
    if (f) {
        char *line = NULL;
        size_t cap = 0;
        while (getline(&line, &cap, f) > 0) {
            char key[64];
            int v;
            if (line[0] == '#' || line[0] == ';') continue;
            /* anything else, "rotate = auto" included, leaves the value as it was */
            if (sscanf(line, " %63[a-z_] = %d", key, &v) != 2) continue;
            for (size_t i = 0; i < NKEYS; i++)
                if (!strcmp(key, keys[i].name)) *field(s, &keys[i]) = v;
        }
        free(line);
        fclose(f);
    }
    settings_clamp(s);
}

static const struct key *player_key(const char *line)
{
    for (size_t i = 0; i < NKEYS; i++) {
        size_t n = strlen(keys[i].name);
        if (keys[i].player && !strncmp(line, keys[i].name, n) && (line[n] == ' ' || line[n] == '=' || line[n] == '\t')) return &keys[i];
    }
    return NULL;
}

int settings_write(const char *path, const struct settings *s)
{
    char *out = NULL;
    size_t out_n = 0;
    FILE *o = open_memstream(&out, &out_n);
    if (!o) return -1;
    int done[NKEYS] = { 0 };
    FILE *f = fopen(path, "r");
    if (f) {
        char *line = NULL;
        size_t cap = 0;
        ssize_t len;
        while ((len = getline(&line, &cap, f)) > 0) {
            const struct key *k = player_key(line);
            if (k) {
                fprintf(o, "%s = %d\n", k->name, value(s, k));
                done[k - keys] = 1;
            } else {
                fwrite(line, 1, len, o);
                if (line[len - 1] != '\n') fputc('\n', o);
            }
        }
        free(line);
        fclose(f);
    }
    for (size_t i = 0; i < NKEYS; i++)
        if (keys[i].player && !done[i]) fprintf(o, "%s = %d\n", keys[i].name, value(s, &keys[i]));
    if (fclose(o)) { free(out); return -1; }
    int r = store(path, out, out_n);
    free(out);
    return r;
}
