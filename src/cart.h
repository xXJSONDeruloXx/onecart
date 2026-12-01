/* The frontend's shared state: settings, the game's files and the requests that end or interrupt a session. */
#pragma once
#include <signal.h>

#include "settings.h"

extern struct settings cfg;
extern volatile int core_options_changed;   /* colours or ghosting changed in the menu: the core reads its options again */

extern char card[256], gamedir[256];        /* the system card (settings, log) and the folder holding the game */
extern char ini[512];                       /* onecart/settings.ini on the system card */
extern char rom[512], sav[512], state[512];
extern char sysdir[512];                    /* onecart/ on the system card: settings, logs, play time, guide places */

/* the build's version (tools/build.sh: the release tag, or git describe) */
#ifndef ONECART_VERSION
#define ONECART_VERSION "dev"
#endif

/* the game's play time over every session, kept in onecart/playtime.txt */
long played_total(void);
void playtime_save(void);

/* SIGTERM: save and power off; SIGUSR1: save and start again (the maintenance shell's restart, after an update) */
extern volatile sig_atomic_t stop_requested, restart_requested;
/* SIGUSR2: open or close the menu (the maintenance shell's "menu", for checking it remotely) */
extern volatile sig_atomic_t menu_signal;
