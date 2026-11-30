/* The handheld's backlight and battery, from sysfs. */
#pragma once
#include <stddef.h>

void backlight_find(void);
/* cfg.brightness onto the panel's backlight */
void backlight_apply(void);
/* "BATTERY 85%", with ", CHARGING" or ", FULL" while plugged in */
void battery_text(char *out, size_t n);
