/* Disposable RG28XX kexec experiment. No swap partition or boot files
 * required. Keep the removable FAT volume outside the hibernated system. */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/suspend_ioctls.h>
#include <linux/input.h>
#include <lz4.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/statvfs.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#include "hwwdt.h"

static char snapshot[80] = "/card/oclab/snapshot";
#define TEMP "/card/oclab/partial"
#define LIMIT (96 << 20)
static int mounted, poweroff, automatic, development, stock, cycle;
static int snapshot_fd = -1;
static double pressed;
static double now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec * 1e-9;
}

static int card(void)
{
    hwwdt_feed();
    if (!mounted && !mount("/dev/mmcblk0p1", "/card", "vfat", MS_NOATIME, NULL)) mounted = 1;
    return mounted;
}

static void leave(void)
{
    if (mounted && !umount("/card")) mounted = 0;
    if (mounted) {
        sync();
        reboot(RB_AUTOBOOT);
        _exit(1);
    }
}

static void note(const char *what, long value)
{
    if (!card()) return;
    FILE *f = fopen("/card/oclab/log.txt", "a");
    if (f) {
        fprintf(f, "%.3f %s %ld\n", now(), what, value);
        fclose(f);
    }
    leave();
}

static void finish(const char *why, int value) __attribute__((noreturn));
static void finish(const char *why, int value)
{
    /* Failure can happen mid-transfer. An open FAT file would prevent
     * unmount and turn rejection of a damaged snapshot into a reset loop. */
    if (snapshot_fd >= 0) close(snapshot_fd);
    note(why, value);
    if (pressed) note("stop to commit ms", (now() - pressed) * 1000);
    sync();
    hwwdt_bite();
    if (cycle && !strcmp(why, "saved")) reboot(RB_AUTOBOOT);
    reboot(automatic || (poweroff && !strcmp(why, "saved")) ? RB_POWER_OFF : RB_AUTOBOOT);
    _exit(1);
}

static void transfer(int fd, void *buf, size_t size, int writing)
{
    char *p = buf;
    while (size) {
        ssize_t n = writing ? write(fd, p, size) : read(fd, p, size);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) finish(writing ? "write error" : "read error", n ? errno : 0);
        size -= n;
        p += n;
    }
}

#define PARTS 4
struct header {
    uint32_t magic, raw;
    uint64_t build;
    uint32_t packed[PARTS], check[PARTS];
};
static uint64_t identity(void)
{
    static const char *files[] = { "/proc/version", "/run", "/observe.so", "/game" };
    uint64_t id = 14695981039346656037ULL;
    for (size_t i = 0; i < sizeof files / sizeof *files; i++) {
        int fd = open(files[i], O_RDONLY);
        if (fd < 0) finish("identity open", errno);
        unsigned char buf[16384];
        ssize_t n;
        while ((n = read(fd, buf, sizeof buf)) > 0)
            for (ssize_t j = 0; j < n; j++) id = (id ^ buf[j]) * 1099511628211ULL;
        if (n < 0) finish("identity read", errno);
        close(fd);
    }
    return id;
}
static uint64_t build;
static uint32_t checksum(const unsigned char *p, size_t n)
{
    uint32_t h = 2166136261u;
    while (n--) h = (h ^ *p++) * 16777619u;
    return h;
}

/* Decode each segment while the next one reads from SD. All threads must
 * finish before entering the freezer. On save, start them after thaw. */
struct part {
    char *raw, *packed;
    int size, length, threaded, ok;
    uint32_t check;
    pthread_t thread;
};

static void *codec(void *arg)
{
    struct part *p = arg;
    if (!p->length) {
        p->length = LZ4_compress_default(p->raw, p->packed, p->size, LZ4_compressBound(p->size));
        p->check = checksum((unsigned char *)p->packed, p->length);
        p->ok = p->length > 0;
    } else {
        p->ok = p->check == checksum((unsigned char *)p->packed, p->length) &&
                LZ4_decompress_safe(p->packed, p->raw, p->length, p->size) == p->size;
    }
    return NULL;
}

static void process_parts(struct header *h, char *raw, int in, struct part *parts)
{
    for (unsigned i = 0; i < PARTS; i++) {
        struct part *p = &parts[i];
        unsigned offset = h->raw * i / PARTS;
        p->raw = raw + offset;
        p->size = h->raw * (i + 1) / PARTS - offset;
        int bound = LZ4_compressBound(p->size);
        p->packed = malloc(bound);
        if (!p->packed) finish("segment memory", i);
        if (in >= 0) {
            if (!h->packed[i] || h->packed[i] > (unsigned)bound) finish("bad segment", i);
            p->length = h->packed[i];
            p->check = h->check[i];
            transfer(in, p->packed, p->length, 0);
        }
        p->threaded = i + 1 < PARTS && !pthread_create(&p->thread, NULL, codec, p);
        if (!p->threaded) codec(p);
    }
    for (unsigned i = 0; i < PARTS; i++) {
        struct part *p = &parts[i];
        if (p->threaded && pthread_join(p->thread, NULL)) finish("join", i);
        if (!p->ok) finish(in < 0 ? "compress failed" : "corrupt", i);
        h->packed[i] = p->length;
        h->check[i] = p->check;
        if (in >= 0) free(p->packed);
    }
}

/* The temporary restore kernel can enumerate on the host before it is
 * replaced. Force fresh USB endpoints for the resumed development console. */
static void serial_link(const char *state)
{
    if (!development) return;
    DIR *dir = opendir("/sys/class/udc");
    if (!dir) return;
    struct dirent *entry;
    while ((entry = readdir(dir))) {
        if (entry->d_name[0] == '.') continue;
        char path[320];
        snprintf(path, sizeof path, "%s/soft_connect", entry->d_name);
        int fd = openat(dirfd(dir), path, O_WRONLY);
        if (fd < 0) continue;
        if (write(fd, state, strlen(state)) < 0) perror("usb link");
        close(fd);
        break;
    }
    closedir(dir);
}

static void restore(void)
{
    if (!card()) finish("mount error", errno);
    int in = snapshot_fd = open(snapshot, O_RDONLY);
    if (in < 0) finish("missing snapshot", errno);
    struct header h;
    transfer(in, &h, sizeof h, 0);
    if (h.magic != 0x4f434833 || h.build != build || h.raw < 4096 || h.raw > LIMIT || h.raw % 4096)
        finish("bad header", 0);
    char *raw = malloc(h.raw);
    if (!raw) finish("restore memory", errno);
    struct part parts[PARTS] = {0};
    process_parts(&h, raw, in, parts);
    close(in);
    snapshot_fd = -1;
    leave();
    double decoded_at = now();
    int fd = open("/dev/snapshot", O_WRONLY);
    if (fd < 0) finish("open restore", errno);
    transfer(fd, raw, h.raw, 1);
    free(raw);
    note("decode end ms", decoded_at * 1000);
    note("restore ready", h.raw);
    serial_link("disconnect");
    if (ioctl(fd, SNAPSHOT_FREEZE, 0)) finish("restore freeze", errno);
    ioctl(fd, SNAPSHOT_ATOMIC_RESTORE, 0);
    int err = errno;
    close(fd);
    finish("restore failed", err);
}

/* Only the side-by-side development install has this backup. Restore the
 * selector after the snapshot is durable, never inside the restored VM. */
static void select_stock(void)
{
    int in = open("/card/onecart/model.before-lab.txt", O_RDONLY);
    char buf[4096];
    ssize_t n = in < 0 ? -1 : read(in, buf, sizeof buf);
    if (in >= 0) close(in);
    if (n <= 0 || n >= (ssize_t)sizeof buf || !memmem(buf, n, "model=rg28xx", 12))
        finish("no stock selector", n);
    int out = snapshot_fd = open(TEMP, O_CREAT | O_EXCL | O_WRONLY, 0600);
    if (out < 0) finish("selector temporary file", errno);
    transfer(out, buf, n, 1);
    if (fsync(out) || close(out) || rename(TEMP, "/card/onecart/model.txt"))
        finish("selector failed", errno);
    snapshot_fd = -1;
    leave();
    note("returning to stock", 0);
    sync();
    reboot(RB_AUTOBOOT);
    _exit(1);
}

static void save(void)
{
    int fd = open("/dev/snapshot", O_RDONLY);
    if (fd < 0) finish("open snapshot", errno);
    note("freezing", 0);
    if (ioctl(fd, SNAPSHOT_PREF_IMAGE_SIZE, (unsigned long)LIMIT) || ioctl(fd, SNAPSHOT_FREEZE, 0)) finish("freeze failed", errno);
    int original = 0;
    if (ioctl(fd, SNAPSHOT_CREATE_IMAGE, &original)) {
        int err = errno;
        close(fd);
        finish("create failed", err);
    }
    if (!original) {
        close(fd);
        hwwdt_arm();
        pressed = 0;
        stock = cycle = 0;
        note("restored", 0);
        close(open("/next-frame", O_WRONLY | O_CREAT, 0600));
        return;
    }
    int64_t bytes = 0;
    double frozen = now();
    if (ioctl(fd, SNAPSHOT_GET_IMAGE_SIZE, &bytes) || bytes < 1 || bytes > LIMIT) finish("image size", bytes);
    char *raw = malloc(bytes);
    if (!raw) finish("save memory", errno);
    transfer(fd, raw, bytes, 0);
    close(fd);
    double copied = now();
    struct header h = { .magic = 0x4f434833, .raw = bytes, .build = build };
    struct part parts[PARTS] = {0};
    process_parts(&h, raw, -1, parts);
    int n = 0;
    for (int i = 0; i < PARTS; i++) n += h.packed[i];
    note("freeze end ms", frozen * 1000);
    note("copy end ms", copied * 1000);
    note("captured", bytes);
    struct statvfs space;
    if (!card() || statvfs("/card", &space) || space.f_bavail * space.f_frsize < (unsigned)n + (5 << 20))
        finish("insufficient space", n);
    int out = snapshot_fd = open(TEMP, O_CREAT | O_EXCL | O_WRONLY, 0600);
    if (out < 0) finish("temporary file", errno);
    transfer(out, &h, sizeof h, 1);
    for (int i = 0; i < PARTS; i++) transfer(out, parts[i].packed, h.packed[i], 1);
    if (fsync(out) || close(out) || rename(TEMP, snapshot)) finish("commit failed", errno);
    snapshot_fd = -1;
    if (stock) select_stock();
    leave();
    finish("saved", n);
}

/* The development card has no maintenance shell in live mode. A read-only
 * query returns the last timing records and the current game session. */
static void report(int tty, const char *path)
{
    char buf[1536];
    int fd = open(path, O_RDONLY);
    if (fd < 0) return;
    off_t n = lseek(fd, 0, SEEK_END);
    lseek(fd, n > (off_t)sizeof buf ? n - sizeof buf : 0, SEEK_SET);
    ssize_t got = read(fd, buf, sizeof buf);
    if (got > 0 && write(tty, buf, got) < 0) perror("serial");
    close(fd);
}

static int serial_open(void)
{
    int fd = open("/dev/ttyGS0", O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (fd >= 0) {
        struct termios t;
        if (!tcgetattr(fd, &t)) { cfmakeraw(&t); tcsetattr(fd, TCSANOW, &t); }
    }
    return fd;
}

/* In live mode the supervisor can stop an arbitrary process, even a game
 * waiting for an event with no new frame to present. */
static int live_wait(pid_t game, int seconds)
{
    int inputs[16], count = 0;
    for (int i = 0; i < 16; ++i) {
        char path[64];
        snprintf(path, sizeof path, "/dev/input/event%d", i);
        int fd = open(path, O_RDONLY | O_NONBLOCK);
        if (fd >= 0) inputs[count++] = fd;
    }
    double until = now() + seconds;
    int tty = serial_open();
    double retry = now() + 1;
    int power = 0;
    unsigned matched = 0, cycling = 0;
    while (!power && (seconds < 0 || now() < until)) {
        hwwdt_feed();
        if (waitpid(game, NULL, WNOHANG) == game) finish("game ended", 0);
        if (tty < 0 && now() >= retry) { tty = serial_open(); retry = now() + 1; }
        if (tty >= 0) {
            char c;
            ssize_t got = read(tty, &c, 1);
            if (got == 1 && development) {
                static const char command[] = "stock\n";
                matched = c == command[matched] ? matched + 1 : 0;
                if (matched == sizeof command - 1) power = stock = 1;
                static const char test[] = "cycle\n";
                cycling = c == test[cycling] ? cycling + 1 : 0;
                if (cycling == sizeof test - 1) power = cycle = 1;
            }
            if (got == 1 && c == '?') {
                if (card()) {
                    struct statvfs space;
                    if (!statvfs("/card", &space)) dprintf(tty, "free %lu\n", space.f_bavail * space.f_frsize);
                    report(tty, "/card/oclab/log.txt");
                    leave();
                }
                report(tty, "/frames");
                dprintf(tty, "END\n");
            } else if (!got || (got < 0 && errno != EAGAIN && errno != EINTR)) {
                close(tty);
                matched = cycling = 0;
                tty = -1;
            }
        }
        for (int i = 0; i < count; i++) {
            struct input_event ev;
            while (read(inputs[i], &ev, sizeof ev) == sizeof ev)
                if (ev.value == 1 && ((ev.type == EV_KEY && ev.code == KEY_POWER) ||
                                      (ev.type == EV_SW && ev.code == SW_LID))) power = 1;
        }
        if (!power) usleep(5000);
    }
    pressed = now();
    if (kill(game, SIGSTOP)) finish("stop", errno);
    if (tty >= 0) close(tty);
    for (int i = 0; i < count; i++) close(inputs[i]);
    return power;
}

int main(void)
{
    hwwdt_open();
    hwwdt_arm();
    char cmd[1024] = "";
    FILE *f = fopen("/proc/cmdline", "r");
    if (!f || !fgets(cmd, sizeof cmd, f)) finish("cmdline", errno);
    fclose(f);
    poweroff = strstr(cmd, "oclab.poweroff=1") != NULL;
    automatic = strstr(cmd, "oclab.auto=1") != NULL;
    development = automatic && strstr(cmd, "oclab.dev=1");
    build = identity();
    char *play = strstr(cmd, "oclab.play=");
    int seconds = play ? atoi(play + strlen("oclab.play=")) : 0;
    if (seconds < 0 || seconds > 1800) finish("invalid duration", seconds);
    int resume = strstr(cmd, "oclab.restore=1") != NULL;
    if (automatic) {
        if (!seconds) seconds = -1;
        snprintf(snapshot, sizeof snapshot, "/card/oclab/%016lx.state", (unsigned long)build);
        if (!card()) finish("mount", errno);
        resume = !access(snapshot, F_OK);
        unlink(TEMP);
        leave();
    }
    if (resume) {
        note("resuming", 0);
        restore();
    }
    note("starting", 0);
    pid_t game = fork();
    if (game < 0) finish("fork", errno);
    if (!game) {
        setenv("SDL_VIDEODRIVER", "dummy", 1);
        setenv("SDL_AUDIODRIVER", "dummy", 1);
        setenv("SDL_RENDER_DRIVER", "software", 1);
        setenv("LD_PRELOAD", "/observe.so", 1);
        setenv("HOME", "/tmp", 1);
        if (seconds) setenv("ONECART_PLAY", "1", 1);
        if (seconds > 0 && strstr(cmd, "oclab.testinput=1")) setenv("ONECART_TEST_INPUT", "1", 1);
        int log = open("/frames", O_CREAT | O_WRONLY, 0600);
        dup2(log, 1);
        dup2(log, 2);
        close(log);
        execl("/game", "game", (char *)NULL);
        _exit(127);
    }
    for (int i = 0; ; ++i) {
        int power = seconds && live_wait(game, seconds);
        int status = 0;
        if (waitpid(game, &status, WUNTRACED) != game || !WIFSTOPPED(status)) finish("game exited", status);
        note(stock ? "stock request" : cycle ? "cycle request" : power ? "power button" : "frame stop", i);
        if (i && !power) break;
        serial_link("disconnect");
        save();
        if (kill(game, SIGCONT)) finish("continue", errno);
        serial_link("connect");
    }
    f = fopen("/frames", "r");
    char line[256];
    if (f) while (fgets(line, sizeof line, f)) if (!strncmp(line, "lab:", 4)) {
        line[strcspn(line, "\r\n")] = 0;
        note(line, 0);
    }
    finish("complete", 0);
}
