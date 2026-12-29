/* RAM-only kexec lab. Leave the system card unmounted. */
#define _GNU_SOURCE
#include "hwwdt.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/reboot.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

static void reset(void)
{
    hwwdt_reset_now();
    reboot(RB_AUTOBOOT);
    for (;;)
        pause();
}

int main(void)
{
    if (getpid() != 1)
        return 1;
    mount("devtmpfs", "/dev", "devtmpfs", 0, NULL);
    mount("proc", "/proc", "proc", 0, NULL);
    mount("sysfs", "/sys", "sysfs", 0, NULL);
    mkdir("/dev/shm", 01777);
    chmod("/tmp", 0700);
    hwwdt_open();
    hwwdt_arm();
    int usb = -1;
    for (int i = 0; i < 100 && usb < 0; i++) {
        usb = open("/dev/ttyGS0", O_RDWR | O_NOCTTY);
        if (usb < 0)
            usleep(50000);
    }
    if (usb < 0)
        reset();
    struct termios t;
    if (tcgetattr(usb, &t))
        reset();
    cfmakeraw(&t);
    if (tcsetattr(usb, TCSANOW, &t))
        reset();
    dup2(usb, 0);
    dup2(usb, 1);
    dup2(usb, 2);
    setenv("HOME", "/tmp", 1);
    setenv("XDG_RUNTIME_DIR", "/tmp", 1);
    setenv("VK_DRIVER_FILES", "/panfrost.json", 1);
    setenv("VK_LOADER_DEBUG", "warn,error", 1);
    setenv("PAN_I_WANT_A_BROKEN_VULKAN_DRIVER", "1", 1);
    setenv("MESA_SHADER_CACHE_DISABLE", "true", 1);
    setenv("SDL_LOGGING", "*=debug", 1);
    setenv("SDL_VIDEO_DRIVER", "offscreen", 1);
    setenv("ONECART_PANVK_TRIAL", "1", 1);
    if (!access("/lib/panel.so", F_OK))
        setenv("LD_PRELOAD", "/lib/panel.so", 1);
    setenv("SDL_GPU_DRIVER", "vulkan", 1);
    setenv("SDL_AUDIO_DRIVER", "alsa", 1);
    setenv("SDL_AUDIO_ALSA_DEFAULT_PLAYBACK_DEVICE", "hw:0,0", 1);
    setenv("B3GFX_TRACE", "1", 1);
    /* Only accept the test options, never arbitrary environment entries. */
    int deadline = TRIAL_SECONDS;
    FILE *cmdline = fopen("/proc/cmdline", "r");
    char word[320];
    while (cmdline && fscanf(cmdline, "%319s", word) == 1) {
        if (!strcmp(word, "trialrace"))
            setenv("ONECART_RACE", "1", 1);
        if (!strncmp(word, "trialkeys=", 10) && strspn(word + 10, "0123456789:,") == strlen(word + 10))
            setenv("ONECART_KEYS", word + 10, 1);
        if (!strncmp(word, "trialtime=", 10) && atoi(word + 10) >= 10 && atoi(word + 10) <= 600) {
            deadline = atoi(word + 10) + 35;
            setenv("ONECART_SECONDS", word + 10, 1);
        }
    }
    if (cmdline)
        fclose(cmdline);
    /* Wait until the host has reopened the serial device after kexec. */
    for (int i = 0; i < 30; i++) {
        hwwdt_feed();
        dprintf(1, "NATIVE READY\n");
        usleep(500000);
        int n = 0;
        if (!ioctl(0, FIONREAD, &n) && n > 0) {
            char c;
            if (read(0, &c, 1) == 1 && c == '!')
                break;
        }
        if (i == 29)
            reset();
    }
    pid_t child = fork();
    if (child == 0) {
        execl("/cart", "cart", NULL);
        perror("cart");
        _exit(127);
    }
    int status = 0;
    for (int i = 0; child > 0 && i < deadline; i++) {
        hwwdt_feed();
        if (waitpid(child, &status, WNOHANG) == child) {
            dprintf(1, "NATIVE EXIT %d\n", status);
            sleep(1);
            reset();
        }
        sleep(1);
    }
    dprintf(1, "\nNATIVE TIMEOUT\n");
    reset();
}
