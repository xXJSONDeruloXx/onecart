/* The SoC watchdog, fed directly. The kernel is built without its watchdog driver, which stops the watchdog when it probes. The PC arms it
 * over FEL and U-Boot keeps it running; from then on only OneCart feeds it: init while it boots, the frontend every frame. A hang anywhere,
 * kernel included, resets the handheld; while developing that lands back in muOS on slot 1.
 *
 * Feeding alone is not enough: during reboot() and poweroff the kernel shuts devices down while user processes keep running, so a shutdown
 * that hangs would be kept alive by the frontend's frame loop. Every reboot and poweroff therefore calls hwwdt_bite() first, which shortens
 * the countdown and stops all feeding for good. A debug boot also stops feeding at a fixed deadline, whatever state it is in. */
#pragma once
#include <stdint.h>

#define HWWDT_BASE 0x03009000u    /* page holding the H616 watchdog (registers at 0x030090a0) */
#define HWWDT_CTRL 0x0b0u         /* control register: writing the reload key restarts the countdown */
#define HWWDT_CFG 0x0b4u          /* 1: whole-system reset */
#define HWWDT_MODE 0x0b8u         /* interval index << 4 | enable */
#define HWWDT_RELOAD 0x14afu      /* (0xa57 << 1) | 1 */
#define HWWDT_DEBUG_DEADLINE 150  /* seconds since boot after which a debug boot is no longer fed */

extern volatile uint32_t *hwwdt_page;
extern long hwwdt_deadline;

void hwwdt_open(void);
/* (re)starts it: whole-system reset, 16 s interval */
void hwwdt_arm(void);
void hwwdt_feed(void);
/* checks that the countdown runs, without any risk of a reset. Leaves the watchdog stopped; the caller arms it again.
 * 1: counts, 0: does not, -1: registers not reachable */
int hwwdt_probe(void);
/* resets the whole SoC now (0.5 s), without the kernel's shutdown path; returns only if the reset did not happen */
void hwwdt_reset_now(void);
/* from now on nobody feeds it: the handheld resets 10 s from now unless the kernel finishes the reboot or poweroff first */
void hwwdt_bite(void);
