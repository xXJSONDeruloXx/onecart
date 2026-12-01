#include "menu.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "cart.h"
#include "device.h"
#include "font.h"
#include "guide.h"
#include "hwwdt.h"
#include "input.h"
#include "libretro.h"
#include "log.h"
#include "pergame.h"
#include "saves.h"
#include "video.h"

enum { M_RESUME, M_SAVE, M_LOAD, M_VOLUME, M_MUTED, M_BRIGHTNESS, M_FF, M_SCALE, M_FILTER, M_COLORS, M_GHOSTING, M_RESET, M_POWER, M_COUNT };
enum { MENU_STAY, MENU_RESUME, MENU_POWER_OFF };
static const int ff_speeds[] = { 2, 3, 4, 6, 8 };
static const char *ghosting_names[] = { "OFF", "SIMPLE", "SMART", "LCD" };
static uint32_t menu_buf[MAX_W * MAX_H];

static int clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

/* the game's name: the ROM's file name without its folder, extension and tags ("Metroid Fusion (USA) (Virtual Console)" -> "Metroid Fusion") */
static void game_name(char *name, size_t n)
{
    const char *base = strrchr(rom, '/') ? strrchr(rom, '/') + 1 : rom;
    snprintf(name, n, "%s", base);
    char *dot = strrchr(name, '.');
    if (dot) *dot = 0;
    char *tag = strstr(name, " (");
    if (!tag) tag = strstr(name, " [");
    if (tag && tag != name) *tag = 0;
    if (strlen(name) > 31) strcpy(name + 28, "...");
}

static void menu_row(int i, char *row, size_t n)
{
    switch (i) {
    case M_RESUME: snprintf(row, n, "RESUME"); break;
    case M_SAVE: snprintf(row, n, "SAVE TO SLOT"); break;
    case M_LOAD: snprintf(row, n, "LOAD SLOT"); break;
    case M_VOLUME: snprintf(row, n, "VOLUME        < %2d >", cfg.volume); break;
    case M_MUTED: snprintf(row, n, "START MUTED   < %s >", cfg.start_muted ? "YES" : "NO"); break;
    case M_BRIGHTNESS: snprintf(row, n, "BRIGHTNESS    < %2d >", cfg.brightness); break;
    case M_FF: snprintf(row, n, "FAST-FORWARD  < %dX >", cfg.ff_speed); break;
    case M_SCALE: snprintf(row, n, "PICTURE       < %s >", cfg.scale_fill == 3 ? "CROP" : cfg.scale_fill == 2 ? "STRETCH" : cfg.scale_fill ? "FILL" : "SHARP"); break;
    case M_FILTER: snprintf(row, n, "FILTER        < %s >", cfg.screen_filter == 1 ? "SCANLINES" : cfg.screen_filter == 2 ? "LCD GRID" : "NONE"); break;
    case M_COLORS: snprintf(row, n, "COLORS        < %s >", cfg.colors ? "GBA LCD" : "NATIVE"); break;
    case M_GHOSTING: snprintf(row, n, "GHOSTING      < %s >", ghosting_names[clamp(cfg.ghosting, 0, 3)]); break;
    case M_RESET: snprintf(row, n, "RESET GAME"); break;
    case M_POWER: snprintf(row, n, "SAVE AND POWER OFF"); break;
    }
}

#define LOGO_BLUE 0x1f00cc

/* a filled rectangle in the logo's blue, cut to the screen */
static void band(uint32_t *buf, int x, int y, int w, int h)
{
    for (int yy = y < 0 ? 0 : y; yy < y + h && yy < lh; yy++)
        for (int xx = x < 0 ? 0 : x; xx < x + w && xx < lw; xx++) buf[yy * lw + xx] = LOGO_BLUE;
}

static int text_w(const char *s, int k) { return (int)strlen(s) * 6 * k - k; }

/* The menu's pages, paged with L1 and R1: the game's guide, the menu itself, and the controls. The page and the menu's row are kept in
 * settings.ini, and where the guide was left in onecart/guide-places.txt, so they come back after the menu closes and after power-off. */
enum { PAGE_GUIDE, PAGE_MENU, PAGE_CONTROLS, PAGES };
static const char *page_names[PAGES] = { "GUIDE", "MENU", "CONTROLS" };

static const char *controls[][2] = {
    { "POWER, CLOSE LID", "SAVE AND SWITCH OFF" },
    { "MENU (TAP)", "THIS MENU" },
    { "VOL+ / VOL-", "VOLUME" },
    { "MENU + VOL+ / VOL-", "BRIGHTNESS" },
    { "MENU + UP / DOWN", "BRIGHTNESS" },
    { "R2 (HOLD)", "FAST-FORWARD" },
    { "MENU + R1", "FAST-FORWARD ON / OFF" },
    { "L2 (HOLD)", "REWIND" },
    { "X (HOLD)", "TURBO A" },
    { "Y (HOLD)", "TURBO B" },
    { "MENU + SELECT", "SAVE TO THE SLOT" },
    { "MENU + START", "LOAD THE SLOT" },
    { "MENU + X (HOLD 1 S)", "RESET THE GAME" },
    { "SELECT AT POWER-ON", "SKIP THE RESUME STATE" },
};

/* the guide, read when its page is first shown and kept while the game runs */
static struct guide guide;
static int guide_tried, guide_top, guide_saved_top = -1;
static char guide_path[600];

static const char *rom_file(void) { return strrchr(rom, '/') ? strrchr(rom, '/') + 1 : rom; }

static void guide_places(char *p, size_t n) { snprintf(p, n, "%s/guide-places.txt", sysdir); }

static int guide_rows(void) { return (lh - 40 - 34) / 18; }

static void guide_open(void)
{
    if (guide_tried) return;
    guide_tried = 1;
    if (guide_find(gamedir, rom, guide_path, sizeof guide_path) || guide_load(&guide, guide_path, (lw - 40) / 12)) {
        logm("no guide in %s", gamedir);
        return;
    }
    char places[700];
    guide_places(places, sizeof places);
    guide_top = guide_line_at(&guide, (size_t)pergame_read(places, rom_file()));
    guide_saved_top = guide_top;
    logm("guide %s: %d lines, %d chapters, at line %d", guide_path, guide.lines, guide.chapters, guide_top);
}

static void guide_scroll(int by)
{
    int last = guide.lines - guide_rows();
    guide_top += by;
    if (guide_top > last) guide_top = last;
    if (guide_top < 0) guide_top = 0;
}

/* where the guide was left, once it moved: the game is paused under the menu, so the write costs no frames */
static void guide_keep_place(void)
{
    if (!guide.text || guide_top == guide_saved_top) return;
    char places[700];
    guide_places(places, sizeof places);
    if (pergame_write(places, rom_file(), (long)guide.line[guide_top])) logm("guide place -> %s: %s", places, strerror(errno));
    else guide_saved_top = guide_top;
}

struct menu_session {
    int sel;
    int page;
    int contents, chapter;   /* the guide's chapter list is open, on this chapter */
    int confirm_reset;
    char note[64];
    char slot[600];
    int settings;   /* a setting changed: written to settings.ini */
};

/* L1 < GUIDE  MENU  CONTROLS > R1, the shown page white on blue */
static void tab_bar(int page)
{
    const int k = 2, gap = 36, y = 10;
    int w = 0;
    for (int i = 0; i < PAGES; i++) w += text_w(page_names[i], k) + (i ? gap : 0);
    int x = (lw - w) / 2;
    draw_text(menu_buf, lw, lh, x - 60, y, k, page > 0 ? 0xa0a0b0 : 0x505060, "L1");
    draw_text(menu_buf, lw, lh, x + w + 36, y, k, page < PAGES - 1 ? 0xa0a0b0 : 0x505060, "R1");
    for (int i = 0; i < PAGES; i++) {
        int tw = text_w(page_names[i], k);
        if (i == page) band(menu_buf, x - 8, y - 4, tw + 16, 7 * k + 8);
        draw_text(menu_buf, lw, lh, x, y, k, i == page ? 0xffffff : 0x808090, page_names[i]);
        x += tw + gap;
    }
}

static void footer(const char *note, const char *help)
{
    int y = lh - 28;
    if (note && note[0]) draw_text(menu_buf, lw, lh, 36, y, 2, 0x80e080, note);
    else if (save_failing()) draw_text(menu_buf, lw, lh, 36, y, 2, 0xff6040, "SAVING TO THE CARD FAILS: CHECK THE CARD");
    else draw_text(menu_buf, lw, lh, 36, y, 2, 0x808090, help);
}

static void page_menu(const struct menu_session *m)
{
    const int x0 = 36;
    int y = 40;
    char name[64];
    game_name(name, sizeof name);
    draw_text(menu_buf, lw, lh, x0, y, 3, 0xffffff, name);
    y += 30;
    char info[96], bat[48];
    battery_text(bat, sizeof bat);
    long played = played_total();
    if (played >= 3600)
        snprintf(info, sizeof info, "%s   PLAYED %ld:%02ld:%02ld", bat, played / 3600, played / 60 % 60, played % 60);
    else
        snprintf(info, sizeof info, "%s   PLAYED %ld:%02ld", bat, played / 60, played % 60);
    draw_text(menu_buf, lw, lh, x0, y, 2, 0xa0a0b0, info);
    /* the firmware's version, at the right end of the line */
    draw_text(menu_buf, lw, lh, lw - x0 - text_w(ONECART_VERSION, 2), y, 2, 0x808090, ONECART_VERSION);
    y += 28;
    for (int i = 0; i < M_COUNT; i++) {
        char row[64];
        menu_row(i, row, sizeof row);
        if (i == m->sel) {
            band(menu_buf, x0 - 12, y - 2, lw - 2 * (x0 - 12), 7 * 3 + 4);
            draw_text(menu_buf, lw, lh, x0 - 4, y, 3, 0xffffff, ">");
        }
        draw_text(menu_buf, lw, lh, x0 + 20, y, 3, i == m->sel ? 0xffffff : 0xe0e0e8, row);
        y += 25;
    }
    footer(m->note, "A: CHOOSE   LEFT/RIGHT: CHANGE   B: BACK");
}

static void page_controls(const struct menu_session *m)
{
    const int x0 = 36, x1 = 36 + 22 * 12;
    int y = 48;
    for (unsigned i = 0; i < sizeof controls / sizeof controls[0]; i++) {
        draw_text(menu_buf, lw, lh, x0, y, 2, 0xa0a0b0, controls[i][0]);
        draw_text(menu_buf, lw, lh, x1, y, 2, 0xe0e0e8, controls[i][1]);
        y += 26;
    }
    footer(m->note, "L1 / R1: PAGES   B: BACK");
}

static void page_guide(const struct menu_session *m)
{
    guide_open();
    if (!guide.text) {
        const char *t = "NO GUIDE FOR THIS GAME";
        int y = lh / 2 - 50;
        draw_text(menu_buf, lw, lh, (lw - text_w(t, 3)) / 2, y, 3, 0xffffff, t);
        const char *l1 = "PUT A .TXT GUIDE (A GAMEFAQS WALKTHROUGH, SAY)", *l2 = "NEXT TO THE GAME ON THE CARD.";
        draw_text(menu_buf, lw, lh, (lw - text_w(l1, 2)) / 2, y + 44, 2, 0xe0e0e8, l1);
        draw_text(menu_buf, lw, lh, (lw - text_w(l2, 2)) / 2, y + 66, 2, 0xe0e0e8, l2);
        footer(m->note, "L1 / R1: PAGES   B: BACK");
        return;
    }
    char line[256];
    int rows = guide_rows(), y = 40;
    if (m->contents) {
        /* the chapter list, scrolled to keep the chosen one in view */
        int first = m->chapter - rows / 2;
        if (first > guide.chapters - rows) first = guide.chapters - rows;
        if (first < 0) first = 0;
        for (int c = first; c < guide.chapters && c < first + rows; c++, y += 18) {
            guide_chapter_title(&guide, c, line);
            if (c == m->chapter) band(menu_buf, 12, y - 2, lw - 24, 18);
            draw_text(menu_buf, lw, lh, 20, y, 2, c == m->chapter ? 0xffffff : 0xe0e0e8, line);
        }
        footer(m->note, "A: GO TO THE CHAPTER   B: BACK TO THE GUIDE");
        return;
    }
    for (int i = guide_top; i < guide.lines && i < guide_top + rows; i++, y += 18) {
        guide_line(&guide, i, line);
        draw_text(menu_buf, lw, lh, 20, y, 2, 0xe0e0e8, line);
    }
    char pos[16];
    snprintf(pos, sizeof pos, "%d%%", guide.lines > rows ? guide_top * 100 / (guide.lines - rows) : 100);
    draw_text(menu_buf, lw, lh, lw - 36 - text_w(pos, 2), lh - 28, 2, 0x808090, pos);
    footer(m->note, guide.chapters ? "UP/DOWN, LEFT/RIGHT: SCROLL   A: CHAPTERS" : "UP/DOWN: LINE   LEFT/RIGHT: PAGE   B: BACK");
}

static void menu_draw(const struct menu_session *m)
{
    /* the paused game, dimmed; darker under the guide, whose lines of text it would otherwise break up */
    if (m->page == PAGE_GUIDE)
        for (int i = 0; i < lw * lh; i++) menu_buf[i] = (frame_buf[i] >> 4) & 0x0f0f0f;
    else
        for (int i = 0; i < lw * lh; i++) menu_buf[i] = (frame_buf[i] >> 2) & 0x3f3f3f;
    tab_bar(m->page);
    if (m->page == PAGE_GUIDE) page_guide(m);
    else if (m->page == PAGE_CONTROLS) page_controls(m);
    else page_menu(m);
    blit(menu_buf);
}

void menu_screenshot(const char *path)
{
    struct menu_session m = { .sel = M_BRIGHTNESS, .page = cfg.menu_page };
    render_frame_buf();
    menu_draw(&m);
    memcpy(frame_buf, menu_buf, sizeof frame_buf);
    screenshot(path);
}

/* a row's value one step left (-1) or right (1); 1 when a setting changed */
static int menu_change(int sel, int step)
{
    switch (sel) {
    case M_VOLUME: cfg.volume = clamp(cfg.volume + step, 0, 20); return 1;
    case M_BRIGHTNESS: cfg.brightness = clamp(cfg.brightness + step, 1, 20); backlight_apply(); return 1;
    case M_FF: {
        int i = 0, n = sizeof ff_speeds / sizeof ff_speeds[0];
        while (i < n - 1 && ff_speeds[i] < cfg.ff_speed) i++;
        cfg.ff_speed = ff_speeds[clamp(i + step, 0, n - 1)];
        return 1;
    }
    case M_MUTED: cfg.start_muted = !cfg.start_muted; return 1;
    case M_SCALE: cfg.scale_fill = (cfg.scale_fill + step + 4) % 4; return 1;
    case M_FILTER: cfg.screen_filter = (cfg.screen_filter + step + 3) % 3; return 1;
    case M_COLORS: cfg.colors = !cfg.colors; core_options_changed = 1; return 1;
    case M_GHOSTING: cfg.ghosting = (cfg.ghosting + step + 4) % 4; core_options_changed = 1; return 1;
    }
    return 0;
}

/* A on a row */
static int menu_choose(struct menu_session *m)
{
    switch (m->sel) {
    case M_RESUME: return MENU_RESUME;
    case M_SAVE:
        if (!save_state(m->slot)) { osd_show(OSD_SAVED, 1); return MENU_RESUME; }
        snprintf(m->note, sizeof m->note, "COULD NOT SAVE");
        return MENU_STAY;
    case M_LOAD:
        if (access(m->slot, F_OK)) { snprintf(m->note, sizeof m->note, "NOTHING SAVED IN THE SLOT YET"); return MENU_STAY; }
        if (!load_state(m->slot)) { osd_show(OSD_LOADED, 1); return MENU_RESUME; }
        snprintf(m->note, sizeof m->note, "COULD NOT LOAD THE SLOT");
        return MENU_STAY;
    case M_RESET:
        if (!m->confirm_reset) { m->confirm_reset = 1; snprintf(m->note, sizeof m->note, "PRESS A AGAIN TO RESET THE GAME"); return MENU_STAY; }
        retro_reset();
        logm("game reset from the menu");
        osd_show(OSD_RESET, 1);
        return MENU_RESUME;
    case M_POWER: return MENU_POWER_OFF;
    case M_MUTED: case M_SCALE: case M_FILTER: case M_COLORS: case M_GHOSTING:
        m->settings |= menu_change(m->sel, 1);
        return MENU_STAY;
    }
    return MENU_STAY;
}

static void guide_press(struct menu_session *m, int code)
{
    if (!guide.text) return;
    int rows = guide_rows();
    if (m->contents) {
        if (code == BTN_DPAD_UP && m->chapter > 0) m->chapter--;
        if (code == BTN_DPAD_DOWN && m->chapter < guide.chapters - 1) m->chapter++;
        if (code == BTN_DPAD_LEFT) m->chapter = clamp(m->chapter - (rows - 1), 0, guide.chapters - 1);
        if (code == BTN_DPAD_RIGHT) m->chapter = clamp(m->chapter + (rows - 1), 0, guide.chapters - 1);
        if (code == BTN_EAST) { guide_top = guide.chapter[m->chapter]; guide_scroll(0); m->contents = 0; }
        return;
    }
    if (code == BTN_DPAD_UP) guide_scroll(-1);
    if (code == BTN_DPAD_DOWN) guide_scroll(1);
    if (code == BTN_DPAD_LEFT) guide_scroll(-(rows - 1));
    if (code == BTN_DPAD_RIGHT) guide_scroll(rows - 1);
    if (code == BTN_EAST && guide.chapters) {
        int c = guide_chapter_of(&guide, guide_top);
        m->chapter = c < 0 ? 0 : c;
        m->contents = 1;
    }
}

static int menu_press(struct menu_session *m, int code)
{
    if (code != BTN_EAST || m->sel != M_RESET) m->confirm_reset = 0;
    m->note[0] = 0;
    if (code == KEY_POWER) return MENU_POWER_OFF;
    if (code == BTN_MODE) return MENU_RESUME;
    if (code == BTN_SOUTH) {
        if (m->page == PAGE_GUIDE && m->contents) { m->contents = 0; return MENU_STAY; }
        return MENU_RESUME;
    }
    /* the volume buttons change the volume whichever page is shown */
    if (code == KEY_VOLUMEUP || code == KEY_VOLUMEDOWN) { m->settings |= menu_change(M_VOLUME, code == KEY_VOLUMEUP ? 1 : -1); return MENU_STAY; }
    if (code == BTN_TL || code == BTN_TR) {
        int page = clamp(m->page + (code == BTN_TR ? 1 : -1), 0, PAGES - 1);
        if (page != m->page) { m->page = page; m->contents = 0; }
        return MENU_STAY;
    }
    if (m->page == PAGE_GUIDE) { guide_press(m, code); return MENU_STAY; }
    if (m->page != PAGE_MENU) return MENU_STAY;
    int step = code == BTN_DPAD_RIGHT ? 1 : code == BTN_DPAD_LEFT ? -1 : 0;
    if (code == BTN_DPAD_UP) m->sel = (m->sel + M_COUNT - 1) % M_COUNT;
    if (code == BTN_DPAD_DOWN) m->sel = (m->sel + 1) % M_COUNT;
    if (step) m->settings |= menu_change(m->sel, step);
    if (code == BTN_EAST) return menu_choose(m);
    return MENU_STAY;
}

struct presses { int code[64]; int n; };

static void collect_press(const struct input_event *ev, void *ctx)
{
    struct presses *p = ctx;
    if (ev->type == EV_SW && ev->code == SW_LID && ev->value == 1 && p->n < 64) { p->code[p->n++] = KEY_POWER; return; }
    if (ev->type != EV_KEY || ev->code > KEY_MAX || ev->value != 1 || p->n >= 64) return;
    p->code[p->n++] = ev->code;
    rep_press(ev->code);
}

int menu(void)
{
    struct menu_session m = { .sel = clamp(cfg.menu_row, 0, M_COUNT - 1), .page = clamp(cfg.menu_page, 0, PAGES - 1) };
    snprintf(m.slot, sizeof m.slot, "%s.1", state);
    render_frame_buf();
    menu_draw(&m);
    double drawn = now();
    int result = MENU_STAY;
    while (result == MENU_STAY) {
        hwwdt_feed();
        if (stop_requested || menu_signal) { menu_signal = 0; result = MENU_RESUME; break; }
        input_wait(30);
        /* the buttons pressed since the last pass, then the held ones that repeat now */
        struct presses p = { .n = 0 };
        input_drain(collect_press, &p);
        static const int repeating[] = { BTN_DPAD_UP, BTN_DPAD_DOWN, BTN_DPAD_LEFT, BTN_DPAD_RIGHT, KEY_VOLUMEUP, KEY_VOLUMEDOWN };
        for (unsigned i = 0; i < sizeof repeating / sizeof repeating[0]; i++)
            if (p.n < 64 && rep_due(repeating[i])) p.code[p.n++] = repeating[i];
        for (int k = 0; k < p.n && result == MENU_STAY; k++) result = menu_press(&m, p.code[k]);
        if (m.settings) { write_later(NULL, 0, NULL, 0, 1); m.settings = 0; }
        /* redrawn on input, and every few seconds for the battery and play time */
        if (result == MENU_STAY && (p.n || now() - drawn > 5)) { menu_draw(&m); drawn = now(); }
    }
    /* the page, the row and the guide's place come back the next time, also after power-off */
    if (cfg.menu_row != m.sel || cfg.menu_page != m.page) {
        cfg.menu_row = m.sel;
        cfg.menu_page = m.page;
        write_later(NULL, 0, NULL, 0, 1);
    }
    guide_keep_place();
    return result == MENU_POWER_OFF;
}

/* ---------------------------------------------------------------- no game */

static void centered(int y, int k, uint32_t color, const char *s)
{
    int w = (int)strlen(s) * 6 * k - k;
    draw_text(frame_buf, lw, lh, (lw - w) / 2, y, k, color, s);
}

static void power_or_lid(const struct input_event *ev, void *ctx)
{
    if ((ev->type == EV_KEY && ev->code == KEY_POWER && ev->value == 1) || (ev->type == EV_SW && ev->code == SW_LID && ev->value == 1))
        *(int *)ctx = 1;
}

/* The USB shell runs meanwhile, so a ROM can also be put on the card over USB and the handheld restarted into it. */
void gameless_screen(void)
{
    char model[64] = "";
    char p[300], line[128];
    snprintf(p, sizeof p, "%s/onecart/model.txt", card);
    FILE *f = fopen(p, "r");
    while (f && fgets(line, sizeof line, f))
        if (sscanf(line, " model = %63[A-Za-z0-9_-]", model) == 1 || sscanf(line, "model=%63[A-Za-z0-9_-]", model) == 1) break;
    if (f) fclose(f);
    memset(frame_buf, 0, sizeof frame_buf);
    int k = (lw - 40) / (16 * 6);
    if (k > 6) k = 6;
    int y = lh / 2 - 7 * k - 20;
    int tw = 16 * 6 * k - k;
    band(frame_buf, (lw - tw) / 2 - 3 * k, y - 2 * k, tw + 6 * k, 7 * k + 4 * k);
    centered(y, k, 0xffffff, "UTTERLY GAMELESS");
    y += 7 * k + 30;
    centered(y, 2, 0xe0e0e8, "Copy a .gba, .gb or .gbc file to the CART drive");
    centered(y + 24, 2, 0xe0e0e8, "and power on again.");
    snprintf(line, sizeof line, "%s%s   power button: off", model[0] ? "model " : "", model);
    centered(lh - 40, 2, 0x808090, line);
    blit(frame_buf);
    input_open();
    logm("no ROM: showing the gameless screen");
    int off = 0;
    while (!off && !stop_requested) {
        hwwdt_feed();
        input_drain(power_or_lid, &off);
        usleep(50000);
    }
    log_close();
    sync();
    exit(restart_requested ? 42 : 0);
}
