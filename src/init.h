/* What init (init.c) shares with its maintenance shell (maintenance.c). */
#pragma once
#include <stddef.h>
#include <sys/types.h>

#define SLOT1 "4020000.mmc"
#define SLOT2 "4022000.mmc"

extern pid_t cart_pid;   /* the frontend, for the shell's restart and menu */

void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
/* this boot's messages so far */
const char *boot_log(size_t *len);
int try_mount(const char *dev, const char *dir);
/* the first partition of the card in an SD slot (its controller's name in sysfs), once the card is up */
int slot_dev(const char *host, char *dev, size_t n);

/* the command line on the USB serial console; never returns */
void shell(void) __attribute__((noreturn));
