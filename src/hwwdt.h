/* The SoC watchdog, fed directly. The kernel is built without its watchdog driver, which stops the watchdog when it probes. The PC arms it
 * over FEL and U-Boot keeps it running; from then on only OneCart feeds it: init while it boots, the frontend every frame. A hang anywhere,
 * kernel included, resets the handheld; while developing that lands back in muOS on slot 1.
 *
 * Feeding alone is not enough: during reboot() and poweroff the kernel shuts devices down while user processes keep running, so a shutdown
 * that hangs would be kept alive by the frontend's frame loop. Every reboot and poweroff therefore calls hwwdt_bite() first, which shortens
 * the countdown and stops all feeding for good. A debug boot also stops feeding at a fixed deadline, whatever state it is in. */
#pragma once
#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#define HWWDT_BASE 0x03009000u    /* page holding the H616 watchdog (registers at 0x030090a0) */
#define HWWDT_CTRL 0x0b0u         /* control register: writing the reload key restarts the countdown */
#define HWWDT_CFG 0x0b4u          /* 1: whole-system reset */
#define HWWDT_MODE 0x0b8u         /* interval index << 4 | enable */
#define HWWDT_RELOAD 0x14afu      /* (0xa57 << 1) | 1 */
#define HWWDT_DEBUG_DEADLINE 150  /* seconds since boot after which a debug boot is no longer fed */

static volatile uint32_t *hwwdt_page;
static int hwwdt_dead;
static long hwwdt_deadline;

static inline long hwwdt_uptime(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_BOOTTIME, &ts);
    return ts.tv_sec;
}

static inline void hwwdt_open(void)
{
    int fd = open("/dev/mem", O_RDWR | O_SYNC | O_CLOEXEC);
    if (fd < 0) return;
    void *p = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, HWWDT_BASE);
    close(fd);
    if (p != MAP_FAILED) hwwdt_page = p;
    if (getenv("ONECART_DEBUG")) hwwdt_deadline = HWWDT_DEBUG_DEADLINE;
}

/* (re)starts it: whole-system reset, 16 s interval (index 0xb of the sun6i table) */
static inline void hwwdt_arm(void)
{
    if (!hwwdt_page) return;
    hwwdt_page[HWWDT_CFG / 4] = 1;
    hwwdt_page[HWWDT_MODE / 4] = (0xb << 4) | 1;
    hwwdt_page[HWWDT_CTRL / 4] = HWWDT_RELOAD;
}

static inline void hwwdt_feed(void)
{
    if (!hwwdt_page || hwwdt_dead) return;
    if (hwwdt_deadline && hwwdt_uptime() > hwwdt_deadline) { hwwdt_dead = 1; return; }
    /* another process bit (shorter interval): stop feeding here too */
    if (((hwwdt_page[HWWDT_MODE / 4] >> 4) & 0xf) != 0xb) { hwwdt_dead = 1; return; }
    hwwdt_page[HWWDT_CTRL / 4] = HWWDT_RELOAD;
}

/* checks that the countdown runs, without any risk of a reset: interrupt-only mode with a 1 s interval, then the pending bit. Leaves the
 * watchdog stopped; the caller arms it again. 1: counts, 0: does not, -1: registers not reachable */
static inline int hwwdt_probe(void)
{
    if (!hwwdt_page) return -1;
    hwwdt_page[0x0a4 / 4] = 1;
    hwwdt_page[HWWDT_CFG / 4] = 2;
    hwwdt_page[HWWDT_MODE / 4] = (0x1 << 4) | 1;
    hwwdt_page[HWWDT_CTRL / 4] = HWWDT_RELOAD;
    usleep(1300000);
    int fired = hwwdt_page[0x0a4 / 4] & 1;
    hwwdt_page[HWWDT_MODE / 4] = 0;
    hwwdt_page[0x0a4 / 4] = 1;
    hwwdt_page[HWWDT_CFG / 4] = 1;
    return fired;
}

/* resets the whole SoC now (0.5 s), without the kernel's shutdown path; returns only if the reset did not happen */
static inline void hwwdt_reset_now(void)
{
    if (!hwwdt_page) return;
    hwwdt_dead = 1;
    hwwdt_page[HWWDT_CFG / 4] = 1;
    hwwdt_page[HWWDT_MODE / 4] = (0x0 << 4) | 1;
    hwwdt_page[HWWDT_CTRL / 4] = HWWDT_RELOAD;
    sleep(3);
}

/* from now on nobody feeds it (every feeder sees the changed interval): the handheld resets 10 s from now unless the kernel finishes the
 * reboot or poweroff first */
static inline void hwwdt_bite(void)
{
    if (!hwwdt_page) return;
    hwwdt_dead = 1;
    hwwdt_page[HWWDT_CFG / 4] = 1;
    hwwdt_page[HWWDT_MODE / 4] = (0x8 << 4) | 1;
    hwwdt_page[HWWDT_CTRL / 4] = HWWDT_RELOAD;
}
