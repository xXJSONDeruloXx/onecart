/* OneCart frontend: runs one game through a statically linked libretro core, straight on the framebuffer, ALSA and evdev.
 *
 * The card is the cartridge: the first ROM in the card's root is the game. Its battery save (<rom>.sav) and its resume state (<rom>.state) sit
 * next to it. The resume state is loaded at start and written when the power button is pressed, then the handheld powers off.
 *
 * Settings and the log live on the system card; the game may sit on another (slot 2), its saves beside it.
 *
 *   cart <card dir> [game dir]
 *
 * This file is the session: start, the game loop and the end. video.c, audio.c, input.c, menu.c, saves.c and settings.c do the work.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <unistd.h>

#include "libretro.h"
#include "audio.h"
#include "cart.h"
#include "device.h"
#include "hwwdt.h"
#include "input.h"
#include "log.h"
#include "menu.h"
#include "saves.h"
#include "storage.h"
#include "playtime.h"
#include "update.h"
#include "video.h"

struct settings cfg = SETTINGS_DEFAULTS;
volatile int core_options_changed;
char card[256], gamedir[256], ini[512];
char rom[512], sav[512], state[512];
volatile sig_atomic_t stop_requested, restart_requested, menu_signal;

static char sysdir[512];

static char playtime_path[600];
static long played_before;      /* seconds of this game from earlier sessions */

long played_total(void)
{
    return played_before + (shown_once ? (long)(now() - first_frame_at) : 0);
}

void playtime_save(void)
{
    if (!rom[0] || !shown_once) return;
    const char *game = strrchr(rom, '/');
    game = game ? game + 1 : rom;
    if (playtime_write(playtime_path, game, played_total())) logm("play time -> %s: %s", playtime_path, strerror(errno));
}

static void on_signal(int s) { if (s == SIGUSR1) restart_requested = 1; stop_requested = 1; }
static void on_menu_signal(int s) { (void)s; menu_signal = 1; }

/* ---------------------------------------------------------------- core plumbing */

static void core_log(enum retro_log_level level, const char *fmt, ...)
{
    if (level < RETRO_LOG_WARN) return;
    va_list ap;
    va_start(ap, fmt);
    log_core(fmt, ap);
    va_end(ap);
}

static bool core_variable(struct retro_variable *v)
{
    /* the GBA BIOS file is optional (gba_bios.bin in the card's root); without it the core's built-in replacement runs and skips the boot logo */
    if (!strcmp(v->key, "mgba_skip_bios")) v->value = "ON";
    else if (!strcmp(v->key, "mgba_frameskip")) v->value = "0";
    else if (!strcmp(v->key, "mgba_idle_optimization")) v->value = "Remove Known";
    else if (!strcmp(v->key, "mgba_color_correction")) v->value = cfg.colors ? "Auto" : "OFF";
    else if (!strcmp(v->key, "mgba_interframe_blending")) {
        static const char *modes[] = { "OFF", "mix", "mix_smart", "lcd_ghosting" };
        v->value = modes[cfg.ghosting >= 0 && cfg.ghosting < 4 ? cfg.ghosting : 0];
    } else return false;
    return true;
}

static bool environ_cb(unsigned cmd, void *data)
{
    switch (cmd) {
    case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
        return video_set_pixel_format(*(const enum retro_pixel_format *)data);
    case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
        ((struct retro_log_callback *)data)->log = core_log;
        return true;
    case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
    case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY:
        *(const char **)data = sysdir;
        return true;
    case RETRO_ENVIRONMENT_GET_CAN_DUPE:
        *(bool *)data = true;
        return true;
    case RETRO_ENVIRONMENT_GET_VARIABLE:
        return core_variable(data);
    case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE:
        *(bool *)data = core_options_changed;
        core_options_changed = 0;
        return true;
    }
    return false;
}

static int core_start(void)
{
    retro_set_environment(environ_cb);
    retro_set_video_refresh(video_cb);
    retro_set_audio_sample(audio_cb);
    retro_set_audio_sample_batch(audio_batch_cb);
    retro_set_input_poll(input_poll_cb);
    retro_set_input_state(input_state_cb);
    retro_init();

    /* by path first: the core maps the file, so only the parts the game touches are read from the card */
    struct retro_game_info gi = { rom, NULL, 0, NULL };
    if (!retro_load_game(&gi)) {
        size_t rom_size;
        void *rom_data = slurp(rom, &rom_size);
        struct retro_game_info gd = { rom, rom_data, rom_size, NULL };
        if (!rom_data || !retro_load_game(&gd)) { logm("the core refused the ROM"); return -1; }
        logm("ROM read whole (the core could not map it)");
    }
    struct retro_system_av_info av;
    retro_get_system_av_info(&av);
    audio_set_core_rate(av.timing.sample_rate);
    if (av.timing.fps > 1) game_fps = av.timing.fps;
    logm("core loaded: %ux%u at %.2f fps, audio %.0f Hz", av.geometry.base_width, av.geometry.base_height, av.timing.fps, av.timing.sample_rate);
    return 0;
}

/* ---------------------------------------------------------------- the end of a session */

static void finish(int how) __attribute__((noreturn));
static void finish(int how)
{
    hwwdt_feed();
    /* the moment the button went down is what the next power-on resumes; the tube-off frames after it are only for show */
    size_t n = retro_serialize_size();
    void *snap = malloc(n);
    int have_state = snap && retro_serialize(snap, n);
    size_t sram_n = retro_get_memory_size(RETRO_MEMORY_SAVE_RAM);
    void *sram_snap = sram_n ? malloc(sram_n) : NULL;
    if (sram_snap) memcpy(sram_snap, retro_get_memory_data(RETRO_MEMORY_SAVE_RAM), sram_n);
    double t0 = now();
    fast_forward = 0;
    while ((tube = 1 - (now() - t0) / 0.35) > 0) {
        hwwdt_feed();
        retro_run();
        present();
    }
    tube = 0;
    present();
    audio_stop();
    /* background writes still running would otherwise land after these, with older data */
    writer_flush();
    if (have_state) logm("state -> %s: %s", state, store(state, snap, n) ? strerror(errno) : "ok");
    if (sram_snap && store(sav, sram_snap, sram_n)) logm("battery save -> %s: %s", sav, strerror(errno));
    if (settings_write(ini, &cfg)) logm("settings -> %s: %s", ini, strerror(errno));
    playtime_save();
    logm("finished after %.1f s of play; powering %s", now() - first_frame_at, how == RB_AUTOBOOT ? "back up (reboot)" : "off");
    log_close();
    sync();
    /* under OneCart's init, init powers off or resets once the card is unmounted */
    if (getenv("ONECART_INIT")) exit(how == RB_AUTOBOOT ? 42 : 0);
    if (getpid() == 1) { hwwdt_bite(); reboot(how); }
    exit(0);
}

/* ---------------------------------------------------------------- the game loop */

struct session {
    int headless;           /* > 0: frames to run without panel, sound or buttons, then the power-off path */
    int power_off;          /* the power button or a closed lid */
    int open_menu;
    int ff_toggle;
    int rewinding;
    int menu_chord;         /* the menu button went down with another button: not a tap */
    double menu_down_at;
    double reset_since;     /* Menu+X held since; -1 once it reset */
    double last_autosave, last_sram;
    uint8_t *sram, *sram_copy;
    size_t sram_n;
};

static void manual_slot(char *p, size_t n) { snprintf(p, n, "%s.1", state); }

/* Menu + another button */
static void chord(struct session *s, int code)
{
    char slot[600];
    switch (code) {
    case BTN_DPAD_UP: case BTN_DPAD_DOWN:
        level_step(1, code == BTN_DPAD_UP ? 1 : -1);
        rep_press(code);
        break;
    case BTN_TR: s->ff_toggle = !s->ff_toggle; osd_show(OSD_FF, s->ff_toggle ? 1.0 : 0.3); break;
    case BTN_EAST: turbo_a = !turbo_a; osd_show(OSD_TURBO, 0.8); break;
    case BTN_SOUTH: turbo_b = !turbo_b; osd_show(OSD_TURBO, 0.8); break;
    case BTN_SELECT: manual_slot(slot, sizeof slot); if (!save_state(slot)) osd_show(OSD_SAVED, 1); break;
    case BTN_START: manual_slot(slot, sizeof slot); if (!load_state(slot)) osd_show(OSD_LOADED, 1); break;
    }
}

/* events update the held table (input_drain); chords with the menu button act here */
static void game_event(const struct input_event *ev, void *ctx)
{
    struct session *s = ctx;
    /* a closed lid (RG35XX SP) saves and powers off, as the power button does */
    if (ev->type == EV_SW && ev->code == SW_LID && ev->value == 1) s->power_off = 1;
    if (ev->type != EV_KEY || ev->code > KEY_MAX) return;
    int code = ev->code, down = ev->value != 0, press = ev->value == 1;
    if (code == KEY_POWER && press) s->power_off = 1;
    /* the menu button on its own (pressed and let go with nothing else) opens the menu; with another button it is a chord */
    if (code == BTN_MODE) {
        if (press) { s->menu_down_at = now(); s->menu_chord = 0; }
        else if (!down && !s->menu_chord && now() - s->menu_down_at < 0.6) s->open_menu = 1;
    } else if (press && held[BTN_MODE]) s->menu_chord = 1;
    if (!press) return;
    if (code == KEY_VOLUMEUP || code == KEY_VOLUMEDOWN) {
        level_step(held[BTN_MODE], code == KEY_VOLUMEUP ? 1 : -1);
        rep_press(code);
    }
    if (held[BTN_MODE]) chord(s, code);
}

/* buttons held down: Menu+X resets after a second, the level buttons repeat */
static void held_buttons(struct session *s)
{
    /* (the state on the card stays until the next save) */
    if (held[BTN_MODE] && held[BTN_NORTH]) {
        if (s->reset_since == 0) s->reset_since = now();
        else if (s->reset_since > 0 && now() - s->reset_since > 1.0) {
            retro_reset();
            logm("game reset");
            osd_show(OSD_RESET, 1.0);
            s->reset_since = -1;
        }
    } else s->reset_since = 0;

    if (rep_due(KEY_VOLUMEUP)) { level_step(held[BTN_MODE], 1); s->menu_chord = 1; }
    if (rep_due(KEY_VOLUMEDOWN)) { level_step(held[BTN_MODE], -1); s->menu_chord = 1; }
    if (held[BTN_MODE] && rep_due(BTN_DPAD_UP)) { level_step(1, 1); s->menu_chord = 1; }
    if (held[BTN_MODE] && rep_due(BTN_DPAD_DOWN)) { level_step(1, -1); s->menu_chord = 1; }
}

/* one shown frame: rewind (L2 held) runs one frame back; fast-forward (R2 held, or toggled with Menu+R1) several */
static void run_frames(struct session *s)
{
    s->rewinding = held[BTN_TL2] && !held[BTN_MODE];
    fast_forward = (held[BTN_TR2] && !held[BTN_MODE]) || s->ff_toggle;
    if (s->rewinding) {
        if (!rewind_pop()) osd_show(OSD_REWIND, 0.2);
        int saved_ff = fast_forward;
        fast_forward = 1;  /* no sound while running backwards */
        retro_run();
        fast_forward = saved_ff;
        usleep(16000);
        return;
    }
    int runs = fast_forward ? cfg.ff_speed : 1;
    for (int i = 0; i < runs; i++) {
        frame_no++;
        if (cfg.rewind_every > 0 && frame_no % cfg.rewind_every == 0) rewind_push();
        retro_run();
    }
    if (fast_forward) { osd.kind = OSD_FF; if (osd.until < now() + 0.1) osd.until = now() + 0.1; }
}

/* The panel paces the game once its refresh is measured and near the game's own rate (as RetroArch's vsync with audio rate control): one
 * frame each refresh, so none is shown twice. Otherwise the sound card paces it (writing blocks while its buffer is full), and until the
 * card is ready, the clock does. */
static void pace(struct session *s)
{
    double refresh_s = video_refresh_s();
    vsync_paced = !s->headless && !fast_forward && !s->rewinding && fb_pages == 3 && video_refresh_known() &&
                  fabs(1 / (refresh_s * game_fps) - 1) < 0.02;
    int paced = vsync_paced && video_wait_shown();
    if (paced || s->headless || fast_forward || (!vsync_paced && audio_ready())) return;
    static double next_frame;
    double tn = now();
    if (next_frame < tn - 0.1) next_frame = tn;
    next_frame += vsync_paced ? refresh_s : 1 / game_fps;
    if (next_frame > tn) usleep((useconds_t)((next_frame - tn) * 1e6));
}

/* loop time: one shown frame (several while fast-forwarding); the worst of each half minute is logged with the audio gaps */
static void log_stats(const struct session *s, double t)
{
    static double last_t, worst_ms, stats_at;
    static unsigned frames_seen;
    if (last_t && !fast_forward && !s->rewinding && (t - last_t) * 1000 > worst_ms) worst_ms = (t - last_t) * 1000;
    last_t = t;
    if (!stats_at) stats_at = t;
    frames_seen++;
    if (t - stats_at <= 30) return;
    double span = (t - stats_at) * 1000;
    struct video_stats v;
    struct audio_stats a;
    video_take_stats(&v);
    audio_take_stats(&a);
    logm("stats: %u audio gaps, slowest frame %.1f ms, %.1f fps, drawing %.1f ms a frame, waiting for sound %.0f%% of the time, "
         "%u flips (%.1f ms each to vblank, %u frames dropped for a newer one, %u refused), %s, panel %.3f Hz, sound x%.4f", a.underruns, worst_ms,
         frames_seen * 1000 / span, v.present_ms / frames_seen, 100 * a.wait_ms / span, v.flips, v.flips ? v.flip_ms / v.flips : 0, v.skipped,
         v.refused, vsync_paced ? "paced by the panel" : "paced by the sound", 1 / video_refresh_s(), a.rate_adjust);
    worst_ms = 0; stats_at = t; frames_seen = 0;
}

/* card writes during play go to the writer thread, so the game never waits on the card (no audio hiccups) */
static void background_saves(struct session *s, double t)
{
    /* the battery save, when the game changed it (checked every few seconds) */
    if (s->sram_copy && t - s->last_sram > 3) {
        s->last_sram = t;
        if (memcmp(s->sram_copy, s->sram, s->sram_n)) {
            memcpy(s->sram_copy, s->sram, s->sram_n);
            write_later(s->sram, s->sram_n, NULL, 0, 0);
        }
    }
    if (cfg.autosave_minutes > 0 && t - s->last_autosave > cfg.autosave_minutes * 60) {
        s->last_autosave = t;
        size_t n = retro_serialize_size();
        void *buf = malloc(n);
        if (buf && retro_serialize(buf, n)) write_later(NULL, 0, buf, n, 0);
        else free(buf);
    }
    if (levels_changed && t - levels_changed > 2) {
        levels_changed = 0;
        write_later(NULL, 0, NULL, 0, 1);
    }
}

static void game_loop(struct session *s)
{
    int devices_ready = 0;
    while (!stop_requested) {
        /* the rewind buffer only once the first frame is on the panel */
        if (shown_once && !devices_ready) {
            devices_ready = 1;
            rewind_init();
        }
        hwwdt_feed();
        input_drain(game_event, s);
        int headless_done = s->headless && (int)frame_no >= s->headless;
        if (headless_done && getenv("ONECART_MENU_SHOT")) menu_screenshot(getenv("ONECART_MENU_SHOT"));
        if (s->power_off || headless_done) finish(RB_POWER_OFF);
        if (menu_signal) { menu_signal = 0; s->open_menu = 1; }
        if (s->open_menu) {
            s->open_menu = 0;
            /* the game is paused under the menu, so a card write here costs no frames */
            playtime_save();
            if (menu()) finish(RB_POWER_OFF);
            s->ff_toggle = 0;
            present();
        }
        held_buttons(s);
        run_frames(s);
        pace(s);
        double t = now();
        log_stats(s, t);
        /* buttons whose driver came up after the game started */
        if (frame_no % 60 == 0) input_open();
        background_saves(s, t);
        if (cfg.debug_seconds > 0 && shown_once && t - first_frame_at > cfg.debug_seconds) {
            char p[600];
            snprintf(p, sizeof p, "%s/screen.ppm", sysdir);
            render_frame_buf();
            screenshot(p);
            finish(RB_AUTOBOOT);
        }
    }
}

/* ---------------------------------------------------------------- start */

int main(int argc, char **argv)
{
    double t0 = now();
    started_at = t0;
    snprintf(card, sizeof card, "%s", argc > 1 ? argv[1] : "/card");
    snprintf(gamedir, sizeof gamedir, "%s", argc > 2 ? argv[2] : card);
    /* everything of OneCart's own sits in onecart/ on the system card; only the game and its saves are in the root */
    snprintf(sysdir, sizeof sysdir, "%s/onecart", card);
    mkdir(sysdir, 0755);
    snprintf(ini, sizeof ini, "%s/settings.ini", sysdir);
    char logpath[600];
    snprintf(logpath, sizeof logpath, "%s/log.txt", sysdir);
    log_open(logpath);
    logm("onecart %s start (kernel up for %.3f s)", ONECART_VERSION, t0);
    hwwdt_open();
    hwwdt_feed();
    settings_read(ini, &cfg);
    if (cfg.start_muted) cfg.volume = 0;
    signal(SIGTERM, on_signal);
    signal(SIGUSR1, on_signal);
    signal(SIGINT, on_signal);
    signal(SIGUSR2, on_menu_signal);
    /* ONECART_HEADLESS=n: n frames without panel, sound or buttons, then the power-off path (tests on the build machine, under qemu) */
    struct session s = { .headless = getenv("ONECART_HEADLESS") ? atoi(getenv("ONECART_HEADLESS")) : 0 };
    if (!s.headless) audio_start();
    int gameless = find_rom(gamedir, rom, sizeof rom, sav, sizeof sav, state, sizeof state) != 0;
    if (gameless) logm("no ROM in %s", gamedir);
    else logm("rom %s", rom);
    snprintf(playtime_path, sizeof playtime_path, "%s/playtime.txt", sysdir);
    if (!gameless) {
        const char *game = strrchr(rom, '/');
        played_before = playtime_read(playtime_path, game ? game + 1 : rom);
    }

    backlight_find();
    backlight_apply();
    if (s.headless) video_headless(480, 640);
    else if (video_open()) { logm("no framebuffer"); return 1; }
    video_layout_panel(&cfg.rotate);
    /* an update copied into the card's root is installed before anything else; init then restarts the handheld into it */
    if (update_from_card(card)) {
        log_close();
        sync();
        return getenv("ONECART_INIT") ? 42 : 0;
    }
    if (gameless) {
        if (s.headless) { logm("headless: gameless screen drawn"); return 1; }
        gameless_screen();
    }

    if (core_start()) return 1;
    hwwdt_feed();
    load_sram();
    input_open();
    /* Select held at power-on starts the game from its battery save, skipping the state (a way out of a state that soft-locks) */
    int skip_state = held[BTN_SELECT];
    int resumed = !skip_state && load_state(state) == 0;
    logm("%s", resumed ? "resumed" : skip_state ? "Select held: started without the state" : "fresh start");
    hwwdt_feed();

    s.last_autosave = s.last_sram = now();
    s.sram = retro_get_memory_data(RETRO_MEMORY_SAVE_RAM);
    s.sram_n = retro_get_memory_size(RETRO_MEMORY_SAVE_RAM);
    s.sram_copy = s.sram && s.sram_n ? malloc(s.sram_n) : NULL;
    if (s.sram_copy) memcpy(s.sram_copy, s.sram, s.sram_n);
    game_loop(&s);
    finish(restart_requested ? RB_AUTOBOOT : RB_POWER_OFF);
}
