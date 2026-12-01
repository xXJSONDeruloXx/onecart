/* Unit tests for the parts of the frontend that do not need the handheld: crash-safe card writes, finding the game, settings.ini and play time.
 * tools/unit-test.sh builds and runs them on the build machine. */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../src/guide.h"
#include "../src/pergame.h"
#include "../src/settings.h"
#include "../src/storage.h"

static int failures, checks;
#define CHECK(cond) do { checks++; if (!(cond)) { failures++; fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); } } while (0)

static char dir[256];

static const char *at(const char *name)
{
    static char p[4][512];
    static int i;
    i = (i + 1) % 4;
    snprintf(p[i], sizeof p[i], "%s/%s", dir, name);
    return p[i];
}

static void put(const char *name, const char *text)
{
    FILE *f = fopen(at(name), "w");
    fputs(text, f);
    fclose(f);
}

static char *get(const char *name)
{
    size_t n;
    char *b = slurp(at(name), &n);
    if (!b) return NULL;
    b = realloc(b, n + 1);
    b[n] = 0;
    return b;
}

/* no temporary files left in dir */
static int no_tmp(void)
{
    DIR *d = opendir(dir);
    struct dirent *e;
    int clean = 1;
    while ((e = readdir(d)))
        if (strstr(e->d_name, ".tmp")) clean = 0;
    closedir(d);
    return clean;
}

static void test_store(void)
{
    CHECK(store(at("a.sav"), "hello", 5) == 0);
    char *s = get("a.sav");
    CHECK(s && !strcmp(s, "hello"));
    free(s);
    CHECK(store(at("a.sav"), "bye", 3) == 0);
    s = get("a.sav");
    CHECK(s && !strcmp(s, "bye"));
    free(s);
    CHECK(no_tmp());

    /* a folder that does not exist */
    errno = 0;
    CHECK(store(at("missing/a.sav"), "x", 1) == -1 && errno == ENOENT);

    /* the rename fails (a folder holding a file sits where the save goes): nothing replaced, nothing left behind */
    mkdir(at("b.state"), 0755);
    put("b.state/keep", "k");
    CHECK(store(at("b.state"), "new", 3) == -1);
    s = get("b.state/keep");
    CHECK(s && !strcmp(s, "k"));
    free(s);
    CHECK(no_tmp());

    /* a zero-length write is a valid (empty) file */
    CHECK(store(at("empty"), "", 0) == 0);
    struct stat st;
    CHECK(!stat(at("empty"), &st) && st.st_size == 0);
}

static void test_slurp(void)
{
    size_t n = 99;
    CHECK(slurp(at("nothing-here"), &n) == NULL && n == 0);
    put("zero", "");
    CHECK(slurp(at("zero"), &n) == NULL && n == 0);
    CHECK(slurp(dir, &n) == NULL && n == 0);
    put("text", "abc");
    char *b = slurp(at("text"), &n);
    CHECK(b && n == 3 && !memcmp(b, "abc", 3));
    free(b);
}

static void test_find_rom(void)
{
    char rom[512], sav[512], state[512];
    mkdir(at("games"), 0755);
    CHECK(find_rom(at("games"), rom, sizeof rom, sav, sizeof sav, state, sizeof state) == -1);
    put("games/notes.txt", "");
    put("games/.hidden.gba", "");
    put("games/b game.gba", "");
    put("games/zelda.GBC", "");
    CHECK(find_rom(at("games"), rom, sizeof rom, sav, sizeof sav, state, sizeof state) == 0);
    CHECK(!strcmp(rom, at("games/b game.gba")));
    CHECK(!strcmp(sav, at("games/b game.sav")));
    CHECK(!strcmp(state, at("games/b game.state")));
    /* byte order: upper case before lower case */
    put("games/Metroid.gb", "");
    CHECK(find_rom(at("games"), rom, sizeof rom, sav, sizeof sav, state, sizeof state) == 0);
    CHECK(!strcmp(rom, at("games/Metroid.gb")));
    CHECK(find_rom(at("no-such-dir"), rom, sizeof rom, sav, sizeof sav, state, sizeof state) == -1);
}

static void test_settings_read(void)
{
    struct settings s = SETTINGS_DEFAULTS;
    settings_read(at("no-ini"), &s);
    struct settings d = SETTINGS_DEFAULTS;
    CHECK(!memcmp(&s, &d, sizeof s));

    char longline[600];
    memset(longline, 'x', sizeof longline - 2);
    longline[sizeof longline - 2] = '\n';
    longline[sizeof longline - 1] = 0;
    FILE *f = fopen(at("bad.ini"), "w");
    fprintf(f, "# comment volume = 3\nvolume = 999\nbrightness = 0\nrotate = 45\nghosting = -2\nscale_fill=9\n%sff_speed = 1\n"
               "this is not a setting\nscreen_filter = two\ncolors = 1\nrewind_seconds = -5\nusb_shell = 0\n", longline);
    fclose(f);
    s = d;
    settings_read(at("bad.ini"), &s);
    CHECK(s.volume == 20);
    CHECK(s.brightness == 1);
    CHECK(s.rotate == -1);
    CHECK(s.ghosting == 0);
    CHECK(s.scale_fill == 3);
    CHECK(s.ff_speed == 2);
    CHECK(s.screen_filter == d.screen_filter);
    CHECK(s.colors == 1);
    CHECK(s.rewind_seconds == 0);
    CHECK(s.usb_shell == 0);

    put("rot.ini", "rotate = auto\n");
    s = d;
    s.rotate = 90;
    settings_read(at("rot.ini"), &s);
    CHECK(s.rotate == 90);
    put("rot.ini", "rotate = 180\n");
    settings_read(at("rot.ini"), &s);
    CHECK(s.rotate == 180);
}

static void test_settings_write(void)
{
    struct settings s = SETTINGS_DEFAULTS;
    put("w.ini", "# my settings\nrotate = auto\nvolume = 3\n; keep me\nunknown_key = 7\nbrightness=9");
    s.volume = 11;
    s.brightness = 5;
    s.ghosting = 2;
    CHECK(settings_write(at("w.ini"), &s) == 0);
    char *t = get("w.ini");
    CHECK(t && strstr(t, "# my settings\nrotate = auto\nvolume = 11\n; keep me\nunknown_key = 7\nbrightness = 5\n") == t);
    CHECK(t && strstr(t, "\nghosting = 2\n"));
    CHECK(t && !strstr(t, "volume = 3"));
    free(t);
    struct settings r = SETTINGS_DEFAULTS;
    settings_read(at("w.ini"), &r);
    CHECK(r.volume == 11 && r.brightness == 5 && r.ghosting == 2 && r.rotate == -1);
    CHECK(no_tmp());

    /* a file larger than any fixed buffer comes back whole */
    FILE *f = fopen(at("big.ini"), "w");
    for (int i = 0; i < 2000; i++) fprintf(f, "# comment line %d\n", i);
    fprintf(f, "volume = 1\n# the end\n");
    fclose(f);
    s.volume = 4;
    CHECK(settings_write(at("big.ini"), &s) == 0);
    t = get("big.ini");
    CHECK(t && strstr(t, "# comment line 1999\nvolume = 4\n# the end\n"));
    free(t);

    /* no file yet: one is made */
    CHECK(settings_write(at("new.ini"), &s) == 0);
    r = (struct settings)SETTINGS_DEFAULTS;
    settings_read(at("new.ini"), &r);
    CHECK(r.volume == 4);

    /* a folder that cannot be written: an error, not a crash */
    CHECK(settings_write(at("missing/settings.ini"), &s) == -1);
}

static void test_playtime(void)
{
    const char *p = at("playtime.txt");
    /* no file: nothing played */
    CHECK(pergame_read(p, "Game.gba") == 0);
    CHECK(pergame_write(p, "Game.gba", 90) == 0);
    CHECK(pergame_read(p, "Game.gba") == 90);

    /* names with spaces, and several games side by side: each keeps its own line */
    CHECK(pergame_write(p, "Metroid Fusion (USA).gba", 3725) == 0);
    CHECK(pergame_read(p, "Game.gba") == 90);
    CHECK(pergame_read(p, "Metroid Fusion (USA).gba") == 3725);
    CHECK(pergame_write(p, "Game.gba", 100) == 0);
    CHECK(pergame_read(p, "Game.gba") == 100);
    CHECK(pergame_read(p, "Metroid Fusion (USA).gba") == 3725);

    /* a name that only starts like another is a different game */
    CHECK(pergame_read(p, "Game") == 0);
    CHECK(pergame_read(p, "Game.gba.bak") == 0);

    /* a hand-edited file with nonsense and Windows line ends: the nonsense is ignored, the rest still read */
    put("playtime.txt", "garbage\r\n-5 Bad.gba\r\n42 Mine.gba\r\n");
    CHECK(pergame_read(p, "Mine.gba") == 42);
    CHECK(pergame_read(p, "Bad.gba") == 0);
    CHECK(pergame_write(p, "Mine.gba", 43) == 0);
    CHECK(pergame_read(p, "Mine.gba") == 43);

    /* a folder that cannot be written: an error, not a crash */
    CHECK(pergame_write(at("missing/playtime.txt"), "Game.gba", 1) == -1);
}

static void test_guide(void)
{
    char path[600];
    /* none; then any .txt; then the one named like the game wins */
    mkdir(at("g"), 0755);
    CHECK(guide_find(at("g"), "/card/Game (USA).gba", path, sizeof path) == -1);
    put("g/zzz.txt", "z\n");
    put("g/walkthrough.txt", "w\n");
    CHECK(guide_find(at("g"), "/card/Game (USA).gba", path, sizeof path) == 0 && strstr(path, "/walkthrough.txt"));
    put("g/Game (USA).txt", "mine\n");
    CHECK(guide_find(at("g"), "/card/Game (USA).gba", path, sizeof path) == 0 && strstr(path, "/Game (USA).txt"));

    /* a guide laid out as GameFAQs guides are: a rule, a framed heading, a contents list, chapters under rules */
    put("g/Game (USA).txt",
        "*****************************************************************************\n"
        "               My Game Guide\n"
        "*****************************************************************************\n"
        "\n"
        "Contents\n"
        "1. Basics\n"
        "2. Walkthrough [WLK01]\n"
        "\n"
        "-=-=-=-=-=-=-=-=-=-=\n"
        "-=  1. Basics      -=\n"
        "-=-=-=-=-=-=-=-=-=-=\n"
        "\n"
        "Version 1.0: the first version of this guide, which has a long first line to wrap.\n"
        "\tTabbed in, and caf\xc3\xa9 has an accent.\n"
        "\n"
        "2. Walkthrough [WLK01]\n"
        "\n"
        "Go right.\n"
        "Boss Fight\n"
        "==========\n"
        "Shoot it.\n");
    struct guide g;
    CHECK(guide_load(&g, at("g/Game (USA).txt"), 30) == 0);
    char line[64];
    int rules = 0, longest = 0;
    for (int i = 0; i < g.lines; i++) {
        guide_line(&g, i, line);
        if ((int)strlen(line) > longest) longest = (int)strlen(line);
        if (line[0] == '*') rules++;
    }
    CHECK(longest <= 30);
    CHECK(rules == 2);   /* the 77-wide rules are cut to the width, one line each, not wrapped */
    /* a long line wraps at a space: no word is split */
    int wrapped_ok = 0;
    for (int i = 0; i < g.lines; i++) {
        guide_line(&g, i, line);
        if (!strcmp(line, "Version 1.0: the first")) wrapped_ok = 1;
    }
    CHECK(wrapped_ok);
    /* tabs are spaces, other bytes a '?' */
    int tab_ok = 0, accent_ok = 0;
    for (int i = 0; i < g.lines; i++) {
        guide_line(&g, i, line);
        if (!strncmp(line, "        Tabbed", 14)) tab_ok = 1;
        if (strstr(line, "caf?")) accent_ok = 1;
    }
    CHECK(tab_ok);
    CHECK(accent_ok);
    /* chapters: the title between rules, the framed heading, the walkthrough by its search code (not the contents line), the boss over
     * its underline */
    char titles[8][64];
    int n = g.chapters < 8 ? g.chapters : 8;
    for (int c = 0; c < n; c++) guide_chapter_title(&g, c, titles[c]);
    CHECK(g.chapters == 4);
    CHECK(n >= 4 && !strcmp(titles[0], "My Game Guide"));
    CHECK(n >= 4 && !strcmp(titles[1], "1. Basics"));
    CHECK(n >= 4 && !strcmp(titles[2], "2. Walkthrough"));
    CHECK(n >= 4 && !strcmp(titles[3], "Boss Fight"));
    /* the walkthrough chapter is the heading's line, not the contents' */
    if (n >= 3) {
        guide_line(&g, g.chapter[2], line);
        CHECK(g.chapter[2] > g.chapter[1]);
    }
    /* a saved place (a byte offset) comes back to the line holding it, and a line to its chapter */
    for (int i = 0; i < g.lines; i++) CHECK(guide_line_at(&g, g.line[i]) == i);
    CHECK(guide_line_at(&g, g.n + 100) == g.lines - 1);
    CHECK(guide_chapter_of(&g, 0) == -1);   /* the rule above the title comes before any chapter */
    CHECK(guide_chapter_of(&g, g.chapter[0]) == 0);
    CHECK(guide_chapter_of(&g, g.lines - 1) == 3);
    guide_free(&g);

    /* a title centred for a wider page keeps its words on one line, centred again */
    put("g/title.txt", "                                        A centred title\nNext\n");
    CHECK(guide_load(&g, at("g/title.txt"), 30) == 0);
    CHECK(g.lines == 2);
    guide_line(&g, 0, line);
    CHECK(!strcmp(line, "       A centred title"));
    guide_free(&g);

    /* prose wrapped for a wider page flows into one paragraph again; a list item and an indented line keep their own lines */
    put("g/prose.txt",
        "You start on the Main Deck. Follow the navigation room's directions down\n"
        "the elevator and through the docking bay.\n"
        "- a list item that stays\n"
        "    an indented line that stays\n");
    CHECK(guide_load(&g, at("g/prose.txt"), 40) == 0);
    char want[][41] = { "You start on the Main Deck. Follow the", "navigation room's directions down the",
                        "elevator and through the docking bay.", "- a list item that stays", "    an indented line that stays" };
    CHECK(g.lines == 5);
    for (int i = 0; i < 5 && i < g.lines; i++) {
        guide_line(&g, i, line);
        CHECK(!strcmp(line, want[i]));
    }
    guide_free(&g);

    /* an empty or missing file is no guide */
    put("g/empty.txt", "");
    CHECK(guide_load(&g, at("g/empty.txt"), 30) == -1);
    CHECK(guide_load(&g, at("g/missing.txt"), 30) == -1);

    /* a file without a final line end, read by pergame (it once wrote past the end) */
    put("places.txt", "12 A.gba\n34 B.gba");
    CHECK(pergame_read(at("places.txt"), "B.gba") == 34);
}

int main(void)
{
    snprintf(dir, sizeof dir, "/tmp/onecart-unit-XXXXXX");
    if (!mkdtemp(dir)) { perror("mkdtemp"); return 1; }
    test_store();
    test_slurp();
    test_find_rom();
    test_settings_read();
    test_settings_write();
    test_playtime();
    test_guide();
    char cmd[300];
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", dir);
    if (system(cmd)) fprintf(stderr, "could not remove %s\n", dir);
    printf("%d checks, %d failed\n", checks, failures);
    return failures != 0;
}
