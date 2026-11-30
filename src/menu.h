/* The menu a tap on the menu button opens over the paused game, and the screen shown when no card holds a game. */
#pragma once

/* runs until the player leaves the menu; 1 when they chose to power off */
int menu(void);
/* the menu over the current frame, written as a PPM (headless tests) */
void menu_screenshot(const char *path);
/* "Utterly Gameless" until the power button or a closed lid; does not return */
void gameless_screen(void) __attribute__((noreturn));
