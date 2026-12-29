#pragma once
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <linux/fs.h>
#include <unistd.h>
#include "init.h"

#define DISC_FILE "/disc/onecart-b3/game.iso"
/* Only the data partition on the test card. Never guess a partition from
 * the order in which the controllers probed. */
static int data_card(int writable)
{
    for (int i = 0; i < 4; i++) {
        char path[96], link[256] = {0}, info[512] = {0};
        snprintf(path, sizeof path, "/sys/class/block/mmcblk%d", i);
        if (readlink(path, link, sizeof link - 1) < 0 || !strstr(link, SLOT2))
            continue;
        snprintf(path, sizeof path, "/sys/class/block/mmcblk%dp3/uevent", i);
        int fd = open(path, O_RDONLY);
        if (fd < 0)
            continue;
        ssize_t n = read(fd, info, sizeof info - 1);
        close(fd);
        if (n <= 0 || !strstr(info, "PARTUUID=53544d52-03\n"))
            continue;
        snprintf(path, sizeof path, "/dev/mmcblk%dp3", i);
        fd = open(path, O_RDONLY);
        if (fd < 0)
            continue;
        uint64_t size = 0;
        unsigned char sb[1024];
        int ok =
            !ioctl(fd, BLKGETSIZE64, &size) && size == 23527424ULL * 512 && pread(fd, sb, sizeof sb, 1024) == sizeof sb;
        close(fd);
        if (!ok)
            continue;
        const char *type = NULL;
        if (sb[56] == 0x53 && sb[57] == 0xef)
            type = "ext4";
        printf("slot2 %s: %s magic=%02x%02x %02x%02x\n", path, type ? type : "unknown", sb[0], sb[1], sb[56], sb[57]);
        if (!type)
            return -1;
        unsigned long flags = MS_NOEXEC | MS_NOSUID | MS_NODEV | MS_NOATIME;
        if (!writable)
            flags |= MS_RDONLY;
        if (!mount(path, "/disc", type, flags, NULL))
            return 0;
        perror("mount slot 2");
    }
    return -1;
}
