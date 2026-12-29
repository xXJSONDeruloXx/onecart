/* Exercise the H700 SDL bridge with synthetic Linux events under qemu-user.
 * Keep the game's cached keyboard pointer across press and release. */
#define _GNU_SOURCE
#include <assert.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <string.h>
#include <linux/input.h>
#include <stdarg.h>

static int queue[2];
static int fake_open(const char *path, int flags, ...)
{
    (void)flags;
    return !strcmp(path, "/dev/input/event3") ? queue[0] : -1;
}
static int fake_ioctl(int fd, unsigned long request, ...)
{
    if (fd != queue[0] || request != EVIOCGNAME(64)) return -1;
    va_list ap;
    va_start(ap, request);
    strcpy(va_arg(ap, char *), "H700 Gamepad");
    va_end(ap);
    return 13;
}
#define open fake_open
#define ioctl fake_ioctl
#define H700_PANEL
#include "hibernate-observe.c"

static void send_key(int code, int value)
{
    struct input_event ev = { .type = EV_KEY, .code = code, .value = value };
    assert(write(queue[1], &ev, sizeof ev) == sizeof ev);
    SDL_PumpEvents();
}

int main(void)
{
    assert(!pipe2(queue, O_NONBLOCK));
    setenv("ONECART_PLAY", "1", 1);
    setenv("SDL_VIDEODRIVER", "dummy", 1);
    assert(!SDL_Init(SDL_INIT_VIDEO));
    SDL_Window *window = SDL_CreateWindow("probe", 0, 0, 0, 0, SDL_WINDOW_FULLSCREEN_DESKTOP);
    assert(window);
    int w, h;
    SDL_GetWindowSize(window, &w, &h);
    assert(w == 320 && h == 240);
    const Uint8 *keys = SDL_GetKeyboardState(NULL);
    send_key(BTN_EAST, 1);
    send_key(BTN_START, 1);
    send_key(BTN_EAST, 0);
    assert(keys[SDL_SCANCODE_RETURN]);
    send_key(BTN_START, 0);
    assert(!keys[SDL_SCANCODE_RETURN]);
    send_key(BTN_DPAD_RIGHT, 1);
    send_key(BTN_SOUTH, 1);
    assert(keys[SDL_SCANCODE_RIGHT] && keys[SDL_SCANCODE_SPACE]);
    send_key(BTN_DPAD_RIGHT, 0);
    send_key(BTN_SOUTH, 0);
    assert(!keys[SDL_SCANCODE_RIGHT] && !keys[SDL_SCANCODE_SPACE]);
    int pressed = 0, released = 0;
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
        if (event.type == SDL_KEYDOWN && event.key.keysym.sym == SDLK_RETURN) pressed++;
        if (event.type == SDL_KEYUP && event.key.keysym.sym == SDLK_RETURN) released++;
    }
    assert(pressed == 1 && released == 1);
    SDL_Quit();
}
