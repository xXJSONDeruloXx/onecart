/* Standalone native OneCart PID 1. Serial is optional and never gates launch. */
#define _GNU_SOURCE
#include "init.h"
#include "hwwdt.h"
#include "native-swap.h"
#include <linux/input.h>
#include <linux/reboot.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <termios.h>

static char name[48], source[12] = "ram";
static int usb = -1, keys[16], count;

static int card(const char *slot, int part, const char *target, const char *fs, unsigned long flags)
{
    for (int i = 0; i < 4; i++) {
        char path[80], link[256] = {0};
        snprintf(path, sizeof path, "/sys/class/block/mmcblk%d", i);
        if (readlink(path, link, sizeof link - 1) < 0 || !strstr(link, slot))
            continue;
        snprintf(path, sizeof path, "/dev/mmcblk%dp%d", i, part);
        if (!mount(path, target, fs, flags | MS_NODEV | MS_NOSUID | MS_NOATIME, NULL))
            return 0;
    }
    return -1;
}

static int held(int key)
{
    for (int i = 0; i < count; i++) {
        unsigned char bits[(KEY_MAX + 8) / 8] = {0};
        if (ioctl(keys[i], EVIOCGKEY(sizeof bits), bits) >= 0 && (bits[key / 8] & (1 << (key % 8))))
            return 1;
    }
    return 0;
}

static void finish(int stock)
{
    sync();
    umount("/saves");
    umount("/game");
    umount("/disc");
    if (stock && !card(SLOT1, 1, "/card", "vfat", MS_RDONLY)) {
        const char args[] = "console=tty3 quiet loglevel=0 vt.global_cursor_default=0 consoleblank=0 panic=5 "
                            "clk_ignore_unused regulator_ignore_unused pd_ignore_unused "
                            "drm_kms_helper.drm_fbdev_overalloc=300 onecart.boot=plain";
        int fd = open("/card/onecart/boot/Image", O_RDONLY);
        int ok = fd >= 0 && !syscall(SYS_kexec_file_load, fd, -1, sizeof args, args, 4);
        close(fd);
        umount("/card");
        hwwdt_feed();
        if (ok)
            reboot(LINUX_REBOOT_CMD_KEXEC);
    }
    hwwdt_bite();
    reboot(RB_POWER_OFF);
    for (;;) pause();
}

static int cartridge(void)
{
    int fd = open("/disc/onecart-active", O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
    struct stat st;
    if (fd < 0 || fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size < 2 ||
        st.st_size >= (off_t)sizeof name || read(fd, name, sizeof name) != st.st_size)
        return -1;
    close(fd);
    if (name[st.st_size - 1] != '\n' || strspn(name, "abcdefghijklmnopqrstuvwxyz0123456789-_") != (size_t)st.st_size - 1)
        return -1;
    name[st.st_size - 1] = 0;
    char dir[80];
    snprintf(dir, sizeof dir, "/disc/%s", name);
    if (lstat(dir, &st) || !S_ISDIR(st.st_mode) || mount(dir, "/game", NULL, MS_BIND, NULL) ||
        lstat("/game/cart", &st) || !S_ISREG(st.st_mode) || access("/game/cart", X_OK) ||
        lstat("/game/saves", &st) || !S_ISDIR(st.st_mode))
        return -1;
    if (mount(NULL, "/disc", NULL, MS_REMOUNT | MS_NODEV | MS_NOSUID | MS_NOATIME, NULL))
        return -1;
    strcat(dir, "/saves");
    return mount(dir, "/saves", NULL, MS_BIND, NULL);
}

static void play(int log)
{
    if (dup2(log, 1) < 0 || dup2(log, 2) < 0 || chdir("/tmp"))
        _exit(126);
    setenv("HOME", "/tmp", 1);
    setenv("XDG_RUNTIME_DIR", "/tmp", 1);
    setenv("VK_DRIVER_FILES", "/panfrost.json", 1);
    setenv("PAN_I_WANT_A_BROKEN_VULKAN_DRIVER", "1", 1);
    setenv("MESA_SHADER_CACHE_DISABLE", "true", 1);
    setenv("SDL_VIDEO_DRIVER", "offscreen", 1);
    setenv("ONECART_PANVK_TRIAL", "1", 1);
    setenv("LD_PRELOAD", "/lib/panel.so", 1);
    setenv("SDL_GPU_DRIVER", "vulkan", 1);
    setenv("SDL_AUDIO_DRIVER", "alsa", 1);
    setenv("SDL_AUDIO_ALSA_DEFAULT_PLAYBACK_DEVICE", "hw:0,0", 1);
    execl("/game/cart", "cart", NULL);
    _exit(127);
}

/* Drain logs even with no cable. Retain only the latest telemetry. */
static char frame[128], audio[128], last[128];
static void drain(int fd)
{
    static char line[512];
    static unsigned used;
    char buf[4096];
    for (int i = 0; i < 32; ++i) {
        int n = read(fd, buf, sizeof buf);
        if (n <= 0) return;
        for (int j = 0; j < n; ++j) {
            if (buf[j] == '\n') {
                line[used] = 0;
                if (!strncmp(line, "panel ", 6) && line[6] >= '0' && line[6] <= '9')
                    snprintf(frame, sizeof frame, "%.127s", line);
                if (!strncmp(line, "codec: playback", 15) || !strncmp(line, "volume ", 7))
                    snprintf(audio, sizeof audio, "%.127s", line);
                if (used) snprintf(last, sizeof last, "%.127s", line);
                used = 0;
            } else if (used < sizeof line - 1) line[used++] = buf[j];
        }
    }
}

static int service(void)
{
    if (usb < 0) {
        usb = open("/dev/ttyGS0", O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
        struct termios t;
        if (usb >= 0 && !tcgetattr(usb, &t)) {
            cfmakeraw(&t);
            tcsetattr(usb, TCSANOW, &t);
        }
    }
    char c;
    while (usb >= 0 && read(usb, &c, 1) == 1) {
        if (c == '?')
            dprintf(usb, "native boot=%s cartridge=%s\n%s\n%s\n%s\nEND\n", source, name, frame, audio, last);
        if (c == '!') return 1;
    }
    return 0;
}

int main(void)
{
    if (getpid() != 1) return 1;
    mount("devtmpfs", "/dev", "devtmpfs", 0, NULL);
    mount("proc", "/proc", "proc", 0, NULL);
    mount("sysfs", "/sys", "sysfs", 0, NULL);
    mkdir("/dev/shm", 01777);
    chmod("/tmp", 0700);
    hwwdt_open();
    hwwdt_arm();
    signal(SIGPIPE, SIG_IGN);
    int null = open("/dev/null", O_RDWR);
    for (int i = 0; i < 3; ++i) dup2(null, i);
    FILE *cmd = fopen("/proc/cmdline", "r");
    char line[1024];
    if (cmd && fgets(line, sizeof line, cmd) && strstr(line, "onecart.native=card"))
        strcpy(source, "card");
    if (cmd) fclose(cmd);
    for (int i = 0; card(SLOT2, 3, "/disc", "ext4", MS_RDONLY); i++) {
        if (i >= 40) finish(1);
        usleep(100000);
    }
    for (int i = 0; i < 16; ++i) {
        char path[80];
        snprintf(path, sizeof path, "/dev/input/event%d", i);
        int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
        if (fd >= 0) keys[count++] = fd;
    }
    int logs[2];
    if (held(BTN_MODE) || cartridge() || pipe2(logs, O_CLOEXEC)) finish(1);
    swap_ram();
    pid_t child = fork();
    if (child < 0) finish(1);
    if (!child) play(logs[1]);
    close(logs[1]);
    fcntl(logs[0], F_SETFL, O_NONBLOCK);
    int power = 0, released = 0, stock = 0;
    for (;;) {
        hwwdt_feed();
        drain(logs[0]);
        int status;
        if (waitpid(child, &status, WNOHANG) == child) finish(status != 0);
        stock = service();
        if (!held(KEY_POWER)) {
            released = 1;
            power = 0;
        } else if (released) power++;
        if (stock || power >= 75) break;
        usleep(20000);
    }
    kill(child, SIGTERM);
    for (int i = 0; i < 100; i++) {
        drain(logs[0]);
        if (waitpid(child, NULL, WNOHANG) == child) finish(stock);
        usleep(20000);
    }
    kill(child, SIGKILL);
    waitpid(child, NULL, 0);
    finish(stock);
}
