/* The frontend's log (onecart/log.txt on the system card), shared by the game loop, the flipper and the card writer threads. */
#pragma once
#include <stdarg.h>

/* seconds since boot (CLOCK_BOOTTIME) */
double now(void);
void log_open(const char *path);
void log_close(void);
void logm(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
/* a line from the core, which brings its own newline */
void log_core(const char *fmt, va_list ap);
