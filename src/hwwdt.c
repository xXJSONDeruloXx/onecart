#include "hwwdt.h"

#include <fcntl.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

volatile uint32_t *hwwdt_page;
long hwwdt_deadline;
static int hwwdt_dead;

static long hwwdt_uptime(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_BOOTTIME, &ts);
    return ts.tv_sec;
}

void hwwdt_open(void)
{
    int fd = open("/dev/mem", O_RDWR | O_SYNC | O_CLOEXEC);
    if (fd < 0) return;
    void *p = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, HWWDT_BASE);
    close(fd);
    if (p != MAP_FAILED) hwwdt_page = p;
    if (getenv("ONECART_DEBUG")) hwwdt_deadline = HWWDT_DEBUG_DEADLINE;
}

/* index 0xb of the sun6i interval table: 16 s */
void hwwdt_arm(void)
{
    if (!hwwdt_page) return;
    hwwdt_page[HWWDT_CFG / 4] = 1;
    hwwdt_page[HWWDT_MODE / 4] = (0xb << 4) | 1;
    hwwdt_page[HWWDT_CTRL / 4] = HWWDT_RELOAD;
}

void hwwdt_feed(void)
{
    if (!hwwdt_page || hwwdt_dead) return;
    if (hwwdt_deadline && hwwdt_uptime() > hwwdt_deadline) { hwwdt_dead = 1; return; }
    /* another process bit (shorter interval): stop feeding here too */
    if (((hwwdt_page[HWWDT_MODE / 4] >> 4) & 0xf) != 0xb) { hwwdt_dead = 1; return; }
    hwwdt_page[HWWDT_CTRL / 4] = HWWDT_RELOAD;
}

/* interrupt-only mode with a 1 s interval, then the pending bit */
int hwwdt_probe(void)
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

void hwwdt_reset_now(void)
{
    if (!hwwdt_page) return;
    hwwdt_dead = 1;
    hwwdt_page[HWWDT_CFG / 4] = 1;
    hwwdt_page[HWWDT_MODE / 4] = (0x0 << 4) | 1;
    hwwdt_page[HWWDT_CTRL / 4] = HWWDT_RELOAD;
    sleep(3);
}

/* every feeder sees the changed interval and stops */
void hwwdt_bite(void)
{
    if (!hwwdt_page) return;
    hwwdt_dead = 1;
    hwwdt_page[HWWDT_CFG / 4] = 1;
    hwwdt_page[HWWDT_MODE / 4] = (0x8 << 4) | 1;
    hwwdt_page[HWWDT_CTRL / 4] = HWWDT_RELOAD;
}
