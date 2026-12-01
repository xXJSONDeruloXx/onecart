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

#include "../src/playtime.h"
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
    CHECK(playtime_read(p, "Game.gba") == 0);
    CHECK(playtime_write(p, "Game.gba", 90) == 0);
    CHECK(playtime_read(p, "Game.gba") == 90);

    /* names with spaces, and several games side by side: each keeps its own line */
    CHECK(playtime_write(p, "Metroid Fusion (USA).gba", 3725) == 0);
    CHECK(playtime_read(p, "Game.gba") == 90);
    CHECK(playtime_read(p, "Metroid Fusion (USA).gba") == 3725);
    CHECK(playtime_write(p, "Game.gba", 100) == 0);
    CHECK(playtime_read(p, "Game.gba") == 100);
    CHECK(playtime_read(p, "Metroid Fusion (USA).gba") == 3725);

    /* a name that only starts like another is a different game */
    CHECK(playtime_read(p, "Game") == 0);
    CHECK(playtime_read(p, "Game.gba.bak") == 0);

    /* a hand-edited file with nonsense and Windows line ends: the nonsense is ignored, the rest still read */
    put("playtime.txt", "garbage\r\n-5 Bad.gba\r\n42 Mine.gba\r\n");
    CHECK(playtime_read(p, "Mine.gba") == 42);
    CHECK(playtime_read(p, "Bad.gba") == 0);
    CHECK(playtime_write(p, "Mine.gba", 43) == 0);
    CHECK(playtime_read(p, "Mine.gba") == 43);

    /* a folder that cannot be written: an error, not a crash */
    CHECK(playtime_write(at("missing/playtime.txt"), "Game.gba", 1) == -1);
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
    char cmd[300];
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", dir);
    if (system(cmd)) fprintf(stderr, "could not remove %s\n", dir);
    printf("%d checks, %d failed\n", checks, failures);
    return failures != 0;
}
