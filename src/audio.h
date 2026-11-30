/* Sound: ALSA at the card's rate, resampled from the core's. The codec takes most of a second to power up, so it is opened on its own
 * thread while the game starts (paced by the clock until then). */
#pragma once
#include <stddef.h>
#include <stdint.h>

extern double game_fps;   /* the core's frame rate */
extern int fast_forward;  /* no sound while set */
extern int vsync_paced;   /* the panel paces the game: the sound is resampled to the panel's rate */

void audio_set_core_rate(double rate);
void audio_start(void);
/* the card is open */
int audio_ready(void);
/* waits for the opening thread and closes the card */
void audio_stop(void);

size_t audio_batch_cb(const int16_t *data, size_t frames);
void audio_cb(int16_t l, int16_t r);

struct audio_stats { unsigned underruns; double wait_ms, rate_adjust; };
/* the counters since the last call, which resets them */
void audio_take_stats(struct audio_stats *s);
