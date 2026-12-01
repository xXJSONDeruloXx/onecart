#define _GNU_SOURCE
#include "storage.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

void *slurp(const char *path, size_t *size)
{
    if (size) *size = 0;
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return NULL;
    struct stat st;
    char *buf = NULL;
    if (!fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_size > 0 && (buf = malloc(st.st_size + 1))) {
        buf[st.st_size] = 0;
        size_t got = 0, n = st.st_size;
        while (got < n) {
            ssize_t r = read(fd, buf + got, n - got);
            if (r < 0 && errno == EINTR) continue;
            if (r <= 0) break;
            got += r;
        }
        if (got != n) { free(buf); buf = NULL; }
        else if (size) *size = n;
    }
    close(fd);
    return buf;
}

int store(const char *path, const void *data, size_t size)
{
    char tmp[600];
    if (snprintf(tmp, sizeof tmp, "%s.%d.tmp", path, (int)getpid()) >= (int)sizeof tmp) { errno = ENAMETOOLONG; return -1; }
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) return -1;
    const char *p = data;
    size_t left = size;
    int err = 0;
    while (left && !err) {
        ssize_t w = write(fd, p, left);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) { err = w < 0 ? errno : EIO; break; }
        p += w;
        left -= w;
    }
    /* a card that fails here (full, pulled, remounted read-only after an error) must not have its old file replaced */
    if (!err && fsync(fd)) err = errno;
    if (close(fd) && !err) err = errno;
    if (!err && rename(tmp, path)) err = errno;
    if (err) {
        unlink(tmp);
        errno = err;
        return -1;
    }
    char dir[600];
    snprintf(dir, sizeof dir, "%s", path);
    char *slash = strrchr(dir, '/');
    if (slash) *slash = 0;
    else snprintf(dir, sizeof dir, ".");
    int dfd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dfd >= 0) { fsync(dfd); close(dfd); }
    return 0;
}

int find_rom(const char *dir, char *rom, size_t rom_n, char *sav, size_t sav_n, char *state, size_t state_n)
{
    static const char *exts[] = { ".gba", ".gbc", ".gb", NULL };
    DIR *d = opendir(dir);
    if (!d) return -1;
    struct dirent *e;
    char best[256] = "";
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        const char *dot = strrchr(e->d_name, '.');
        if (!dot) continue;
        for (int i = 0; exts[i]; i++)
            if (!strcasecmp(dot, exts[i]) && (!best[0] || strcmp(e->d_name, best) < 0)) snprintf(best, sizeof best, "%s", e->d_name);
    }
    closedir(d);
    if (!best[0]) return -1;
    snprintf(rom, rom_n, "%s/%s", dir, best);
    char base[512];
    snprintf(base, sizeof base, "%s", rom);
    char *dot = strrchr(base, '.');
    if (dot) *dot = 0;
    snprintf(sav, sav_n, "%s.sav", base);
    snprintf(state, state_n, "%s.state", base);
    return 0;
}
