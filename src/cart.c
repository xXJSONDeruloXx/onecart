/* OneCart frontend: runs one game through a statically linked libretro core, straight on the framebuffer, ALSA and evdev.
 *
 * The card is the cartridge: the first ROM in the card's root is the game. Its battery save (<rom>.sav) and its resume state (<rom>.state) sit
 * next to it. The resume state is loaded at start and written when the power button is pressed, then the handheld powers off.
 *
 * Settings and the log live on the system card; the game may sit on another (slot 2), its saves beside it.
 *
 *   cart <card dir> [game dir]
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <linux/watchdog.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/reboot.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "libretro.h"
#include <tinyalsa/asoundlib.h>

/* ---------------------------------------------------------------- settings (card's onecart.ini) */

static struct {
    int rotate;            /* how the framebuffer is turned relative to the landscape picture: 0, 90, 180, 270; -1 ("auto"): 270 on a
                            * portrait panel (RG28XX), else 0 */
    int scale_fill;        /* 0: largest whole-number scale (sharp); 1: as large as the panel allows keeping the aspect; 2: the whole panel;
                            * 3: crop (keeping the aspect, as large as covers the panel, the edges cut off) */
    int volume;            /* 0..20 */
    int brightness;        /* 0..20 */
    int ff_speed;          /* frames per shown frame while fast-forwarding */
    int rewind_seconds;    /* how far back rewind reaches */
    int rewind_every;      /* frames between rewind snapshots */
    int autosave_minutes;  /* resume state written this often as well (crash safety); 0 = only at power off */
    int debug_seconds;     /* > 0: run this long, write a screenshot and the log, save, reboot (for testing without hands) */
    int screen_filter;     /* 0: none; 1: scanlines; 2: LCD grid (the last row/column of each game pixel drawn at half brightness) */
    int colors;            /* 0: as the game draws them; 1: the GBA LCD's colours (the core's colour correction) */
    int ghosting;          /* the core's interframe blending: 0 off, 1 simple, 2 smart, 3 LCD ghosting */
    int start_muted;       /* 1: every power-on starts at volume 0 (somewhere quiet), raised with the volume buttons */
} cfg = { -1, 1, 14, 14, 4, 30, 6, 5, 0, 0, 0, 0, 0 };
static volatile int core_options_changed;   /* colours or ghosting changed in the menu: the core reads its options again */

static char card[256], gamedir[256], rom[512], sav[512], state[512], logpath[512], ini[512];
static FILE *logfile;

static double now(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_BOOTTIME, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

static double audio_wait_ms, present_ms;  /* time spent waiting for the sound card, and drawing to the panel (for the stats log) */

static void logm(const char *fmt, ...)
{
    if (!logfile) return;
    va_list ap;
    va_start(ap, fmt);
    fprintf(logfile, "[%8.3f] ", now());
    vfprintf(logfile, fmt, ap);
    va_end(ap);
    fputc('\n', logfile);
    fflush(logfile);
    if (getenv("ONECART_DEBUG")) fsync(fileno(logfile));
}

static void read_ini(void)
{
    FILE *f = fopen(ini, "r");
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof line, f)) {
        char key[64];
        int v;
        if (line[0] == '#' || line[0] == ';') continue;
        if (sscanf(line, " %63[a-z_] = %d", key, &v) != 2) continue;
        if (!strcmp(key, "rotate")) cfg.rotate = v;
        else if (!strcmp(key, "scale_fill")) cfg.scale_fill = v;
        else if (!strcmp(key, "volume")) cfg.volume = v;
        else if (!strcmp(key, "brightness")) cfg.brightness = v;
        else if (!strcmp(key, "ff_speed")) cfg.ff_speed = v;
        else if (!strcmp(key, "rewind_seconds")) cfg.rewind_seconds = v;
        else if (!strcmp(key, "rewind_every")) cfg.rewind_every = v;
        else if (!strcmp(key, "autosave_minutes")) cfg.autosave_minutes = v;
        else if (!strcmp(key, "debug_seconds")) cfg.debug_seconds = v;
        else if (!strcmp(key, "screen_filter")) cfg.screen_filter = v;
        else if (!strcmp(key, "colors")) cfg.colors = v;
        else if (!strcmp(key, "ghosting")) cfg.ghosting = v;
        else if (!strcmp(key, "start_muted")) cfg.start_muted = v;
    }
    fclose(f);
}

/* the user's volume and brightness survive power-offs: written back to the ini in place of the old lines */
/* the settings the player changes on the handheld, rewritten in place in onecart.ini (comments and other settings stay as they are) */
static void write_ini_levels(void)
{
    struct { const char *key; int value; int done; } kv[] = {
        { "volume", cfg.volume, 0 }, { "brightness", cfg.brightness, 0 }, { "ff_speed", cfg.ff_speed, 0 }, { "scale_fill", cfg.scale_fill, 0 },
        { "screen_filter", cfg.screen_filter, 0 }, { "colors", cfg.colors, 0 }, { "ghosting", cfg.ghosting, 0 },
        { "start_muted", cfg.start_muted, 0 },
    };
    const int nkv = sizeof kv / sizeof kv[0];
    char buf[8192] = "";
    size_t used = 0;
    FILE *f = fopen(ini, "r");
    if (f) {
        char line[256];
        while (fgets(line, sizeof line, f) && used + 300 < sizeof buf) {
            int replaced = 0;
            for (int i = 0; i < nkv && !replaced; i++) {
                size_t n = strlen(kv[i].key);
                if (!strncmp(line, kv[i].key, n) && (line[n] == ' ' || line[n] == '=' || line[n] == '\t')) {
                    used += snprintf(buf + used, sizeof buf - used, "%s = %d\n", kv[i].key, kv[i].value);
                    kv[i].done = replaced = 1;
                }
            }
            if (!replaced) used += snprintf(buf + used, sizeof buf - used, "%s", line);
        }
        fclose(f);
    }
    for (int i = 0; i < nkv; i++)
        if (!kv[i].done) used += snprintf(buf + used, sizeof buf - used, "%s = %d\n", kv[i].key, kv[i].value);
    char tmp[600];
    snprintf(tmp, sizeof tmp, "%s.%d.tmp", ini, (int)getpid());
    f = fopen(tmp, "w");
    if (!f) return;
    fputs(buf, f);
    fflush(f);
    fsync(fileno(f));
    fclose(f);
    rename(tmp, ini);
}

/* ---------------------------------------------------------------- files */

static void *slurp(const char *path, size_t *size)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    void *buf = n > 0 ? malloc(n) : NULL;
    if (buf && fread(buf, 1, n, f) != (size_t)n) { free(buf); buf = NULL; }
    fclose(f);
    if (size) *size = buf ? n : 0;
    return buf;
}

/* written to a temporary name, flushed to the card, then renamed over the old file: a power cut leaves either the old or the new one */
static int store(const char *path, const void *data, size_t size)
{
    char tmp[600];
    snprintf(tmp, sizeof tmp, "%s.%d.tmp", path, (int)getpid());
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return -1;
    const char *p = data;
    size_t left = size;
    while (left) {
        ssize_t w = write(fd, p, left);
        if (w <= 0) { close(fd); return -1; }
        p += w;
        left -= w;
    }
    fsync(fd);
    close(fd);
    if (rename(tmp, path)) return -1;
    char dir[600];
    snprintf(dir, sizeof dir, "%s", path);
    if (strrchr(dir, '/')) *strrchr(dir, '/') = 0;
    int dfd = open(dir, O_RDONLY | O_DIRECTORY);
    if (dfd >= 0) { fsync(dfd); close(dfd); }
    return 0;
}

static int find_rom(void)
{
    static const char *exts[] = { ".gba", ".gbc", ".gb", NULL };
    DIR *d = opendir(gamedir);
    if (!d) return -1;
    struct dirent *e;
    char best[256] = "";
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        const char *dot = strrchr(e->d_name, '.');
        if (!dot) continue;
        for (int i = 0; exts[i]; i++)
            if (!strcasecmp(dot, exts[i]) && (!best[0] || strcmp(e->d_name, best) < 0)) snprintf(best, sizeof best, "%s", e->d_name);
    }
    closedir(d);
    if (!best[0]) return -1;
    snprintf(rom, sizeof rom, "%s/%s", gamedir, best);
    char base[512];
    snprintf(base, sizeof base, "%s", rom);
    char *dot = strrchr(base, '.');
    if (dot) *dot = 0;
    snprintf(sav, sizeof sav, "%s.sav", base);
    snprintf(state, sizeof state, "%s.state", base);
    return 0;
}

/* ---------------------------------------------------------------- video: the framebuffer, turned and scaled in software */

static int fb_fd = -1;
static uint32_t *fb_mem;
static struct fb_var_screeninfo vinfo;
static int fb_w, fb_h, fb_stride, fb_pages, fb_page;

/* Frames are never drawn onto the page the panel is showing (that tears). With three pages, one is shown, one waits for the flip and one
 * is drawn. The flip waits for the panel's vblank, so it runs on its own thread and the game loop keeps its pace from the sound. */
static pthread_mutex_t flip_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t flip_cond = PTHREAD_COND_INITIALIZER;
static pthread_cond_t shown_cond = PTHREAD_COND_INITIALIZER;
static int page_shown, page_flipping = -1, page_next = -1, page_sent = -1;
static unsigned flips, flips_skipped, flips_refused;
static double flip_ms;   /* time the flips spent waiting for the panel */
/* The panel's refresh period, measured from the flips themselves: each comes back at a vblank, so the time between two is a whole number
 * of refreshes. (A second thread waiting for vblanks, or opening the display's DRM device, disturbs the flips: they share its locks.) */
static double refresh_s = 1 / 60.0;
static int refresh_known;
static void refresh_count(double t)
{
    static double last, span;
    static long vblanks;
    double gap = t - last;
    last = t;
    long k = lround(gap / refresh_s);
    if (k < 1 || k > 4 || fabs(gap - k * refresh_s) > refresh_s * 0.25) return;
    span += gap;
    vblanks += k;
    /* the last few thousand refreshes count: a clock that drifts with temperature is followed */
    if (vblanks > 6000) { span /= 2; vblanks /= 2; }
    if (vblanks >= 300) {
        refresh_s = span / vblanks;
        __atomic_store_n(&refresh_known, 1, __ATOMIC_RELEASE);
    }
}

static void *flipper(void *arg)
{
    struct fb_var_screeninfo v = *(struct fb_var_screeninfo *)arg;
    for (;;) {
        pthread_mutex_lock(&flip_lock);
        while (page_next < 0) pthread_cond_wait(&flip_cond, &flip_lock);
        page_flipping = page_next;
        page_next = -1;
        pthread_mutex_unlock(&flip_lock);
        v.yoffset = page_flipping * fb_h;
        double t0 = now();
        int refused = ioctl(fb_fd, FBIOPAN_DISPLAY, &v);
        if (refused) {
            /* The kernel flips by the difference from the offset it last set, and a display probe (a hotplug check) puts the panel back
             * at offset 0 without changing that offset: from then on every flip lands one page off and every other one outside the
             * buffer. Setting the screen again (offset 0) brings both back in line. */
            int err = errno;
            struct fb_var_screeninfo r = v;
            r.yoffset = 0;
            r.activate = FB_ACTIVATE_NOW | FB_ACTIVATE_FORCE;
            int fixed = !ioctl(fb_fd, FBIOPUT_VSCREENINFO, &r) && !ioctl(fb_fd, FBIOPAN_DISPLAY, &v);
            static unsigned resyncs;
            if (resyncs++ < 5) logm("flip refused (%s): screen offset %s", strerror(err), fixed ? "set again" : "could not be set again");
            refused = !fixed;
        }
        double t = now();
        if (refused) flips_refused++;
        else refresh_count(t);
        pthread_mutex_lock(&flip_lock);
        flip_ms += (t - t0) * 1000;
        static int first_flip;
        if (!first_flip++) logm("first flip on the panel (it waited %.0f ms)", (t - t0) * 1000);
        page_shown = page_flipping;
        page_flipping = -1;
        flips++;
        pthread_cond_broadcast(&shown_cond);
        pthread_mutex_unlock(&flip_lock);
    }
    return NULL;
}

/* the page to draw the next frame into: neither shown nor being flipped to; a finished frame still waiting is replaced by a newer one
 * only when no other page is free */
static uint32_t *draw_page(void)
{
    if (fb_pages < 3) return fb_mem;
    pthread_mutex_lock(&flip_lock);
    int p = 0;
    while (p < 3 && (p == page_shown || p == page_flipping || p == page_next)) p++;
    if (p == 3) {
        p = page_next;
        page_next = -1;
        flips_skipped++;
    }
    fb_page = p;
    pthread_mutex_unlock(&flip_lock);
    return fb_mem + (size_t)p * fb_h * fb_stride;
}

static void page_done(void)
{
    if (fb_pages < 3) return;
    pthread_mutex_lock(&flip_lock);
    page_next = page_sent = fb_page;
    pthread_cond_signal(&flip_cond);
    pthread_mutex_unlock(&flip_lock);
}

/* the game's pace when the panel sets it: back once the last frame sent is on the panel (one refresh after it was drawn, so input is read
 * right after a vblank). Returns 0 when nothing paced it (no flips, or a flip that never came). */
static int wait_shown(void)
{
    if (fb_pages < 3) return 0;
    pthread_mutex_lock(&flip_lock);
    int sent = page_sent;
    page_sent = -1;
    struct timespec dl;
    clock_gettime(CLOCK_REALTIME, &dl);
    dl.tv_nsec += 50 * 1000000;
    if (dl.tv_nsec >= 1000000000) { dl.tv_sec++; dl.tv_nsec -= 1000000000; }
    int ok = sent >= 0;
    while (ok && (page_next == sent || page_flipping == sent))
        if (pthread_cond_timedwait(&shown_cond, &flip_lock, &dl)) ok = 0;
    pthread_mutex_unlock(&flip_lock);
    return ok;
}
static enum retro_pixel_format pixfmt = RETRO_PIXEL_FORMAT_0RGB1555;

static int fb_open(void)
{
    /* the panel's driver may still be probing when the game starts: up to three seconds */
    for (int i = 0; i < 300 && (fb_fd = open("/dev/fb0", O_RDWR)) < 0; i++) usleep(10000);
    if (fb_fd < 0) return -1;
    struct fb_fix_screeninfo finfo;
    ioctl(fb_fd, FBIOGET_VSCREENINFO, &vinfo);
    vinfo.bits_per_pixel = 32;
    vinfo.yres_virtual = vinfo.yres * 3;
    vinfo.yoffset = 0;
    if (ioctl(fb_fd, FBIOPUT_VSCREENINFO, &vinfo)) {
        ioctl(fb_fd, FBIOGET_VSCREENINFO, &vinfo);
        vinfo.yres_virtual = vinfo.yres;
    }
    ioctl(fb_fd, FBIOGET_FSCREENINFO, &finfo);
    ioctl(fb_fd, FBIOGET_VSCREENINFO, &vinfo);
    fb_w = vinfo.xres;
    fb_h = vinfo.yres;
    fb_stride = finfo.line_length / 4;
    /* three pages (the kernel must allocate them: drm_kms_helper.drm_fbdev_overalloc=300), or drawing straight onto the shown one */
    fb_pages = vinfo.yres_virtual >= vinfo.yres * 3 ? 3 : 1;
    fb_mem = mmap(NULL, finfo.line_length * vinfo.yres_virtual, PROT_READ | PROT_WRITE, MAP_SHARED, fb_fd, 0);
    if (fb_mem == MAP_FAILED) return -1;
    memset(fb_mem, 0, finfo.line_length * vinfo.yres_virtual);
    if (fb_pages == 3) {
        static struct fb_var_screeninfo flip_vinfo;
        flip_vinfo = vinfo;
        pthread_t t;
        if (pthread_create(&t, NULL, flipper, &flip_vinfo)) fb_pages = 1;
    }
    logm("fb %dx%d bpp %d stride %d pages %d", fb_w, fb_h, vinfo.bits_per_pixel, fb_stride, fb_pages);
    return 0;
}

static inline uint32_t to_xrgb(const void *src, int i)
{
    if (pixfmt == RETRO_PIXEL_FORMAT_XRGB8888) return ((const uint32_t *)src)[i];
    uint16_t p = ((const uint16_t *)src)[i];
    uint32_t r, g, b;
    if (pixfmt == RETRO_PIXEL_FORMAT_RGB565) { r = p >> 11; g = (p >> 5) & 63; b = p & 31; g = (g << 2) | (g >> 4); }
    else { r = (p >> 10) & 31; g = (p >> 5) & 31; b = p & 31; g = (g << 3) | (g >> 2); }
    r = (r << 3) | (r >> 2);
    b = (b << 3) | (b >> 2);
    return r << 16 | g << 8 | b;
}

/* overlay drawn over the picture: a level bar (volume, brightness) or a mark (fast-forward, rewind, saved) */
static struct { int kind; int value; double until; } osd;
enum { OSD_NONE, OSD_VOLUME, OSD_BRIGHTNESS, OSD_FF, OSD_REWIND, OSD_SAVED, OSD_LOADED, OSD_TURBO, OSD_RESET };

/* the largest landscape picture: the RG CubeXX's 720x720 panel */
#define MAX_W 720
#define MAX_H 720
static uint32_t frame_buf[MAX_W * MAX_H];   /* the landscape picture, before it is turned onto the panel */
static int lw, lh;                       /* landscape size: the panel's long side across */

static void osd_draw(void)
{
    if (osd.kind == OSD_NONE || now() > osd.until) { osd.kind = OSD_NONE; return; }
    int bx = 20, by = 20;
    switch (osd.kind) {
    case OSD_VOLUME: case OSD_BRIGHTNESS: {
        uint32_t col = osd.kind == OSD_VOLUME ? 0x40a0ff : 0xffd040;
        for (int i = 0; i < 20; i++)
            for (int y = 0; y < 14; y++)
                for (int x = 0; x < 9; x++)
                    frame_buf[(by + y) * lw + bx + i * 12 + x] = i < osd.value ? col : 0x303030;
        break;
    }
    case OSD_FF: case OSD_REWIND: {
        for (int t = 0; t < 2; t++)
            for (int y = 0; y < 24; y++) {
                int len = y < 12 ? y : 23 - y;
                for (int x = 0; x <= len; x++) {
                    int px = osd.kind == OSD_FF ? bx + t * 14 + x : bx + t * 14 + 12 - x;
                    frame_buf[(by + y) * lw + px] = 0xffffff;
                }
            }
        break;
    }
    case OSD_SAVED: case OSD_LOADED: case OSD_TURBO: case OSD_RESET: {
        uint32_t col = osd.kind == OSD_SAVED ? 0x40d060 : osd.kind == OSD_LOADED ? 0x40a0ff : osd.kind == OSD_RESET ? 0xffffff : 0xff6040;
        for (int y = 0; y < 16; y++)
            for (int x = 0; x < 16; x++) frame_buf[(by + y) * lw + bx + x] = col;
        break;
    }
    }
}

/* picture tube switching off at power-off: 1 is the whole picture, 0 a dark screen. Between them the picture squeezes to a bright line, the line to a dot,
 * the dot fades. */
static double tube = 1;
static uint32_t tube_buf[MAX_W * MAX_H];

static inline uint32_t brighten(uint32_t c, int boost)
{
    int r = (c >> 16 & 255) + boost, g = (c >> 8 & 255) + boost, b = (c & 255) + boost;
    return (uint32_t)(r > 255 ? 255 : r) << 16 | (uint32_t)(g > 255 ? 255 : g) << 8 | (uint32_t)(b > 255 ? 255 : b);
}

static const uint32_t *tube_compose(void)
{
    if (tube >= 1) return frame_buf;
    memset(tube_buf, 0, (size_t)lw * lh * 4);
    double p = tube < 0 ? 0 : tube;
    int cy = lh / 2, cx = lw / 2;
    if (p > 0.35) {
        double v = (p - 0.35) / 0.65;
        int h = (int)(lh * v * v);
        if (h < 2) h = 2;
        int boost = (int)((1 - v) * 160);
        for (int y = 0; y < h; y++) {
            const uint32_t *s = frame_buf + (y * lh / h) * lw;
            uint32_t *d = tube_buf + (cy - h / 2 + y) * lw;
            for (int x = 0; x < lw; x++) d[x] = brighten(s[x], boost);
        }
    } else if (p > 0.12) {
        int w = (int)(lw * (p - 0.12) / 0.23);
        if (w < 4) w = 4;
        for (int y = cy - 1; y <= cy; y++)
            for (int x = cx - w / 2; x < cx + w / 2; x++) tube_buf[y * lw + x] = 0xf0f4ff;
    } else if (p > 0) {
        int r = 1 + (int)(p / 0.12 * 3);
        uint32_t c = brighten(0, (int)(p / 0.12 * 255));
        for (int y = -r; y <= r; y++)
            for (int x = -r; x <= r; x++)
                if (x * x + y * y <= r * r) tube_buf[(cy + y) * lw + cx + x] = c;
    }
    return tube_buf;
}

/* Until the display driver has settled (its first mode set runs into the game's first frames, and a display probe held back meanwhile
 * then puts the panel on page 0), every frame goes to all three pages: whichever page the kernel shows is the game, never a black one. */
static double started_at;
static void draw_pages(void (*draw)(uint32_t *dst, const uint32_t *src), const uint32_t *src)
{
    uint32_t *dst = draw_page();
    draw(dst, src);
    if (fb_pages == 3 && now() - started_at < 2.0)
        for (int k = 1; k < 3; k++) draw(fb_mem + (size_t)((fb_page + k) % 3) * fb_h * fb_stride, src);
    page_done();
}

/* a landscape picture onto the panel */
static void blit_to(uint32_t *dst, const uint32_t *src)
{
    /* landscape (lx, ly) lands on the panel at rotated coordinates */
    switch (cfg.rotate) {
    case 90:
        for (int lx = 0; lx < lw; lx++) { uint32_t *d = dst + lx * fb_stride + fb_w - 1; const uint32_t *s = src + lx; for (int ly = 0; ly < lh; ly++) d[-ly] = s[ly * lw]; }
        break;
    case 270:
        /* panel rows in order: the framebuffer is uncached (write-combined) memory, where only sequential writes are fast */
        for (int lx = 0; lx < lw; lx++) { uint32_t *d = dst + (fb_h - 1 - lx) * fb_stride; const uint32_t *s = src + lx; for (int ly = 0; ly < lh; ly++) d[ly] = s[ly * lw]; }
        break;
    case 180:
        for (int ly = 0; ly < lh; ly++) { const uint32_t *s = src + ly * lw; for (int lx = 0; lx < lw; lx++) dst[(fb_h - 1 - ly) * fb_stride + (fb_w - 1 - lx)] = s[lx]; }
        break;
    default:
        for (int ly = 0; ly < lh; ly++) memcpy(dst + ly * fb_stride, src + ly * lw, lw * 4);
    }
}

static void blit(const uint32_t *src)
{
    draw_pages(blit_to, src);
}

static void present(void)
{
    osd_draw();
    blit(tube_compose());
}

/* the core's last frame at its own size, already converted: scaled onto the panel each frame, and into frame_buf when something is
 * drawn over it (the menu, the volume bar, the power-off effect) */
static uint32_t src_buf[256 * 224];
static int src_w, src_h;
static int pic_w, pic_h, pic_x, pic_y;   /* the scaled picture's size and place in the landscape screen */
static int xmap[MAX_W], ymap[MAX_H];
static uint8_t xedge[MAX_W], yedge[MAX_H];   /* the picture's last column/row of each game pixel (screen filters) */

/* scanlines darken the last row of each game pixel, the LCD grid its last row and column */
static inline uint32_t filtered(uint32_t v, int x, int y)
{
    if (cfg.screen_filter == 1 ? yedge[y] : cfg.screen_filter == 2 ? (xedge[x] | yedge[y]) : 0) return (v >> 1) & 0x7f7f7f;
    return v;
}

static void layout(void)
{
    if (!src_w || !src_h) return;
    /* the picture's full scaled size; crop scales past the panel and only the middle (lw x lh) is drawn */
    int full_w, full_h, cx = 0, cy = 0;
    if (cfg.scale_fill == 3) {
        full_w = lw; full_h = src_h * lw / src_w;
        if (full_h < lh) { full_h = lh; full_w = src_w * lh / src_h; }
        cx = (full_w - lw) / 2;
        cy = (full_h - lh) / 2;
        pic_w = lw; pic_h = lh;
    } else if (cfg.scale_fill == 2) {
        pic_w = lw; pic_h = lh;
    } else if (cfg.scale_fill) {
        pic_w = lw; pic_h = src_h * lw / src_w;
        if (pic_h > lh) { pic_h = lh; pic_w = src_w * lh / src_h; }
    } else {
        int k = lw / src_w < lh / src_h ? lw / src_w : lh / src_h;
        if (k < 1) k = 1;
        pic_w = src_w * k; pic_h = src_h * k;
    }
    if (cfg.scale_fill != 3) { full_w = pic_w; full_h = pic_h; }
    pic_x = (lw - pic_w) / 2;
    pic_y = (lh - pic_h) / 2;
    for (int x = 0; x < pic_w; x++) xmap[x] = (x + cx) * src_w / full_w;
    for (int y = 0; y < pic_h; y++) ymap[y] = (y + cy) * src_h / full_h;
    for (int x = 0; x < pic_w; x++) xedge[x] = x + 1 == pic_w || xmap[x + 1] != xmap[x];
    for (int y = 0; y < pic_h; y++) yedge[y] = y + 1 == pic_h || ymap[y + 1] != ymap[y];
}

static void render_frame_buf(void)
{
    layout();
    memset(frame_buf, 0, (size_t)lw * lh * 4);
    for (int y = 0; y < pic_h; y++) {
        const uint32_t *row = src_buf + ymap[y] * src_w;
        uint32_t *out = frame_buf + (pic_y + y) * lw + pic_x;
        for (int x = 0; x < pic_w; x++) out[x] = filtered(row[xmap[x]], x, y);
    }
}

/* scaled and turned onto a 270-degree panel in one pass, panel rows in order (the framebuffer is uncached memory, where only sequential
 * writes are fast); the letterbox is written black each time */
static void draw_direct_to(uint32_t *dst, const uint32_t *unused)
{
    for (int lx = 0; lx < lw; lx++) {
        uint32_t *d = dst + (fb_h - 1 - lx) * fb_stride;
        int px = lx - pic_x;
        if (px < 0 || px >= pic_w) { memset(d, 0, (size_t)lh * 4); continue; }
        const uint32_t *col = src_buf + xmap[px];
        for (int ly = 0; ly < pic_y; ly++) d[ly] = 0;
        for (int y = 0; y < pic_h; y++) d[pic_y + y] = filtered(col[ymap[y] * src_w], px, y);
        for (int ly = pic_y + pic_h; ly < lh; ly++) d[ly] = 0;
    }
}

static void draw_direct(void)
{
    layout();
    draw_pages(draw_direct_to, NULL);
}

/* the same for a landscape panel (rotate 0): panel rows are picture rows */
static void draw_direct_landscape_to(uint32_t *dst, const uint32_t *unused)
{
    for (int ly = 0; ly < lh; ly++) {
        uint32_t *d = dst + ly * fb_stride;
        int py = ly - pic_y;
        if (py < 0 || py >= pic_h) { memset(d, 0, (size_t)lw * 4); continue; }
        const uint32_t *row = src_buf + ymap[py] * src_w;
        for (int x = 0; x < pic_x; x++) d[x] = 0;
        for (int x = 0; x < pic_w; x++) d[pic_x + x] = filtered(row[xmap[x]], x, py);
        for (int x = pic_x + pic_w; x < lw; x++) d[x] = 0;
    }
}

static void draw_direct_landscape(void)
{
    layout();
    draw_pages(draw_direct_landscape_to, NULL);
}

static int shown_once;
static double first_frame_at;

static void video_cb(const void *data, unsigned width, unsigned height, size_t pitch)
{
    if (!data) return;  /* a duplicated frame: keep what is on the panel */
    if (width * height > sizeof src_buf / sizeof src_buf[0]) return;
    for (unsigned y = 0; y < height; y++) {
        const uint8_t *row = (const uint8_t *)data + y * pitch;
        uint32_t *out = src_buf + y * width;
        for (unsigned x = 0; x < width; x++) out[x] = to_xrgb(row, x);
    }
    src_w = width;
    src_h = height;
    double p0 = now();
    /* while nothing is drawn over the game, it goes straight to the panel; overlays and effects are composed in frame_buf first */
    if (cfg.rotate == 270 && osd.kind == OSD_NONE && tube >= 1) draw_direct();
    else if (cfg.rotate == 0 && osd.kind == OSD_NONE && tube >= 1) draw_direct_landscape();
    else { render_frame_buf(); present(); }
    present_ms += (now() - p0) * 1000;
    if (!shown_once) {
        shown_once = 1;
        first_frame_at = now();
        uint64_t cnt, freq;
        __asm__ volatile("mrs %0, cntvct_el0" : "=r"(cnt));
        __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(freq));
        logm("first frame shown, %.3f s since the SoC reset", freq ? (double)cnt / freq : 0.0);
    }
}

/* ---------------------------------------------------------------- audio: ALSA at the card's rate, resampled from the core's */

static struct pcm *pcm;
static double core_rate = 32768, out_rate = 48000;
static int fast_forward;
static unsigned underruns;   /* audio gaps, logged with the frame times every half minute */

static int audio_open(void)
{
    struct pcm_config c = { .channels = 2, .rate = 48000, .period_size = 512, .period_count = 4, .format = PCM_FORMAT_S16_LE,
                              .start_threshold = 1024 };  /* (tinyalsa's default, a full buffer, is never reached when the panel paces) */
    struct pcm *p = pcm_open(0, 0, PCM_OUT, &c);
    if (!p || !pcm_is_ready(p)) { logm("pcm: %s", p ? pcm_get_error(p) : "open failed"); return -1; }
    out_rate = c.rate;
    __atomic_store_n(&pcm, p, __ATOMIC_RELEASE);
    return 0;
}

/* When the panel paces the game (vsync_paced), the game runs at the panel's rate, not its own (59.73 fps): the sound is resampled by the
 * same small ratio, nudged by up to half a percent (inaudible) to keep the card's buffer half full, so writing it never blocks. */
static int vsync_paced;
static double game_fps = 59.7275;
static double rate_adjust = 1;   /* logged with the stats */

static int16_t abuf[8192 * 2];
static size_t audio_batch_cb(const int16_t *data, size_t frames)
{
    if (!pcm || fast_forward) return frames;
    unsigned int avail = 0;
    struct timespec ts;
    /* (after an underrun the stream is stopped and has no position) */
    int have_pos = !pcm_get_htimestamp(pcm, &avail, &ts);
    double step = core_rate / out_rate;
    if (vsync_paced) {
        double adj = 1 / (game_fps * refresh_s);
        if (have_pos) {
            /* aim, just before each write, for room for this frame's sound plus a quarter buffer, and the rest queued: ~20 ms in hand
             * for a slow frame */
            double size = pcm_get_buffer_size(pcm), target = size * 0.75 - out_rate * refresh_s;
            double err = (size - avail - target) / (size / 2);
            if (err > 1) err = 1;
            if (err < -1) err = -1;
            adj *= 1 + 0.005 * err;
        }
        rate_adjust = adj;
        step *= adj;
    }
    static double pos;
    size_t n = 0;
    int gain = cfg.volume * cfg.volume;  /* 0..400, a rough loudness curve */
    while (pos < frames && n < 8192) {
        size_t i = (size_t)pos;
        double f = pos - i;
        size_t j = i + 1 < frames ? i + 1 : i;
        for (int ch = 0; ch < 2; ch++) {
            double v = data[i * 2 + ch] * (1 - f) + data[j * 2 + ch] * f;
            v = v * gain / 400 * (tube < 0 ? 0 : tube);
            abuf[n * 2 + ch] = (int16_t)v;
        }
        n++;
        pos += step;
    }
    pos -= frames;
    if (n) {
        /* the card's buffer ran dry since the last write: an audible gap */
        static int started;
        if (!have_pos ? started : avail >= pcm_get_buffer_size(pcm)) underruns++;
        started = 1;
        double w0 = now();
        pcm_writei(pcm, abuf, n);  /* blocks while the card's buffer is full: this paces emulation */
        audio_wait_ms += (now() - w0) * 1000;
    }
    return frames;
}

static void audio_cb(int16_t l, int16_t r)
{
    int16_t s[2] = { l, r };
    audio_batch_cb(s, 1);
}

/* the codec's own mixer: the "DAC" / "Line Out" stages are kept at 0 dB so the software volume is the only control */
static void mixer_setup(void)
{
    struct mixer *m = mixer_open(0);
    if (!m) return;
    const char *names[] = { "DAC Playback Volume", "Line Out Playback Volume", "Speaker Playback Switch", "Line Out Playback Switch", "DAC Playback Switch", NULL };
    for (int i = 0; names[i]; i++) {
        struct mixer_ctl *c = mixer_get_ctl_by_name(m, names[i]);
        if (!c) continue;
        int n = mixer_ctl_get_num_values(c);
        for (int k = 0; k < n; k++) mixer_ctl_set_value(c, k, mixer_ctl_get_range_max(c));
    }
    mixer_close(m);
}

/* ---------------------------------------------------------------- brightness */

static char bl_path[256];
/* the codec takes most of a second to power up: it is opened on this thread while the game starts (paced by the clock until then) */
static pthread_t audio_thread;
static int audio_thread_started;

static void *audio_start(void *unused)
{
    (void)unused;
    double t0 = now();
    mixer_setup();
    audio_open();
    logm("sound ready after %.0f ms", (now() - t0) * 1000);
    return NULL;
}

static int bl_max;

static void backlight_find(void)
{
    DIR *d = opendir("/sys/class/backlight");
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)))
        if (e->d_name[0] != '.') {
            char p[256];
            snprintf(p, sizeof p, "/sys/class/backlight/%s/max_brightness", e->d_name);
            FILE *f = fopen(p, "r");
            if (f) { if (fscanf(f, "%d", &bl_max) != 1) bl_max = 0; fclose(f); }
            snprintf(bl_path, sizeof bl_path, "/sys/class/backlight/%s/brightness", e->d_name);
            break;
        }
    closedir(d);
}

static void backlight_apply(void)
{
    if (!bl_path[0] || bl_max <= 0) return;
    int v = cfg.brightness < 1 ? 1 : cfg.brightness;
    int level = bl_max * v * v / 400;  /* perceptual curve */
    if (level < 1) level = 1;
    FILE *f = fopen(bl_path, "w");
    if (f) { fprintf(f, "%d\n", level); fclose(f); }
}

/* ---------------------------------------------------------------- input */

#define MAX_DEV 12
static int in_fd[MAX_DEV], in_n;
static uint32_t in_seen;   /* event nodes already open: input_open() run again picks up devices that appeared since (late probes) */
static uint8_t held[KEY_MAX + 1];

/* Hold to repeat: a press acts at once; held for 0.4 s it repeats, each repeat 15% sooner than the last, down to every 30 ms. */
static double rep_at[KEY_MAX + 1];
static int rep_n[KEY_MAX + 1];
static void rep_press(int code) { rep_at[code] = now() + 0.4; rep_n[code] = 0; }
static int rep_due(int code)
{
    if (!held[code] || !rep_at[code] || now() < rep_at[code]) return 0;
    double iv = 0.15 * pow(0.85, rep_n[code]++);
    rep_at[code] = now() + (iv < 0.03 ? 0.03 : iv);
    return 1;
}

/* volume and brightness from the buttons, shown on the volume/brightness bar; written to onecart.ini once the buttons settle */
static double levels_changed;
static void level_step(int brightness, int d)
{
    if (brightness) {
        cfg.brightness = cfg.brightness + d < 1 ? 1 : cfg.brightness + d > 20 ? 20 : cfg.brightness + d;
        backlight_apply();
    } else cfg.volume = cfg.volume + d < 0 ? 0 : cfg.volume + d > 20 ? 20 : cfg.volume + d;
    osd.kind = brightness ? OSD_BRIGHTNESS : OSD_VOLUME;
    osd.value = brightness ? cfg.brightness : cfg.volume;
    osd.until = now() + 1.2;
    levels_changed = now();
}
static int turbo_a, turbo_b;
static unsigned frame_no;

static void input_open(void)
{
    for (int i = 0; i < 32 && in_n < MAX_DEV; i++) {
        if (in_seen & (1u << i)) continue;
        char p[64];
        snprintf(p, sizeof p, "/dev/input/event%d", i);
        int fd = open(p, O_RDONLY | O_NONBLOCK);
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

static int16_t input_state_cb(unsigned port, unsigned device, unsigned index, unsigned id)
{
    if (port || device != RETRO_DEVICE_JOYPAD) return 0;
    if (held[BTN_MODE]) return 0;  /* menu chords never reach the game */
    switch (id) {
    case RETRO_DEVICE_ID_JOYPAD_A: return held[BTN_EAST] && (!turbo_a || (frame_no / 3) % 2);
    case RETRO_DEVICE_ID_JOYPAD_B: return held[BTN_SOUTH] && (!turbo_b || (frame_no / 3) % 2);
    case RETRO_DEVICE_ID_JOYPAD_X: return held[BTN_NORTH];
    case RETRO_DEVICE_ID_JOYPAD_Y: return held[BTN_WEST];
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

static void input_poll_cb(void) {}

/* ---------------------------------------------------------------- core plumbing */

static char sysdir[512];
static void core_log(enum retro_log_level level, const char *fmt, ...)
{
    if (!logfile || level < RETRO_LOG_WARN) return;
    va_list ap;
    va_start(ap, fmt);
    fprintf(logfile, "[%8.3f] core: ", now());
    vfprintf(logfile, fmt, ap);
    va_end(ap);
    fflush(logfile);
    if (getenv("ONECART_DEBUG")) fsync(fileno(logfile));
}

static bool environ_cb(unsigned cmd, void *data)
{
    switch (cmd) {
    case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT: {
        enum retro_pixel_format f = *(const enum retro_pixel_format *)data;
        if (f == RETRO_PIXEL_FORMAT_XRGB8888 || f == RETRO_PIXEL_FORMAT_RGB565 || f == RETRO_PIXEL_FORMAT_0RGB1555) { pixfmt = f; return true; }
        return false;
    }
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
    case RETRO_ENVIRONMENT_GET_VARIABLE: {
        struct retro_variable *v = data;
        /* the GBA BIOS file is optional (gba_bios.bin in the card's root); without it the core's built-in replacement runs and skips the boot logo */
        if (!strcmp(v->key, "mgba_skip_bios")) { v->value = "ON"; return true; }
        if (!strcmp(v->key, "mgba_frameskip")) { v->value = "0"; return true; }
        if (!strcmp(v->key, "mgba_idle_optimization")) { v->value = "Remove Known"; return true; }
        if (!strcmp(v->key, "mgba_color_correction")) { v->value = cfg.colors ? "Auto" : "OFF"; return true; }
        if (!strcmp(v->key, "mgba_interframe_blending")) {
            static const char *modes[] = { "OFF", "mix", "mix_smart", "lcd_ghosting" };
            v->value = modes[cfg.ghosting >= 0 && cfg.ghosting < 4 ? cfg.ghosting : 0];
            return true;
        }
        return false;
    }
    case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE:
        *(bool *)data = core_options_changed;
        core_options_changed = 0;
        return true;
    }
    return false;
}

/* ---------------------------------------------------------------- states */

static size_t state_size;

static int save_state(const char *path)
{
    size_t n = retro_serialize_size();
    void *buf = malloc(n);
    if (!buf) return -1;
    int ok = retro_serialize(buf, n) && !store(path, buf, n);
    free(buf);
    logm("state -> %s: %s", path, ok ? "ok" : "FAILED");
    return ok ? 0 : -1;
}

static int load_state(const char *path)
{
    size_t n;
    void *buf = slurp(path, &n);
    if (!buf) return -1;
    int ok = retro_unserialize(buf, n);
    free(buf);
    logm("state <- %s: %s", path, ok ? "ok" : "FAILED");
    return ok ? 0 : -1;
}


/* card writes during play: done on this thread, from copies, so the game never waits for the card (each would cost frames and audio).
 * Newer data replaces what is still waiting. writer_flush() waits until everything is on the card. */
static pthread_mutex_t wr_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wr_cond = PTHREAD_COND_INITIALIZER;
static void *wr_sram, *wr_state;
static size_t wr_sram_n, wr_state_n;
static int wr_ini, wr_busy, wr_started;

static void *writer(void *unused)
{
    (void)unused;
    pthread_mutex_lock(&wr_lock);
    for (;;) {
        while (!wr_sram && !wr_state && !wr_ini) pthread_cond_wait(&wr_cond, &wr_lock);
        void *s = wr_sram, *st = wr_state;
        size_t sn = wr_sram_n, stn = wr_state_n;
        int ini_too = wr_ini;
        wr_sram = wr_state = NULL;
        wr_ini = 0;
        wr_busy = 1;
        pthread_mutex_unlock(&wr_lock);
        if (s) { store(sav, s, sn); free(s); }
        if (st) { if (store(state, st, stn)) logm("autosave FAILED"); free(st); }
        if (ini_too) write_ini_levels();
        pthread_mutex_lock(&wr_lock);
        wr_busy = 0;
        pthread_cond_broadcast(&wr_cond);
    }
    return NULL;
}

/* hands data to the writer: sram is copied, a state buffer is taken over (freed by the writer) */
static void write_later(const void *sram, size_t sram_n, void *state_buf, size_t state_n, int ini_too)
{
    void *copy = NULL;
    if (sram && (copy = malloc(sram_n))) memcpy(copy, sram, sram_n);
    pthread_mutex_lock(&wr_lock);
    if (!wr_started) {
        pthread_t t;
        wr_started = !pthread_create(&t, NULL, writer, NULL);
        if (wr_started) pthread_detach(t);
    }
    if (copy) { free(wr_sram); wr_sram = copy; wr_sram_n = sram_n; }
    if (state_buf) { free(wr_state); wr_state = state_buf; wr_state_n = state_n; }
    if (ini_too) wr_ini = 1;
    pthread_cond_broadcast(&wr_cond);
    pthread_mutex_unlock(&wr_lock);
}

static void writer_flush(void)
{
    pthread_mutex_lock(&wr_lock);
    while (wr_started && (wr_sram || wr_state || wr_ini || wr_busy)) pthread_cond_wait(&wr_cond, &wr_lock);
    pthread_mutex_unlock(&wr_lock);
}

static void load_sram(void)
{
    size_t n = retro_get_memory_size(RETRO_MEMORY_SAVE_RAM), got;
    void *p = retro_get_memory_data(RETRO_MEMORY_SAVE_RAM);
    void *buf = slurp(sav, &got);
    if (buf && p && n) memcpy(p, buf, got < n ? got : n);
    free(buf);
}

/* rewind: a ring of snapshots taken every few frames */
static uint8_t *rw_ring;
static int rw_slots, rw_head, rw_count;

static void rewind_init(void)
{
    rw_slots = cfg.rewind_seconds * 60 / (cfg.rewind_every > 0 ? cfg.rewind_every : 6);
    if (rw_slots <= 0 || !state_size) return;
    size_t want = (size_t)rw_slots * state_size;
    if (want > 160u << 20) { rw_slots = (160u << 20) / state_size; want = (size_t)rw_slots * state_size; }
    rw_ring = malloc(want);
    if (!rw_ring) rw_slots = 0;
    logm("rewind: %d snapshots of %zu bytes", rw_slots, state_size);
}

static void rewind_push(void)
{
    if (!rw_ring) return;
    retro_serialize(rw_ring + (size_t)rw_head * state_size, state_size);
    rw_head = (rw_head + 1) % rw_slots;
    if (rw_count < rw_slots) rw_count++;
}

static int rewind_pop(void)
{
    if (!rw_ring || !rw_count) return -1;
    rw_head = (rw_head - 1 + rw_slots) % rw_slots;
    rw_count--;
    retro_unserialize(rw_ring + (size_t)rw_head * state_size, state_size);
    return 0;
}

/* ---------------------------------------------------------------- the end of a session */

static void screenshot(const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", lw, lh);
    for (int i = 0; i < lw * lh; i++) {
        uint32_t p = frame_buf[i];
        uint8_t rgb[3] = { p >> 16, p >> 8, p };
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
}

#include "hwwdt.h"

static volatile sig_atomic_t stop_requested;
/* SIGTERM: save and power off; SIGUSR1: save and start again (the maintenance shell's restart, after an update) */
static volatile sig_atomic_t restart_requested;
static void on_signal(int s) { if (s == SIGUSR1) restart_requested = 1; stop_requested = 1; }
/* SIGUSR2: open or close the menu (the maintenance shell's "menu", for checking it remotely) */
static volatile sig_atomic_t menu_signal;
static void on_menu_signal(int s) { (void)s; menu_signal = 1; }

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
    if (audio_thread_started) pthread_join(audio_thread, NULL);
    if (pcm) { pcm_close(pcm); pcm = NULL; }
    /* background writes still running would otherwise land after these, with older data */
    writer_flush();
    if (have_state) logm("state -> %s: %s", state, store(state, snap, n) ? "FAILED" : "ok");
    if (sram_snap) store(sav, sram_snap, sram_n);
    write_ini_levels();
    logm("finished after %.1f s of play; powering %s", now() - first_frame_at, how == RB_AUTOBOOT ? "back up (reboot)" : "off");
    if (logfile) fclose(logfile);
    sync();
    /* under OneCart's init, init powers off or resets once the card is unmounted */
    if (getenv("ONECART_INIT")) exit(how == RB_AUTOBOOT ? 42 : 0);
    if (getpid() == 1) { hwwdt_bite(); reboot(how); }
    exit(0);
}

/* ---------------------------------------------------------------- the menu: a tap on the menu button pauses the game under a small overlay */

#include "font.h"

static char battery_dir[300];

static void battery_find(void)
{
    DIR *d = opendir("/sys/class/power_supply");
    struct dirent *e;
    if (!d) return;
    while ((e = readdir(d))) {
        char p[300], type[32] = "";
        snprintf(p, sizeof p, "/sys/class/power_supply/%s/type", e->d_name);
        FILE *f = fopen(p, "r");
        if (!f) continue;
        if (fgets(type, sizeof type, f) && !strncmp(type, "Battery", 7))
            snprintf(battery_dir, sizeof battery_dir, "/sys/class/power_supply/%s", e->d_name);
        fclose(f);
    }
    closedir(d);
}

/* "BATTERY 85%", with ", CHARGING" or ", FULL" while plugged in */
static void battery_text(char *out, size_t n)
{
    char p[340], cap[16] = "", status[32] = "";
    if (!battery_dir[0]) battery_find();
    snprintf(p, sizeof p, "%s/capacity", battery_dir);
    FILE *f = fopen(p, "r");
    if (f) { if (!fgets(cap, sizeof cap, f)) cap[0] = 0; fclose(f); }
    snprintf(p, sizeof p, "%s/status", battery_dir);
    f = fopen(p, "r");
    if (f) { if (!fgets(status, sizeof status, f)) status[0] = 0; fclose(f); }
    cap[strcspn(cap, "\n")] = 0;
    if (!cap[0]) { snprintf(out, n, "BATTERY ?"); return; }
    snprintf(out, n, "BATTERY %s%%%s", cap, !strncmp(status, "Charging", 8) ? ", CHARGING" : !strncmp(status, "Full", 4) ? ", FULL" : "");
}

enum { M_RESUME, M_SAVE, M_LOAD, M_VOLUME, M_MUTED, M_BRIGHTNESS, M_FF, M_SCALE, M_FILTER, M_COLORS, M_GHOSTING, M_RESET, M_POWER, M_COUNT };
static const int ff_speeds[] = { 2, 3, 4, 6, 8 };
static uint32_t menu_buf[MAX_W * MAX_H];

static void menu_draw(int sel, const char *note)
{
    for (int i = 0; i < lw * lh; i++) menu_buf[i] = (frame_buf[i] >> 2) & 0x3f3f3f;
    const int x0 = 36;
    int y = 24;
    /* the game's name: the ROM's file name without its folder and extension */
    char name[64];
    const char *base = strrchr(rom, '/') ? strrchr(rom, '/') + 1 : rom;
    snprintf(name, sizeof name, "%s", base);
    char *dot = strrchr(name, '.');
    if (dot) *dot = 0;
    /* "Metroid Fusion (USA) (Virtual Console)" -> "Metroid Fusion" */
    char *tag = strstr(name, " (");
    if (!tag) tag = strstr(name, " [");
    if (tag && tag != name) *tag = 0;
    if (strlen(name) > 31) strcpy(name + 28, "...");
    draw_text(menu_buf, lw, lh, x0, y, 3, 0xffffff, name);
    y += 34;
    char info[96], bat[48];
    battery_text(bat, sizeof bat);
    int played = shown_once ? (int)(now() - first_frame_at) : 0;
    snprintf(info, sizeof info, "%s   PLAYED %d:%02d", bat, played / 60, played % 60);
    draw_text(menu_buf, lw, lh, x0, y, 2, 0xa0a0b0, info);
    y += 34;
    for (int i = 0; i < M_COUNT; i++) {
        char row[64];
        switch (i) {
        case M_RESUME: snprintf(row, sizeof row, "RESUME"); break;
        case M_SAVE: snprintf(row, sizeof row, "SAVE TO SLOT"); break;
        case M_LOAD: snprintf(row, sizeof row, "LOAD SLOT"); break;
        case M_VOLUME: snprintf(row, sizeof row, "VOLUME        < %2d >", cfg.volume); break;
        case M_MUTED: snprintf(row, sizeof row, "START MUTED   < %s >", cfg.start_muted ? "YES" : "NO"); break;
        case M_BRIGHTNESS: snprintf(row, sizeof row, "BRIGHTNESS    < %2d >", cfg.brightness); break;
        case M_FF: snprintf(row, sizeof row, "FAST-FORWARD  < %dX >", cfg.ff_speed); break;
        case M_SCALE: snprintf(row, sizeof row, "PICTURE       < %s >", cfg.scale_fill == 3 ? "CROP" : cfg.scale_fill == 2 ? "STRETCH" : cfg.scale_fill ? "FILL" : "SHARP"); break;
        case M_FILTER: snprintf(row, sizeof row, "FILTER        < %s >", cfg.screen_filter == 1 ? "SCANLINES" : cfg.screen_filter == 2 ? "LCD GRID" : "NONE"); break;
        case M_COLORS: snprintf(row, sizeof row, "COLORS        < %s >", cfg.colors ? "GBA LCD" : "NATIVE"); break;
        case M_GHOSTING: {
            static const char *names[] = { "OFF", "SIMPLE", "SMART", "LCD" };
            snprintf(row, sizeof row, "GHOSTING      < %s >", names[cfg.ghosting >= 0 && cfg.ghosting < 4 ? cfg.ghosting : 0]);
            break;
        }
        case M_RESET: snprintf(row, sizeof row, "RESET GAME"); break;
        case M_POWER: snprintf(row, sizeof row, "SAVE AND POWER OFF"); break;
        }
        if (i == sel) draw_text(menu_buf, lw, lh, x0 - 4, y, 3, 0xffd040, ">");
        draw_text(menu_buf, lw, lh, x0 + 20, y, 3, i == sel ? 0xffd040 : 0xe0e0e8, row);
        y += 27;
    }
    y += 4;
    draw_text(menu_buf, lw, lh, x0, y, 2, note && note[0] ? 0x80e080 : 0x808090,
              note && note[0] ? note : "A: CHOOSE   LEFT/RIGHT: CHANGE   B: BACK");
    blit(menu_buf);
}

/* runs until the player leaves the menu; returns 1 when they chose to power off */
static int menu(void)
{
    static int sel;   /* the row last used: the menu opens on it again */
    int confirm_reset = 0;
    char note[64] = "";
    char slot[600];
    snprintf(slot, sizeof slot, "%s.1", state);
    render_frame_buf();
    menu_draw(sel, note);
    double drawn = now();
    for (;;) {
        hwwdt_feed();
        if (stop_requested || menu_signal) { menu_signal = 0; return 0; }
        struct pollfd pf[MAX_DEV];
        for (int d = 0; d < in_n; d++) pf[d] = (struct pollfd){ in_fd[d], POLLIN, 0 };
        poll(pf, in_n, 30);
        int changed = 0, settings = 0;
        /* the buttons pressed since the last pass, then the held ones that repeat now */
        int presses[64], np = 0;
        for (int d = 0; d < in_n; d++) {
            struct input_event ev[32];
            ssize_t r;
            while ((r = read(in_fd[d], ev, sizeof ev)) > 0)
                for (size_t k = 0; k < (size_t)r / sizeof ev[0]; k++) {
                    if (ev[k].type != EV_KEY || ev[k].code > KEY_MAX) continue;
                    held[ev[k].code] = ev[k].value != 0;
                    if (ev[k].value == 1 && np < 64) { presses[np++] = ev[k].code; rep_press(ev[k].code); }
                }
        }
        static const int repeating[] = { BTN_DPAD_UP, BTN_DPAD_DOWN, BTN_DPAD_LEFT, BTN_DPAD_RIGHT, KEY_VOLUMEUP, KEY_VOLUMEDOWN };
        for (unsigned i = 0; i < sizeof repeating / sizeof repeating[0]; i++)
            if (np < 64 && rep_due(repeating[i])) presses[np++] = repeating[i];
        {
                for (int k = 0; k < np; k++) {
                    int code = presses[k];
                    changed = 1;
                    if (code != BTN_EAST || sel != M_RESET) confirm_reset = 0;
                    note[0] = 0;
                    int step = code == BTN_DPAD_RIGHT || code == KEY_VOLUMEUP ? 1 : code == BTN_DPAD_LEFT || code == KEY_VOLUMEDOWN ? -1 : 0;
                    if (code == KEY_POWER) return 1;
                    if (code == BTN_SOUTH || code == BTN_MODE) return 0;
                    if (code == BTN_DPAD_UP) sel = (sel + M_COUNT - 1) % M_COUNT;
                    if (code == BTN_DPAD_DOWN) sel = (sel + 1) % M_COUNT;
                    if (code == KEY_VOLUMEUP || code == KEY_VOLUMEDOWN) {
                        cfg.volume = cfg.volume + step < 0 ? 0 : cfg.volume + step > 20 ? 20 : cfg.volume + step;
                        settings = 1;
                    } else if (step) {
                        switch (sel) {
                        case M_VOLUME: cfg.volume = cfg.volume + step < 0 ? 0 : cfg.volume + step > 20 ? 20 : cfg.volume + step; settings = 1; break;
                        case M_BRIGHTNESS:
                            cfg.brightness = cfg.brightness + step < 1 ? 1 : cfg.brightness + step > 20 ? 20 : cfg.brightness + step;
                            backlight_apply();
                            settings = 1;
                            break;
                        case M_FF: {
                            int i = 0, n = sizeof ff_speeds / sizeof ff_speeds[0];
                            while (i < n - 1 && ff_speeds[i] < cfg.ff_speed) i++;
                            i = i + step < 0 ? 0 : i + step >= n ? n - 1 : i + step;
                            cfg.ff_speed = ff_speeds[i];
                            settings = 1;
                            break;
                        }
                        case M_MUTED: cfg.start_muted = !cfg.start_muted; settings = 1; break;
                        case M_SCALE: cfg.scale_fill = (cfg.scale_fill + step + 4) % 4; settings = 1; break;
                        case M_FILTER: cfg.screen_filter = (cfg.screen_filter + step + 3) % 3; settings = 1; break;
                        case M_COLORS: cfg.colors = !cfg.colors; core_options_changed = 1; settings = 1; break;
                        case M_GHOSTING: cfg.ghosting = (cfg.ghosting + step + 4) % 4; core_options_changed = 1; settings = 1; break;
                        }
                    }
                    if (code == BTN_EAST) {
                        switch (sel) {
                        case M_RESUME: return 0;
                        case M_SAVE:
                            if (!save_state(slot)) { osd.kind = OSD_SAVED; osd.until = now() + 1; return 0; }
                            snprintf(note, sizeof note, "COULD NOT SAVE");
                            break;
                        case M_LOAD:
                            if (access(slot, F_OK)) { snprintf(note, sizeof note, "NOTHING SAVED IN THE SLOT YET"); break; }
                            if (!load_state(slot)) { osd.kind = OSD_LOADED; osd.until = now() + 1; return 0; }
                            snprintf(note, sizeof note, "COULD NOT LOAD THE SLOT");
                            break;
                        case M_RESET:
                            if (!confirm_reset) { confirm_reset = 1; snprintf(note, sizeof note, "PRESS A AGAIN TO RESET THE GAME"); break; }
                            retro_reset();
                            logm("game reset from the menu");
                            osd.kind = OSD_RESET; osd.until = now() + 1;
                            return 0;
                        case M_POWER: return 1;
                        case M_MUTED: cfg.start_muted = !cfg.start_muted; settings = 1; break;
                        case M_SCALE: cfg.scale_fill = (cfg.scale_fill + 1) % 4; settings = 1; break;
                        case M_FILTER: cfg.screen_filter = (cfg.screen_filter + 1) % 3; settings = 1; break;
                        case M_COLORS: cfg.colors = !cfg.colors; core_options_changed = 1; settings = 1; break;
                        case M_GHOSTING: cfg.ghosting = (cfg.ghosting + 1) % 4; core_options_changed = 1; settings = 1; break;
                        }
                    }
                }
        }
        if (settings) write_later(NULL, 0, NULL, 0, 1);
        /* redrawn on input, and every few seconds for the battery and play time */
        if (changed || now() - drawn > 5) { menu_draw(sel, note); drawn = now(); }
    }
}

/* No ROM on either card: a screen that says so until the power button (or a closed lid) switches the handheld off. The USB shell runs
 * meanwhile, so a ROM can also be put on the card over USB and the handheld restarted into it. */
static void centered(int y, int k, uint32_t color, const char *s)
{
    int w = (int)strlen(s) * 6 * k - k;
    draw_text(frame_buf, lw, lh, (lw - w) / 2, y, k, color, s);
}

static void gameless_screen(void)
{
    char model[64] = "";
    char p[300], line[128];
    snprintf(p, sizeof p, "%s/model.txt", card);
    FILE *f = fopen(p, "r");
    while (f && fgets(line, sizeof line, f))
        if (sscanf(line, " model = %63[A-Za-z0-9_-]", model) == 1 || sscanf(line, "model=%63[A-Za-z0-9_-]", model) == 1) break;
    if (f) fclose(f);
    memset(frame_buf, 0, sizeof frame_buf);
    int k = (lw - 40) / (16 * 6);
    if (k > 6) k = 6;
    int y = lh / 2 - 7 * k - 20;
    centered(y, k, 0xffd040, "UTTERLY GAMELESS");
    y += 7 * k + 30;
    centered(y, 2, 0xe0e0e8, "Copy a .gba, .gb or .gbc file to the CART drive");
    centered(y + 24, 2, 0xe0e0e8, "and power on again.");
    snprintf(line, sizeof line, "%s%s   power button: off", model[0] ? "model " : "", model);
    centered(lh - 40, 2, 0x808090, line);
    blit(frame_buf);
    input_open();
    logm("no ROM: showing the gameless screen");
    for (int off = 0; !off && !stop_requested;) {
        hwwdt_feed();
        for (int d = 0; d < in_n; d++) {
            struct input_event ev[16];
            ssize_t r;
            while ((r = read(in_fd[d], ev, sizeof ev)) > 0)
                for (size_t i = 0; i < (size_t)r / sizeof ev[0]; i++)
                    if ((ev[i].type == EV_KEY && ev[i].code == KEY_POWER && ev[i].value == 1) ||
                        (ev[i].type == EV_SW && ev[i].code == SW_LID && ev[i].value == 1)) off = 1;
        }
        usleep(50000);
    }
    if (logfile) fclose(logfile);
    sync();
    exit(restart_requested ? 42 : 0);
}

/* ---------------------------------------------------------------- main loop */

int main(int argc, char **argv)
{
    double t0 = now();
    started_at = t0;
    snprintf(card, sizeof card, "%s", argc > 1 ? argv[1] : "/card");
    snprintf(gamedir, sizeof gamedir, "%s", argc > 2 ? argv[2] : card);
    snprintf(logpath, sizeof logpath, "%s/onecart.log", card);
    snprintf(ini, sizeof ini, "%s/onecart.ini", card);
    snprintf(sysdir, sizeof sysdir, "%s", card);
    logfile = fopen(logpath, "w");
    logm("onecart start (kernel up for %.3f s)", t0);
    hwwdt_open();
    hwwdt_feed();
    read_ini();
    if (cfg.start_muted) cfg.volume = 0;
    signal(SIGTERM, on_signal);
    signal(SIGUSR1, on_signal);
    signal(SIGUSR2, on_menu_signal);
    if (!getenv("ONECART_HEADLESS")) audio_thread_started = !pthread_create(&audio_thread, NULL, audio_start, NULL);
    signal(SIGINT, on_signal);
    int gameless = find_rom() != 0;
    if (gameless) logm("no ROM in %s", gamedir);
    else logm("rom %s", rom);

    backlight_find();
    backlight_apply();
    /* ONECART_HEADLESS=n: n frames without panel, sound or buttons, then the power-off path (tests on the build machine, under qemu) */
    int headless = getenv("ONECART_HEADLESS") ? atoi(getenv("ONECART_HEADLESS")) : 0;
    if (headless) { fb_w = 480; fb_h = 640; fb_stride = 480; fb_pages = 1; fb_mem = calloc(480 * 640, 4); }
    else if (fb_open()) { logm("no framebuffer"); return 1; }
    if (cfg.rotate < 0) cfg.rotate = fb_h > fb_w ? 270 : 0;
    int landscape = cfg.rotate == 90 || cfg.rotate == 270;
    lw = landscape ? fb_h : fb_w;
    lh = landscape ? fb_w : fb_h;
    if (lw > MAX_W) lw = MAX_W;
    if (lh > MAX_H) lh = MAX_H;
    if (gameless) {
        if (headless) { logm("headless: gameless screen drawn"); return 1; }
        gameless_screen();
    }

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
        if (!rom_data || !retro_load_game(&gd)) { logm("the core refused the ROM"); return 1; }
        logm("ROM read whole (the core could not map it)");
    }
    struct retro_system_av_info av;
    retro_get_system_av_info(&av);
    core_rate = av.timing.sample_rate;
    if (av.timing.fps > 1) game_fps = av.timing.fps;
    logm("core loaded: %ux%u at %.2f fps, audio %.0f Hz", av.geometry.base_width, av.geometry.base_height, av.timing.fps, core_rate);
    hwwdt_feed();
    load_sram();
    state_size = retro_serialize_size();
    input_open();
    /* Select held at power-on starts the game from its battery save, skipping the state (a way out of a state that soft-locks) */
    int skip_state = held[BTN_SELECT];
    int resumed = !skip_state && load_state(state) == 0;
    logm("%s", resumed ? "resumed" : skip_state ? "Select held: started without the state" : "fresh start");

    hwwdt_feed();

    double last_autosave = now(), last_sram = now();
    uint8_t *sram = retro_get_memory_data(RETRO_MEMORY_SAVE_RAM);
    size_t sram_n = retro_get_memory_size(RETRO_MEMORY_SAVE_RAM);
    uint8_t *sram_copy = sram_n ? malloc(sram_n) : NULL;
    if (sram_copy) memcpy(sram_copy, sram, sram_n);
    int rewinding = 0, ff_toggle = 0, power_down_pressed = 0;
    double reset_since = 0, menu_down_at = 0;
    int menu_chord = 0, open_menu = 0;

    int devices_ready = 0;
    while (!stop_requested) {
        /* sound (the codec takes a while to power up) and the rewind buffer only once the first frame is on the panel */
        if (shown_once && !devices_ready) {
            devices_ready = 1;

            rewind_init();
        }
        hwwdt_feed();
        /* input: events update the held table; chords with the menu button act here */
        for (int d = 0; d < in_n; d++) {
            struct input_event ev[32];
            ssize_t r;
            while ((r = read(in_fd[d], ev, sizeof ev)) > 0)
                for (size_t k = 0; k < (size_t)r / sizeof ev[0]; k++) {
                    /* a closed lid (RG35XX SP) saves and powers off, as the power button does */
                    if (ev[k].type == EV_SW && ev[k].code == SW_LID && ev[k].value == 1) power_down_pressed = 1;
                    if (ev[k].type != EV_KEY || ev[k].code > KEY_MAX) continue;
                    int code = ev[k].code, down = ev[k].value != 0, press = ev[k].value == 1;
                    held[code] = down;
                    if (code == KEY_POWER && press) power_down_pressed = 1;
                    /* the menu button on its own (pressed and let go with nothing else) opens the menu; with another button it is a chord */
                    if (code == BTN_MODE) {
                        if (press) { menu_down_at = now(); menu_chord = 0; }
                        else if (!down && !menu_chord && now() - menu_down_at < 0.6) open_menu = 1;
                    } else if (press && held[BTN_MODE]) menu_chord = 1;
                    if (!press) continue;
                    if (code == KEY_VOLUMEUP || code == KEY_VOLUMEDOWN) {
                        level_step(held[BTN_MODE], code == KEY_VOLUMEUP ? 1 : -1);
                        rep_press(code);
                    }
                    if (held[BTN_MODE]) {
                        switch (code) {
                        case BTN_DPAD_UP: case BTN_DPAD_DOWN:
                            level_step(1, code == BTN_DPAD_UP ? 1 : -1);
                            rep_press(code);
                            break;
                        case BTN_TR: ff_toggle = !ff_toggle; osd.kind = OSD_FF; osd.until = now() + (ff_toggle ? 1.0 : 0.3); break;
                        case BTN_EAST: turbo_a = !turbo_a; osd.kind = OSD_TURBO; osd.until = now() + 0.8; break;
                        case BTN_SOUTH: turbo_b = !turbo_b; osd.kind = OSD_TURBO; osd.until = now() + 0.8; break;
                        case BTN_SELECT: { char p[600]; snprintf(p, sizeof p, "%s.1", state); if (!save_state(p)) { osd.kind = OSD_SAVED; osd.until = now() + 1; } break; }
                        case BTN_START: { char p[600]; snprintf(p, sizeof p, "%s.1", state); if (!load_state(p)) { osd.kind = OSD_LOADED; osd.until = now() + 1; } break; }
                        }
                    }
                }
        }
        if (headless && (int)frame_no >= headless && getenv("ONECART_MENU_SHOT")) {
            render_frame_buf();
            menu_draw(M_BRIGHTNESS, "");
            memcpy(frame_buf, menu_buf, sizeof frame_buf);
            screenshot(getenv("ONECART_MENU_SHOT"));
        }
        if (power_down_pressed || (headless && (int)frame_no >= headless)) finish(RB_POWER_OFF);
        if (menu_signal) { menu_signal = 0; open_menu = 1; }
        if (open_menu) {
            open_menu = 0;
            if (menu()) finish(RB_POWER_OFF);
            ff_toggle = 0;
            present();
        }

        /* Menu+X held for a second: reset the game (the state on the card stays until the next save) */
        if (held[BTN_MODE] && held[BTN_NORTH]) {
            if (reset_since == 0) reset_since = now();
            else if (reset_since > 0 && now() - reset_since > 1.0) {
                retro_reset();
                logm("game reset");
                osd.kind = OSD_RESET; osd.until = now() + 1.0;
                reset_since = -1;
            }
        } else reset_since = 0;

        /* volume and brightness buttons held down repeat */
        if (rep_due(KEY_VOLUMEUP)) { level_step(held[BTN_MODE], 1); menu_chord = 1; }
        if (rep_due(KEY_VOLUMEDOWN)) { level_step(held[BTN_MODE], -1); menu_chord = 1; }
        if (held[BTN_MODE] && rep_due(BTN_DPAD_UP)) { level_step(1, 1); menu_chord = 1; }
        if (held[BTN_MODE] && rep_due(BTN_DPAD_DOWN)) { level_step(1, -1); menu_chord = 1; }

        /* rewind (L2 held), fast-forward (R2 held, or toggled with Menu+R1) */
        rewinding = held[BTN_TL2] && !held[BTN_MODE];
        fast_forward = (held[BTN_TR2] && !held[BTN_MODE]) || ff_toggle;
        if (rewinding) {
            if (!rewind_pop()) { osd.kind = OSD_REWIND; osd.until = now() + 0.2; }
            int saved_ff = fast_forward;
            fast_forward = 1;  /* no sound while running backwards */
            retro_run();
            fast_forward = saved_ff;
            usleep(16000);
        } else {
            int runs = fast_forward ? (cfg.ff_speed > 1 ? cfg.ff_speed : 2) : 1;
            for (int i = 0; i < runs; i++) {
                frame_no++;
                if (cfg.rewind_every > 0 && frame_no % cfg.rewind_every == 0) rewind_push();
                retro_run();
            }
            if (fast_forward) { osd.kind = OSD_FF; if (osd.until < now() + 0.1) osd.until = now() + 0.1; }
        }

        /* The panel paces the game once its refresh is measured and near the game's own rate (as RetroArch's vsync with audio rate
         * control): one frame each refresh, so none is shown twice. Otherwise the sound card paces it (writing blocks while its buffer is
         * full), and until the card is ready, the clock does. */
        int paced = 0;
        vsync_paced = !headless && !fast_forward && !rewinding && fb_pages == 3 && __atomic_load_n(&refresh_known, __ATOMIC_ACQUIRE) &&
                      fabs(1 / (refresh_s * game_fps) - 1) < 0.02;
        if (vsync_paced) paced = wait_shown();
        if (!paced && !headless && !fast_forward && (vsync_paced || !__atomic_load_n(&pcm, __ATOMIC_ACQUIRE))) {
            static double next_frame;
            double tn = now();
            if (next_frame < tn - 0.1) next_frame = tn;
            next_frame += vsync_paced ? refresh_s : 1 / game_fps;
            if (next_frame > tn) usleep((useconds_t)((next_frame - tn) * 1e6));
        }
        double t = now();
        /* loop time: one shown frame (several while fast-forwarding); the worst of each half minute is logged with the audio gaps */
        static double last_t, worst_ms, stats_at;
        if (last_t && !fast_forward && !rewinding && (t - last_t) * 1000 > worst_ms) worst_ms = (t - last_t) * 1000;
        last_t = t;
        if (!stats_at) stats_at = t;
        static unsigned frames_seen;
        frames_seen++;
        if (t - stats_at > 30) {
            double span = (t - stats_at) * 1000;
            logm("stats: %u audio gaps, slowest frame %.1f ms, %.1f fps, drawing %.1f ms a frame, waiting for sound %.0f%% of the time, "
                 "%u flips (%.1f ms each to vblank, %u frames dropped for a newer one, %u refused), %s, panel %.3f Hz, sound x%.4f", underruns, worst_ms,
                 frames_seen * 1000 / span, present_ms / frames_seen, 100 * audio_wait_ms / span, flips, flips ? flip_ms / flips : 0, flips_skipped, flips_refused,
                 vsync_paced ? "paced by the panel" : "paced by the sound", 1 / refresh_s, rate_adjust);
            underruns = 0; worst_ms = 0; stats_at = t; frames_seen = 0; present_ms = 0; audio_wait_ms = 0; flips = 0; flips_skipped = 0; flip_ms = 0; flips_refused = 0;
        }
        /* buttons whose driver came up after the game started */
        if (frame_no % 60 == 0 && in_n < MAX_DEV) input_open();
        /* battery save written when the game changed it (checked every few seconds) */
        if (sram_copy && t - last_sram > 3) {
            last_sram = t;
            if (memcmp(sram_copy, sram, sram_n)) { memcpy(sram_copy, sram, sram_n); write_later(sram, sram_n, NULL, 0, 0); logm("battery save written"); }
        }
        /* card writes during play happen in a forked copy, so the game never waits on the card (no audio hiccups) */
        if (cfg.autosave_minutes > 0 && t - last_autosave > cfg.autosave_minutes * 60) {
            last_autosave = t;
            size_t n = retro_serialize_size();
            void *buf = malloc(n);
            if (buf && retro_serialize(buf, n)) write_later(NULL, 0, buf, n, 0); else free(buf);
        }
        if (levels_changed && t - levels_changed > 2) {
            levels_changed = 0;
            write_later(NULL, 0, NULL, 0, 1);
        }
        if (cfg.debug_seconds > 0 && t - first_frame_at > cfg.debug_seconds && shown_once) {
            char p[600];
            snprintf(p, sizeof p, "%s/onecart-screen.ppm", card);
            render_frame_buf();
            screenshot(p);
            finish(RB_AUTOBOOT);
        }
    }
    finish(restart_requested ? RB_AUTOBOOT : RB_POWER_OFF);
    return 0;
}
