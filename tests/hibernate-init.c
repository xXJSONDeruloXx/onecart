/* QEMU lab PID 1. The game and the dedicated swap partition are external to
 * the firmware. Resume before mounting anything from the previous boot. */
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/swap.h>
#include <sys/sysmacros.h>
#include <sys/wait.h>
#include <unistd.h>

static void fail(const char *why)
{
    perror(why);
    reboot(RB_POWER_OFF);
    _exit(1);
}

static int put(const char *path, const char *value)
{
    int fd = open(path, O_WRONLY);
    if (fd < 0) fail(path);
    int ok = write(fd, value, strlen(value)) == (ssize_t)strlen(value);
    close(fd);
    return ok;
}

int main(void)
{
    setbuf(stdout, NULL);
    if (mount("devtmpfs", "/dev", "devtmpfs", 0, NULL) ||
        mount("proc", "/proc", "proc", 0, NULL) ||
        mount("sysfs", "/sys", "sysfs", 0, NULL)) fail("mount");
    struct stat st;
    for (int i = 0; i < 500 && stat("/dev/vda2", &st); ++i) usleep(10000);
    if (stat("/dev/vda2", &st)) fail("swap partition");
    char dev[40];
    snprintf(dev, sizeof dev, "%u:%u", major(st.st_rdev), minor(st.st_rdev));
    printf("lab: checking %s for a previous session\n", dev);
    put("/sys/power/resume", dev);
    if (swapon("/dev/vda2", 0)) fail("swapon");
    if (!put("/sys/power/disk", "shutdown")) fail("shutdown mode");
    if (!put("/sys/power/image_size", "0")) fail("minimize snapshot");
    if (mount("/dev/vda1", "/card", "ext4", MS_RDONLY, "noload")) fail("game disk");
    if (symlink("/card/lib", "/lib")) fail("runtime");
    mkdir("/tmp", 0755);
    pid_t game = fork();
    if (game < 0) fail("fork");
    if (!game) {
        setenv("SDL_VIDEODRIVER", "dummy", 1);
        setenv("SDL_AUDIODRIVER", "dummy", 1);
        setenv("SDL_RENDER_DRIVER", "software", 1);
        setenv("LD_PRELOAD", "/lib/observe.so", 1);
        setenv("HOME", "/tmp", 1);
        if (chdir("/card")) _exit(1);
        execl("./game", "./game", (char *)NULL);
        perror("exec");
        _exit(1);
    }
    printf("lab: launched pid=%d\n", game);
    for (int cycle = 1; cycle <= 3; ++cycle) {
        int status = 0;
        if (waitpid(game, &status, WUNTRACED) != game || !WIFSTOPPED(status) || WSTOPSIG(status) != SIGSTOP) {
            printf("lab: unexpected game exit %d\n", status);
            fail("waitpid");
        }
        usleep(100000);  /* drain the emulated UART before suspending it */
        if (cycle == 3) break;
        printf("lab: hibernate cycle=%d\n", cycle);
        if (!put("/sys/power/state", "disk")) fail("hibernate");
        printf("lab: restored cycle=%d pid=%d\n", cycle, game);
        if (kill(game, SIGCONT)) fail("continue");
    }
    puts("lab: PASS");
    usleep(100000);
    kill(game, SIGKILL);
    waitpid(game, NULL, 0);
    umount("/card");
    reboot(RB_POWER_OFF);
    return 1;
}
