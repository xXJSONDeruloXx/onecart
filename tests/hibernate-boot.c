/* RG28XX kexec trial only. Copy the experiment into RAM so no files are
 * open on the FAT card during snapshot or restore. Never replace /init on SD. */
#include <fcntl.h>
#include <stdio.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <unistd.h>
#include "hwwdt.h"

static int copy(const char *name)
{
    char path[128];
    snprintf(path, sizeof path, "/card/oclab/%s", name);
    int in = open(path, O_RDONLY);
    int out = open(name, O_WRONLY | O_CREAT | O_EXCL, 0755);
    if (in < 0 || out < 0) return -1;
    char buf[65536];
    ssize_t n;
    while ((n = read(in, buf, sizeof buf)) > 0)
        if (write(out, buf, n) != n) return -1;
    close(in);
    close(out);
    return n < 0 ? -1 : 0;
}

int main(void)
{
    mount("devtmpfs", "/dev", "devtmpfs", 0, NULL);
    mount("sysfs", "/sys", "sysfs", 0, NULL);
    mount("proc", "/proc", "proc", 0, NULL);
    hwwdt_open();
    hwwdt_arm();
    mkdir("/tmp", 0755);
    for (int i = 0; i < 300; ++i) {
        if (!mount("/dev/mmcblk0p1", "/card", "vfat", MS_RDONLY, NULL)) {
            int ok = !copy("run") && !copy("game") && !copy("observe.so");
            if (!umount("/card") && ok) execl("/run", "run", (char *)NULL);
            break;
        }
        usleep(10000);
    }
    hwwdt_reset_now();
    for (;;) pause();
}
