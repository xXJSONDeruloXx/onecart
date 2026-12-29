/* Native PS2 port trial. Disc and system cards remain read-only/unmounted.
 * Game-created files live in /tmp for this run. */
#define _GNU_SOURCE
#include "native-slot.h"
#include <sys/stat.h>
#include <sys/wait.h>
#include <stdlib.h>
#include <sys/swap.h>
#include <sys/sysinfo.h>
#include <sys/klog.h>

static void gpu_log(void)
{
    static char buf[65536];
    int n = klogctl(3, buf, sizeof buf - 1);
    if (n <= 0)
        return;
    buf[n] = 0;
    int lines = 0;
    for (char *p = strtok(buf, "\n"); p && lines < 12; p = strtok(NULL, "\n")) {
        if (strstr(p, "panfrost") || strstr(p, "gpu fault")) {
            printf("gpu: %.220s\n", p);
            ++lines;
        }
    }
}

static int swap_ram(void)
{
    /* A fresh 512 MiB virtual swap area on the kernel's RAM-only device. */
    int cfg = open("/sys/block/zram0/disksize", O_WRONLY);
    if (cfg < 0)
        return -1;
    int ok = write(cfg, "536870912", 9) == 9;
    close(cfg);
    if (!ok || sysconf(_SC_PAGESIZE) != 4096)
        return -1;
    int fd = open("/dev/zram0", O_WRONLY);
    if (fd < 0)
        return -1;
    uint32_t header[1024] = {0};
    header[256] = 1;
    header[257] = 131071;
    memcpy((char *)header + 4086, "SWAPSPACE2", 10);
    ok = write(fd, header, sizeof header) == sizeof header;
    close(fd);
    return ok ? swapon("/dev/zram0", 0) : -1;
}

static void memory(pid_t game)
{
    char path[80];
    snprintf(path, sizeof path, "/proc/%d/statm", game);
    FILE *f = fopen(path, "r");
    unsigned long pages = 0;
    if (f) {
        if (fscanf(f, "%*u %lu", &pages) != 1)
            pages = 0;
        fclose(f);
    }
    struct sysinfo s;
    if (!sysinfo(&s))
        printf("memory: resident %lu free %lu swap used %lu MiB\n", pages / 256, s.freeram * s.mem_unit >> 20,
               (s.totalswap - s.freeswap) * s.mem_unit >> 20);
}

int main(void)
{
    setbuf(stdout, NULL);
    if (swap_ram())
        perror("zram");
    if (data_card(0))
        return 1;
    struct stat st;
    if (stat(DISC_FILE, &st) || st.st_size != 2867822592LL) {
        fprintf(stderr, "Expected US disc at %s\n", DISC_FILE);
        return 2;
    }
    pid_t game = fork();
    if (game < 0)
        return 3;
    if (!game) {
        int null = open("/dev/null", O_RDONLY);
        if (null < 0 || dup2(null, 0) < 0 || chdir("/tmp"))
            _exit(126);
        setenv("B3_NO_USER_SETTINGS", "1", 1);
        setenv("B3NATIVE_RUN_LOG", "0", 1);
        setenv("B3NATIVE_PAGE_LOG", "1", 1);
        setenv("B3_GPU_MARKS", "0", 1);
        if (getenv("ONECART_RACE"))
            setenv("B3_PERF_LOG", "/tmp/perf", 1);
        setenv("B3_PIPELINE_WARM", "0", 1);
        setenv("B3_CAR_REFLECTIONS", "off", 1);
        setenv("B3_LOADCACHE", "0", 1);
        setenv("B3_UPLOAD_BATCH", "0", 1);
        setenv("MALLOC_ARENA_MAX", "2", 1);
        setenv("MALLOC_TRIM_THRESHOLD_", "131072", 1);
        char *keys = getenv("ONECART_KEYS");
        /* Timed smoke test on a fresh RAM profile. Start skips the three
         * movies. Down selects New Profile, then Single Event. Confirm
         * advances through car selection and the first-race tutorials. */
        if (getenv("ONECART_RACE"))
            keys = "500:41:1,510:41:0,850:41:1,860:41:0,1200:41:1,1210:41:0,1500:41:1,1510:41:0,"
                   "2000:81:1,2010:81:0,2200:29:1,2210:29:0,2700:29:1,2710:29:0,3900:29:1,3910:29:0,"
                   "4400:81:1,4410:81:0,4600:29:1,4610:29:0,5000:29:1,5010:29:0,5400:29:1,5410:29:0,"
                   "5900:29:1,5910:29:0,6400:29:1,6410:29:0,6900:29:1,6910:29:0,7400:29:1";
        char *seconds = getenv("ONECART_SECONDS");
        char *args[] = {"native_play",
                        "--game",
                        DISC_FILE,
                        "--render-lib",
                        "/lib/libb3render.so",
                        "--quit-after",
                        seconds ? seconds : "85",
                        "--render-args",
                        "--size 320x240 --msaa 1 --no-effects --driver vulkan --no-sun --no-bloom --no-blur "
                        "--no-specular --no-reflection --no-room-env --car-reflections off --movie-fill black",
                        keys ? "--keys" : NULL,
                        keys,
                        NULL};
        execv("/native_play", args);
        perror("exec");
        _exit(127);
    }
    int status;
    for (;;) {
        pid_t result = waitpid(game, &status, WNOHANG);
        if (result < 0)
            return 4;
        if (result)
            break;
        memory(game);
        const char *counters[] = {"/sys/devices/system/cpu/cpufreq/policy0/scaling_cur_freq",
                                  "/sys/class/devfreq/1800000.gpu/cur_freq",
                                  "/sys/class/thermal/thermal_zone0/temp"};
        unsigned long values[3] = {0};
        for (int i = 0; i < 3; ++i) {
            FILE *f = fopen(counters[i], "r");
            if (f) {
                if (fscanf(f, "%lu", &values[i]) != 1)
                    values[i] = 0;
                fclose(f);
            }
        }
        printf("clocks: CPU %lu MHz GPU %lu MHz SoC %lu C\n", values[0] / 1000, values[1] / 1000000, values[2] / 1000);
        sleep(4);
    }
    printf("\ngame status=%d\n", status);
    FILE *perf = fopen("/tmp/perf", "r");
    if (perf) {
        char line[4096];
        unsigned sample = 0;
        while (fgets(line, sizeof line, perf))
            if (line[0] == '#' || ++sample % 5 == 0)
                printf("perf %s", line);
        fclose(perf);
    }
    gpu_log();
    const char *files[] = {"/tmp/early.bgra", "/tmp/middle.bgra", "/tmp/frame.bgra"};
    for (int i = 0; i < 3; i++) {
        int frame = open(files[i], O_RDONLY);
        if (frame < 0)
            continue;
        static char pixels[320 * 240 * 4];
        if (read(frame, pixels, sizeof pixels) == sizeof pixels) {
            printf("PANEL CHUNKS%s\n", i == 0 ? " early" : i == 1 ? " middle" : "");
            size_t sent = 0;
            while (sent < sizeof pixels) {
                char next;
                if (read(0, &next, 1) != 1 || next != '+')
                    return 7;
                size_t end = sent + 15360;
                while (sent < end) {
                    ssize_t n = write(1, pixels + sent, end - sent);
                    if (n <= 0)
                        return 7;
                    sent += n;
                }
            }
        }
        close(frame);
    }
    if (umount("/disc"))
        return 5;
    return status ? 6 : 0;
}
