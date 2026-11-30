#include "device.h"

#include <dirent.h>
#include <stdio.h>
#include <string.h>

#include "cart.h"

static char bl_path[256];
static int bl_max;
static char battery_dir[300];

void backlight_find(void)
{
    DIR *d = opendir("/sys/class/backlight");
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)))
        if (e->d_name[0] != '.') {
            char p[300];
            snprintf(p, sizeof p, "/sys/class/backlight/%s/max_brightness", e->d_name);
            FILE *f = fopen(p, "r");
            if (f) { if (fscanf(f, "%d", &bl_max) != 1) bl_max = 0; fclose(f); }
            snprintf(bl_path, sizeof bl_path, "/sys/class/backlight/%s/brightness", e->d_name);
            break;
        }
    closedir(d);
}

void backlight_apply(void)
{
    if (!bl_path[0] || bl_max <= 0) return;
    int v = cfg.brightness < 1 ? 1 : cfg.brightness;
    int level = bl_max * v * v / 400;  /* perceptual curve */
    if (level < 1) level = 1;
    FILE *f = fopen(bl_path, "w");
    if (f) { fprintf(f, "%d\n", level); fclose(f); }
}

static void battery_find(void)
{
    DIR *d = opendir("/sys/class/power_supply");
    struct dirent *e;
    if (!d) return;
    while ((e = readdir(d))) {
        char p[300], type[32] = "";
        snprintf(p, sizeof p, "/sys/class/power_supply/%s/type", e->d_name);
        FILE *f = fopen(p, "r");
        if (!f) continue;
        if (fgets(type, sizeof type, f) && !strncmp(type, "Battery", 7))
            snprintf(battery_dir, sizeof battery_dir, "/sys/class/power_supply/%s", e->d_name);
        fclose(f);
    }
    closedir(d);
}

void battery_text(char *out, size_t n)
{
    char p[340], cap[16] = "", status[32] = "";
    if (!battery_dir[0]) battery_find();
    snprintf(p, sizeof p, "%s/capacity", battery_dir);
    FILE *f = fopen(p, "r");
    if (f) { if (!fgets(cap, sizeof cap, f)) cap[0] = 0; fclose(f); }
    snprintf(p, sizeof p, "%s/status", battery_dir);
    f = fopen(p, "r");
    if (f) { if (!fgets(status, sizeof status, f)) status[0] = 0; fclose(f); }
    cap[strcspn(cap, "\n")] = 0;
    if (!cap[0]) { snprintf(out, n, "BATTERY ?"); return; }
    snprintf(out, n, "BATTERY %s%%%s", cap, !strncmp(status, "Charging", 8) ? ", CHARGING" : !strncmp(status, "Full", 4) ? ", FULL" : "");
}
