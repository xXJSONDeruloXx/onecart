/* The boot picture: a small cartridge in the middle of the screen, drawn by init the moment the kernel hands over, until the game opens. */
#pragma once
#include <stdint.h>

static const char *const cart_art[] = {
    "..BBBBBBBBBBBBBBBBBB....",
    ".BHHHHHHHHHHHHHHHHHHB...",
    ".BHBBBBBBBBBBBBBBBBHBB..",
    ".BHBLLLLLLLLLLLLLLBHBB..",
    ".BHBLAAAAAAAAAAAALBHBB..",
    ".BHBLAAAAAAAAAAAALBHBB..",
    ".BHBLAAAAAAAAAAAALBHBB..",
    ".BHBLLLLLLLLLLLLLLBHBB..",
    ".BHBLLWWWWWWWWLLLLBHBB..",
    ".BHBLLLLLLLLLLLLLLBHBB..",
    ".BHBBBBBBBBBBBBBBBBHBB..",
    ".BHHHHHHHHHHHHHHHHHHBB..",
    ".BDDDDDDDDDDDDDDDDDDBB..",
    ".BDGDGDGDGDGDGDGDGDDB...",
    ".BDGDGDGDGDGDGDGDGDDB...",
    "..BBBBBBBBBBBBBBBBBB....",
};

static uint32_t cart_color(char c)
{
    switch (c) {
    case 'B': return 0x2a2a38;
    case 'H': return 0x8a8aa0;
    case 'D': return 0x55556a;
    case 'L': return 0xd8d8e8;
    case 'A': return 0x6040c0;
    case 'W': return 0x9090a8;
    case 'G': return 0xd8b040;
    }
    return 0;
}

/* landscape (lx, ly) -> the panel's memory, for the panel rotations OneCart supports */
static inline void art_plot(uint32_t *fb, int fb_w, int fb_h, int stride, int rotate, int lx, int ly, uint32_t c)
{
    switch (rotate) {
    case 90: fb[lx * stride + (fb_w - 1 - ly)] = c; break;
    case 270: fb[(fb_h - 1 - lx) * stride + ly] = c; break;
    case 180: fb[(fb_h - 1 - ly) * stride + (fb_w - 1 - lx)] = c; break;
    default: fb[ly * stride + lx] = c;
    }
}

static void draw_cartridge(uint32_t *fb, int fb_w, int fb_h, int stride, int rotate)
{
    int landscape = rotate == 90 || rotate == 270;
    int lw = landscape ? fb_h : fb_w, lh = landscape ? fb_w : fb_h;
    const int rows = sizeof cart_art / sizeof cart_art[0], cols = 24, k = 5;
    int ox = (lw - cols * k) / 2, oy = (lh - rows * k) / 2;
    for (int r = 0; r < rows; r++)
        for (int c = 0; c < cols; c++) {
            char ch = cart_art[r][c];
            if (ch == '.') continue;
            for (int y = 0; y < k; y++)
                for (int x = 0; x < k; x++) art_plot(fb, fb_w, fb_h, stride, rotate, ox + c * k + x, oy + r * k + y, cart_color(ch));
        }
}
