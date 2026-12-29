/* Test-only display probe. No game state is saved or loaded here. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/auxv.h>
#include <string.h>
#include <unistd.h>
#include <SDL.h>
#ifdef H700_PANEL
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <linux/input.h>

static int interactive(void) { return getenv("ONECART_PLAY") != NULL; }

/* Basic keyboard fallback for ports that expect a keyboard mapping tool. */
static const SDL_Scancode pad[KEY_MAX + 1] = {
    [BTN_DPAD_LEFT] = SDL_SCANCODE_LEFT, [BTN_DPAD_RIGHT] = SDL_SCANCODE_RIGHT,
    [BTN_DPAD_UP] = SDL_SCANCODE_UP, [BTN_DPAD_DOWN] = SDL_SCANCODE_DOWN,
    [BTN_EAST] = SDL_SCANCODE_RETURN, [BTN_SOUTH] = SDL_SCANCODE_SPACE,
    [BTN_WEST] = SDL_SCANCODE_M, [BTN_NORTH] = SDL_SCANCODE_TAB,
    [BTN_START] = SDL_SCANCODE_RETURN, [BTN_SELECT] = SDL_SCANCODE_ESCAPE,
};
static Uint8 keyboard[SDL_NUM_SCANCODES];
static Uint8 held[KEY_MAX + 1];

static void key_change(unsigned code, int down)
{
    SDL_Scancode key = pad[code];
    if (!key) return;
    held[code] = down;
    if (key == SDL_SCANCODE_RETURN) down = held[BTN_EAST] || held[BTN_START];
    if (keyboard[key] == down) return;
    SDL_Event e = {0};
    e.type = down ? SDL_KEYDOWN : SDL_KEYUP;
    e.key.state = keyboard[key] = down ? SDL_PRESSED : SDL_RELEASED;
    e.key.keysym.scancode = key;
    e.key.keysym.sym = SDL_GetKeyFromScancode(key);
    SDL_PushEvent(&e);
}

static void sync_pad(int device)
{
    unsigned char bits[KEY_MAX / 8 + 1] = {0};
    if (ioctl(device, EVIOCGKEY(sizeof bits), bits) < 0) return;
    for (int i = 0; i <= KEY_MAX; i++) key_change(i, (bits[i / 8] >> (i % 8)) & 1);
}

static int device = -1;
static void pump_pad(void)
{
    if (device < 0) {
        for (int i = 0; i < 12; ++i) {
            char path[64], name[64] = "";
            snprintf(path, sizeof path, "/dev/input/event%d", i);
            int fd = open(path, O_RDONLY | O_NONBLOCK);
            if (fd < 0) continue;
            ioctl(fd, EVIOCGNAME(sizeof name), name);
            if (!strcmp(name, "H700 Gamepad")) { device = fd; break; }
            close(fd);
        }
        if (device < 0) return;
        dprintf(1, "lab: H700 pad opened\n");
        sync_pad(device);
    }
    static int logged;
    struct input_event ev;
    ssize_t n;
    while ((n = read(device, &ev, sizeof ev)) == sizeof ev) {
        if (ev.type == EV_SYN && ev.code == SYN_DROPPED) sync_pad(device);
        if (ev.type != EV_KEY || ev.code > KEY_MAX || ev.value == 2) continue;
        if (ev.value && logged < 32) {
            dprintf(1, "lab: button=%u key=%s\n", ev.code, SDL_GetScancodeName(pad[ev.code]));
            logged++;
        }
        key_change(ev.code, !!ev.value);
    }
    if (n == 0 || (n < 0 && errno == ENODEV)) {
        close(device);
        device = -1;
        for (int i = 0; i <= KEY_MAX; i++) key_change(i, 0);
    }
}

void SDL_PumpEvents(void)
{
    static void (*real)(void);
    if (!real) real = dlsym(RTLD_NEXT, "SDL_PumpEvents");
    real();
    if (interactive()) pump_pad();
}

/* SDL dummy defaults to 1024x768. Give fullscreen software ports a 4:3
 * logical display and do the final upscale only once during rotation. */
#define MODE_HOOK(name) \
int name(int index, SDL_DisplayMode *mode) { \
    static int (*real)(int, SDL_DisplayMode *); \
    if (!real) real = dlsym(RTLD_NEXT, #name); \
    int rc = real(index, mode); \
    if (!rc && interactive()) { mode->w = 320; mode->h = 240; } \
    return rc; \
}
MODE_HOOK(SDL_GetDesktopDisplayMode)
MODE_HOOK(SDL_GetCurrentDisplayMode)

SDL_Window *SDL_CreateWindow(const char *title, int x, int y, int w, int h, Uint32 flags)
{
    SDL_Window *(*real)(const char *, int, int, int, int, Uint32) = dlsym(RTLD_NEXT, "SDL_CreateWindow");
    if (interactive() && (flags & SDL_WINDOW_FULLSCREEN)) {
        flags &= ~SDL_WINDOW_FULLSCREEN_DESKTOP;
        w = 320;
        h = 240;
    }
    SDL_Window *window = real(title, x, y, w, h, flags);
    if (interactive()) dprintf(1, "lab: window %dx%d\n", w, h);
    return window;
}

const Uint8 *SDL_GetKeyboardState(int *count)
{
    if (interactive()) {
        if (count) *count = SDL_NUM_SCANCODES;
        return keyboard;
    }
    const Uint8 *(*real)(int *) = dlsym(RTLD_NEXT, "SDL_GetKeyboardState");
    return real(count);
}

/* The disposable RG28XX trial presents SDL's software surface to fb0. */
static void panel(const uint32_t *src, int w, int h, int stride)
{
    int fd = open("/dev/fb0", O_RDWR);
    if (fd < 0) return;
    struct fb_var_screeninfo v;
    struct fb_fix_screeninfo fix;
    if (!ioctl(fd, FBIOGET_VSCREENINFO, &v) && !ioctl(fd, FBIOGET_FSCREENINFO, &fix) &&
        v.xres == 480 && v.yres == 640 && v.bits_per_pixel == 32 && fix.line_length == 1920 &&
        fix.smem_len >= 640 * 1920) {
        uint32_t *fb = mmap(NULL, 640 * 1920, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (fb != MAP_FAILED) {
            static int first = 1;
            if (first) dprintf(1, "lab: fb0 %dx%d -> 640x480\n", w, h);
            first = 0;
            int pw = w * 480 > h * 640 ? 640 : w * 480 / h;
            int ph = w * 480 > h * 640 ? h * 640 / w : 480;
            int offsets[480];
            for (int y = 0; y < ph; y++) offsets[y] = (y * h / ph) * stride;
            if (pw != 640 || ph != 480) memset(fb, 0, 640 * 1920);
            for (int x = 0; x < pw; x++) {
                uint32_t *row = fb + (639 - x - (640 - pw) / 2) * 480 + (480 - ph) / 2;
                const uint32_t *column = src + x * w / pw;
                for (int y = 0; y < ph; y++) row[y] = column[offsets[y]];
            }
            munmap(fb, 640 * 1920);
        }
    }
    close(fd);
}
#endif

/* Some ports only repaint on input. Give every game the same test pad. */
int SDL_PollEvent(SDL_Event *event)
{
    static int (*poll)(SDL_Event *);
    static unsigned last, step;
    static const SDL_Scancode keys[] = { SDL_SCANCODE_RETURN, SDL_SCANCODE_RIGHT, SDL_SCANCODE_SPACE, SDL_SCANCODE_DOWN };
    if (!poll) poll = dlsym(RTLD_NEXT, "SDL_PollEvent");
#ifdef H700_PANEL
    if (interactive() && !getenv("ONECART_TEST_INPUT")) { pump_pad(); return poll(event); }
#endif
    Uint32 now = SDL_GetTicks();
    if (now - last >= 180) {
        SDL_Event e = {0};
        last = now;
        e.type = step % 2 ? SDL_KEYUP : SDL_KEYDOWN;
        e.key.state = step % 2 ? SDL_RELEASED : SDL_PRESSED;
        e.key.keysym.scancode = keys[step / 2 % SDL_arraysize(keys)];
        e.key.keysym.sym = SDL_GetKeyFromScancode(e.key.keysym.scancode);
        step++;
        SDL_PushEvent(&e);
    }
    return poll(event);
}

/* Read the currently queued frame twice, on either side of the VM power
 * cycle. The renderer stays owned by the game. No pixels are restored. */
static uint32_t pixels(SDL_Renderer *renderer)
{
    int w, h;
    if (SDL_GetRendererOutputSize(renderer, &w, &h) || w < 1 || h < 1 || w > 4096 || h > 4096) _exit(3);
    uint32_t *buf = calloc(w * h, sizeof *buf);
    if (!buf || SDL_RenderReadPixels(renderer, NULL, SDL_PIXELFORMAT_ARGB8888, buf, w * 4)) _exit(4);
    uint32_t hash = 2166136261u;
#ifdef H700_PANEL
    panel(buf, w, h, w);
#endif
#ifdef H700_PANEL
    if (!interactive())
#endif
        for (int i = 0; i < w * h; i++) hash = (hash ^ buf[i]) * 16777619u;
    free(buf);
    return hash;
}

void SDL_RenderPresent(SDL_Renderer *renderer)
{
    static void (*present)(SDL_Renderer *);
    static unsigned frame;
    static uint64_t cookie;
    if (!present) {
        present = dlsym(RTLD_NEXT, "SDL_RenderPresent");
        if (!present) _exit(2);
        memcpy(&cookie, (void *)getauxval(AT_RANDOM), sizeof cookie);
    }
#ifdef H700_PANEL
    if (interactive()) {
        pump_pad();
        SDL_Window *window = SDL_RenderGetWindow(renderer);
        SDL_Surface *s = window && !SDL_GetRenderTarget(renderer) && !SDL_RenderFlush(renderer)
            ? SDL_GetWindowSurface(window) : NULL;
        if (s && s->format->BytesPerPixel == 4 && s->format->Rmask == 0xff0000 &&
            s->format->Gmask == 0xff00 && s->format->Bmask == 0xff && !SDL_MUSTLOCK(s))
            panel(s->pixels, s->w, s->h, s->pitch / 4);
        else pixels(renderer);
        ++frame;
        if (frame == 1 || !unlink("/next-frame")) {
            if (device >= 0) sync_pad(device);
            uint64_t ticks, hz;
            __asm__ volatile("mrs %0, cntvct_el0" : "=r"(ticks));
            __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(hz));
            dprintf(1, "lab: panel frame=%u session=%016lx reset_ms=%lu\n", frame,
                    (unsigned long)cookie, (unsigned long)(ticks * 1000 / hz));
        }
        static Uint32 last;
        if (frame == 1 || (frame - 1) % 120 == 0) {
            Uint32 now = SDL_GetTicks();
            /* /frames lives in RAM and follows the game across reboots. */
            if (lseek(1, 0, SEEK_CUR) > 65536 && !ftruncate(1, 0)) lseek(1, 0, SEEK_SET);
            dprintf(1, "lab: live frame=%u session=%016lx fps=%.1f\n", frame, (unsigned long)cookie,
                    frame > 1 && now != last ? 120000.0 / (now - last) : 0.0);
            last = now;
        }
        present(renderer);
        return;
    }
#endif
    if (++frame % 10 == 0) {
        uint32_t before = pixels(renderer);
        dprintf(1, "lab: frame=%u session=%016lx pixels=%08x\n", frame, (unsigned long)cookie, before);
        raise(SIGSTOP);
        if (before != pixels(renderer)) _exit(5);
        dprintf(1, "lab: frame=%u pixels matched after restore\n", frame);
    }
    present(renderer);
}
