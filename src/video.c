#define _GNU_SOURCE
#include "video.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include "libretro.h"
#include "cart.h"
#include "log.h"

uint32_t frame_buf[MAX_W * MAX_H];
int lw, lh;
int fb_w, fb_h, fb_pages;
struct osd osd;
double tube = 1;
double started_at;
int shown_once;
double first_frame_at;

static int fb_fd = -1;
static uint32_t *fb_mem;
static int fb_stride, fb_page;
static double present_ms;   /* time spent drawing to the panel (for the stats log) */

void osd_show(int kind, double seconds)
{
    osd.kind = kind;
    osd.until = now() + seconds;
}

/* ---------------------------------------------------------------- pages and the flipper thread */

/* Frames are never drawn onto the page the panel is showing (that tears). With three pages, one is shown, one waits for the flip and one
 * is drawn. The flip waits for the panel's vblank, so it runs on its own thread and the game loop keeps its pace from the sound.
 * Everything below up to the refresh measurement is shared with the flipper and guarded by flip_lock. */
static pthread_mutex_t flip_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t flip_cond = PTHREAD_COND_INITIALIZER;
static pthread_cond_t shown_cond = PTHREAD_COND_INITIALIZER;
static int page_shown, page_flipping = -1, page_next = -1, page_sent = -1;
static unsigned flips, flips_skipped, flips_refused;
static double flip_ms;   /* time the flips spent waiting for the panel */

/* The panel's refresh period, measured from the flips themselves: each comes back at a vblank, so the time between two is a whole number
 * of refreshes. (A second thread waiting for vblanks, or opening the display's DRM device, disturbs the flips: they share its locks.)
 * Written by the flipper, read by the game loop and the sound. */
static _Atomic double refresh_s = 1 / 60.0;
static atomic_int refresh_known;

double video_refresh_s(void) { return atomic_load_explicit(&refresh_s, memory_order_relaxed); }
int video_refresh_known(void) { return atomic_load_explicit(&refresh_known, memory_order_acquire); }

/* on the flipper thread only */
static void refresh_count(double t)
{
    static double last, span;
    static long vblanks;
    double period = video_refresh_s();
    double gap = t - last;
    last = t;
    long k = lround(gap / period);
    if (k < 1 || k > 4 || fabs(gap - k * period) > period * 0.25) return;
    span += gap;
    vblanks += k;
    /* the last few thousand refreshes count: a clock that drifts with temperature is followed */
    if (vblanks > 6000) { span /= 2; vblanks /= 2; }
    if (vblanks >= 300) {
        atomic_store_explicit(&refresh_s, span / vblanks, memory_order_relaxed);
        atomic_store_explicit(&refresh_known, 1, memory_order_release);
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
        if (!refused) refresh_count(t);
        static int first_flip;
        if (!first_flip++) logm("first flip on the panel (it waited %.0f ms)", (t - t0) * 1000);
        pthread_mutex_lock(&flip_lock);
        if (refused) flips_refused++;
        flip_ms += (t - t0) * 1000;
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
 * right after a vblank) */
int video_wait_shown(void)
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

void video_take_stats(struct video_stats *s)
{
    pthread_mutex_lock(&flip_lock);
    *s = (struct video_stats){ flips, flips_skipped, flips_refused, flip_ms, present_ms };
    flips = flips_skipped = flips_refused = 0;
    flip_ms = 0;
    pthread_mutex_unlock(&flip_lock);
    present_ms = 0;
}

int video_open(void)
{
    /* the panel's driver may still be probing when the game starts: up to three seconds */
    for (int i = 0; i < 300 && (fb_fd = open("/dev/fb0", O_RDWR | O_CLOEXEC)) < 0; i++) usleep(10000);
    if (fb_fd < 0) return -1;
    struct fb_var_screeninfo vinfo;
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
        else pthread_detach(t);
    }
    logm("fb %dx%d bpp %d stride %d pages %d", fb_w, fb_h, vinfo.bits_per_pixel, fb_stride, fb_pages);
    return 0;
}

void video_headless(int w, int h)
{
    fb_w = w;
    fb_h = h;
    fb_stride = w;
    fb_pages = 1;
    fb_mem = calloc((size_t)w * h, 4);
}

void video_layout_panel(int *rotate)
{
    if (*rotate < 0) *rotate = fb_h > fb_w ? 270 : 0;
    int landscape = *rotate == 90 || *rotate == 270;
    lw = landscape ? fb_h : fb_w;
    lh = landscape ? fb_w : fb_h;
    if (lw > MAX_W) lw = MAX_W;
    if (lh > MAX_H) lh = MAX_H;
}

/* ---------------------------------------------------------------- pixels */

static enum retro_pixel_format pixfmt = RETRO_PIXEL_FORMAT_0RGB1555;

int video_set_pixel_format(int f)
{
    if (f != RETRO_PIXEL_FORMAT_XRGB8888 && f != RETRO_PIXEL_FORMAT_RGB565 && f != RETRO_PIXEL_FORMAT_0RGB1555) return 0;
    pixfmt = f;
    return 1;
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

/* ---------------------------------------------------------------- overlays and the power-off effect */

/* The overlay's corner of the landscape picture. Over the plain picture it is drawn into osd_buf, where OSD_KEY lets the game show
 * through, and laid over the panel rows as they are written: composing the whole picture first costs a rotated full-screen copy, which
 * on a portrait panel (RG28XX) made frames late and the sound crackle while a level bar was up. */
#define OSD_X0 20
#define OSD_Y0 20
#define OSD_W 260
#define OSD_H 24
#define OSD_KEY 0xff000000u
static uint32_t osd_buf[MAX_W * MAX_H];
static int osd_on;

static void osd_draw(uint32_t *buf)
{
    if (osd.kind == OSD_NONE || now() > osd.until) { osd.kind = OSD_NONE; return; }
    int bx = OSD_X0, by = OSD_Y0;
    switch (osd.kind) {
    case OSD_VOLUME: case OSD_BRIGHTNESS: {
        uint32_t col = osd.kind == OSD_VOLUME ? 0x40a0ff : 0xffd040;
        for (int i = 0; i < 20; i++)
            for (int y = 0; y < 14; y++)
                for (int x = 0; x < 9; x++)
                    buf[(by + y) * lw + bx + i * 12 + x] = i < osd.value ? col : 0x303030;
        break;
    }
    case OSD_FF: case OSD_REWIND: {
        for (int t = 0; t < 2; t++)
            for (int y = 0; y < 24; y++) {
                int len = y < 12 ? y : 23 - y;
                for (int x = 0; x <= len; x++) {
                    int px = osd.kind == OSD_FF ? bx + t * 14 + x : bx + t * 14 + 12 - x;
                    buf[(by + y) * lw + px] = 0xffffff;
                }
            }
        break;
    }
    case OSD_SAVED: case OSD_LOADED: case OSD_RESET: {
        uint32_t col = osd.kind == OSD_SAVED ? 0x40d060 : osd.kind == OSD_LOADED ? 0x40a0ff : osd.kind == OSD_RESET ? 0xffffff : 0xff6040;
        for (int y = 0; y < 16; y++)
            for (int x = 0; x < 16; x++) buf[(by + y) * lw + bx + x] = col;
        break;
    }
    }
}

/* Between the whole picture and a dark screen the picture squeezes to a bright line, the line to a dot, the dot fades. */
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

/* ---------------------------------------------------------------- onto the panel */

/* Until the display driver has settled (its first mode set runs into the game's first frames, and a display probe held back meanwhile
 * then puts the panel on page 0), every frame goes to all three pages: whichever page the kernel shows is the game, never a black one. */
static void draw_pages(void (*draw)(uint32_t *dst, const uint32_t *src), const uint32_t *src)
{
    uint32_t *dst = draw_page();
    draw(dst, src);
    if (fb_pages == 3 && now() - started_at < 2.0)
        for (int k = 1; k < 3; k++) draw(fb_mem + (size_t)((fb_page + k) % 3) * fb_h * fb_stride, src);
    page_done();
}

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

void blit(const uint32_t *src)
{
    draw_pages(blit_to, src);
}

void present(void)
{
    osd_draw(frame_buf);
    blit(tube_compose());
}

/* the overlay into osd_buf for the direct paths; 0 when none is shown */
static int osd_prepare(void)
{
    if (osd.kind == OSD_NONE || now() > osd.until) { osd.kind = OSD_NONE; return 0; }
    for (int y = OSD_Y0; y < OSD_Y0 + OSD_H && y < lh; y++)
        for (int x = OSD_X0; x < OSD_X0 + OSD_W && x < lw; x++) osd_buf[y * lw + x] = OSD_KEY;
    osd_draw(osd_buf);
    return 1;
}

/* landscape row ly's overlay pixels into d, where landscape x lands at d[x * step] */
static inline void osd_row(uint32_t *d, int ly, int step)
{
    if (!osd_on || ly < OSD_Y0 || ly >= OSD_Y0 + OSD_H) return;
    for (int x = OSD_X0; x < OSD_X0 + OSD_W && x < lw; x++) {
        uint32_t v = osd_buf[ly * lw + x];
        if (v != OSD_KEY) d[x * step] = v;
    }
}

/* landscape column lx's overlay pixels into d, a panel row on a 270-degree panel (landscape y lands at d[y]) */
static inline void osd_col(uint32_t *d, int lx)
{
    if (!osd_on || lx < OSD_X0 || lx >= OSD_X0 + OSD_W) return;
    for (int y = OSD_Y0; y < OSD_Y0 + OSD_H && y < lh; y++) {
        uint32_t v = osd_buf[y * lw + lx];
        if (v != OSD_KEY) d[y] = v;
    }
}

/* ---------------------------------------------------------------- scaling */

/* the core's last frame at its own size, already converted: scaled onto the panel each frame, and into frame_buf when something is
 * drawn over it (the menu, the volume bar, the power-off effect) */
static uint32_t src_buf[256 * 224];
static int src_w, src_h;
static int pic_w, pic_h, pic_x, pic_y;   /* the scaled picture's size and place in the landscape screen */
static int xmap[MAX_W], ymap[MAX_H];
/* The screen filters follow mGBA's scanlines and LCD shaders (Copyright (C) 2017 Dominus Iniquitatis, MIT licence; see
 * res/shaders/scanlines.shader and lcd.shader in mGBA). Each game pixel is split into 2 rows (scanlines: the first at half brightness) or
 * into 3 x 3 (LCD grid: the first row and column at 90%). A screen pixel takes the part of its game pixel where it starts (as xmap and
 * ymap pick the game pixel), so the pattern stays even at scales that are not whole numbers. */
static uint8_t scan_row[MAX_H], lcd_col[MAX_W], lcd_row[MAX_H];

/* where screen pixel i starts in its game pixel, in parts of n */
static int part(int i, int src, int full, int n)
{
    return (int)((long)i * src % full * n / full);
}

static inline uint32_t filtered(uint32_t v, int x, int y)
{
    if (cfg.screen_filter == 1) return scan_row[y] ? (v >> 1) & 0x7f7f7f : v;
    if (cfg.screen_filter == 2 && (lcd_col[x] | lcd_row[y]))
        return ((v & 0xff00ff) * 230 >> 8 & 0xff00ff) | ((v & 0x00ff00) * 230 >> 8 & 0x00ff00);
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
    for (int x = 0; x < pic_w; x++) lcd_col[x] = part(x + cx, src_w, full_w, 3) == 0;
    for (int y = 0; y < pic_h; y++) {
        lcd_row[y] = part(y + cy, src_h, full_h, 3) == 0;
        scan_row[y] = part(y + cy, src_h, full_h, 2) == 0;
    }
}

void render_frame_buf(void)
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
    (void)unused;
    for (int lx = 0; lx < lw; lx++) {
        uint32_t *d = dst + (fb_h - 1 - lx) * fb_stride;
        int px = lx - pic_x;
        if (px < 0 || px >= pic_w) memset(d, 0, (size_t)lh * 4);
        else {
            const uint32_t *col = src_buf + xmap[px];
            for (int ly = 0; ly < pic_y; ly++) d[ly] = 0;
            for (int y = 0; y < pic_h; y++) d[pic_y + y] = filtered(col[ymap[y] * src_w], px, y);
            for (int ly = pic_y + pic_h; ly < lh; ly++) d[ly] = 0;
        }
        osd_col(d, lx);
    }
}

/* the same for a landscape panel (rotate 0): panel rows are picture rows */
static void draw_direct_landscape_to(uint32_t *dst, const uint32_t *unused)
{
    (void)unused;
    for (int ly = 0; ly < lh; ly++) {
        uint32_t *d = dst + ly * fb_stride;
        int py = ly - pic_y;
        if (py < 0 || py >= pic_h) memset(d, 0, (size_t)lw * 4);
        else {
            const uint32_t *row = src_buf + ymap[py] * src_w;
            for (int x = 0; x < pic_x; x++) d[x] = 0;
            for (int x = 0; x < pic_w; x++) d[pic_x + x] = filtered(row[xmap[x]], x, py);
            for (int x = pic_x + pic_w; x < lw; x++) d[x] = 0;
        }
        osd_row(d, ly, 1);
    }
}

void video_cb(const void *data, unsigned width, unsigned height, size_t pitch)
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
    /* the game goes straight to the panel, a level bar or mark laid over the rows it covers; the power-off effect and the other panel
     * turns are composed in frame_buf first */
    int direct = tube >= 1 && (cfg.rotate == 270 || cfg.rotate == 0);
    if (direct) {
        osd_on = osd_prepare();
        layout();
        draw_pages(cfg.rotate == 270 ? draw_direct_to : draw_direct_landscape_to, NULL);
    } else { render_frame_buf(); present(); }
    present_ms += (now() - p0) * 1000;
    if (!shown_once) {
        shown_once = 1;
        first_frame_at = now();
        uint64_t cnt = 0, freq = 0;
#ifdef __aarch64__
        __asm__ volatile("mrs %0, cntvct_el0" : "=r"(cnt));
        __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(freq));
#endif
        logm("first frame shown, %.3f s since the SoC reset", freq ? (double)cnt / freq : 0.0);
    }
}

void screenshot(const char *path)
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
