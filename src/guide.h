/* A text guide for the game (a GameFAQs walkthrough, say): a .txt file next to the game, wrapped to the menu's width, with its chapters
 * found from the headings. No drawing, logging or globals, so tests/unit.c runs it on the build machine. */
#pragma once
#include <stddef.h>

struct guide {
    char *text;
    size_t n;
    size_t *line;      /* where each wrapped line starts in text */
    int lines;
    int *chapter;      /* the wrapped lines that start a chapter */
    int chapters;
    int cols;
};

/* the guide for rom in dir: <name>.txt beside it, or else the first .txt there (by name); 0, or -1 when there is none */
int guide_find(const char *dir, const char *rom, char *path, size_t n);

/* reads path and wraps it to cols characters; 0, or -1 */
int guide_load(struct guide *g, const char *path, int cols);
void guide_free(struct guide *g);

/* wrapped line i as cols printable ASCII characters at most (tabs expanded, anything else shown as '?'), into out[cols + 1] */
void guide_line(const struct guide *g, int i, char *out);

/* a chapter's heading without its decoration, into out[cols + 1] */
void guide_chapter_title(const struct guide *g, int c, char *out);

/* the wrapped line holding byte offset off of the text */
int guide_line_at(const struct guide *g, size_t off);

/* the chapter that line i is in (the last one starting at or before it); -1 before the first */
int guide_chapter_of(const struct guide *g, int i);
