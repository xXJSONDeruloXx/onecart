#include "audio.h"

#include <pthread.h>
#include <stdatomic.h>
#include <time.h>
#include <tinyalsa/asoundlib.h>

#include "cart.h"
#include "log.h"
#include "video.h"

double game_fps = 59.7275;
int fast_forward;
int vsync_paced;

/* set by the opening thread, used by the game loop */
static struct pcm *_Atomic pcm;
static double core_rate = 32768, out_rate = 48000;
static pthread_t audio_thread;
static int audio_thread_started;
static unsigned underruns;   /* audio gaps, logged with the frame times every half minute */
static double audio_wait_ms; /* time spent waiting for the sound card */
static double rate_adjust = 1;

void audio_set_core_rate(double rate) { core_rate = rate; }
int audio_ready(void) { return atomic_load_explicit(&pcm, memory_order_acquire) != NULL; }

void audio_take_stats(struct audio_stats *s)
{
    *s = (struct audio_stats){ underruns, audio_wait_ms, rate_adjust };
    underruns = 0;
    audio_wait_ms = 0;
}

static int audio_open(void)
{
    struct pcm_config c = { .channels = 2, .rate = 48000, .period_size = 512, .period_count = 4, .format = PCM_FORMAT_S16_LE,
                              .start_threshold = 1024 };  /* (tinyalsa's default, a full buffer, is never reached when the panel paces) */
    struct pcm *p = pcm_open(0, 0, PCM_OUT, &c);
    if (!p || !pcm_is_ready(p)) {
        logm("pcm: %s", p ? pcm_get_error(p) : "open failed");
        if (p) pcm_close(p);
        return -1;
    }
    out_rate = c.rate;
    atomic_store_explicit(&pcm, p, memory_order_release);
    return 0;
}

/* the codec's own mixer: the "DAC" / "Line Out" stages are kept at 0 dB so the software volume is the only control */
static void mixer_setup(void)
{
    struct mixer *m = mixer_open(0);
    if (!m) return;
    const char *names[] = { "DAC Playback Volume", "Line Out Playback Volume", "Speaker Playback Switch", "Line Out Playback Switch", "DAC Playback Switch", NULL };
    for (int i = 0; names[i]; i++) {
        struct mixer_ctl *c = mixer_get_ctl_by_name(m, names[i]);
        if (!c) continue;
        int n = mixer_ctl_get_num_values(c);
        for (int k = 0; k < n; k++) mixer_ctl_set_value(c, k, mixer_ctl_get_range_max(c));
    }
    mixer_close(m);
}

static void *audio_thread_main(void *unused)
{
    (void)unused;
    double t0 = now();
    mixer_setup();
    audio_open();
    logm("sound ready after %.0f ms", (now() - t0) * 1000);
    return NULL;
}

void audio_start(void)
{
    audio_thread_started = !pthread_create(&audio_thread, NULL, audio_thread_main, NULL);
}

void audio_stop(void)
{
    if (audio_thread_started) pthread_join(audio_thread, NULL);
    audio_thread_started = 0;
    struct pcm *p = atomic_exchange(&pcm, NULL);
    if (p) pcm_close(p);
}

/* When the panel paces the game (vsync_paced), the game runs at the panel's rate, not its own (59.73 fps): the sound is resampled by the
 * same small ratio, nudged by up to half a percent (inaudible) to keep the card's buffer half full, so writing it never blocks. */
static int16_t abuf[8192 * 2];
size_t audio_batch_cb(const int16_t *data, size_t frames)
{
    struct pcm *p = atomic_load_explicit(&pcm, memory_order_acquire);
    if (!p || fast_forward) return frames;
    unsigned int avail = 0;
    struct timespec ts;
    /* (after an underrun the stream is stopped and has no position) */
    int have_pos = !pcm_get_htimestamp(p, &avail, &ts);
    double step = core_rate / out_rate;
    if (vsync_paced) {
        double refresh_s = video_refresh_s();
        double adj = 1 / (game_fps * refresh_s);
        if (have_pos) {
            /* aim, just before each write, for room for this frame's sound plus a quarter buffer, and the rest queued: ~20 ms in hand
             * for a slow frame */
            double size = pcm_get_buffer_size(p), target = size * 0.75 - out_rate * refresh_s;
            double err = (size - avail - target) / (size / 2);
            if (err > 1) err = 1;
            if (err < -1) err = -1;
            adj *= 1 + 0.005 * err;
        }
        rate_adjust = adj;
        step *= adj;
    }
    static double pos;
    size_t n = 0;
    int gain = cfg.volume * cfg.volume;  /* 0..400, a rough loudness curve */
    double fade = tube < 0 ? 0 : tube;
    while (pos < frames && n < 8192) {
        size_t i = (size_t)pos;
        double f = pos - i;
        size_t j = i + 1 < frames ? i + 1 : i;
        for (int ch = 0; ch < 2; ch++) {
            double v = data[i * 2 + ch] * (1 - f) + data[j * 2 + ch] * f;
            v = v * gain / 400 * fade;
            abuf[n * 2 + ch] = (int16_t)v;
        }
        n++;
        pos += step;
    }
    pos -= frames;
    if (n) {
        /* the card's buffer ran dry since the last write: an audible gap */
        static int started;
        if (!have_pos ? started : avail >= pcm_get_buffer_size(p)) underruns++;
        started = 1;
        double w0 = now();
        pcm_writei(p, abuf, n);  /* blocks while the card's buffer is full: this paces emulation */
        audio_wait_ms += (now() - w0) * 1000;
    }
    return frames;
}

void audio_cb(int16_t l, int16_t r)
{
    int16_t s[2] = { l, r };
    audio_batch_cb(s, 1);
}
