#include "saves.h"

#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "cart.h"
#include "libretro.h"
#include "log.h"
#include "storage.h"

#define RETRY_SECONDS 5

int save_state(const char *path)
{
    size_t n = retro_serialize_size();
    void *buf = malloc(n);
    if (!buf) return -1;
    int ok = retro_serialize(buf, n);
    int err = ok && store(path, buf, n) ? errno : 0;
    if (err) ok = 0;
    free(buf);
    logm("state -> %s: %s", path, ok ? "ok" : err ? strerror(err) : "FAILED");
    return ok ? 0 : -1;
}

/* the core refuses a state of the wrong size or format; on a refusal the game carries on from where it was */
int load_state(const char *path)
{
    size_t n;
    void *buf = slurp(path, &n);
    if (!buf) return -1;
    int ok = retro_unserialize(buf, n);
    free(buf);
    logm("state <- %s: %s", path, ok ? "ok" : "FAILED");
    return ok ? 0 : -1;
}

void load_sram(void)
{
    size_t n = retro_get_memory_size(RETRO_MEMORY_SAVE_RAM), got;
    void *p = retro_get_memory_data(RETRO_MEMORY_SAVE_RAM);
    void *buf = slurp(sav, &got);
    if (buf && p && n) memcpy(p, buf, got < n ? got : n);
    free(buf);
}

/* ---------------------------------------------------------------- the writer thread */

/* Card writes during play are done on this thread, from copies, so the game never waits for the card (each would cost frames and
 * audio). Everything below is guarded by wr_lock. */
static pthread_mutex_t wr_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wr_cond = PTHREAD_COND_INITIALIZER;
static void *wr_sram, *wr_state;
static size_t wr_sram_n, wr_state_n;
static struct settings wr_cfg;
static int wr_ini, wr_busy, wr_started, wr_final;
static atomic_int failing;

int save_failing(void) { return atomic_load(&failing); }

/* a failed write goes back in the queue unless something newer is already waiting there or the session is ending */
static void requeue(void **slot, size_t *slot_n, void *data, size_t n)
{
    if (!*slot && !wr_final) { *slot = data; *slot_n = n; }
    else free(data);
}

static void wait_before_retry(void)
{
    struct timespec dl;
    clock_gettime(CLOCK_REALTIME, &dl);
    dl.tv_sec += RETRY_SECONDS;
    while (!wr_final && pthread_cond_timedwait(&wr_cond, &wr_lock, &dl) != ETIMEDOUT)
        ;
}

static void *writer(void *unused)
{
    (void)unused;
    pthread_mutex_lock(&wr_lock);
    for (;;) {
        while (!wr_sram && !wr_state && !wr_ini) pthread_cond_wait(&wr_cond, &wr_lock);
        void *s = wr_sram, *st = wr_state;
        size_t sn = wr_sram_n, stn = wr_state_n;
        int ini_too = wr_ini;
        struct settings c = wr_cfg;
        wr_sram = wr_state = NULL;
        wr_ini = 0;
        wr_busy = 1;
        pthread_mutex_unlock(&wr_lock);

        int s_err = 0, st_err = 0, ini_err = 0;
        if (s) {
            s_err = store(sav, s, sn) ? errno : 0;
            if (s_err) logm("battery save -> %s: %s", sav, strerror(s_err));
            else { logm("battery save written"); free(s); s = NULL; }
        }
        if (st) {
            st_err = store(state, st, stn) ? errno : 0;
            if (st_err) logm("autosave -> %s: %s", state, strerror(st_err));
            else { free(st); st = NULL; }
        }
        if (ini_too && settings_write(ini, &c)) {
            ini_err = errno;
            logm("settings -> settings.ini: %s", strerror(ini_err));
        }
        atomic_store(&failing, s_err || st_err);

        pthread_mutex_lock(&wr_lock);
        if (s) requeue(&wr_sram, &wr_sram_n, s, sn);
        if (st) requeue(&wr_state, &wr_state_n, st, stn);
        if (ini_err && !wr_ini && !wr_final) { wr_ini = 1; wr_cfg = c; }
        wr_busy = 0;
        pthread_cond_broadcast(&wr_cond);
        if (s_err || st_err || ini_err) wait_before_retry();
    }
    return NULL;
}

void write_later(const void *sram, size_t sram_n, void *state_buf, size_t state_n, int settings_too)
{
    void *copy = NULL;
    if (sram && (copy = malloc(sram_n))) memcpy(copy, sram, sram_n);
    pthread_mutex_lock(&wr_lock);
    if (!wr_started) {
        pthread_t t;
        wr_started = !pthread_create(&t, NULL, writer, NULL);
        if (wr_started) pthread_detach(t);
    }
    if (copy) { free(wr_sram); wr_sram = copy; wr_sram_n = sram_n; }
    if (state_buf) { free(wr_state); wr_state = state_buf; wr_state_n = state_n; }
    if (settings_too) { wr_ini = 1; wr_cfg = cfg; }
    pthread_cond_broadcast(&wr_cond);
    pthread_mutex_unlock(&wr_lock);
}

void writer_flush(void)
{
    pthread_mutex_lock(&wr_lock);
    wr_final = 1;
    pthread_cond_broadcast(&wr_cond);
    while (wr_started && (wr_sram || wr_state || wr_ini || wr_busy)) pthread_cond_wait(&wr_cond, &wr_lock);
    pthread_mutex_unlock(&wr_lock);
}

/* ---------------------------------------------------------------- rewind: a ring of snapshots taken every few frames */

static uint8_t *rw_ring;
static size_t state_size;
static int rw_slots, rw_head, rw_count;

void rewind_init(void)
{
    state_size = retro_serialize_size();
    rw_slots = cfg.rewind_every > 0 ? cfg.rewind_seconds * 60 / cfg.rewind_every : 0;
    if (rw_slots <= 0 || !state_size) return;
    size_t want = (size_t)rw_slots * state_size;
    if (want > 160u << 20) { rw_slots = (160u << 20) / state_size; want = (size_t)rw_slots * state_size; }
    rw_ring = malloc(want);
    if (!rw_ring) rw_slots = 0;
    logm("rewind: %d snapshots of %zu bytes", rw_slots, state_size);
}

void rewind_push(void)
{
    if (!rw_ring) return;
    retro_serialize(rw_ring + (size_t)rw_head * state_size, state_size);
    rw_head = (rw_head + 1) % rw_slots;
    if (rw_count < rw_slots) rw_count++;
}

int rewind_pop(void)
{
    if (!rw_ring || !rw_count) return -1;
    rw_head = (rw_head - 1 + rw_slots) % rw_slots;
    rw_count--;
    retro_unserialize(rw_ring + (size_t)rw_head * state_size, state_size);
    return 0;
}
