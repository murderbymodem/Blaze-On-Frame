// A second, ordinary pad that lies untouched beside the headset's controllers, as
// Steam adds one: its sticks rest a hair off the middle (-1). For LD_PRELOAD.
//     g++ -shared -fPIC $(sdl2-config --cflags) -o libsecondpad.so second_pad.cpp -ldl
#include <SDL.h>
#include <dlfcn.h>

static void add_pad() {
    static bool done = false;
    if (done || !SDL_WasInit(SDL_INIT_GAMECONTROLLER)) return;
    done = true;
    const int at = SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_GAMECONTROLLER, 6, 15, 0);
    if (SDL_Joystick *pad = at < 0 ? nullptr : SDL_JoystickOpen(at))
        for (int axis = 0; axis < 4; ++axis) SDL_JoystickSetVirtualAxis(pad, axis, -1);
    SDL_Log("[test] second pad: %s", at < 0 ? SDL_GetError() : "there");
}

extern "C" int SDL_PollEvent(SDL_Event *event) {
    static const auto real = reinterpret_cast<int (*)(SDL_Event *)>(dlsym(RTLD_NEXT, "SDL_PollEvent"));
    add_pad();
    return real(event);
}
