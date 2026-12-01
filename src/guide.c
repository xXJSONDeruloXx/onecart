#include "guide.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "storage.h"

int guide_find(const char *dir, const char *rom, char *path, size_t n)
{
    const char *base = strrchr(rom, '/') ? strrchr(rom, '/') + 1 : rom;
    char name[256];
    snprintf(name, sizeof name, "%s", base);
    char *dot = strrchr(name, '.');
    if (dot) *dot = 0;
    struct stat st;
    snprintf(path, n, "%s/%s.txt", dir, name);
    if (!stat(path, &st) && S_ISREG(st.st_mode)) return 0;
    DIR *d = opendir(dir);
    if (!d) return -1;
    char best[256] = "";
    struct dirent *e;
    while ((e = readdir(d))) {
        size_t l = strlen(e->d_name);
        if (l < 5 || e->d_name[0] == '.' || strcasecmp(e->d_name + l - 4, ".txt")) continue;
        snprintf(path, n, "%s/%s", dir, e->d_name);
        if (stat(path, &st) || !S_ISREG(st.st_mode)) continue;
        if (!best[0] || strcmp(e->d_name, best) < 0) snprintf(best, sizeof best, "%s", e->d_name);
    }
    closedir(d);
    if (!best[0]) return -1;
    snprintf(path, n, "%s/%s", dir, best);
    return 0;
}

/* the columns byte i takes at column col: tabs reach the next multiple of 8; a line end inside a joined paragraph is a space; carriage
 * returns and UTF-8 continuation bytes take none */
static int width(const struct guide *g, size_t i, int col)
{
    unsigned char c = g->text[i];
    if (c == '\r' || (c & 0xc0) == 0x80) return 0;
    if (c == '\t') return 8 - col % 8;
    return 1;
}

static int decoration(unsigned char c) { return c > ' ' && c < 127 && !isalnum(c); }

/* a line of symbols only (=====, -=-=-=, *****): a rule, never wrapped */
static int is_rule(const char *s, const char *e)
{
    int marks = 0;
    for (; s < e; s++) {
        unsigned char c = *s;
        if (isalnum(c) || c >= 0x80) return 0;
        if (decoration(c)) marks++;
    }
    return marks >= 8;
}

static int has_letters(const char *s, const char *e)
{
    for (; s < e; s++)
        if (isalpha((unsigned char)*s)) return 1;
    return 0;
}

/* "=== Title ===", "-=  1. Title -=": decorated at both ends */
static int framed(const char *s, const char *e)
{
    while (s < e && *s == ' ') s++;
    while (e > s && (e[-1] == ' ' || e[-1] == '\r')) e--;
    return e - s > 4 && decoration(s[0]) && decoration(s[1]) && decoration(e[-1]) && decoration(e[-2]);
}

/* a search code like [WLK01] on the line: where it starts and its length, or 0 */
static int code_at(const char *s, const char *e, const char **code)
{
    for (const char *p = s; p < e; p++) {
        if (*p != '[') continue;
        const char *q = p + 1;
        while (q < e && q - p <= 9 && (isupper((unsigned char)*q) || isdigit((unsigned char)*q))) q++;
        if (q < e && *q == ']' && q - p >= 4) { *code = p; return (int)(q - p + 1); }
    }
    return 0;
}

static size_t line_end(const struct guide *g, size_t s)
{
    const char *nl = memchr(g->text + s, '\n', g->n - s);
    return nl ? (size_t)(nl - g->text) : g->n;
}

/* a numbered or bulleted list item ("- x", "* x", "3. x", "2) x"): kept on its own line */
static int list_item(const char *s, const char *e)
{
    if (e - s >= 2 && strchr("-*+o", s[0]) && s[1] == ' ') return 1;
    const char *p = s;
    while (p < e && isdigit((unsigned char)*p)) p++;
    return p > s && p + 1 < e && (*p == '.' || *p == ')') && p[1] == ' ';
}

/* whether the source line after the one ending at e continues the paragraph that line ends: the guide's own wrapping for its width
 * (the line above runs long, the next goes on as plain text) rather than a list, a table, a heading or a new paragraph */
static int joins(const struct guide *g, size_t ps, size_t e)
{
    size_t ns = e + 1;
    if (ns >= g->n) return 0;
    size_t ne = line_end(g, ns);
    const char *p = g->text + ps, *pe = g->text + e, *n = g->text + ns, *nend = g->text + ne;
    while (pe > p && (pe[-1] == ' ' || pe[-1] == '\r')) pe--;
    /* (an indented line, a title centred with spaces say, is not running prose) */
    if (*p == ' ' || *p == '\t' || pe - p < 55 || n >= nend || *n == ' ' || *n == '\t' || *n == '\r') return 0;
    if (!has_letters(n, nend) || is_rule(n, nend) || framed(p, pe) || framed(n, nend) || list_item(n, nend)) return 0;
    /* a line over a rule is a heading */
    if (ne < g->n) {
        size_t as = ne + 1, ae = line_end(g, as);
        if (is_rule(g->text + as, g->text + ae)) return 0;
    }
    return 1;
}

static void push(size_t **a, int *n, int *cap, size_t v)
{
    if (*n == *cap) { *cap = *cap ? *cap * 2 : 1024; *a = realloc(*a, *cap * sizeof **a); }
    (*a)[(*n)++] = v;
}

int guide_load(struct guide *g, const char *path, int cols)
{
    memset(g, 0, sizeof *g);
    g->text = slurp(path, &g->n);
    if (!g->text || cols < 8) { free(g->text); g->text = NULL; return -1; }
    g->cols = cols;
    int cap = 0, src_n = 0, src_cap = 0;
    size_t *src = NULL;      /* each source line's start, then its first wrapped line */
    size_t *first = NULL;
    int first_n = 0, first_cap = 0;
    for (size_t s = 0; s < g->n;) {
        size_t e = line_end(g, s);
        push(&src, &src_n, &src_cap, s);
        push(&first, &first_n, &first_cap, (size_t)g->lines);
        push(&g->line, &g->lines, &cap, s);
        if (!is_rule(g->text + s, g->text + e)) {
            /* the lines after it that were wrapped for a wider page join it, and the paragraph is wrapped again to this width */
            size_t ps = s;
            while (e < g->n && joins(g, ps, e)) {
                ps = e + 1;
                push(&src, &src_n, &src_cap, ps);
                push(&first, &first_n, &first_cap, (size_t)(g->lines - 1));
                e = line_end(g, ps);
            }
            /* a line centred for a wider page (a title) loses indentation instead of wrapping, and is centred again */
            size_t lead = 0, body = 0;
            while (s + lead < e && g->text[s + lead] == ' ') lead++;
            for (size_t i = s + lead; i < e; i++) body += width(g, i, (int)body);
            size_t from = s;
            if (lead + body > (size_t)cols && body <= (size_t)cols) {
                from = s + lead - (cols - body) / 2;
                g->line[g->lines - 1] = from;
            }
            int col = 0;
            size_t ls = from, sp = 0;
            for (size_t i = from; i < e; i++) {
                int w = width(g, i, col);
                if (col + w > cols && col > 0) {
                    size_t brk = sp > ls ? sp : i;
                    push(&g->line, &g->lines, &cap, brk);
                    ls = brk;
                    sp = 0;
                    col = 0;
                    for (size_t j = brk; j < i; j++) col += width(g, j, col);
                    w = width(g, i, col);
                }
                col += w;
                if (g->text[i] == ' ' || g->text[i] == '\t' || g->text[i] == '\n') sp = i + 1;
            }
        }
        s = e + 1;
    }
    /* chapters: a heading between two rules, over a rule, decorated at both ends, or carrying a search code seen earlier (in the
     * contents) */
    int chap_cap = 0, chap_n = 0;
    size_t *chap = NULL;
    for (int k = 0; k < src_n && chap_n < 500; k++) {
        const char *s = g->text + src[k], *e = g->text + (k + 1 < src_n ? src[k + 1] - 1 : g->n);
        if (!has_letters(s, e) || e - s > 76) continue;
        const char *ps = k > 0 ? g->text + src[k - 1] : NULL, *pe = s - 1;
        const char *ns = k + 1 < src_n ? e + 1 : NULL, *ne = k + 2 < src_n ? g->text + src[k + 2] - 1 : g->text + g->n;
        int rule_above = ps && is_rule(ps, pe), rule_below = ns && is_rule(ns, ne);
        int heading = (rule_above && rule_below) || (rule_below && !rule_above) || framed(s, e);
        const char *code;
        int len = code_at(s, e, &code);
        if (!heading && len) {
            for (int j = 0; j < k && !heading; j++) {
                const char *js = g->text + src[j], *je = g->text + src[j + 1] - 1;
                for (const char *p = js; p + len <= je; p++)
                    if (!memcmp(p, code, len)) { heading = 1; break; }
            }
        }
        if (heading) push(&chap, &chap_n, &chap_cap, first[k]);
    }
    g->chapters = chap_n;
    g->chapter = malloc((chap_n ? chap_n : 1) * sizeof *g->chapter);
    for (int i = 0; i < chap_n; i++) g->chapter[i] = (int)chap[i];
    free(chap);
    free(src);
    free(first);
    return 0;
}

void guide_free(struct guide *g)
{
    free(g->text);
    free(g->line);
    free(g->chapter);
    memset(g, 0, sizeof *g);
}

/* bytes s..e as at most cols printable characters, trailing spaces dropped */
static void printable(const struct guide *g, size_t s, size_t e, char *out)
{
    int col = 0;
    for (size_t j = s; j < e && col < g->cols; j++) {
        unsigned char c = g->text[j];
        /* a line end within a joined paragraph is a space; the one ending the line, the end */
        if (c == '\n') {
            if (j + 1 >= e) break;
            out[col++] = ' ';
            continue;
        }
        if (c == '\r' || (c & 0xc0) == 0x80) continue;
        if (c == '\t') {
            int to = col + 8 - col % 8;
            while (col < to && col < g->cols) out[col++] = ' ';
            continue;
        }
        out[col++] = c >= 0x80 ? '?' : c < ' ' || c == 127 ? ' ' : (char)c;
    }
    while (col > 0 && out[col - 1] == ' ') col--;
    out[col] = 0;
}

void guide_line(const struct guide *g, int i, char *out)
{
    if (i < 0 || i >= g->lines) { out[0] = 0; return; }
    printable(g, g->line[i], i + 1 < g->lines ? g->line[i + 1] : g->n, out);
}

void guide_chapter_title(const struct guide *g, int c, char *out)
{
    if (c < 0 || c >= g->chapters) { out[0] = 0; return; }
    size_t s = g->line[g->chapter[c]];
    const char *nl = memchr(g->text + s, '\n', g->n - s);
    size_t e = nl ? (size_t)(nl - g->text) : g->n;
    const char *code;
    int len = code_at(g->text + s, g->text + e, &code);
    /* the search code goes, then the decoration at both ends */
    char line[512];
    int n = 0;
    for (size_t j = s; j < e && n < (int)sizeof line - 1; j++) {
        if (len && g->text + j >= code && g->text + j < code + len) continue;
        line[n++] = g->text[j];
    }
    int a = 0, b = n;
    while (a < b && !isalnum((unsigned char)line[a])) a++;
    while (b > a && !isalnum((unsigned char)line[b - 1]) && line[b - 1] != ')') b--;
    struct guide one = *g;
    one.text = line + a;
    one.n = (size_t)(b - a);
    printable(&one, 0, one.n, out);
}

int guide_line_at(const struct guide *g, size_t off)
{
    int lo = 0, hi = g->lines - 1;
    if (hi < 0) return 0;
    while (lo < hi) {
        int mid = (lo + hi + 1) / 2;
        if (g->line[mid] <= off) lo = mid; else hi = mid - 1;
    }
    return lo;
}

int guide_chapter_of(const struct guide *g, int i)
{
    int found = -1;
    for (int c = 0; c < g->chapters && g->chapter[c] <= i; c++) found = c;
    return found;
}
