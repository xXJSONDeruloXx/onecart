/* This pad has only buttons, so SDL's Linux joystick classification can
 * miss it. Export a virtual pad only if there is no mapped gamepad. */
#include <SDL3/SDL.h>
#include "buttons.h"
#include <sys/ioctl.h>
#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>
#include <string.h>

static int fd = -1;
static SDL_Joystick *pad;
static const struct {
    int key;
    SDL_GamepadButton button;
} bindings[] = {{BTN_SOUTH, SDL_GAMEPAD_BUTTON_SOUTH},
                {BTN_EAST, SDL_GAMEPAD_BUTTON_EAST},
                {PAD_X, SDL_GAMEPAD_BUTTON_NORTH},
                {PAD_Y, SDL_GAMEPAD_BUTTON_WEST},
                {BTN_START, SDL_GAMEPAD_BUTTON_START},
                {BTN_SELECT, SDL_GAMEPAD_BUTTON_BACK},
                {BTN_TL, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER},
                {BTN_TR, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER},
                {BTN_DPAD_LEFT, SDL_GAMEPAD_BUTTON_DPAD_LEFT},
                {BTN_DPAD_RIGHT, SDL_GAMEPAD_BUTTON_DPAD_RIGHT},
                {BTN_DPAD_UP, SDL_GAMEPAD_BUTTON_DPAD_UP},
                {BTN_DPAD_DOWN, SDL_GAMEPAD_BUTTON_DPAD_DOWN}};

static void update(void *unused)
{
    if (!pad)
        return;
    unsigned char keys[(KEY_CNT + 7) / 8] = {0};
    if (ioctl(fd, EVIOCGKEY(sizeof keys), keys) < 0)
        return;
    for (unsigned i = 0; i < SDL_arraysize(bindings); i++) {
        int key = bindings[i].key;
        SDL_SetJoystickVirtualButton(pad, bindings[i].button, (keys[key / 8] >> (key % 8)) & 1);
    }
}

void native_pad(void)
{
    if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD))
        return;
    int n = 0;
    SDL_JoystickID *ids = SDL_GetGamepads(&n);
    if (n > 0)
        fprintf(stderr, "pad: SDL detected %s\n", SDL_GetGamepadNameForID(ids[0]));
    SDL_free(ids);
    if (n || pad)
        return;
    for (int i = 0; i < 16; i++) {
        char path[64], name[128] = {0};
        snprintf(path, sizeof path, "/dev/input/event%d", i);
        fd = open(path, O_RDONLY | O_CLOEXEC);
        if (fd < 0)
            continue;
        if (ioctl(fd, EVIOCGNAME(sizeof name), name) >= 0 && !strcmp(name, "H700 Gamepad"))
            break;
        close(fd);
        fd = -1;
    }
    if (fd < 0)
        return;
    SDL_VirtualJoystickDesc desc;
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.name = "OneCart H700";
    desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    desc.Update = update;
    SDL_JoystickID id = SDL_AttachVirtualJoystick(&desc);
    pad = SDL_OpenJoystick(id);
    fprintf(stderr, "pad: H700 evdev mapped=%d\n", pad && SDL_IsGamepad(id));
}
