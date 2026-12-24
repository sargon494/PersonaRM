// The player's keyboard and gamepads as the console's buttons and circle pad, for personarm_ctr run (built with
// -DPRM_WITH_SDL3=ON). Names are SDL's, as in the PS1 host's input.keyboard / input.gamepad tables (docs/SETTINGS.md),
// so these defaults can move into the settings file unchanged. Gamepads are read without a window; the keyboard only
// once one has focus (the GPU part of milestone 1 opens it).
// shortcut: default bindings only and no touch from the mouse; settings come with milestone 5's settings part.

#include <SDL3/SDL.h>

#include <vector>

#include "ctr/runtime/runtime.h"

namespace personarm::ctr {

namespace {
struct Bind { const char* key; const char* pad; uint32_t bit; };
const Bind kBinds[] = {
    {"X", "a", kHidA}, {"Z", "b", kHidB}, {"S", "x", kHidX}, {"A", "y", kHidY},
    {"Q", "leftshoulder", kHidL}, {"W", "rightshoulder", kHidR},
    {"Return", "start", kHidStart}, {"Backspace", "back", kHidSelect},
    {"T", "dpup", kHidUp}, {"G", "dpdown", kHidDown}, {"F", "dpleft", kHidLeft}, {"H", "dpright", kHidRight},
};
std::vector<SDL_Gamepad*> g_pads;
bool g_open = false;
} // namespace

bool SdlInputOpen() {
    if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD)) return false;
    int n = 0;
    if (SDL_JoystickID* ids = SDL_GetGamepads(&n)) {
        for (int i = 0; i < n; ++i)
            if (SDL_Gamepad* g = SDL_OpenGamepad(ids[i])) g_pads.push_back(g);
        SDL_free(ids);
    }
    return g_open = true;
}

HidInput SdlInputRead() {
    HidInput in;
    if (!g_open) return in;
    SDL_PumpEvents();
    SDL_UpdateGamepads();
    const bool* keys = SDL_GetKeyboardState(nullptr);
    for (const Bind& b : kBinds) {
        if (keys && keys[SDL_GetScancodeFromName(b.key)]) in.buttons |= b.bit;
        for (SDL_Gamepad* g : g_pads)
            if (SDL_GetGamepadButton(g, SDL_GetGamepadButtonFromString(b.pad))) in.buttons |= b.bit;
    }
    // the circle pad: the arrow keys, or the left stick (SDL's y grows downwards)
    if (keys) {
        in.circle_x = float(keys[SDL_SCANCODE_RIGHT]) - float(keys[SDL_SCANCODE_LEFT]);
        in.circle_y = float(keys[SDL_SCANCODE_UP]) - float(keys[SDL_SCANCODE_DOWN]);
    }
    for (SDL_Gamepad* g : g_pads) {
        const float x = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTX) / 32767.0f, y = -SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTY) / 32767.0f;
        if (x * x + y * y > 0.15f * 0.15f) { in.circle_x = x; in.circle_y = y; }  // past the dead zone
    }
    return in;
}

} // namespace personarm::ctr
