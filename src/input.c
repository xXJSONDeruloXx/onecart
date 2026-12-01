#include "input.h"

#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "buttons.h"
#include "cart.h"
#include "device.h"
#include "libretro.h"
#include "log.h"
#include "video.h"

#define MAX_DEV 12

uint8_t held[KEY_MAX + 1];
unsigned frame_no;
double levels_changed;

static int in_fd[MAX_DEV], in_n;
static uint32_t in_seen;   /* event nodes already open */

void input_open(void)
{
    static int fifo_tried;
    if (!fifo_tried && in_n < MAX_DEV) {
        fifo_tried = 1;
        /* read and write, so the pipe never reads as closed between two of the shell's presses */
        mkfifo(BUTTONS_FIFO, 0600);
        int fd = open(BUTTONS_FIFO, O_RDWR | O_NONBLOCK | O_CLOEXEC);
        if (fd >= 0) in_fd[in_n++] = fd;
    }
    for (int i = 0; i < 32 && in_n < MAX_DEV; i++) {
        if (in_seen & (1u << i)) continue;
        char p[64];
        snprintf(p, sizeof p, "/dev/input/event%d", i);
        int fd = open(p, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) continue;
        in_seen |= 1u << i;
        char name[128] = "";
        ioctl(fd, EVIOCGNAME(sizeof name), name);
        logm("input %s: %s", p, name);
        /* buttons already down (held through power-on) */
        uint8_t bits[(KEY_MAX + 8) / 8] = { 0 };
        if (ioctl(fd, EVIOCGKEY(sizeof bits), bits) >= 0)
            for (int k = 0; k <= KEY_MAX; k++)
                if (bits[k / 8] & (1 << (k % 8))) held[k] = 1;
        in_fd[in_n++] = fd;
    }
}

int input_devices(void) { return in_n; }

void input_wait(int ms)
{
    struct pollfd pf[MAX_DEV];
    for (int d = 0; d < in_n; d++) pf[d] = (struct pollfd){ in_fd[d], POLLIN, 0 };
    poll(pf, in_n, ms);
}

void input_drain(void (*on_event)(const struct input_event *ev, void *ctx), void *ctx)
{
    for (int d = 0; d < in_n; d++) {
        struct input_event ev[32];
        ssize_t r;
        while ((r = read(in_fd[d], ev, sizeof ev)) > 0)
            for (size_t k = 0; k < (size_t)r / sizeof ev[0]; k++) {
                if (ev[k].type == EV_KEY && ev[k].code <= KEY_MAX) held[ev[k].code] = ev[k].value != 0;
                on_event(&ev[k], ctx);
            }
    }
}

static double rep_at[KEY_MAX + 1];
static int rep_n[KEY_MAX + 1];

void rep_press(int code)
{
    rep_at[code] = now() + 0.4;
    rep_n[code] = 0;
}

int rep_due(int code)
{
    if (!held[code] || !rep_at[code] || now() < rep_at[code]) return 0;
    double iv = 0.15 * pow(0.85, rep_n[code]++);
    rep_at[code] = now() + (iv < 0.03 ? 0.03 : iv);
    return 1;
}

static int clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

void level_step(int brightness, int d)
{
    if (brightness) {
        cfg.brightness = clamp(cfg.brightness + d, 1, 20);
        backlight_apply();
    } else cfg.volume = clamp(cfg.volume + d, 0, 20);
    osd.value = brightness ? cfg.brightness : cfg.volume;
    osd_show(brightness ? OSD_BRIGHTNESS : OSD_VOLUME, 1.2);
    levels_changed = now();
}

int16_t input_state_cb(unsigned port, unsigned device, unsigned index, unsigned id)
{
    (void)index;
    if (port || device != RETRO_DEVICE_JOYPAD) return 0;
    if (held[BTN_MODE]) return 0;  /* menu chords never reach the game */
    switch (id) {
    /* X held is turbo A and Y held turbo B: pressed for 3 frames, let go for 3 (10 presses a second) */
    case RETRO_DEVICE_ID_JOYPAD_A: return held[BTN_EAST] || (held[PAD_X] && (frame_no / 3) % 2);
    case RETRO_DEVICE_ID_JOYPAD_B: return held[BTN_SOUTH] || (held[PAD_Y] && (frame_no / 3) % 2);
    case RETRO_DEVICE_ID_JOYPAD_UP: return held[BTN_DPAD_UP];
    case RETRO_DEVICE_ID_JOYPAD_DOWN: return held[BTN_DPAD_DOWN];
    case RETRO_DEVICE_ID_JOYPAD_LEFT: return held[BTN_DPAD_LEFT];
    case RETRO_DEVICE_ID_JOYPAD_RIGHT: return held[BTN_DPAD_RIGHT];
    case RETRO_DEVICE_ID_JOYPAD_L: return held[BTN_TL];
    case RETRO_DEVICE_ID_JOYPAD_R: return held[BTN_TR];
    case RETRO_DEVICE_ID_JOYPAD_START: return held[BTN_START];
    case RETRO_DEVICE_ID_JOYPAD_SELECT: return held[BTN_SELECT];
    }
    return 0;
}

void input_poll_cb(void) {}
