// What the player chose for a 3DS game, read from the same files the Classic engine reads, so the launcher writes
// them once for both engines (docs/CTR_RUNTIME.md, "Settings and enhancements"):
//   <data>/../zakuro/settings.toml   the screens, volume, window scale (top-level keys), the controls ([keys], [pad])
//   <data>/cheats/<TITLEID>.txt      cheats, the enhancements among them (games/smt4/overrides read the bytes they write)
#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <vector>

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

struct CtrSettings {
    std::string layout = "stacked";    // stacked, side_by_side, large_top, top_only, bottom_only
    std::string top_shape = "console";  // console (5:3), wide16x9, wide21x9
    int scale = 0;                       // window size, times the console's; 0 = not set
    int resolution = 3;                  // internal resolution, times the console's (the GPU renderer; software draws at 1x)
    std::string renderer = "gpu";        // native_renderer: gpu (the host GPU, software when there is none) or software
    float volume = 1.0f;                 // 0 to 1
    bool mute = false;
    std::map<std::string, std::string> keys, pad;  // input name -> key code / button; the defaults unless the file says
    CtrSettings();
};

/// The keys above from a settings.toml's top level (before its first [table]) and its [keys] and [pad] tables;
/// unknown keys and bad values are skipped.
CtrSettings ParseSettings(const std::string& toml);

/// One cheat of a Citra-format cheat file: `[name]`, `*citra_enabled` when on, `*` notes, then "XXXXXXXX YYYYYYYY" lines.
struct Cheat {
    std::string name;
    bool enabled = false;
    std::vector<std::pair<uint32_t, uint32_t>> code;
    bool supported = true;  // only plain writes (types 0, 1, 2) run here
};
std::vector<Cheat> ParseCheats(const std::string& text);
/// Runs the cheats that are on and supported, once a frame like the console's cheat engines. How many ran.
int ApplyCheats(const std::vector<Cheat>& cheats, Memory& mem);

/// Where the screens go, in the console's pixels: the top screen `top_w` wide (its shape), the bottom one 320x240.
struct Rect { float x = 0, y = 0, w = 0, h = 0; };
struct ScreenLayout {
    float width = 0, height = 0;  // the whole picture
    Rect top, bottom;             // w == 0: not shown
};
float TopWidth(const std::string& top_shape);
ScreenLayout LayoutScreens(const std::string& layout, const std::string& top_shape);
/// The layout F9 moves to, and the one F10 swaps (top only <-> bottom only), as in the Classic engine.
std::string NextLayout(const std::string& layout);
std::string OtherScreen(const std::string& layout);
/// Both screens (0xAABBGGRR, 400x240 and 320x240) drawn into the layout's picture, nearest texel; size in w/h.
std::vector<uint32_t> ComposeScreens(const ScreenLayout& l, const std::vector<uint32_t>& top, const std::vector<uint32_t>& bottom, int* w, int* h);

} // namespace personarm::ctr
