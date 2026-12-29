#pragma once
#include <sys/swap.h>
#include <stdint.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>

static int swap_ram(void)
{
    /* A fresh 512 MiB virtual swap area on the kernel's RAM-only device. */
    int cfg = open("/sys/block/zram0/disksize", O_WRONLY);
    if (cfg < 0)
        return -1;
    int ok = write(cfg, "536870912", 9) == 9;
    close(cfg);
    if (!ok || sysconf(_SC_PAGESIZE) != 4096)
        return -1;
    int fd = open("/dev/zram0", O_WRONLY);
    if (fd < 0)
        return -1;
    uint32_t header[1024] = {0};
    header[256] = 1;
    header[257] = 131071;
    memcpy((char *)header + 4086, "SWAPSPACE2", 10);
    ok = write(fd, header, sizeof header) == sizeof header;
    close(fd);
    return ok ? swapon("/dev/zram0", 0) : -1;
}
