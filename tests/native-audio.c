/* Configure the same playback path as src/audio.c. Gain is per SDL device. */
#include <SDL3/SDL.h>
#include <alsa/asoundlib.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <linux/input.h>
#include <stdatomic.h>
#include <unistd.h>

static _Atomic SDL_AudioDeviceID output;
static atomic_int level;

static void mixer(void)
{
    snd_ctl_t *ctl;
    if (snd_ctl_open(&ctl, "hw:0", 0))
        return;
    const char *names[] = {"DAC Playback Volume", "Line Out Playback Volume", "Speaker Playback Switch",
                           "Line Out Playback Switch", "DAC Playback Switch"};
    snd_ctl_elem_info_t *info;
    snd_ctl_elem_value_t *value;
    snd_ctl_elem_info_alloca(&info);
    snd_ctl_elem_value_alloca(&value);
    for (unsigned i = 0; i < SDL_arraysize(names); ++i) {
        snd_ctl_elem_info_clear(info);
        snd_ctl_elem_info_set_interface(info, SND_CTL_ELEM_IFACE_MIXER);
        snd_ctl_elem_info_set_name(info, names[i]);
        if (snd_ctl_elem_info(ctl, info))
            continue;
        snd_ctl_elem_value_clear(value);
        snd_ctl_elem_value_set_numid(value, snd_ctl_elem_info_get_numid(info));
        for (unsigned k = 0; k < snd_ctl_elem_info_get_count(info); ++k) {
            if (snd_ctl_elem_info_get_type(info) == SND_CTL_ELEM_TYPE_BOOLEAN)
                snd_ctl_elem_value_set_boolean(value, k, 1);
            else
                snd_ctl_elem_value_set_integer(value, k, snd_ctl_elem_info_get_max(info));
        }
        fprintf(stderr, "codec: %s rc=%d\n", names[i], snd_ctl_elem_write(ctl, value));
    }
    snd_ctl_close(ctl);
}

static bool gain(SDL_AudioDeviceID id)
{
    int v = level;
    return SDL_SetAudioDeviceGain(id, v * v / 400.0f);
}

SDL_AudioStream *SDL_OpenAudioDeviceStream(SDL_AudioDeviceID id, const SDL_AudioSpec *spec, SDL_AudioStreamCallback cb,
                                           void *user)
{
    typeof(&SDL_OpenAudioDeviceStream) real_open = dlsym(RTLD_NEXT, "SDL_OpenAudioDeviceStream");
    SDL_AudioStream *s = real_open(id, spec, cb, user);
    if (s && id == SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK) {
        /* Cold starts are silent until the player raises the volume. */
        SDL_AudioDeviceID dev = SDL_GetAudioStreamDevice(s);
        if (!gain(dev)) {
            SDL_DestroyAudioStream(s);
            SDL_SetError("Cannot set initial volume");
            return NULL;
        }
        mixer();
        output = dev;
        fprintf(stderr, "codec: playback %u volume %d/20\n", dev, level);
    }
    return s;
}

void volume_keys(Uint32 *pixels, int width, int height)
{
    static int fds[16], n = -1;
    static Uint64 until;
    if (n < 0) {
        n = 0;
        for (int i = 0; i < 16; ++i) {
            char path[64];
            snprintf(path, sizeof path, "/dev/input/event%d", i);
            int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
            if (fd >= 0)
                fds[n++] = fd;
        }
    }
    for (int i = 0; i < n; i++) {
        struct input_event e;
        while (read(fds[i], &e, sizeof e) == sizeof e) {
            if (e.type != EV_KEY || !e.value || (e.code != KEY_VOLUMEUP && e.code != KEY_VOLUMEDOWN))
                continue;
            level = SDL_clamp(level + (e.code == KEY_VOLUMEUP ? 1 : -1), 0, 20);
            bool ok = output && gain(output);
            fprintf(stderr, "volume %d/20 applied=%d\n", level, ok);
            until = SDL_GetTicks() + 1200;
        }
    }
    if (SDL_GetTicks() < until)
        for (int y = height - 18; y < height - 10; y++)
            for (int x = 0; x < 120; x++)
                pixels[y * width + width / 2 - 60 + x] = x < level * 6 ? 0xffffffff : 0xff202020;
}
