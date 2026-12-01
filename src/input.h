/* Buttons: every evdev device read directly, a table of what is held, hold-to-repeat, and the game's joypad. */
#pragma once
#include <linux/input.h>
#include <stdint.h>

extern uint8_t held[KEY_MAX + 1];
extern int turbo_a, turbo_b;
extern unsigned frame_no;   /* frames run (turbo's rhythm) */

/* opens the event devices not opened yet (drivers that probe late are picked up by calling it again) */
void input_open(void);
int input_devices(void);
/* waits up to ms for any event */
void input_wait(int ms);
/* every event waiting, in order; held[] is updated before on_event sees a key */
void input_drain(void (*on_event)(const struct input_event *ev, void *ctx), void *ctx);

/* Hold to repeat: a press acts at once; held for 0.4 s it repeats, each repeat 15% sooner than the last, down to every 30 ms. */
void rep_press(int code);
int rep_due(int code);

/* volume (brightness 0) or brightness (1) one step up or down, shown on the level bar; written to settings.ini once the buttons settle */
void level_step(int brightness, int d);
/* when a level last changed, 0 once written */
extern double levels_changed;

int16_t input_state_cb(unsigned port, unsigned device, unsigned index, unsigned id);
void input_poll_cb(void);
