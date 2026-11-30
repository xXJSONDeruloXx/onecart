/* Video: the framebuffer, turned and scaled in software, triple-buffered with a flipper thread that the panel paces. */
#pragma once
#include <stddef.h>
#include <stdint.h>

/* the largest landscape picture: the RG CubeXX's 720x720 panel */
#define MAX_W 720
#define MAX_H 720

extern uint32_t frame_buf[MAX_W * MAX_H];   /* the landscape picture, before it is turned onto the panel */
extern int lw, lh;                          /* landscape size: the panel's long side across */
extern int fb_w, fb_h, fb_pages;

/* overlay drawn over the picture: a level bar (volume, brightness) or a mark (fast-forward, rewind, saved) */
enum { OSD_NONE, OSD_VOLUME, OSD_BRIGHTNESS, OSD_FF, OSD_REWIND, OSD_SAVED, OSD_LOADED, OSD_TURBO, OSD_RESET };
struct osd { int kind; int value; double until; };
extern struct osd osd;
void osd_show(int kind, double seconds);

/* picture tube switching off at power-off: 1 is the whole picture, 0 a dark screen */
extern double tube;

extern double started_at;       /* when the frontend started */
extern int shown_once;          /* the first frame is on the panel */
extern double first_frame_at;

int video_open(void);
/* a framebuffer in memory instead of the panel (headless tests) */
void video_headless(int w, int h);
/* sets rotate's "auto" and the landscape size from the panel */
void video_layout_panel(int *rotate);
/* the core's pixel format; 0 when it is not one the frontend draws */
int video_set_pixel_format(int retro_pixel_format);

/* the panel's refresh period in seconds, measured from the flips; known once enough flips were seen */
double video_refresh_s(void);
int video_refresh_known(void);
/* back once the last frame sent is on the panel; 0 when nothing paced it */
int video_wait_shown(void);

void video_cb(const void *data, unsigned width, unsigned height, size_t pitch);
/* the core's last frame, scaled into frame_buf */
void render_frame_buf(void);
/* frame_buf with the overlay and the power-off effect onto the panel */
void present(void);
/* a landscape picture onto the panel */
void blit(const uint32_t *src);
/* frame_buf as a PPM */
void screenshot(const char *path);

struct video_stats { unsigned flips, skipped, refused; double flip_ms, present_ms; };
/* the counters since the last call, which resets them */
void video_take_stats(struct video_stats *s);
