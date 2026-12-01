/* OneCart init (PID 1, in the initramfs): mounts the kernel filesystems, finds the cartridge card and runs the
 * frontend. Nothing else runs. When the frontend ends (it powers off by itself on the power button), the card is synced and the handheld
 * powers off.
 *
 * The cartridge is the first FAT partition that holds a onecart/ folder or a ROM in its root: on the final single-card setup that is slot 1, while
 * developing (booted from slot 2 over FEL) it is the slot-2 card. "onecart.debug" on the kernel command line reboots instead of powering off
 * when something fails (the boot ROM then starts muOS from slot 1 again), and leaves the boot log on any card it can write.
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/reboot.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/klog.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "hwwdt.h"
#include "init.h"
#include "settings.h"

static char logbuf[16384];
static size_t loglen;
static int debug;
static int watchdog_ok;
pid_t cart_pid;

void say(const char *fmt, ...)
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

const char *boot_log(size_t *len)
{
    *len = loglen;
    return logbuf;
}

/* this boot's messages and the kernel's, in the card's onecart/ folder (or on any writable card when the game was not found) */
static void save_log(const char *dir)
{
    char path[256];
    snprintf(path, sizeof path, "%s/onecart", dir);
    mkdir(path, 0755);
    snprintf(path, sizeof path, "%s/onecart/boot-log.txt", dir);
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return;
    write(fd, logbuf, loglen);
    static char kbuf[1 << 18];
    int n = klogctl(3, kbuf, sizeof kbuf);
    if (n > 0) { write(fd, "\n--- kernel ---\n", 16); write(fd, kbuf, n); }
    fsync(fd);
    close(fd);
}

static int has_game(const char *dir, int rom_only)
{
    DIR *d = opendir(dir);
    if (!d) return 0;
    struct dirent *e;
    int found = 0;
    while ((e = readdir(d)) && !found) {
        const char *dot = strrchr(e->d_name, '.');
        if (!rom_only && !strcasecmp(e->d_name, "onecart")) found = 1;
        else if (dot && (!strcasecmp(dot, ".gba") || !strcasecmp(dot, ".gb") || !strcasecmp(dot, ".gbc"))) found = 1;
    }
    closedir(d);
    return found;
}

int try_mount(const char *dev, const char *dir)
{
    static const char *types[] = { "vfat", "exfat", "ext4", NULL };
    for (int i = 0; types[i]; i++) {
        const char *opts = !strcmp(types[i], "vfat") ? "utf8,shortname=mixed,errors=remount-ro" : "";
        if (!mount(dev, dir, types[i], MS_NOATIME | MS_NODIRATIME, opts)) return 0;
    }
    return -1;
}

int slot_dev(const char *host, char *dev, size_t n)
{
    for (int i = 0; i < 4; i++) {
        char p[48], link[256];
        snprintf(p, sizeof p, "/sys/class/block/mmcblk%d", i);
        ssize_t l = readlink(p, link, sizeof link - 1);
        if (l <= 0) continue;
        link[l] = 0;
        if (!strstr(link, host)) continue;
        snprintf(dev, n, "/dev/mmcblk%dp1", i);
        return access(dev, F_OK) ? -1 : 0;
    }
    return -1;
}

static uint32_t be32(const unsigned char *b) { return (uint32_t)b[0] << 24 | b[1] << 16 | b[2] << 8 | b[3]; }

/* slot 2's card-detect switch, read from the pin controller: 1 a card, 0 empty, -1 not known. An empty slot must not delay the boot, and
 * the kernel only reports a card once it is up, so the switch itself tells "empty" from "not ready yet". The pin comes from the device
 * tree; its level means something only once the SD driver has made it an input (function 0) or interrupt (6), not in the reset state. */
#define PIO_BASE 0x0300B000
static int slot2_card(void)
{
    static int bank = -2, pin, active_low;
    if (bank == -2) {
        bank = -1;
        unsigned char c[16];
        FILE *f = fopen("/proc/device-tree/soc/mmc@4022000/cd-gpios", "rb");
        if (f) {
            if (fread(c, 1, sizeof c, f) == sizeof c) { bank = be32(c + 4); pin = be32(c + 8); active_low = be32(c + 12) & 1; }
            fclose(f);
        }
    }
    if (bank < 0 || bank > 10 || pin < 0 || pin > 31) return -1;
    int mem = open("/dev/mem", O_RDONLY | O_SYNC);
    if (mem < 0) return -1;
    volatile uint32_t *pio = mmap(NULL, 4096, PROT_READ, MAP_SHARED, mem, PIO_BASE);
    close(mem);
    if (pio == MAP_FAILED) return -1;
    uint32_t func = pio[(bank * 0x24 + pin / 8 * 4) / 4] >> (pin % 8 * 4) & 0xF;
    int level = pio[(bank * 0x24 + 0x10) / 4] >> pin & 1;
    munmap((void *)pio, 4096);
    if (func != 0 && func != 6) return -1;
    return level != active_low;
}

/* the game runs from here: slot 2's card when it holds a game, otherwise the system card in slot 1 */
static char game_dir[16] = "/card";
static char card_dev[32], slot2_dev[32];   /* the partitions mounted at /card and /slot2 */

/* slot 1 holds the system (kernel, settings, log) and its own game; a game on a card in slot 2 takes its place */
static int mount_slots(void)
{
    mkdir("/card", 0755);
    mkdir("/slot2", 0755);
    int sys = 0, slot2 = 0, waited = 0, cd = -1;
    char dev[32];
    for (int t = 0; t < 500 && !(sys && slot2); t++) {
        if (!sys && !slot_dev(SLOT1, dev, sizeof dev)) {
            if (try_mount(dev, "/card")) { if (t % 50 == 0) say("%s: cannot mount (%s)", dev, strerror(errno)); }
            else if (has_game("/card", 0)) { say("system card in slot 1 (%s)", dev); snprintf(card_dev, sizeof card_dev, "%s", dev); sys = 1; }
            else { say("%s: no game on it", dev); umount("/card"); }
        }
        if (!slot2) {
            cd = slot2_card();
            if (cd == 0) { slot2 = 1; say("slot 2 empty"); }
            else if (!slot_dev(SLOT2, dev, sizeof dev) && !try_mount(dev, "/slot2")) {
                slot2 = 1;
                if (has_game("/slot2", 1)) { strcpy(game_dir, "/slot2"); snprintf(slot2_dev, sizeof slot2_dev, "%s", dev); say("cartridge in slot 2 (%s)", dev); }
                else { say("slot 2 (%s): no game on it", dev); umount("/slot2"); }
            /* a card that never comes up gets three seconds; without a switch reading, a short look */
            } else if (sys && ++waited > (cd > 0 ? 150 : 25)) {
                slot2 = 1;
                say(cd > 0 ? "slot 2: the card did not come up" : "slot 2: no card-detect reading");
            }
        }
        if (sys && slot2) break;
        hwwdt_feed();
        usleep(20000);
    }
    if (sys) return 0;
    umount("/slot2");
    strcpy(game_dir, "/card");
    return -1;
}

/* any card with a game, wherever it sits (a board whose slots are not where mount_slots looks) */
static int mount_card(void)
{
    mkdir("/card", 0755);
    for (int attempt = 0; attempt < 100; attempt++) {
        for (int n = 0; n < 4; n++) {
            char dev[32];
            snprintf(dev, sizeof dev, "/dev/mmcblk%dp1", n);
            if (access(dev, F_OK)) continue;
            if (try_mount(dev, "/card")) { if (attempt % 50 == 0) say("%s: cannot mount (%s)", dev, strerror(errno)); continue; }
            if (has_game("/card", 0)) { say("cartridge on %s", dev); snprintf(card_dev, sizeof card_dev, "%s", dev); return 0; }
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

/* the processes that still have a file under dir open or mapped, as "pid:comm path" lines */
static void list_holders(const char *dir, char *buf, size_t n)
{
    buf[0] = 0;
    DIR *d = opendir("/proc");
    if (!d) return;
    struct dirent *e;
    size_t dl = strlen(dir);
    while ((e = readdir(d))) {
        if (e->d_name[0] < '1' || e->d_name[0] > '9') continue;
        char p[300], link[300], comm[32] = "?";
        snprintf(p, sizeof p, "/proc/%s/comm", e->d_name);
        FILE *c = fopen(p, "r");
        if (c) { if (fgets(comm, sizeof comm, c)) comm[strcspn(comm, "\n")] = 0; fclose(c); }
        snprintf(p, sizeof p, "/proc/%s/cwd", e->d_name);
        ssize_t l = readlink(p, link, sizeof link - 1);
        if (l > 0) { link[l] = 0; if (!strncmp(link, dir, dl)) snprintf(buf + strlen(buf), n - strlen(buf), "%s:%s cwd %s\n", e->d_name, comm, link); }
        snprintf(p, sizeof p, "/proc/%s/fd", e->d_name);
        DIR *fd = opendir(p);
        struct dirent *f;
        while (fd && (f = readdir(fd))) {
            snprintf(p, sizeof p, "/proc/%s/fd/%s", e->d_name, f->d_name);
            l = readlink(p, link, sizeof link - 1);
            if (l <= 0) continue;
            link[l] = 0;
            if (!strncmp(link, dir, dl)) snprintf(buf + strlen(buf), n - strlen(buf), "%s:%s fd %s\n", e->d_name, comm, link);
        }
        if (fd) closedir(fd);
        snprintf(p, sizeof p, "/proc/%s/maps", e->d_name);
        FILE *m = fopen(p, "r");
        char line[512];
        while (m && fgets(line, sizeof line, m)) {
            char *path = strchr(line, '/');
            if (path && !strncmp(path, dir, dl)) snprintf(buf + strlen(buf), n - strlen(buf), "%s:%s map %s", e->d_name, comm, path);
        }
        if (m) fclose(m);
    }
    closedir(d);
}

/* Both cards are unmounted before power-off: a FAT volume still mounted keeps its dirty flag, and the next boot finds it "not properly
 * unmounted". If one cannot be, why is written to the card (onecart/unmount.txt) while it still can be. */
/* Linux sets a FAT volume's dirty flag while it is mounted and clears it at unmount, but never clears one it found already set (from a
 * power cut, or a reset during a write): every later boot then warns. Once the volume is cleanly unmounted, the flag is cleared here. */
static void clear_fat_dirty(const char *dev)
{
    unsigned char s[512];
    int fd = dev[0] ? open(dev, O_RDWR | O_SYNC) : -1;
    if (fd < 0) return;
    if (pread(fd, s, sizeof s, 0) == sizeof s && s[510] == 0x55 && s[511] == 0xaa) {
        int off = !memcmp(s + 82, "FAT32   ", 8) ? 65 : !memcmp(s + 54, "FAT1", 4) ? 37 : -1;   /* the boot sector's state byte */
        if (off > 0 && (s[off] & 1)) {
            unsigned char v = s[off] & ~1;
            if (pwrite(fd, &v, 1, off) == 1) say("%s: dirty flag from an earlier unclean shutdown cleared", dev);
        }
    }
    fsync(fd);
    close(fd);
}

static void unmount_cards(void)
{
    const char *dirs[] = { "/slot2", "/card" };
    const char *devs[] = { slot2_dev, card_dev };
    for (int i = 0; i < 2; i++) {
        if (!umount(dirs[i])) { clear_fat_dirty(devs[i]); continue; }
        if (errno == EINVAL) continue;
        int err = errno;
        static char holders[4096];
        list_holders(dirs[i], holders, sizeof holders);
        say("%s: cannot unmount (%s)\n%s", dirs[i], strerror(err), holders);
        int f = open("/card/onecart/unmount.txt", O_WRONLY | O_CREAT | O_APPEND, 0644);
        if (f >= 0) { dprintf(f, "%s: cannot unmount (%s)\n%s", dirs[i], strerror(err), holders); fsync(f); close(f); }
    }
}

static void reset_board(void);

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
    if (debug) reset_board();
    hwwdt_bite();
    reboot(RB_POWER_OFF);
}

/* back to muOS (debug) or the next boot of the game: the SoC is reset by the watchdog directly, the kernel's reboot path is not used */
static void reset_board(void)
{
    if (!access("/hold", F_OK)) { say("holding (shell asked): not resetting"); for (;;) pause(); }
    /* a trial kernel was loaded from the shell: boot it (the watchdog keeps running across, so a hang still ends in a reset) */
    char loaded = '0';
    int kl = open("/sys/kernel/kexec_loaded", O_RDONLY);
    if (kl >= 0) { if (read(kl, &loaded, 1) != 1) loaded = '0'; close(kl); }
    if (loaded == '1') {
        say("booting the trial kernel");
        sync();
        hwwdt_arm();
        reboot(LINUX_REBOOT_CMD_KEXEC);
        say("kexec failed: %s", strerror(errno));
    }
    say("resetting the board");
    hwwdt_reset_now();
    say("the direct reset did not happen; trying the kernel's");
    hwwdt_bite();
    reboot(RB_AUTOBOOT);
}

static void probe_watchdog(const char *when)
{
    uint32_t rtc0 = 0, rtc1 = 0, losc = 0, gate = 0;
    int mem = open("/dev/mem", O_RDONLY | O_SYNC);
    volatile uint32_t *rtc = mem < 0 ? MAP_FAILED : mmap(NULL, 4096, PROT_READ, MAP_SHARED, mem, 0x07000000);
    if (mem >= 0) close(mem);
    if (rtc != MAP_FAILED) { rtc0 = rtc[0x14 / 4]; losc = rtc[0]; gate = rtc[0x60 / 4]; }
    int ok = hwwdt_probe();
    if (rtc != MAP_FAILED) { rtc1 = rtc[0x14 / 4]; munmap((void *)rtc, 4096); }
    hwwdt_arm();
    say("watchdog check %s: %s (rtc time %#x -> %#x, losc_ctrl %#x, losc_out %#x)", when,
        ok == 1 ? "counts" : ok == 0 ? "DOES NOT COUNT" : "not reachable", rtc0, rtc1, losc, gate);
    watchdog_ok = ok == 1;
}

/* full speed from the start: the game is the only thing running */
static void performance_governor(void)
{
    for (int c = 0; c < 4; c++) {
        char p[96];
        snprintf(p, sizeof p, "/sys/devices/system/cpu/cpu%d/cpufreq/scaling_governor", c);
        int g = open(p, O_WRONLY);
        if (g >= 0) { write(g, "performance", 11); close(g); }
    }
}

/* a debug boot has the shell from the start and always comes back to muOS: after two minutes the board is reset whatever else happens */
static void debug_helpers(void)
{
    if (fork() == 0) shell();
    probe_watchdog("at boot");
    if (fork() == 0) {
        sleep(120);
        if (!access("/hold", F_OK)) _exit(0);
        say("two minutes are up");
        kill(-1, SIGKILL);
        sync();
        reset_board();
        _exit(0);
    }
}

/* a debug boot whose watchdog does not count: nothing could bring the board back, so it stays up for the shell rather than risk a hang */
static void hold_for_shell(void)
{
    say("the watchdog does not count: not starting the game, holding for the shell");
    close(open("/hold", O_CREAT | O_WRONLY, 0644));
    save_log("/card");
    sync();
    for (;;) pause();
}

static pid_t start_frontend(void)
{
    setenv("ONECART_INIT", "1", 1);
    pid_t pid = fork();
    if (pid == 0) {
        execl("/cart", "cart", "/card", game_dir, (char *)NULL);
        _exit(127);
    }
    return pid;
}

/* helpers that run beside the game on a normal boot */
static void game_helpers(pid_t cart, int trial)
{
    /* a trial kernel (tools/trial.sh) is only measured, never kept: after a minute the game saves and the handheld resets into the kernel
     * on the card, whether or not the trial's USB link works */
    if (trial && fork() == 0) {
        sleep(60);
        say("trial over: back to the card's kernel");
        kill(cart, SIGUSR1);
        sleep(15);
        hwwdt_reset_now();
        _exit(0);
    }
    if (debug) return;
    /* the maintenance shell, once the game has the CPU it needs to start (debug boots have had it from the start) */
    if (fork() == 0) {
        sleep(3);
        struct settings s = SETTINGS_DEFAULTS;
        settings_read("/card/onecart/settings.ini", &s);
        if (s.usb_shell) shell();
        say("usb_shell = 0: no maintenance shell");
        _exit(0);
    }
    /* the boot log goes to the card once the game runs (writing it first cost the boot ~50 ms) */
    if (fork() == 0) { sleep(5); save_log("/card"); _exit(0); }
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
    if (debug) setenv("ONECART_DEBUG", "1", 1);
    hwwdt_open();
    hwwdt_arm();
    /* the arm generic counter (24 MHz) runs from the SoC's reset: time since power-on, boot ROM and U-Boot included */
    uint64_t cnt, freq;
    __asm__ volatile("mrs %0, cntvct_el0" : "=r"(cnt));
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(freq));
    say("init up, %.3f s since the SoC reset", freq ? (double)cnt / freq : 0.0);
    if (debug) debug_helpers();
    if (mount_slots() && mount_card()) give_up("no cartridge card found");
    if (debug) save_log("/card");
    if (debug && !watchdog_ok) hold_for_shell();
    performance_governor();
    hwwdt_feed();
    say("watchdog %s (mode %#x cfg %#x)", hwwdt_page ? "fed directly" : "NOT reachable", hwwdt_page ? hwwdt_page[HWWDT_MODE / 4] : 0, hwwdt_page ? hwwdt_page[HWWDT_CFG / 4] : 0);
    if (debug) save_log("/card");
    pid_t pid = cart_pid = start_frontend();
    game_helpers(pid, strstr(cmdline, "onecart.trial") != NULL);
    int status;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
        ;
    int restart = WIFEXITED(status) && WEXITSTATUS(status) == 42;
    say("frontend ended (status %d)", status);
    if (debug) probe_watchdog("at the end");
    save_log("/card");
    sync();
    unmount_cards();
    sync();
    if (debug || restart) reset_board();
    hwwdt_bite();
    reboot(RB_POWER_OFF);
    return 0;
}
