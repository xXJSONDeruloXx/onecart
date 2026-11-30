/* OneCart init (PID 1, in the initramfs): mounts the kernel filesystems, loads the pad driver, finds the cartridge card and runs the
 * frontend. Nothing else runs. When the frontend ends (it powers off by itself on the power button), the card is synced and the handheld
 * powers off.
 *
 * The cartridge is the first FAT partition that holds onecart.ini or a ROM in its root: on the final single-card setup that is slot 1, while
 * developing (booted from slot 2 over FEL) it is the slot-2 card. "onecart.debug" on the kernel command line reboots instead of powering off
 * when something fails (the boot ROM then starts muOS from slot 1 again), and leaves the boot log on any card it can write.
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/klog.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "hwwdt.h"

static char logbuf[16384];
static size_t loglen;
static int debug;

static void say(const char *fmt, ...)
{
    struct timespec ts;
    clock_gettime(CLOCK_BOOTTIME, &ts);
    char line[512];
    int n = snprintf(line, sizeof line, "[%5ld.%03ld] ", (long)ts.tv_sec, ts.tv_nsec / 1000000);
    va_list ap;
    va_start(ap, fmt);
    n += vsnprintf(line + n, sizeof line - n - 2, fmt, ap);
    va_end(ap);
    line[n++] = '\n';
    line[n] = 0;
    if (loglen + n < sizeof logbuf) { memcpy(logbuf + loglen, line, n); loglen += n; }
    int fd = open("/dev/kmsg", O_WRONLY);
    if (fd >= 0) { char k[600]; int m = snprintf(k, sizeof k, "onecart-init: %s", line); write(fd, k, m); close(fd); }
    if (debug) { fd = open("/dev/tty0", O_WRONLY); if (fd >= 0) { write(fd, line, n); close(fd); } }
}

/* this boot's messages and the kernel's, next to the game (or on any writable card when the game was not found) */
static void save_log(const char *dir)
{
    char path[256];
    snprintf(path, sizeof path, "%s/onecart-boot.log", dir);
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return;
    write(fd, logbuf, loglen);
    static char kbuf[1 << 18];
    int n = klogctl(3, kbuf, sizeof kbuf);
    if (n > 0) { write(fd, "\n--- kernel ---\n", 16); write(fd, kbuf, n); }
    fsync(fd);
    close(fd);
}

static void load_module(const char *path)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) { say("no %s", path); return; }
    if (syscall(SYS_finit_module, fd, "", 0) && errno != EEXIST) say("loading %s: %s", path, strerror(errno));
    else say("loaded %s", path);
    close(fd);
}

static int has_game(const char *dir)
{
    DIR *d = opendir(dir);
    if (!d) return 0;
    struct dirent *e;
    int found = 0;
    while ((e = readdir(d)) && !found) {
        const char *dot = strrchr(e->d_name, '.');
        if (!strcasecmp(e->d_name, "onecart.ini")) found = 1;
        else if (dot && (!strcasecmp(dot, ".gba") || !strcasecmp(dot, ".gb") || !strcasecmp(dot, ".gbc"))) found = 1;
    }
    closedir(d);
    return found;
}

static int try_mount(const char *dev, const char *dir)
{
    static const char *types[] = { "vfat", "exfat", "ext4", NULL };
    for (int i = 0; types[i]; i++) {
        const char *opts = !strcmp(types[i], "vfat") ? "utf8,shortname=mixed,errors=remount-ro" : "";
        if (!mount(dev, dir, types[i], MS_NOATIME | MS_NODIRATIME, opts)) return 0;
    }
    return -1;
}

/* the first partition of each card; cards are probed while init already runs, so it keeps looking for a few seconds */
static int mount_card(void)
{
    mkdir("/card", 0755);
    for (int attempt = 0; attempt < 500; attempt++) {
        for (int n = 0; n < 4; n++) {
            char dev[32];
            snprintf(dev, sizeof dev, "/dev/mmcblk%dp1", n);
            if (access(dev, F_OK)) continue;
            if (try_mount(dev, "/card")) { if (attempt % 50 == 0) say("%s: cannot mount (%s)", dev, strerror(errno)); continue; }
            if (has_game("/card")) { say("cartridge on %s", dev); return 0; }
            say("%s: no game on it", dev);
            umount("/card");
        }
        hwwdt_feed();
        usleep(20000);
    }
    return -1;
}

static void list_block(void)
{
    DIR *d = opendir("/sys/class/block");
    if (!d) return;
    struct dirent *e;
    char names[512] = "";
    while ((e = readdir(d)))
        if (e->d_name[0] != '.' && strlen(names) + strlen(e->d_name) + 2 < sizeof names) { strcat(names, e->d_name); strcat(names, " "); }
    closedir(d);
    say("block devices: %s", names);
}

static void give_up(const char *why)
{
    say("%s", why);
    list_block();
    /* leave the log on any card that takes it */
    mkdir("/any", 0755);
    for (int n = 0; n < 4; n++)
        for (int p = 1; p < 8; p++) {
            char dev[32];
            snprintf(dev, sizeof dev, "/dev/mmcblk%dp%d", n, p);
            if (access(dev, F_OK) || try_mount(dev, "/any")) continue;
            save_log("/any");
            umount("/any");
        }
    sync();
    sleep(debug ? 15 : 5);
    reboot(debug ? RB_AUTOBOOT : RB_POWER_OFF);
}

int main(void)
{
    mount("devtmpfs", "/dev", "devtmpfs", 0, NULL);
    mount("proc", "/proc", "proc", 0, NULL);
    mount("sysfs", "/sys", "sysfs", 0, NULL);
    char cmdline[1024] = "";
    int fd = open("/proc/cmdline", O_RDONLY);
    if (fd >= 0) { read(fd, cmdline, sizeof cmdline - 1); close(fd); }
    debug = strstr(cmdline, "onecart.debug") != NULL;
    hwwdt_open();
    hwwdt_arm();
    say("init up");
    /* a debug boot always comes back to muOS: a watchdog reboots after two minutes whatever else happens */
    if (debug && fork() == 0) { sleep(120); sync(); reboot(RB_AUTOBOOT); _exit(0); }
    if (mount_card()) give_up("no cartridge card found");
    save_log("/card");
    /* full speed from the start: the game is the only thing running */
    for (int c = 0; c < 4; c++) {
        char p[96];
        snprintf(p, sizeof p, "/sys/devices/system/cpu/cpu%d/cpufreq/scaling_governor", c);
        int g = open(p, O_WRONLY);
        if (g >= 0) { write(g, "performance", 11); close(g); }
    }
    hwwdt_feed();
    say("watchdog %s", hwwdt_page ? "fed directly" : "NOT reachable");
    save_log("/card");
    setenv("ONECART_INIT", "1", 1);
    if (debug) setenv("ONECART_DEBUG", "1", 1);
    pid_t pid = fork();
    if (pid == 0) {
        execl("/cart", "cart", "/card", (char *)NULL);
        _exit(127);
    }
    int status;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
        ;
    say("frontend ended (status %d)", status);
    save_log("/card");
    sync();
    umount("/card");
    sleep(debug ? 3 : 0);
    reboot(debug ? RB_AUTOBOOT : RB_POWER_OFF);
    return 0;
}
