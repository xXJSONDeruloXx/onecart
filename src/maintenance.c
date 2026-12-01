/* The maintenance shell: a command line on the USB serial console (tools/oc.py on the PC), so a running OneCart can be inspected, updated
 * and reset without hands or a second system. Started after the game, so it costs no boot time. "usb_shell = 0" in onecart/settings.ini leaves it
 * off on normal boots.
 *
 *   r ADDR [N] | w ADDR VAL | set PATH VALUE | dmesg | log | cat PATH | ls PATH | put PATH SIZE | rm PATH | mv FROM TO | mount DEV DIR
 *   | probe | menu | kexec PATH [CMDLINE] | bootloader PATH | restart (save first) | reset | reboot | poweroff | hold | release
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/klog.h>
#include <sys/mman.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <termios.h>
#include <unistd.h>

#include "buttons.h"
#include "hwwdt.h"
#include "init.h"

struct shell {
    int fd;            /* the console, for uploads */
    FILE *out;
    int mem;           /* /dev/mem */
    const char *line;  /* the whole command line */
    const char *arg;   /* its first argument */
};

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

/* r ADDR [N] | w ADDR VAL: physical memory (registers) */
static void cmd_mem(struct shell *sh)
{
    unsigned long a1 = 0, a2 = 0;
    sscanf(sh->line, "%*s %lx %lx", &a1, &a2);
    off_t base = a1 & ~4095UL;
    volatile uint32_t *p = sh->mem < 0 ? MAP_FAILED : mmap(NULL, 8192, PROT_READ | PROT_WRITE, MAP_SHARED, sh->mem, base);
    if (p == MAP_FAILED) { fprintf(sh->out, "ERR mmap %s\n", strerror(errno)); return; }
    size_t o = (a1 - base) / 4;
    char op = 0;
    sscanf(sh->line, " %c", &op);
    if (op == 'w') { p[o] = a2; fprintf(sh->out, "OK %#lx <- %#lx\n", a1, a2); }
    else {
        int n = a2 ? (int)a2 : 1;
        if (n > 64) n = 64;
        for (int i = 0; i < n; i++) fprintf(sh->out, "%#lx %#010x\n", a1 + i * 4, p[o + i]);
    }
    munmap((void *)p, 8192);
}

/* put PATH SIZE, then SIZE raw bytes: written next to PATH, flushed, then renamed over it (a cut transfer leaves the old file) */
static void cmd_put(struct shell *sh)
{
    unsigned long size = 0;
    sscanf(sh->line, "%*s %*s %lu", &size);
    fflush(sh->out);
    char tmp[600];
    /* the folders on the way are made as needed */
    snprintf(tmp, sizeof tmp, "%s", sh->arg);
    for (char *s = strchr(tmp + 1, '/'); s; s = strchr(s + 1, '/')) { *s = 0; mkdir(tmp, 0755); *s = '/'; }
    snprintf(tmp, sizeof tmp, "%s.upload", sh->arg);
    int f = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    static char buf[1 << 16];
    size_t left = size;
    uint32_t sum = 0;
    int bad = f < 0, err = errno;
    while (left) {
        size_t n = left < sizeof buf ? left : sizeof buf;
        if (read_exact(sh->fd, buf, n)) {
            fprintf(sh->out, "ERR transfer stopped with %zu bytes to go\n", left);
            if (f >= 0) { close(f); unlink(tmp); }
            return;
        }
        for (size_t i = 0; i < n; i++) sum = sum * 31 + (uint8_t)buf[i];
        ssize_t w = bad ? 0 : write(f, buf, n);
        /* a write cut short by a full card sets no errno */
        if (!bad && w != (ssize_t)n) { bad = 1; err = w < 0 ? errno : ENOSPC; }
        left -= n;
    }
    /* the file is closed whatever happened: an open, unlinked upload keeps its space on the card */
    int failed = bad;
    if (!failed && fsync(f)) { failed = 1; err = errno; }
    if (f >= 0 && close(f) && !failed) { failed = 1; err = errno; }
    if (!failed && rename(tmp, sh->arg)) { failed = 1; err = errno; }
    if (failed) {
        fprintf(sh->out, "ERR writing %s: %s\n", sh->arg, strerror(err));
        unlink(tmp);
        return;
    }
    sync();
    fprintf(sh->out, "OK %lu bytes sum %08x\n", size, sum);
}

/* rm PATH: a file, or a folder once it is empty */
static void cmd_rm(struct shell *sh) { fprintf(sh->out, remove(sh->arg) ? "ERR %s\n" : "OK\n", strerror(errno)); sync(); }

/* mv FROM TO, or mv FROM|TO for names with spaces */
static void cmd_mv(struct shell *sh)
{
    char from[400] = "", to[400] = "";
    const char *bar = strchr(sh->line, '|');
    if (bar) { sscanf(sh->line, "%*s %399[^|]", from); snprintf(to, sizeof to, "%s", bar + 1); }
    else { snprintf(from, sizeof from, "%s", sh->arg); sscanf(sh->line, "%*s %*s %399s", to); }
    fprintf(sh->out, rename(from, to) ? "ERR %s\n" : "OK\n", strerror(errno));
    sync();
}

static void cmd_log(struct shell *sh)
{
    size_t n;
    const char *log = boot_log(&n);
    fwrite(log, 1, n, sh->out);
}

static void cmd_dmesg(struct shell *sh)
{
    static char k[1 << 18];
    int n = klogctl(3, k, sizeof k);
    if (n > 0) fwrite(k, 1, n, sh->out);
}

static void cmd_cat(struct shell *sh)
{
    int f = open(sh->arg, O_RDONLY);
    if (f < 0) { fprintf(sh->out, "ERR %s\n", strerror(errno)); return; }
    char b[4096];
    ssize_t n;
    while ((n = read(f, b, sizeof b)) > 0) fwrite(b, 1, n, sh->out);
    close(f);
}

static void cmd_ls(struct shell *sh)
{
    DIR *d = opendir(sh->arg[0] ? sh->arg : "/");
    if (!d) { fprintf(sh->out, "ERR %s\n", strerror(errno)); return; }
    struct dirent *e;
    while ((e = readdir(d))) fprintf(sh->out, "%s\n", e->d_name);
    closedir(d);
}

static void cmd_probe(struct shell *sh)
{
    int ok = hwwdt_probe();
    hwwdt_arm();
    fprintf(sh->out, "probe %d\n", ok);
}

static void cmd_hold(struct shell *sh) { close(open("/hold", O_CREAT | O_WRONLY, 0644)); fprintf(sh->out, "OK holding\n"); }

static const struct { const char *name; int code; } buttons[] = {
    { "a", BTN_EAST }, { "b", BTN_SOUTH }, { "x", PAD_X }, { "y", PAD_Y }, { "l1", BTN_TL }, { "r1", BTN_TR }, { "l2", BTN_TL2 },
    { "r2", BTN_TR2 }, { "up", BTN_DPAD_UP }, { "down", BTN_DPAD_DOWN }, { "left", BTN_DPAD_LEFT }, { "right", BTN_DPAD_RIGHT },
    { "start", BTN_START }, { "select", BTN_SELECT }, { "menu", BTN_MODE }, { "power", KEY_POWER }, { "volup", KEY_VOLUMEUP },
    { "voldown", KEY_VOLUMEDOWN },
};

static void send_key(int fd, int code, int value)
{
    struct input_event ev[2] = { { .type = EV_KEY, .code = code, .value = value }, { .type = EV_SYN, .code = SYN_REPORT } };
    if (write(fd, ev, sizeof ev) < 0) { /* the frontend has gone: nothing to press */ }
}

/* press BUTTONS [MS]: the buttons (a, menu+x, ...) pressed together on the running game or menu, held MS milliseconds (100), let go */
static void cmd_press(struct shell *sh)
{
    int codes[8], n = 0, ms = 100;
    char list[64];
    snprintf(list, sizeof list, "%s", sh->arg);
    sscanf(sh->line, "%*s %*s %d", &ms);
    for (char *t = strtok(list, "+"); t && n < 8; t = strtok(NULL, "+")) {
        int code = -1;
        for (unsigned i = 0; i < sizeof buttons / sizeof buttons[0]; i++)
            if (!strcmp(t, buttons[i].name)) code = buttons[i].code;
        if (code < 0) { fprintf(sh->out, "ERR no button %s\n", t); return; }
        codes[n++] = code;
    }
    if (!n || ms < 0 || ms > 10000) { fprintf(sh->out, "ERR press BUTTONS [MS]\n"); return; }
    int fd = open(BUTTONS_FIFO, O_WRONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) { fprintf(sh->out, "ERR no game running (%s)\n", strerror(errno)); return; }
    for (int i = 0; i < n; i++) send_key(fd, codes[i], 1);
    usleep(ms * 1000);
    for (int i = n - 1; i >= 0; i--) send_key(fd, codes[i], 0);
    close(fd);
    fprintf(sh->out, "OK\n");
}
static void cmd_release(struct shell *sh) { unlink("/hold"); fprintf(sh->out, "OK released\n"); }

/* set PATH VALUE: writes VALUE into PATH as it is (sysfs knobs) */
static void cmd_set(struct shell *sh)
{
    char value[128] = "";
    sscanf(sh->line, "%*s %*s %127s", value);
    int f = open(sh->arg, O_WRONLY);
    int ok = f >= 0 && write(f, value, strlen(value)) == (ssize_t)strlen(value);
    fprintf(sh->out, ok ? "OK\n" : "ERR %s\n", strerror(errno));
    if (f >= 0) close(f);
}

/* kexec PATH [command line]: loads a trial kernel; the game saves and init boots it instead of resetting. If it hangs, the watchdog
 * resets into the kernel on the card. */
static void cmd_kexec(struct shell *sh)
{
    const char *cl = strstr(sh->line, sh->arg) + strlen(sh->arg);
    while (*cl == ' ') cl++;
    char cmdline[512];
    if (!*cl) {
        int c = open("/proc/cmdline", O_RDONLY);
        ssize_t n = c >= 0 ? read(c, cmdline, sizeof cmdline - 1) : 0;
        if (c >= 0) close(c);
        cmdline[n > 0 ? n : 0] = 0;
        cmdline[strcspn(cmdline, "\n")] = 0;
    } else snprintf(cmdline, sizeof cmdline, "%s", cl);
    int k = open(sh->arg, O_RDONLY | O_CLOEXEC);
    if (k < 0) fprintf(sh->out, "ERR %s: %s\n", sh->arg, strerror(errno));
    else if (syscall(SYS_kexec_file_load, k, -1, strlen(cmdline) + 1, cmdline, 0x4 /* KEXEC_FILE_NO_INITRAMFS */))
        fprintf(sh->out, "ERR kexec_file_load: %s\n", strerror(errno));
    else {
        fprintf(sh->out, "OK loaded, cmdline: %s\n", cmdline);
        if (cart_pid) kill(cart_pid, SIGUSR1);
    }
    if (k >= 0) close(k);
}

/* bootloader PATH: the boot loader in PATH (a u-boot-sunxi-with-spl.bin) written to the slot-1 card at 8 KiB, where the boot ROM reads it.
 * The card's original is saved first as onecart/boot/bootloader-backup.bin; what was written is read back and compared. It must end before
 * the first partition (16 MiB on OneCart cards). */
static void cmd_bootloader(struct shell *sh)
{
    FILE *out = sh->out;
    const char *path = sh->arg;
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
    int b = open("/card/onecart/boot/bootloader-backup.bin", O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (b < 0 && errno != EEXIST) { fprintf(out, "ERR saving the old boot loader: %s\n", strerror(errno)); goto done; }
    if (b >= 0 && (write(b, old, n) != (ssize_t)n || fsync(b))) { fprintf(out, "ERR saving the old boot loader\n"); close(b); goto done; }
    if (b >= 0) close(b);
    if (pwrite(d, img, n, 8192) != (ssize_t)n || fsync(d)) { fprintf(out, "ERR writing %s: %s\n", dev, strerror(errno)); goto done; }
    posix_fadvise(d, 8192, n, POSIX_FADV_DONTNEED);
    if (pread(d, back, n, 8192) != (ssize_t)n || memcmp(back, img, n)) { fprintf(out, "ERR read back differs\n"); goto done; }
    fprintf(out, "OK %zu bytes at 8 KiB of %s (old one in /card/onecart/boot/bootloader-backup.bin)\n", n, dev);
done:
    if (d >= 0) close(d);
    close(f);
    free(img); free(old); free(back);
}

/* mount DEV DIR: a card init left unmounted (slot 2 without a game), for maintenance */
static void cmd_mount(struct shell *sh)
{
    char dir[200] = "";
    sscanf(sh->line, "%*s %*s %199s", dir);
    mkdir(dir, 0755);
    fprintf(sh->out, try_mount(sh->arg, dir) ? "ERR %s\n" : "OK\n", strerror(errno));
}

static void cmd_menu(struct shell *sh) { fprintf(sh->out, cart_pid && !kill(cart_pid, SIGUSR2) ? "OK\n" : "ERR no frontend\n"); }
static void cmd_restart(struct shell *sh) { fprintf(sh->out, cart_pid && !kill(cart_pid, SIGUSR1) ? "OK saving and restarting\n" : "ERR no frontend\n"); }
static void cmd_reset(struct shell *sh) { fprintf(sh->out, "OK resetting\n"); sync(); hwwdt_reset_now(); fprintf(sh->out, "ERR still here\n"); }
static void cmd_reboot(struct shell *sh) { fprintf(sh->out, "OK\n"); sync(); hwwdt_bite(); reboot(RB_AUTOBOOT); }
static void cmd_poweroff(struct shell *sh) { fprintf(sh->out, "OK\n"); sync(); hwwdt_bite(); reboot(RB_POWER_OFF); }

static const struct command {
    const char *name;
    void (*run)(struct shell *sh);
} commands[] = {
    { "r", cmd_mem }, { "w", cmd_mem }, { "put", cmd_put }, { "rm", cmd_rm }, { "mv", cmd_mv }, { "log", cmd_log }, { "dmesg", cmd_dmesg },
    { "cat", cmd_cat }, { "ls", cmd_ls }, { "probe", cmd_probe }, { "hold", cmd_hold }, { "release", cmd_release }, { "set", cmd_set },
    { "kexec", cmd_kexec }, { "bootloader", cmd_bootloader }, { "mount", cmd_mount }, { "menu", cmd_menu }, { "press", cmd_press },
    { "restart", cmd_restart }, { "reset", cmd_reset }, { "reboot", cmd_reboot }, { "poweroff", cmd_poweroff },
};

static void run_command(struct shell *sh, const char *line)
{
    char cmd[32] = "", arg[400] = "";
    sscanf(line, "%31s %399s", cmd, arg);
    sh->line = line;
    sh->arg = arg;
    const struct command *c = NULL;
    for (size_t i = 0; i < sizeof commands / sizeof commands[0] && !c; i++)
        if (!strcmp(cmd, commands[i].name)) c = &commands[i];
    if (c) c->run(sh);
    else fprintf(sh->out, "ERR unknown %s\n", cmd);
    fprintf(sh->out, "END\n");
}

/* the console comes and goes with the USB link (and can appear late): opened again whenever it is not usable */
static int console_open(struct shell *sh)
{
    if (sh->out) { fclose(sh->out); sh->out = NULL; }
    sh->fd = open("/dev/ttyGS0", O_RDWR | O_NOCTTY);
    if (sh->fd < 0) return -1;
    struct termios t;
    if (!tcgetattr(sh->fd, &t)) { cfmakeraw(&t); tcsetattr(sh->fd, TCSANOW, &t); }
    sh->out = fdopen(dup(sh->fd), "w");
    if (!sh->out) { close(sh->fd); sh->fd = -1; return -1; }
    setvbuf(sh->out, NULL, _IOLBF, 0);
    fprintf(sh->out, "\nonecart shell ready\n");
    return 0;
}

static void console_lost(struct shell *sh)
{
    close(sh->fd);
    sh->fd = -1;
    sleep(1);
}

void shell(void)
{
    struct shell sh = { .fd = -1, .mem = open("/dev/mem", O_RDWR | O_SYNC) };
    char line[512];
    size_t len = 0;
    for (;;) {
        if (sh.fd < 0) {
            if (console_open(&sh)) { sleep(1); continue; }
            len = 0;
        }
        struct pollfd pf = { sh.fd, POLLIN, 0 };
        int r = poll(&pf, 1, 1000);
        if (!access("/hold", F_OK)) { hwwdt_deadline = 0; hwwdt_feed(); }
        if (r < 0 || (r > 0 && (pf.revents & (POLLERR | POLLHUP | POLLNVAL)))) { console_lost(&sh); continue; }
        if (r == 0) continue;
        char c;
        if (read(sh.fd, &c, 1) != 1) { console_lost(&sh); continue; }
        if (c != '\n' && c != '\r') { if (len < sizeof line - 1) line[len++] = c; continue; }
        line[len] = 0;
        len = 0;
        if (line[0]) run_command(&sh, line);
    }
}
