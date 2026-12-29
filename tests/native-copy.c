#define _GNU_SOURCE
#include "native-slot.h"
#include <sys/statvfs.h>
#include <sys/stat.h>
#include <poll.h>
#include <zlib.h>

#define PART DISC_FILE ".partial"
static unsigned char buf[1024 * 1024];
static const off_t size = 2867822592LL;

static int receive(void *dst, size_t n)
{
    unsigned char *p = dst;
    while (n) {
        struct pollfd f = {.fd = 0, .events = POLLIN};
        if (poll(&f, 1, 15000) <= 0)
            return -1;
        ssize_t got = read(0, p, n);
        if (got <= 0)
            return -1;
        p += got;
        n -= got;
    }
    return 0;
}

static int copy(void)
{
    struct statvfs fs;
    if (statvfs("/disc", &fs))
        return 1;
    uint64_t space = fs.f_bavail * fs.f_frsize;
    printf("slot2 free=%llu\n", (unsigned long long)space);
    if (space < (uint64_t)size + 67108864 || !access(DISC_FILE, F_OK))
        return 2;
    printf("DISC SIZE\n");
    off_t total;
    if (receive(&total, sizeof total) || total != size)
        return 3;
    if (mkdir("/disc/onecart-b3", 0755) && errno != EEXIST)
        return 4;
    struct stat st;
    if (lstat("/disc/onecart-b3", &st) || !S_ISDIR(st.st_mode))
        return 5;
    int fd = open(PART, O_RDWR | O_CREAT | O_EXCL, 0644);
    if (fd < 0)
        return 6;
    int result = 7;
    for (off_t offset = 0; offset < size;) {
        size_t n = (size - offset) > (off_t)sizeof buf ? sizeof buf : (size_t)(size - offset);
        printf("DISC READ %lld %zu\n", (long long)offset, n);
        if (receive(buf, n) || write(fd, buf, n) != (ssize_t)n)
            goto done;
        offset += n;
        if (!(offset % 134217728))
            printf("Copied %lld MiB\n", (long long)offset >> 20);
    }
    if (fsync(fd) || lseek(fd, 0, SEEK_SET))
        goto done;
    posix_fadvise(fd, 0, 0, POSIX_FADV_DONTNEED);
    printf("DISC CRC\n");
    uint32_t expected, crc = 0;
    if (receive(&expected, 4))
        goto done;
    for (off_t off = 0; off < size;) {
        ssize_t n = read(fd, buf, sizeof buf);
        if (n <= 0)
            goto done;
        crc = crc32(crc, buf, n);
        off += n;
    }
    printf("Readback %08x host %08x\n", crc, expected);
    if (crc == expected && !renameat2(AT_FDCWD, PART, AT_FDCWD, DISC_FILE, RENAME_NOREPLACE))
        result = 0;
done:
    close(fd);
    if (result)
        unlink(PART);
    return result;
}

int main(void)
{
    setbuf(stdout, NULL);
    if (data_card(1))
        return 10;
    int status = copy();
    if (umount("/disc"))
        return 11;
    return status;
}
