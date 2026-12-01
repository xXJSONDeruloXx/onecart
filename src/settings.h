/* Settings, from onecart/settings.ini on the system card. Values out of range are brought into it when read, so a hand-edited file cannot make
 * the frontend misbehave. */
#pragma once

struct settings {
    int rotate;            /* how the framebuffer is turned relative to the landscape picture: 0, 90, 180, 270; -1 ("auto"): 270 on a
                            * portrait panel (RG28XX), else 0 */
    int scale_fill;        /* 0: largest whole-number scale (sharp); 1: as large as the panel allows keeping the aspect; 2: the whole panel;
                            * 3: crop (keeping the aspect, as large as covers the panel, the edges cut off) */
    int volume;            /* 0..20 */
    int brightness;        /* 1..20 */
    int ff_speed;          /* frames per shown frame while fast-forwarding */
    int rewind_seconds;    /* how far back rewind reaches */
    int rewind_every;      /* frames between rewind snapshots; 0: no rewind */
    int autosave_minutes;  /* resume state written this often as well (crash safety); 0 = only at power off */
    int debug_seconds;     /* > 0: run this long, write a screenshot and the log, save, reboot (for testing without hands) */
    int screen_filter;     /* 0: none; 1: scanlines; 2: LCD grid (after mGBA's shaders, see video.c) */
    int colors;            /* 0: as the game draws them; 1: the GBA LCD's colours (the core's colour correction) */
    int ghosting;          /* the core's interframe blending: 0 off, 1 simple, 2 smart, 3 LCD ghosting */
    int start_muted;       /* 1: every power-on starts at volume 0 (somewhere quiet), raised with the volume buttons */
    int usb_shell;         /* the maintenance shell on the USB serial console (init): 0 off, 1 on */
    int menu_page;         /* the menu's page last shown: 0 the guide, 1 the menu, 2 the controls */
    int menu_row;          /* the menu's row last chosen */
};

#define SETTINGS_DEFAULTS { .rotate = -1, .scale_fill = 1, .volume = 14, .brightness = 14, .ff_speed = 4, .rewind_seconds = 30, \
                            .rewind_every = 6, .autosave_minutes = 5, .usb_shell = 1, .menu_page = 1 }

/* reads path over the values already in s (missing keys keep them), then clamps */
void settings_read(const char *path, struct settings *s);
void settings_clamp(struct settings *s);
/* the settings the player changes on the handheld, rewritten in place in path (comments and other lines stay); 0, or -1 with errno */
int settings_write(const char *path, const struct settings *s);
