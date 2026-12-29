/* RAM installer, restricted to the known RG28XX data card. */
#define _GNU_SOURCE
#include "native-slot.h"
#include <sys/stat.h>
#include <stdlib.h>

static void check(int error, const char *what)
{
    if (error) {
        perror(what);
        exit(1);
    }
}

static void install(const char *name)
{
    char src[128];
    snprintf(src, sizeof src, "/payload/%s", name);
    int in = open(src, O_RDONLY);
    check(in < 0, src);
    int out = open(name, O_CREAT | O_EXCL | O_RDWR, 0755);
    if (out < 0 && errno == EEXIST)
        out = open(name, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
    else if (out >= 0) {
        static char buf[131072];
        ssize_t n;
        while ((n = read(in, buf, sizeof buf)) > 0)
            check(write(out, buf, n) != n, name);
        check(n || fsync(out) || lseek(in, 0, SEEK_SET) || lseek(out, 0, SEEK_SET), name);
        posix_fadvise(out, 0, 0, POSIX_FADV_DONTNEED);
    }
    check(out < 0, name);
    struct stat st;
    check(fstat(out, &st), name);
    if (!S_ISREG(st.st_mode) || !(st.st_mode & S_IXUSR)) {
        fprintf(stderr, "Unexpected file type or mode for %s\n", name);
        exit(2);
    }
    static char a[131072], b[131072];
    ssize_t n;
    do {
        n = read(in, a, sizeof a);
        if (n < 0 || read(out, b, sizeof b) != n || memcmp(a, b, n)) {
            fprintf(stderr, "%s mismatch, refusing activation\n", name);
            exit(2);
        }
    } while (n);
    close(in);
    close(out);
    printf("verified %s\n", name);
}

int main(void)
{
    setbuf(stdout, NULL);
    check(data_card(1), "data card");
    int dir = open("/disc/onecart-b3", O_DIRECTORY | O_NOFOLLOW);
    check(dir < 0 || fchdir(dir), "cartridge");
    close(dir);
    struct stat st;
    if (lstat("game.iso", &st) || !S_ISREG(st.st_mode) || st.st_size != 2867822592LL)
        return 3;
    check(mkdir("saves", 0700) && errno != EEXIST, "saves");
    check(lstat("saves", &st) || !S_ISDIR(st.st_mode), "save directory");
    install("native_play");
    install("libb3render.so");
    install("cart");
    check(chdir("/disc"), "root");
    install("onecart-active");
    check(chdir("/") || umount("/disc"), "unmount");
    return 0;
}
