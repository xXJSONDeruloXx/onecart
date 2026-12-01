#include "update.h"

#include <dirent.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "font.h"
#include "hwwdt.h"
#include "log.h"
#include "storage.h"
#include "video.h"

#define LOGO_BLUE 0x1f00cc
#define MAX_FILES 256

struct entry { const char *name; size_t name_n; const uint8_t *data; size_t size; };

static uint32_t rd16(const uint8_t *p) { return p[0] | p[1] << 8; }
static uint32_t rd32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

static uint32_t crc32(const uint8_t *p, size_t n)
{
    static uint32_t table[256];
    if (!table[1])
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
    uint32_t c = 0xffffffff;
    while (n--) c = table[(c ^ *p++) & 0xff] ^ (c >> 8);
    return c ^ 0xffffffff;
}

/* a name an update may write: a file under onecart/boot/ or onecart/extlinux/, and nothing that climbs out of them */
static int allowed(const char *name, size_t n)
{
    if (n >= 200 || memchr(name, '\\', n) || memchr(name, 0, n)) return 0;
    int boot = n > 13 && !strncmp(name, "onecart/boot/", 13), entries = n > 17 && !strncmp(name, "onecart/extlinux/", 17);
    if (!boot && !entries) return 0;
    for (size_t i = 0; i + 1 < n; i++)
        if (name[i] == '.' && name[i + 1] == '.') return 0;
    return 1;
}

/* The zip's files, all checked before anything is written: stored (the release's zips are not compressed), whole, each matching its CRC,
 * and the kernel among them. Their number, or -1 with why. */
static int read_zip(const uint8_t *z, size_t n, struct entry *e, int max, const char **why)
{
    *why = "not a zip";
    if (n < 22) return -1;
    size_t eocd = 0, lo = n > 22 + 65535 ? n - 22 - 65535 : 0;
    int found = 0;
    for (size_t i = n - 21; i-- > lo;)
        if (rd32(z + i) == 0x06054b50) { eocd = i; found = 1; break; }
    if (!found) return -1;
    unsigned count = rd16(z + eocd + 10);
    size_t off = rd32(z + eocd + 16);
    int k = 0;
    *why = "cut short";
    for (unsigned i = 0; i < count; i++) {
        if (off + 46 > n || rd32(z + off) != 0x02014b50) return -1;
        const uint8_t *c = z + off;
        unsigned method = rd16(c + 10);
        uint32_t crc = rd32(c + 16);
        size_t csize = rd32(c + 20), usize = rd32(c + 24), nlen = rd16(c + 28), lho = rd32(c + 42);
        const char *name = (const char *)c + 46;
        if (off + 46 + nlen > n) return -1;
        off += 46 + nlen + rd16(c + 30) + rd16(c + 32);
        if (nlen && name[nlen - 1] == '/') continue;   /* a folder */
        if (!allowed(name, nlen)) { *why = "a file outside onecart/boot and onecart/extlinux"; return -1; }
        if (method != 0 || csize != usize) { *why = "compressed (not a release's update zip)"; return -1; }
        if (lho + 30 > n || rd32(z + lho) != 0x04034b50) return -1;
        size_t data = lho + 30 + rd16(z + lho + 26) + rd16(z + lho + 28);
        if (data + usize > n) return -1;
        if (crc32(z + data, usize) != crc) { *why = "damaged (a file does not match its checksum)"; return -1; }
        if (k == max) { *why = "too many files"; return -1; }
        e[k++] = (struct entry){ name, nlen, z + data, usize };
        hwwdt_feed();
    }
    for (int i = 0; i < k; i++)
        if (e[i].name_n == 22 && !memcmp(e[i].name, "onecart/boot/Image.lz4", 22)) return k;
    *why = "no kernel in it";
    return -1;
}

static void fill(int x, int y, int w, int h, uint32_t color)
{
    for (int yy = y < 0 ? 0 : y; yy < y + h && yy < lh; yy++)
        for (int xx = x < 0 ? 0 : x; xx < x + w && xx < lw; xx++) frame_buf[yy * lw + xx] = color;
}

/* the title white on the logo's blue, a line under it, and a progress bar while files are written */
static void screen(const char *title, const char *line, int done, int total)
{
    memset(frame_buf, 0, sizeof frame_buf);
    int k = lw >= 600 ? 4 : 3, y = lh / 2 - 60;
    int tw = (int)strlen(title) * 6 * k - k;
    fill((lw - tw) / 2 - 3 * k, y - 2 * k, tw + 6 * k, 11 * k, LOGO_BLUE);
    draw_text(frame_buf, lw, lh, (lw - tw) / 2, y, k, 0xffffff, title);
    y += 11 * k + 20;
    int lw2 = (int)strlen(line) * 12 - 2;
    draw_text(frame_buf, lw, lh, (lw - lw2) / 2, y, 2, 0xe0e0e8, line);
    if (total > 0) {
        int bw = lw * 2 / 3, bx = (lw - bw) / 2, by = y + 40;
        fill(bx - 3, by - 3, bw + 6, 24, 0xffffff);
        fill(bx, by, bw, 18, 0x000000);
        fill(bx, by, bw * done / total, 18, LOGO_BLUE);
    }
    blit(frame_buf);
}

static void hold(double seconds)
{
    for (double t = 0; t < seconds; t += 0.25) { hwwdt_feed(); usleep(250000); }
}

int update_from_card(const char *card)
{
    DIR *d = opendir(card);
    if (!d) return 0;
    char name[256] = "";
    struct dirent *de;
    while ((de = readdir(d))) {
        size_t l = strlen(de->d_name);
        if (l > 11 && !strncasecmp(de->d_name, "onecart", 7) && !strcasecmp(de->d_name + l - 4, ".zip")) {
            snprintf(name, sizeof name, "%s", de->d_name);
            break;
        }
    }
    closedir(d);
    if (!name[0]) return 0;

    /* the version from the release's file name, onecart-v0.3.1.update.zip */
    char version[32] = "", title[64];
    const char *v = strchr(name, '-');
    if (v) {
        v++;
        const char *end = strstr(v, ".update");
        if (!end) end = strstr(v, ".zip");
        size_t len = end ? (size_t)(end - v) : 0, ddr = strcspn(v, "_");
        if (ddr < len) len = ddr;
        if (len < sizeof version) snprintf(version, sizeof version, "%.*s", (int)len, v);
    }
    snprintf(title, sizeof title, "UPDATING ONECART%s%s", version[0] ? " " : "", version);
    char zip[600];
    snprintf(zip, sizeof zip, "%s/%s", card, name);
    logm("update: %s", zip);
    screen(title, "CHECKING THE UPDATE", 0, 0);

    size_t n = 0;
    uint8_t *z = slurp(zip, &n);
    static struct entry e[MAX_FILES];
    const char *why = "unreadable";
    int count = z ? read_zip(z, n, e, MAX_FILES, &why) : -1;
    if (count < 0) {
        /* renamed, so the next power-on goes straight to the game */
        char failed[620];
        snprintf(failed, sizeof failed, "%s.failed", zip);
        rename(zip, failed);
        sync();
        logm("update: %s is %s; nothing installed, renamed to %s", name, why, failed);
        screen("UPDATE NOT INSTALLED", "THE FILE IS DAMAGED: DOWNLOAD IT AGAIN", 0, 0);
        hold(5);
        free(z);
        return 0;
    }
    for (int i = 0; i < count; i++) {
        char path[700];
        snprintf(path, sizeof path, "%s/%.*s", card, (int)e[i].name_n, e[i].name);
        for (char *s = strchr(path + strlen(card) + 1, '/'); s; s = strchr(s + 1, '/')) { *s = 0; mkdir(path, 0755); *s = '/'; }
        if (store(path, e[i].data, e[i].size)) {
            /* the zip stays: the next power-on tries again */
            logm("update: %s: %s", path, strerror(errno));
            screen("UPDATE NOT FINISHED", "THE CARD REFUSED A WRITE: CHECK IT", i, count);
            hold(5);
            free(z);
            return 0;
        }
        hwwdt_feed();
        screen(title, "DO NOT POWER OFF", i + 1, count);
    }
    free(z);
    unlink(zip);
    sync();
    logm("update: %d files installed from %s", count, name);
    screen(version[0] ? version : "UPDATED", "UPDATED: RESTARTING", count, count);
    hold(1.5);
    return 1;
}
