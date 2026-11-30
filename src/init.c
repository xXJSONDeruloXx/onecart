/* OneCart init (PID 1, in the initramfs): mounts the kernel filesystems, finds the cartridge card and runs the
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
#include <poll.h>
#include <stdint.h>
#include <sys/klog.h>
#include <sys/mman.h>
#include <termios.h>
#include <sys/mount.h>
#include <linux/reboot.h>
#include <sys/reboot.h>
#include <sys/syscall.h>
#include <sys/stat.h>
#include <signal.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <sys/ioctl.h>

#include "hwwdt.h"

static char logbuf[16384];
static size_t loglen;
static int debug;
static int watchdog_ok;
static pid_t cart_pid;   /* the frontend, for the shell's restart */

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

static int has_game(const char *dir, int rom_only)
{
    DIR *d = opendir(dir);
    if (!d) return 0;
    struct dirent *e;
    int found = 0;
    while ((e = readdir(d)) && !found) {
        const char *dot = strrchr(e->d_name, '.');
        if (!rom_only && !strcasecmp(e->d_name, "onecart.ini")) found = 1;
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

/* the first partition of the card in an SD slot (its controller's name in sysfs), once the card is up */
static int slot_dev(const char *host, char *dev, size_t n)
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
#define SLOT1 "4020000.mmc"
#define SLOT2 "4022000.mmc"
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
 * unmounted". If one cannot be, why is written to the card (onecart-unmount.txt) while it still can be. */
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
        int f = open("/card/onecart-unmount.txt", O_WRONLY | O_CREAT | O_APPEND, 0644);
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

/* exactly n bytes from the console (an upload), with a few seconds' patience per chunk */
static int read_exact(int fd, char *buf, size_t n)
{
    size_t got = 0;
    while (got < n) {
        struct pollfd pf = { fd, POLLIN, 0 };
        if (poll(&pf, 1, 5000) <= 0) return -1;
        ssize_t r = read(fd, buf + got, n - got);
        if (r <= 0) return -1;
        got += r;
    }
    return 0;
}

/* bootloader PATH: the boot loader in PATH (a u-boot-sunxi-with-spl.bin) written to the slot-1 card at 8 KiB, where the boot ROM reads it.
 * The card's original is saved first as boot/bootloader-backup.bin; what was written is read back and compared. It must end before the first
 * partition (16 MiB on OneCart cards). */
static void bootloader_write(FILE *out, const char *path)
{
    char dev[32];
    if (slot_dev(SLOT1, dev, sizeof dev)) { fprintf(out, "ERR no slot-1 card\n"); return; }
    dev[strlen(dev) - 2] = 0;   /* the card, not its partition */
    int f = open(path, O_RDONLY);
    struct stat st;
    if (f < 0 || fstat(f, &st)) { fprintf(out, "ERR %s: %s\n", path, strerror(errno)); if (f >= 0) close(f); return; }
    size_t n = st.st_size;
    if (n < 32768 || n > 8 * 1024 * 1024) { fprintf(out, "ERR %s: %zu bytes is not a boot loader\n", path, n); close(f); return; }
    char *img = malloc(n), *old = malloc(n), *back = malloc(n);
    int d = -1;
    if (!img || !old || !back || read(f, img, n) != (ssize_t)n) { fprintf(out, "ERR reading %s\n", path); goto done; }
    if (memcmp(img + 4, "eGON.BT0", 8)) { fprintf(out, "ERR %s has no boot ROM header (eGON.BT0)\n", path); goto done; }
    d = open(dev, O_RDWR | O_SYNC);
    if (d < 0 || pread(d, old, n, 8192) != (ssize_t)n) { fprintf(out, "ERR %s: %s\n", dev, strerror(errno)); goto done; }
    /* (the first backup is kept: after several writes it is still the card's original) */
    int b = open("/card/boot/bootloader-backup.bin", O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (b < 0 && errno != EEXIST) { fprintf(out, "ERR saving the old boot loader: %s\n", strerror(errno)); goto done; }
    if (b >= 0 && (write(b, old, n) != (ssize_t)n || fsync(b))) { fprintf(out, "ERR saving the old boot loader\n"); close(b); goto done; }
    if (b >= 0) close(b);
    if (pwrite(d, img, n, 8192) != (ssize_t)n || fsync(d)) { fprintf(out, "ERR writing %s: %s\n", dev, strerror(errno)); goto done; }
    posix_fadvise(d, 8192, n, POSIX_FADV_DONTNEED);
    if (pread(d, back, n, 8192) != (ssize_t)n || memcmp(back, img, n)) { fprintf(out, "ERR read back differs\n"); goto done; }
    fprintf(out, "OK %zu bytes at 8 KiB of %s (old one in /card/boot/bootloader-backup.bin)\n", n, dev);
done:
    if (d >= 0) close(d);
    close(f);
    free(img); free(old); free(back);
}

/* put PATH SIZE, then SIZE raw bytes: written next to PATH, flushed, then renamed over it (a cut transfer leaves the old file) */
static void shell_put(int fd, FILE *out, const char *path, size_t size)
{
    char tmp[600];
    /* the folders on the way are made as needed */
    snprintf(tmp, sizeof tmp, "%s", path);
    for (char *s = strchr(tmp + 1, '/'); s; s = strchr(s + 1, '/')) { *s = 0; mkdir(tmp, 0755); *s = '/'; }
    snprintf(tmp, sizeof tmp, "%s.upload", path);
    int f = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    static char buf[1 << 16];
    size_t left = size;
    uint32_t sum = 0;
    int bad = f < 0;
    while (left) {
        size_t n = left < sizeof buf ? left : sizeof buf;
        if (read_exact(fd, buf, n)) { fprintf(out, "ERR transfer stopped with %zu bytes to go\n", left); if (f >= 0) { close(f); unlink(tmp); } return; }
        for (size_t i = 0; i < n; i++) sum = sum * 31 + (uint8_t)buf[i];
        if (!bad && write(f, buf, n) != (ssize_t)n) bad = 1;
        left -= n;
    }
    if (bad || fsync(f) || close(f) || rename(tmp, path)) { fprintf(out, "ERR writing %s: %s\n", path, strerror(errno)); unlink(tmp); return; }
    sync();
    fprintf(out, "OK %zu bytes sum %08x\n", size, sum);
}

/* a command line on the USB serial console (tools/oc.py on the PC): a running OneCart can be inspected, updated and reset without hands
 * or a second system. Started after the game, so it costs no boot time.
 *   r ADDR [N] | w ADDR VAL | dmesg | log | cat PATH | ls PATH | put PATH SIZE | rm PATH | mv FROM TO | probe | menu | kexec PATH [CMDLINE] | restart (save first) | reset
 *   | hold | release */
static void shell(void)
{
    int mem = open("/dev/mem", O_RDWR | O_SYNC);
    char line[512];
    size_t len = 0;
    int fd = -1;
    FILE *out = NULL;
    for (;;) {
        /* the console comes and goes with the USB link (and can appear late): opened again whenever it is not usable */
        if (fd < 0) {
            if (out) { fclose(out); out = NULL; }
            fd = open("/dev/ttyGS0", O_RDWR | O_NOCTTY);
            if (fd < 0) { sleep(1); continue; }
            struct termios t;
            if (!tcgetattr(fd, &t)) { cfmakeraw(&t); tcsetattr(fd, TCSANOW, &t); }
            out = fdopen(dup(fd), "w");
            if (!out) { close(fd); fd = -1; sleep(1); continue; }
            setvbuf(out, NULL, _IOLBF, 0);
            fprintf(out, "\nonecart shell ready\n");
            len = 0;
        }
        struct pollfd pf = { fd, POLLIN, 0 };
        int r = poll(&pf, 1, 1000);
        if (!access("/hold", F_OK)) { hwwdt_deadline = 0; hwwdt_feed(); }
        if (r < 0 || (r > 0 && (pf.revents & (POLLERR | POLLHUP | POLLNVAL)))) { close(fd); fd = -1; sleep(1); continue; }
        if (r == 0) continue;
        char c;
        if (read(fd, &c, 1) != 1) { close(fd); fd = -1; sleep(1); continue; }
        if (c != '\n' && c != '\r') { if (len < sizeof line - 1) line[len++] = c; continue; }
        line[len] = 0;
        len = 0;
        if (!line[0]) continue;
        char cmd[32] = "", arg[400] = "";
        unsigned long a1 = 0, a2 = 0;
        sscanf(line, "%31s %399s", cmd, arg);
        if (!strcmp(cmd, "r") || !strcmp(cmd, "w")) {
            sscanf(line, "%*s %lx %lx", &a1, &a2);
            off_t base = a1 & ~4095UL;
            volatile uint32_t *p = mem < 0 ? MAP_FAILED : mmap(NULL, 8192, PROT_READ | PROT_WRITE, MAP_SHARED, mem, base);
            if (p == MAP_FAILED) fprintf(out, "ERR mmap %s\n", strerror(errno));
            else {
                size_t o = (a1 - base) / 4;
                if (cmd[0] == 'w') { p[o] = a2; fprintf(out, "OK %#lx <- %#lx\n", a1, a2); }
                else { int n = a2 ? (int)a2 : 1; if (n > 64) n = 64; for (int i = 0; i < n; i++) fprintf(out, "%#lx %#010x\n", a1 + i * 4, p[o + i]); }
                munmap((void *)p, 8192);
            }
        } else if (!strcmp(cmd, "put")) {
            unsigned long size = 0;
            sscanf(line, "%*s %*s %lu", &size);
            fflush(out);
            shell_put(fd, out, arg, size);
        } else if (!strcmp(cmd, "rm")) fprintf(out, unlink(arg) ? "ERR %s\n" : "OK\n", strerror(errno));
        else if (!strcmp(cmd, "mv")) {
            /* mv FROM TO, or mv FROM|TO for names with spaces */
            char from[400] = "", to[400] = "";
            const char *bar = strchr(line, '|');
            if (bar) { sscanf(line, "%*s %399[^|]", from); snprintf(to, sizeof to, "%s", bar + 1); }
            else { snprintf(from, sizeof from, "%s", arg); sscanf(line, "%*s %*s %399s", to); }
            fprintf(out, rename(from, to) ? "ERR %s\n" : "OK\n", strerror(errno));
            sync();
        } else if (!strcmp(cmd, "log")) {
            fwrite(logbuf, 1, loglen, out);
        } else if (!strcmp(cmd, "dmesg")) {
            static char k[1 << 18];
            int n = klogctl(3, k, sizeof k);
            if (n > 0) fwrite(k, 1, n, out);
        } else if (!strcmp(cmd, "cat")) {
            int f = open(arg, O_RDONLY);
            if (f < 0) fprintf(out, "ERR %s\n", strerror(errno));
            else { char b[4096]; ssize_t n; while ((n = read(f, b, sizeof b)) > 0) fwrite(b, 1, n, out); close(f); }
        } else if (!strcmp(cmd, "ls")) {
            DIR *d = opendir(arg[0] ? arg : "/");
            struct dirent *e;
            if (!d) fprintf(out, "ERR %s\n", strerror(errno));
            else { while ((e = readdir(d))) fprintf(out, "%s\n", e->d_name); closedir(d); }
        } else if (!strcmp(cmd, "probe")) {
            int ok = hwwdt_probe();
            hwwdt_arm();
            fprintf(out, "probe %d\n", ok);
        } else if (!strcmp(cmd, "hold")) { close(open("/hold", O_CREAT | O_WRONLY, 0644)); fprintf(out, "OK holding\n"); }
        else if (!strcmp(cmd, "release")) { unlink("/hold"); fprintf(out, "OK released\n"); }
        else if (!strcmp(cmd, "set")) {
            /* set PATH VALUE: writes VALUE into PATH as it is (sysfs knobs) */
            char value[128] = "";
            sscanf(line, "%*s %*s %127s", value);
            int f = open(arg, O_WRONLY);
            int ok = f >= 0 && write(f, value, strlen(value)) == (ssize_t)strlen(value);
            fprintf(out, ok ? "OK\n" : "ERR %s\n", strerror(errno));
            if (f >= 0) close(f);
        }
        else if (!strcmp(cmd, "kexec")) {
            /* kexec PATH [command line]: loads a trial kernel; the game saves and init boots it instead of resetting. If it hangs, the
             * watchdog resets into the kernel on the card. */
            const char *cl = strstr(line, arg) + strlen(arg);
            while (*cl == ' ') cl++;
            char cmdline_buf[512];
            if (!*cl) {
                int c = open("/proc/cmdline", O_RDONLY);
                ssize_t n = c >= 0 ? read(c, cmdline_buf, sizeof cmdline_buf - 1) : 0;
                if (c >= 0) close(c);
                cmdline_buf[n > 0 ? n : 0] = 0;
                cmdline_buf[strcspn(cmdline_buf, "\n")] = 0;
            } else snprintf(cmdline_buf, sizeof cmdline_buf, "%s", cl);
            int k = open(arg, O_RDONLY | O_CLOEXEC);
            if (k < 0) fprintf(out, "ERR %s: %s\n", arg, strerror(errno));
            else if (syscall(SYS_kexec_file_load, k, -1, strlen(cmdline_buf) + 1, cmdline_buf, 0x4 /* KEXEC_FILE_NO_INITRAMFS */))
                fprintf(out, "ERR kexec_file_load: %s\n", strerror(errno));
            else {
                fprintf(out, "OK loaded, cmdline: %s\n", cmdline_buf);
                if (cart_pid) kill(cart_pid, SIGUSR1);
            }
            if (k >= 0) close(k);
        }
        else if (!strcmp(cmd, "bootloader")) bootloader_write(out, arg);
        else if (!strcmp(cmd, "mount")) {
            /* mount DEV DIR: a card init left unmounted (slot 2 without a game), for maintenance */
            char dir[200] = "";
            sscanf(line, "%*s %*s %199s", dir);
            mkdir(dir, 0755);
            fprintf(out, try_mount(arg, dir) ? "ERR %s\n" : "OK\n", strerror(errno));
        }
        else if (!strcmp(cmd, "menu")) fprintf(out, cart_pid && !kill(cart_pid, SIGUSR2) ? "OK\n" : "ERR no frontend\n");
        else if (!strcmp(cmd, "restart")) fprintf(out, cart_pid && !kill(cart_pid, SIGUSR1) ? "OK saving and restarting\n" : "ERR no frontend\n");
        else if (!strcmp(cmd, "reset")) { fprintf(out, "OK resetting\n"); sync(); hwwdt_reset_now(); fprintf(out, "ERR still here\n"); }
        else if (!strcmp(cmd, "reboot")) { fprintf(out, "OK\n"); sync(); hwwdt_bite(); reboot(RB_AUTOBOOT); }
        else if (!strcmp(cmd, "poweroff")) { fprintf(out, "OK\n"); sync(); hwwdt_bite(); reboot(RB_POWER_OFF); }
        else fprintf(out, "ERR unknown %s\n", cmd);
        fprintf(out, "END\n");
    }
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
    if (debug && fork() == 0) shell();
    if (debug) probe_watchdog("at boot");
    /* a debug boot always comes back to muOS: after two minutes the board is reset whatever else happens */
    if (debug && fork() == 0) {
        sleep(120);
        if (!access("/hold", F_OK)) _exit(0);
        say("two minutes are up");
        kill(-1, SIGKILL);
        sync();
        reset_board();
        _exit(0);
    }
    if (mount_slots() && mount_card()) give_up("no cartridge card found");
    if (debug) save_log("/card");
    if (debug && !watchdog_ok) {
        /* nothing could bring the board back: stay up for the shell rather than risk a hang */
        say("the watchdog does not count: not starting the game, holding for the shell");
        close(open("/hold", O_CREAT | O_WRONLY, 0644));
        save_log("/card");
        sync();
        for (;;) pause();
    }
    /* full speed from the start: the game is the only thing running */
    for (int c = 0; c < 4; c++) {
        char p[96];
        snprintf(p, sizeof p, "/sys/devices/system/cpu/cpu%d/cpufreq/scaling_governor", c);
        int g = open(p, O_WRONLY);
        if (g >= 0) { write(g, "performance", 11); close(g); }
    }
    hwwdt_feed();
    say("watchdog %s (mode %#x cfg %#x)", hwwdt_page ? "fed directly" : "NOT reachable", hwwdt_page ? hwwdt_page[HWWDT_MODE / 4] : 0, hwwdt_page ? hwwdt_page[HWWDT_CFG / 4] : 0);
    if (debug) save_log("/card");
    setenv("ONECART_INIT", "1", 1);
    pid_t pid = fork();
    if (pid == 0) {
        execl("/cart", "cart", "/card", game_dir, (char *)NULL);
        _exit(127);
    }
    cart_pid = pid;
    /* a trial kernel (tools/trial.sh) is only measured, never kept: after a minute the game saves and the handheld resets into the kernel
     * on the card, whether or not the trial's USB link works */
    if (strstr(cmdline, "onecart.trial") && fork() == 0) {
        sleep(60);
        say("trial over: back to the card's kernel");
        kill(pid, SIGUSR1);
        sleep(15);
        hwwdt_reset_now();
        _exit(0);
    }
    /* the maintenance shell, once the game has the CPU it needs to start (debug boots have had it from the start) */
    if (!debug && fork() == 0) { sleep(3); shell(); }
    /* the boot log goes to the card once the game runs (writing it first cost the boot ~50 ms) */
    if (!debug && fork() == 0) { sleep(5); save_log("/card"); _exit(0); }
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
