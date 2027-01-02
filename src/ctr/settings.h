// What the player chose for a 3DS game, read from the same files the Classic engine reads, so the launcher writes
// them once for both engines (docs/CTR_RUNTIME.md, "Settings and enhancements"):
//   <data>/../zakuro/settings.toml   the screens, volume, window scale (top-level keys), the controls ([keys], [pad])
//   <data>/cheats/<TITLEID>.txt      cheats, the enhancements among them (games/smt4/overrides read the bytes they write)
#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "ctr/camera.h"

namespace personarm::ctr {

class Memory;

/// A console input the player binds: its name in settings.toml's [keys] / [pad] tables (the names Classic reads),
/// and the defaults the launcher starts from (CTR_INPUTS in launcher/src/model.rs, the same table). Keys are
/// keyboard codes as Classic writes them ("KeyW", "ArrowUp", "Enter"), buttons a controller's by place ("South").
/// The circle pad has keys only: on a controller it is the left stick.
struct CtrInput { const char* name; const char* label; const char* key; const char* pad; };
extern const CtrInput kCtrInputs[16];

/// The USB HID usage (= SDL's scancode) of a keyboard code like "KeyW", "Digit1", "ArrowUp", "ShiftLeft"; 0 if unknown.
int KeyScancode(const std::string& code);

/// The keyboard code of a scancode, the inverse of KeyScancode ("KeyW" for 26); "" if it has none.
std::string KeyCode(int scancode);

struct CtrSettings {
    std::string layout = "stacked";    // stacked, side_by_side, large_top, single, top_only, bottom_only
    std::string top_shape = "console";  // console (5:3), wide16x9, wide21x9
    int scale = 0;                       // window size, times the console's; 0 = not set
    int resolution = 3;                  // internal resolution, times the console's (the GPU renderer; software draws at 1x)
    std::string renderer = "gpu";        // native_renderer: gpu (the host GPU, software when there is none) or software
    float volume = 1.0f;                 // 0 to 1
    bool mute = false;
    bool texture_packs = true;           // draw the title's HD texture pack (both engines read this key)
    bool dump_textures = false;          // Native: write each texture drawn to <data>/dump/textures (making a pack)
    std::string movie_filter = "sharp";  // Native, GPU renderer: movies enlarged as off (square pixels), smooth or sharp
    std::string achievements = "on";     // on, quiet (no pop-up) or off (docs/ACHIEVEMENTS.md)
    std::map<std::string, std::string> keys, pad;  // input name -> key code / button; the defaults unless the file says
    // Native's window only, settings.toml's [native] table (Classic does not read it)
    int fast_forward_max = 4;                     // held fast-forward's speed, 2-16 times the console's
    std::string fast_forward_key = "Tab";         // held to fast-forward: a key code, a controller button
    std::string fast_forward_pad = "RightTrigger2";
    std::string touch_pad = "RightThumb";         // the button that touches the bottom screen at the stick's cursor
    std::string cursor_pad = "LeftTrigger2";      // held in the field: the right stick moves the cursor, not the camera
    std::string overlay_key = "KeyT";             // layout single: shows and hides the bottom screen
    std::string overlay_pad = "LeftThumb";
    std::string overlay_size = "medium";          // small, medium, large: that bottom screen, in a corner of the window
    std::string overlay_corner = "bottom_right";  // bottom_left, top_right, top_left
    CameraSettings camera;                        // SMT IV's free camera
    bool autosave = true;                         // its own state file (docs/CTR_RUNTIME.md "Autosave")
    CtrSettings();
};

/// The controller's cursor on the bottom screen (320x240): the right stick moves it (in the field, where the stick is
/// the camera's, with settings' cursor_pad held), a button touches there. It is
/// shown while used and hides after two seconds without use.
struct TouchCursor {
    float x = 160, y = 120;
    int idle = 1 << 20;  // frames since it was last moved or tapped
    /// One frame: the stick (-1..1, y down) and whether the tap button is held. True when it touches at (x, y).
    bool Step(float stick_x, float stick_y, bool tap);
    bool Shown() const { return idle < 120; }
};

/// What the window reads besides the console's buttons (tools/personarm_ctr/sdl_input.cpp, SdlHostRead).
struct SdlHostInput {
    bool fast_forward = false, tap = false, cursor = false, overlay = false;  // cursor, overlay: settings' buttons held
    float stick_x = 0, stick_y = 0;          // the right stick, -1..1, y down
    bool finger = false;                      // a finger on a controller's touchpad, at 0..1
    float finger_x = 0, finger_y = 0;
};

/// The keys above from a settings.toml's top level (before its first [table]) and its [keys] and [pad] tables;
/// unknown keys and bad values are skipped.
CtrSettings ParseSettings(const std::string& toml);

/// `toml` with the keys above (the screens, scale, volume, mute; [keys], [pad]) set to `s`'s, every other line kept
/// (the launcher's toml_set: a key replaced where it is, else added at the end of its table).
std::string WriteSettings(const std::string& toml, const CtrSettings& s);
/// Sets `key = value` lines (value as TOML: "\"text\"", "3") in `[table]` ("" = the top level) of a TOML text.
std::string TomlSet(const std::string& text, const std::string& table, const std::vector<std::pair<std::string, std::string>>& kv);

/// One cheat of a Citra-format cheat file: `[name]`, `*citra_enabled` when on, `*` notes, then "XXXXXXXX YYYYYYYY" lines.
struct Cheat {
    std::string name;
    bool enabled = false;
    std::vector<std::pair<uint32_t, uint32_t>> code;
    bool supported = true;  // only plain writes (types 0, 1, 2) run here
};
std::vector<Cheat> ParseCheats(const std::string& text);
/// A cheat file without the blocks named in `managed`, then the cheats of `on` (name, code lines) turned on; the
/// player's own cheats kept as they are (the launcher's cheats_merge).
std::string MergeCheats(const std::string& text, const std::vector<std::string>& managed,
                        const std::vector<std::pair<std::string, std::string>>& on);
/// Runs the cheats that are on and supported, once a frame like the console's cheat engines. How many ran.
int ApplyCheats(const std::vector<Cheat>& cheats, Memory& mem);

/// Where the screens go, in the console's pixels: the top screen `top_w` wide (its shape), the bottom one 320x240.
struct Rect { float x = 0, y = 0, w = 0, h = 0; };
struct ScreenLayout {
    float width = 0, height = 0;  // the whole picture
    Rect top, bottom;             // w == 0: not shown
};
float TopWidth(const std::string& top_shape);
/// What "single" depends on besides the top screen's shape: the window's size, whose shape the picture takes (0 = the
/// top screen's), and the bottom screen over it, in that corner of the window.
struct Overlay {
    float window_w = 0, window_h = 0;
    bool shown = false;
    std::string size = "medium", corner = "bottom_right";
};
ScreenLayout LayoutScreens(const std::string& layout, const std::string& top_shape, const Overlay& overlay = {});
/// The bottom screen's pixel at (x, y) of the picture; false when that is not on it.
bool BottomPixel(const ScreenLayout& l, float x, float y, uint16_t* px, uint16_t* py);
/// A mouse button that keeps, while it is held, whether its press began on the bottom screen.
struct ScreenPress {
    bool held = false, on_bottom = false;
    bool Step(bool down, bool over_bottom) {
        if (down && !held) on_bottom = over_bottom;
        held = down;
        return down && on_bottom;
    }
};
/// The layout F9 moves to, and the one F10 swaps (top only <-> bottom only), as in the Classic engine.
std::string NextLayout(const std::string& layout);
std::string OtherScreen(const std::string& layout);
/// Both screens (0xAABBGGRR, 400x240 and 320x240) drawn into the layout's picture, nearest texel; size in w/h.
std::vector<uint32_t> ComposeScreens(const ScreenLayout& l, const std::vector<uint32_t>& top, const std::vector<uint32_t>& bottom, int* w, int* h);

} // namespace personarm::ctr
