/* The SoC watchdog, fed directly. U-Boot starts it (16 s); the kernel's own driver is kept from loading (initcall_blacklist on the command line)
 * because it stops the watchdog when it probes. From then on only OneCart feeds it: init while it boots, the frontend every frame. A hang anywhere,
 * kernel included, resets the handheld; while developing that lands back in muOS on slot 1. */
#pragma once
#include <fcntl.h>
#include <stdint.h>
#include <sys/mman.h>
#include <unistd.h>

#define HWWDT_BASE 0x03009000u    /* page holding the H616 watchdog (registers at 0x030090a0) */
#define HWWDT_CTRL 0x0b0u         /* control register: writing the reload key restarts the countdown */
#define HWWDT_RELOAD 0x14afu      /* (0xa57 << 1) | 1 */

static volatile uint32_t *hwwdt_page;

static inline void hwwdt_open(void)
{
    int fd = open("/dev/mem", O_RDWR | O_SYNC | O_CLOEXEC);
    if (fd < 0) return;
    void *p = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, HWWDT_BASE);
    close(fd);
    if (p != MAP_FAILED) hwwdt_page = p;
}

/* starts it from userspace as well (in case U-Boot did not): whole-system reset, 16 s interval (index 0xb of the sun6i table) */
static inline void hwwdt_arm(void)
{
    if (!hwwdt_page) return;
    hwwdt_page[0x0b4 / 4] = 1;
    hwwdt_page[0x0b8 / 4] = (0xb << 4) | 1;
    hwwdt_page[HWWDT_CTRL / 4] = HWWDT_RELOAD;
}

static inline void hwwdt_feed(void)
{
    if (hwwdt_page) hwwdt_page[HWWDT_CTRL / 4] = HWWDT_RELOAD;
}
