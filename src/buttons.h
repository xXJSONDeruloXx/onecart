/* The handheld's buttons by their printed names, and the pipe the maintenance shell's "press" writes input events into (the frontend
 * reads it like one more input device, so pressed buttons take the same way as the handheld's own). */
#pragma once
#include <linux/input.h>

/* The H700 gamepad driver reports the X button (top) as BTN_WEST and Y (left) as BTN_NORTH, whatever their names say. */
#define PAD_X BTN_WEST
#define PAD_Y BTN_NORTH

#define BUTTONS_FIFO "/buttons.fifo"
