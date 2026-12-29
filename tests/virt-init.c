/* QEMU virt has no H700 SD controller. Present its second flash bank to
 * OneCart's fallback card scan, then run the firmware's real PID 1. */
#include <sys/mount.h>
#include <unistd.h>

int main(void)
{
    if (mount("devtmpfs", "/dev", "devtmpfs", 0, NULL)) return 1;
    /* The H700 watchdog address falls inside QEMU's first flash bank. */
    unlink("/dev/mem");
#ifdef LAB_VIRTIO
    if (symlink("/dev/vda", "/dev/mmcblk0p1")) return 1;
#else
    if (symlink("/dev/mtdblock0", "/dev/mmcblk0p1")) return 1;
#endif
    execl("/init", "init", (char *)NULL);
    return 1;
}
