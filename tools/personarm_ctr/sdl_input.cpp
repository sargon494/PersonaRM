// The player's keyboard and gamepads as the console's buttons and circle pad, for personarm_ctr run (built with
// -DPRM_WITH_SDL3=ON). The bindings are the player's from settings.toml's [keys] and [pad] (src/ctr/settings.h), the
// names Classic reads, so the launcher sets them once for both engines. Gamepads are read without a window; the
// keyboard only once one has focus. The circle pad is also the left stick; the pause menu (pause_menu.cpp) takes
// Guide, or Start and Select together.

#include <SDL3/SDL.h>

#include <vector>

#include "ctr/runtime/runtime.h"
#include "ctr/settings.h"

namespace personarm::ctr {

// A controller button by its place, as settings.toml names it ("South"), as SDL's; the triggers are axes, given
// as SDL_GAMEPAD_BUTTON_COUNT + the axis. -1 when unknown.
int SdlPadButton(const std::string& name) {
    static const std::pair<const char*, int> kPad[] = {
        {"South", SDL_GAMEPAD_BUTTON_SOUTH}, {"East", SDL_GAMEPAD_BUTTON_EAST}, {"West", SDL_GAMEPAD_BUTTON_WEST},
        {"North", SDL_GAMEPAD_BUTTON_NORTH}, {"Select", SDL_GAMEPAD_BUTTON_BACK}, {"Mode", SDL_GAMEPAD_BUTTON_GUIDE},
        {"Start", SDL_GAMEPAD_BUTTON_START}, {"LeftThumb", SDL_GAMEPAD_BUTTON_LEFT_STICK},
        {"RightThumb", SDL_GAMEPAD_BUTTON_RIGHT_STICK}, {"LeftTrigger", SDL_GAMEPAD_BUTTON_LEFT_SHOULDER},
        {"RightTrigger", SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER}, {"DPadUp", SDL_GAMEPAD_BUTTON_DPAD_UP},
        {"DPadDown", SDL_GAMEPAD_BUTTON_DPAD_DOWN}, {"DPadLeft", SDL_GAMEPAD_BUTTON_DPAD_LEFT},
        {"DPadRight", SDL_GAMEPAD_BUTTON_DPAD_RIGHT},
        {"LeftTrigger2", SDL_GAMEPAD_BUTTON_COUNT + SDL_GAMEPAD_AXIS_LEFT_TRIGGER},
        {"RightTrigger2", SDL_GAMEPAD_BUTTON_COUNT + SDL_GAMEPAD_AXIS_RIGHT_TRIGGER},
    };
    for (const auto& [n, b] : kPad)
        if (name == n) return b;
    return -1;
}

bool SdlPadDown(SDL_Gamepad* g, int button) {
    if (button < 0) return false;
    if (button < SDL_GAMEPAD_BUTTON_COUNT) return SDL_GetGamepadButton(g, SDL_GamepadButton(button));
    return SDL_GetGamepadAxis(g, SDL_GamepadAxis(button - SDL_GAMEPAD_BUTTON_COUNT)) > 16000;  // a trigger past half
}

namespace {
struct Bind { int key; int pad; uint32_t bit; };  // scancode (0 = none), SdlPadButton (-1 = none), kHid...
std::vector<Bind> g_binds;
int g_circle[4] = {};  // scancodes of the circle pad's up, down, left, right
std::vector<SDL_Gamepad*> g_pads;
bool g_open = false;
int g_ff_key = 0, g_ff_pad = -1, g_touch_pad = -1, g_cursor_pad = -1, g_overlay_key = 0, g_overlay_pad = -1;  // the window's own inputs ([native])
} // namespace

bool SdlInputOpen(const CtrSettings& s) {
    static const std::pair<const char*, uint32_t> kBits[] = {
        {"a", kHidA}, {"b", kHidB}, {"x", kHidX}, {"y", kHidY}, {"l", kHidL}, {"r", kHidR}, {"start", kHidStart},
        {"select", kHidSelect}, {"up", kHidUp}, {"down", kHidDown}, {"left", kHidLeft}, {"right", kHidRight},
    };
    auto get = [](const std::map<std::string, std::string>& m, const char* k) { const auto it = m.find(k); return it == m.end() ? std::string() : it->second; };
    g_binds.clear();  // again from the pause menu: the new bindings, the controllers stay open
    for (const auto& [name, bit] : kBits) g_binds.push_back({KeyScancode(get(s.keys, name)), SdlPadButton(get(s.pad, name)), bit});
    const char* circle[4] = {"circle_up", "circle_down", "circle_left", "circle_right"};
    for (int i = 0; i < 4; ++i) g_circle[i] = KeyScancode(get(s.keys, circle[i]));
    g_ff_key = KeyScancode(s.fast_forward_key);
    g_ff_pad = SdlPadButton(s.fast_forward_pad);
    g_touch_pad = SdlPadButton(s.touch_pad);
    g_cursor_pad = SdlPadButton(s.cursor_pad);
    g_overlay_key = KeyScancode(s.overlay_key);
    g_overlay_pad = SdlPadButton(s.overlay_pad);
    if (g_open) return true;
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
    int nkeys = 0;
    const bool* keys = SDL_GetKeyboardState(&nkeys);
    auto down = [&](int sc) { return keys && sc > 0 && sc < nkeys && keys[sc]; };
    for (const Bind& b : g_binds) {
        if (down(b.key)) in.buttons |= b.bit;
        for (SDL_Gamepad* g : g_pads)
            if (SdlPadDown(g, b.pad)) in.buttons |= b.bit;
    }
    // the circle pad: its keys, or the left stick (SDL's y grows downwards)
    in.circle_x = float(down(g_circle[3])) - float(down(g_circle[2]));
    in.circle_y = float(down(g_circle[0])) - float(down(g_circle[1]));
    for (SDL_Gamepad* g : g_pads) {
        const float x = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTX) / 32767.0f, y = -SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTY) / 32767.0f;
        if (x * x + y * y > 0.15f * 0.15f) { in.circle_x = x; in.circle_y = y; }  // past the dead zone
    }
    return in;
}

// After SdlInputRead in the same frame (its events pumped): fast-forward and the overlay's input held, the right stick (the
// camera's or the touch cursor's), the buttons of that cursor, and a finger on a controller's touchpad (DualShock 4, DualSense) as a touch of its own.
SdlHostInput SdlHostRead() {
    SdlHostInput in;
    if (!g_open) return in;
    int nkeys = 0;
    const bool* keys = SDL_GetKeyboardState(&nkeys);
    auto down = [&](int sc) { return keys && sc > 0 && sc < nkeys && keys[sc]; };
    in.fast_forward = down(g_ff_key);
    in.overlay = down(g_overlay_key);
    for (SDL_Gamepad* g : g_pads) {
        in.fast_forward |= SdlPadDown(g, g_ff_pad);
        in.tap |= SdlPadDown(g, g_touch_pad);
        in.cursor |= SdlPadDown(g, g_cursor_pad);
        in.overlay |= SdlPadDown(g, g_overlay_pad);
        const float x = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_RIGHTX) / 32767.0f, y = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_RIGHTY) / 32767.0f;
        if (x * x + y * y > in.stick_x * in.stick_x + in.stick_y * in.stick_y) in.stick_x = x, in.stick_y = y;
        bool finger = false;
        float fx = 0, fy = 0;
        if (!in.finger && SDL_GetNumGamepadTouchpads(g) > 0 && SDL_GetGamepadTouchpadFinger(g, 0, 0, &finger, &fx, &fy, nullptr) && finger)
            in.finger = true, in.finger_x = fx, in.finger_y = fy;
    }
    return in;
}

// A controller plugged in or out (the window's events): -1 when one in use went away, 1 when one came, else 0.
int SdlInputEvent(const SDL_Event& e) {
    if (!g_open) return 0;
    if (e.type == SDL_EVENT_GAMEPAD_ADDED) {
        if (SDL_GetGamepadFromID(e.gdevice.which)) return 0;  // open already (SDL reports those there at start too)
        SDL_Gamepad* g = SDL_OpenGamepad(e.gdevice.which);
        if (!g) return 0;
        g_pads.push_back(g);
        return 1;
    }
    if (e.type == SDL_EVENT_GAMEPAD_REMOVED) {
        for (size_t i = 0; i < g_pads.size(); ++i)
            if (SDL_GetGamepadID(g_pads[i]) == e.gdevice.which) {
                SDL_CloseGamepad(g_pads[i]);
                g_pads.erase(g_pads.begin() + long(i));
                return -1;
            }
    }
    return 0;
}

} // namespace personarm::ctr
