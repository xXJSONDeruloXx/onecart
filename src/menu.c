#include "menu.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "cart.h"
#include "device.h"
#include "font.h"
#include "hwwdt.h"
#include "input.h"
#include "libretro.h"
#include "log.h"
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

static void menu_draw(int sel, const char *note)
{
    for (int i = 0; i < lw * lh; i++) menu_buf[i] = (frame_buf[i] >> 2) & 0x3f3f3f;
    const int x0 = 36;
    int y = 24;
    char name[64];
    game_name(name, sizeof name);
    draw_text(menu_buf, lw, lh, x0, y, 3, 0xffffff, name);
    y += 34;
    char info[96], bat[48];
    battery_text(bat, sizeof bat);
    long played = played_total();
    if (played >= 3600)
        snprintf(info, sizeof info, "%s   PLAYED %ld:%02ld:%02ld", bat, played / 3600, played / 60 % 60, played % 60);
    else
        snprintf(info, sizeof info, "%s   PLAYED %ld:%02ld", bat, played / 60, played % 60);
    draw_text(menu_buf, lw, lh, x0, y, 2, 0xa0a0b0, info);
    /* the firmware's version, at the right end of the line */
    int vw = (int)strlen(ONECART_VERSION) * 12 - 2;
    draw_text(menu_buf, lw, lh, lw - x0 - vw, y, 2, 0x808090, ONECART_VERSION);
    y += 34;
    for (int i = 0; i < M_COUNT; i++) {
        char row[64];
        menu_row(i, row, sizeof row);
        if (i == sel) {
            band(menu_buf, x0 - 12, y - 3, lw - 2 * (x0 - 12), 7 * 3 + 6);
            draw_text(menu_buf, lw, lh, x0 - 4, y, 3, 0xffffff, ">");
        }
        draw_text(menu_buf, lw, lh, x0 + 20, y, 3, i == sel ? 0xffffff : 0xe0e0e8, row);
        y += 27;
    }
    y += 4;
    if (note && note[0]) draw_text(menu_buf, lw, lh, x0, y, 2, 0x80e080, note);
    else if (save_failing()) draw_text(menu_buf, lw, lh, x0, y, 2, 0xff6040, "SAVING TO THE CARD FAILS: CHECK THE CARD");
    else draw_text(menu_buf, lw, lh, x0, y, 2, 0x808090, "A: CHOOSE   LEFT/RIGHT: CHANGE   B: BACK");
    blit(menu_buf);
}

void menu_screenshot(const char *path)
{
    render_frame_buf();
    menu_draw(M_BRIGHTNESS, "");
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

struct menu_session {
    int sel;
    int confirm_reset;
    char note[64];
    char slot[600];
    int settings;   /* a setting changed: written to settings.ini */
};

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

static int menu_press(struct menu_session *m, int code)
{
    if (code != BTN_EAST || m->sel != M_RESET) m->confirm_reset = 0;
    m->note[0] = 0;
    int step = code == BTN_DPAD_RIGHT || code == KEY_VOLUMEUP ? 1 : code == BTN_DPAD_LEFT || code == KEY_VOLUMEDOWN ? -1 : 0;
    if (code == KEY_POWER) return MENU_POWER_OFF;
    if (code == BTN_SOUTH || code == BTN_MODE) return MENU_RESUME;
    if (code == BTN_DPAD_UP) m->sel = (m->sel + M_COUNT - 1) % M_COUNT;
    if (code == BTN_DPAD_DOWN) m->sel = (m->sel + 1) % M_COUNT;
    /* the volume buttons change the volume whichever row is chosen */
    if (code == KEY_VOLUMEUP || code == KEY_VOLUMEDOWN) m->settings |= menu_change(M_VOLUME, step);
    else if (step) m->settings |= menu_change(m->sel, step);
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
    static int last_sel;   /* the row last used: the menu opens on it again */
    struct menu_session m = { .sel = last_sel };
    snprintf(m.slot, sizeof m.slot, "%s.1", state);
    render_frame_buf();
    menu_draw(m.sel, m.note);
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
        last_sel = m.sel;
        if (m.settings) { write_later(NULL, 0, NULL, 0, 1); m.settings = 0; }
        /* redrawn on input, and every few seconds for the battery and play time */
        if (result == MENU_STAY && (p.n || now() - drawn > 5)) { menu_draw(m.sel, m.note); drawn = now(); }
    }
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
