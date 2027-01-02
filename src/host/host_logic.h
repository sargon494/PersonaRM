#pragma once
// Pure host logic for the SDL3 front end (no SDL / OS headers): unit-tested in tests/unit/test_host_logic.cpp.

#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace personarm::host {

struct Rect { int x = 0, y = 0, w = 0, h = 0; };

/// Largest 4:3 rectangle centred in a win_w x win_h window (letterbox / pillarbox bars).
Rect Letterbox4x3(int win_w, int win_h);

/// Largest aw:ah rectangle centred in the window.
Rect LetterboxAspect(int win_w, int win_h, int aw, int ah);

/// Present schedule: at `hz` pictures/s (30, 60, 90, 120, or a display's 143.96...) present i shows game time
/// i*60/hz frames. Returns the phases in [0,1) of the pictures shown during emulated frame `frame` (time = frame +
/// phase): 30 -> {0} on even frames, {} on odd ones (skipped); 60 -> {0}; 90 -> {0, 2/3} then {1/3}; 120 -> {0, 1/2};
/// 144 -> 2 or 3 per frame, 0.4 frame apart.
std::vector<double> PresentPhases(double hz, uint64_t frame);

/// fps_target / --interp "display": present at the refresh rate of the window's display, interpolated.
constexpr int kFpsDisplay = -1;

/// Vsync pacing (video.vsync with a present rate equal to the display's). With vsync the display takes one queued
/// picture per vblank, so the k-th picture is shown one refresh period after the one before it: each picture shows
/// the game time of its own vblank (no present timestamps needed: SDL_RenderPresent of the GPU renderer returns
/// at once on D3D12). Pictures are presented kLead periods ahead, so the swap queue holds pictures and absorbs an
/// emulated frame that takes longer than a period. Game time is the wall clock (frames are emulated when a picture's
/// vblank passes them), so the game speed never depends on the presents.
class VsyncPacer {
public:
    void SetRefresh(double hz) { period_ = 1e9 / (hz > 0 ? hz : 60); }
    /// Phase in [0,1) of the frame that started at `frame_start` (ns, game clock) to show in the next picture, or
    /// -1 when that picture's vblank is past this frame: `frame_start` then moves to the next frame (emulate it
    /// first). More than 6 frames behind (a stall): the debt is dropped, `frame_start` = that vblank, phase 0.
    double Phase(uint64_t now, uint64_t& frame_start, uint64_t slot_ns);
    /// ns to sleep before presenting the picture of the last Phase(): until kLead periods before its vblank.
    uint64_t Wait(uint64_t now) const;
    void Presented() { shown_ = next_; }
private:
    static constexpr double kLead = 2;
    double period_ = 1e9 / 60;
    double shown_ = 0, next_ = 0;  // the vblank (ns) of the last presented picture, of the one being made
};

/// Vsync pacing with interpolation: on when vsync is on and the present rate is the display's ("display", or a fixed
/// 90/120 on a display of that rate). A fixed 90/120 on a faster display keeps its rate on the timer (VsyncOn: still
/// tear-free); paced to a 200 Hz display it made a CPU replay per vblank, missed a third of them and stuttered.
inline bool VsyncPaced(bool vsync, int interp_hz, bool unthrottled, double present_hz, double refresh) {
    return vsync && interp_hz && !unthrottled && present_hz - refresh <= 1 && refresh - present_hz <= 1;
}
/// Vsync on the swap chain (tear-free): asked for and the pictures come no faster than the display takes them (90/120
/// on a 60 Hz display would block every present and slow the game: timer-paced without vsync).
inline bool VsyncOn(bool vsync, bool unthrottled, double present_hz, double refresh) {
    return vsync && !unthrottled && present_hz <= refresh + 1;
}

/// Timer-paced interpolation (no vsync pacing): drop the in-between picture `s` (> 0) of a frame when its present
/// `deadline` (ns) is more than half a present period (`sub_ns`) gone by. A synthesized picture is a CPU replay of the
/// frame; when they do not fit (a 200 Hz display), presenting them all would slow the game and starve the audio.
inline bool DropLatePicture(int s, uint64_t now, uint64_t deadline, uint64_t sub_ns) {
    return s > 0 && now > deadline + sub_ns / 2;
}

/// Where the picture goes: whole window if `stretch`, else the aw:ah box (default 4:3); with `integer` the
/// box is the largest whole multiple of (tex_h*aw/ah) x tex_h that fits (else the plain fit).
Rect PresentRect(int win_w, int win_h, bool stretch, bool integer, int tex_h, int aw = 4, int ah = 3);

/// Movie (24bpp) picture of tex_w x tex_h, shown at 4:3, in an aw:ah widescreen box under video.fmv_fill: the
/// texture area to draw. "zoom" = the rows that fill aw:ah at the movie's own aspect, centred (top and bottom
/// cropped equally) unless the non-black rows [top, bottom) fit in them: then the least shift from centre that
/// keeps them all (a letterboxed movie loses only its black bands, a subtitle near the bottom stays);
/// "off" / "stretch" = the whole picture.
Rect FmvSourceRect(const std::string& fill, int tex_w, int tex_h, int aw, int ah, int top = 0, int bottom = 0);

/// Rows [top, bottom) of a w x h 0xAABBGGRR picture holding a pixel brighter than near-black (MDEC noise
/// ignored); top == bottom when it is all black.
void ContentRows(const std::vector<uint32_t>& rgba, int w, int h, int& top, int& bottom);

/// The PS1 pad's motors as SDL_RumbleGamepad's {low, high} frequency strengths: the large motor (0-255) is the
/// low-frequency one, the small motor (on/off) the high one; both scaled by input.vibration (0-100).
std::pair<uint16_t, uint16_t> RumbleStrength(uint8_t small_motor, uint8_t large_motor, int percent);

/// input.glyphs (docs/CONTROLLER_GLYPHS.md): the controller whose glyphs replace the games' PS1 button icons.
/// playstation / xbox / nintendo are kept; auto picks from `pad_type` (SDL_GetGamepadStringForType of the first
/// gamepad, "" = none): xbox360 / xboxone -> xbox, ps3 / ps4 / ps5 -> playstation, switchpro / joycon* -> nintendo.
/// "" = keep the original icons (off, no gamepad, a type without a known layout, anything else).
std::string GlyphLayout(const std::string& setting, const std::string& pad_type);

/// Glyph image (third_party/kenney-input-prompts/<name>.png) of host gamepad button `button` (SDL name: a, b, x,
/// y, leftshoulder, lefttrigger, start, back...) on `layout`; "" = none (the original icon stays). SDL names face
/// buttons by position (a = south), so on a Nintendo pad a is its B button.
std::string GlyphFile(const std::string& layout, const std::string& button);

/// Where to draw a square glyph image over an icon (x, y, w, h in window pixels): its opaque box (fractions
/// bx0..bx1, by0..by1 of the image) centred on the icon and covering it, so no part of the old icon shows.
void GlyphCover(float x, float y, float w, float h, float bx0, float by0, float bx1, float by1, float out[4]);

/// The host gamepad button the player presses for PS1 button `action` (cross, circle...): its first
/// input.gamepad binding, "" = unbound.
std::string PadButtonFor(const std::map<std::string, std::vector<std::string>>& gamepad, const std::string& action);

/// Widescreen aspect "W:H" (W:H at least 4:3, both 1..64) or "off" (= 4:3). False on anything else.
bool ParseWidescreen(const std::string& s, int& aw, int& ah);

/// `resolution_scale` "auto" for a display `h` lines high showing the picture at aw:ah: enough lines and enough
/// columns (the 320-px frame is stretched to h*aw/ah), 1..9. 1080p: 4:3 5, 16:9 6; 2160p: 9.
int AutoScale(int h, int aw, int ah);

/// Display area of a 1024x512 16-bit VRAM to 0xAABBGGRR (bytes R,G,B,A in memory). 15bpp: BGR555 words;
/// 24bpp: packed RGB888 bytes starting at VRAM column x. Wraps at the VRAM edges like the GPU.
/// scale > 1 (15bpp only): `vram` is Ps1Gpu::GetScaledVram() and the output is (w*scale)x(h*scale).
void DisplayToRgba(const std::vector<uint16_t>& vram, uint32_t x, uint32_t y, uint32_t w, uint32_t h,
                   bool is_24bit, std::vector<uint32_t>& out, uint32_t scale = 1);

/// Top-right status badges, fixed order: encounters (ENC OFF / ENC 1/2), battle speed (BTL x2/x3), skip movies
/// (FMV >>), text speed (TXT >> fast, TXT >>> instant), fast-forward held (FF >>). Defaults show nothing.
std::vector<std::string> StatusBadges(const std::string& encounter_rate, int battle_speed, bool skip_fmv,
                                      const std::string& text_speed, bool fast_forward);
/// Toast opacity 0..1 for `remaining_ms` left of its life: full until the last 500 ms, then a linear fade; 0 when over.
float ToastAlpha(int64_t remaining_ms);

struct NamedBit { const char* name; uint16_t bit; };
/// Digital pad bit (psx-spx "Controllers", bit set = pressed) per SDL key name (SDL_GetScancodeName
/// spelling, e.g. "Return") and per SDL gamepad button/axis name (SDL_GetGamepadStringForButton/Axis
/// spelling, e.g. "a", "lefttrigger"). The host resolves the names to SDL codes once at start.
const std::vector<NamedBit>& KeyboardMap();
const std::vector<NamedBit>& GamepadMap();
/// Analog stick (SDL axis values, y down) -> d-pad bits, with a half-travel dead zone.
uint16_t StickToDpad(int x, int y);
/// Action names (the keys of the settings file's input maps) -> pad bit: up down left right cross circle
/// square triangle start select l1 r1 l2 r2. Usable with PadBitForName.
const std::vector<NamedBit>& ActionNames();
/// Pad bit for one name of the tables above, 0 = unmapped.
uint16_t PadBitForName(const std::vector<NamedBit>& map, const std::string& name);

/// Keyboard hotkey "Ctrl+Shift+Alt+Gui+Key": modifier prefixes (case-insensitive: ctrl/control, shift, alt, gui/win/cmd/meta/super)
/// then an SDL key name ("F5", "Return", "Keypad +"). False when no key name is left.
constexpr unsigned kModCtrl = 1, kModShift = 2, kModAlt = 4, kModGui = 8;
bool ParseKeyChord(const std::string& text, std::string& key, unsigned& mods);
std::string FormatKeyChord(const std::string& key, unsigned mods);  // canonical spelling, inverse of ParseKeyChord

/// Gamepad button ids = SDL_GamepadButton values (south=0 "a" ... touchpad=20), plus 30 "lefttrigger" and 31 "righttrigger"
/// (axes, folded in as buttons by the host). -1 for an unknown name.
int PadButtonId(const std::string& name);
const char* PadButtonName(int id);
/// Gamepad hotkeys: hold `modifier`, press another button. While the modifier is held (and until released, if the button
/// went down under it) the combo's buttons are reported in `swallow` so the game never sees them.
class PadHotkeys {
public:
    struct Result { std::vector<std::string> pressed; bool fast_forward = false; uint32_t swallow = 0; };
    void Configure(int modifier, std::vector<std::pair<std::string, int>> binds);  // action -> button id (-1 = unbound)
    Result Step(uint32_t down);  // `down`: bit per button id held now
private:
    int modifier_ = -1;
    std::vector<std::pair<std::string, int>> binds_;
    uint32_t prev_ = 0, latched_ = 0;
};

/// "just now", "30 s ago", "2 min ago", "3 h ago", "4 d ago".
std::string AgoText(int64_t seconds);

/// When the autosave is due: a map change, or 5 minutes of play since the last one (docs/SETTINGS.md "Autosave"), from the game's scene mode, field area
/// word (0 is an area; 0xFFFF while one loads) and protagonist's level (outside 1..99 = no game in memory).
struct AutosaveClock {
    static constexpr int64_t kEvery = 60;  // seconds between map-change autosaves
    static constexpr uint32_t kTimed = 5 * 60 * 60;  // frames of play (InGame, not paused) to a timed one
    // Field (1), dungeon (0) or battle (& 0xFF == 2). The title screen is 4, with a level and area 0 in memory.
    // `game_over`: the area after a lost battle, never saved (it would replace the autosave from before the battle).
    static bool InGame(uint32_t mode, uint32_t area, uint32_t level, uint32_t game_over = 0xFFFF) {
        return area != game_over && (mode <= 1 || (mode & 0xFFu) == 2) && area != 0xFFFF && level >= 1 && level <= 99;
    }
    bool Due(uint32_t mode, uint32_t area, uint32_t level, int64_t now_s);  // once per emulated frame
    void Forget() { last_area = -1, played = 0; }  // a state was loaded: not a change of map, the count restarts
    int64_t last_area = -1;
    int64_t saved_at = -kEvery;
    uint32_t played = 0;
};

/// Writes `path` through `path`.tmp and a rename: a crash or a full disk leaves the old file as it was.
bool WriteFileAtomic(const std::string& path, const std::vector<uint8_t>& data);

/// personarm_sdl command line.
struct HostOptions {
    std::string disc, screenshot, input_script, dump_dir;
    std::string texture_dump, mods; // --texture-dump D (dump used VRAM textures as PNG), --mods D (HD replacement)
    std::string text_speed;         // --text-speed normal|fast|instant (empty = the mods manifests decide)
    std::string encounters;         // --encounters normal|reduced|none (empty = the settings file decides)
    int battle_speed = 0;           // --battle-speed 1..3 (0 = the settings file decides)
    std::string widescreen;         // --widescreen off|16:9|21:9|W:H (empty = the settings file decides)
    std::string fmv_fill;           // --fmv-fill off|zoom|stretch (empty = the settings file decides)
    std::string widescreen_edges;   // --widescreen-edges off|glow (empty = the settings file decides)
    std::string fmv_quality;        // --fmv-quality original|enhanced (empty = the settings file decides)
    std::string texture_filter;     // --texture-filter off|smooth|smooth_mip (empty = the settings file decides)
    std::string glyphs;             // --glyphs auto|playstation|xbox|nintendo|off (empty = the settings file decides)
    std::string memcard[2];         // --memcard1/2: raw .mcd per slot, empty = no card
    uint64_t max_frames = 0, dump_from = 0, dump_to = 0;
    int interp_hz = 0;
    uint32_t resolution_scale = 1;  // --resolution-scale 1-4 (display-only internal resolution); gpu: 1-9 or auto (0)
    std::string renderer;           // --renderer software|gpu (docs/GPU_RENDERER.md; empty = the settings file decides)
    bool recomp = false;            // --recomp: native (recompiled) code on (the default)
    bool no_recomp = false;         // --no-recomp: interpreter only
    uint32_t recomp_quantum = 1;    // --recomp-quantum
    // Settings file (src/host/settings.h): "unset" = empty / 0 / -1, so the file's value stays.
    std::string settings_path;      // --settings F (default: per-user config dir)
    std::string window_mode;        // --window-mode windowed|fullscreen|borderless
    int window_scale = 0;           // --window-scale 1..8
    int volume = -1;                // --volume 0..100
    bool mute = false;              // --mute
    bool interp_given = false;      // --interp was on the command line (even --interp 0)
    bool resolution_scale_given = false;  // --resolution-scale was on the command line
    bool save_settings = false;     // --save-settings: write the effective settings back to the file
    int load_slot = -1;             // --load-state N: load save-state slot N right after boot (as F8)
    std::string record_input;       // --record-input F: write the played pad presses as an --input-script
    bool skip_fmv = false;          // --skip-fmv: every movie ends at once (false = the settings file decides)
    bool fast_loading = false;      // --fast-loading: faster CD data reads (false = the settings file decides)
    bool true_color = false;        // --true-color: 24-bit colour, no dithering (false = the settings file decides)
    bool pgxp = false;              // --pgxp: PGXP-style vertex precision (false = the settings file decides)
    bool stats = false, unthrottled = false, hidden = false;
};
/// False on an unknown option, a missing value, no disc, --interp not 30, 90 or a multiple of 60, a resolution
/// scale outside 1-9 or auto (--renderer software: 1-4), or --interp above 60 with a resolution scale above 1
/// and --renderer software (the software interpolator replays at 1x only).
bool ParseHostArgs(int argc, const char* const* argv, HostOptions& out);

/// Emulated frames per 1/60 s: held fast-forward wins (ff_max), else battle_speed (1..3) while in battle, else 1.
/// Above 1 the host shows one picture in that many; battle_speed keeps the sound (SpeedUpAudio), fast-forward drops it.
int FrameSpeed(bool fast_forward, int ff_max, bool in_battle, int battle_speed);

/// 44.1 kHz stereo sound played `speed` times faster at its own pitch: 40 ms pieces, each taken speed x 40 ms after the
/// one before, moved by up to 15 ms to where its wave lines up with the end of that one, and faded over 10 ms.
class SpeedUpAudio {
public:
    /// Replaces pcm with what to play now. speed 1 passes it on, after joining it to a faster stretch that just ended.
    void Process(std::vector<int16_t>& pcm, double speed);
    void Reset() { m_in.clear(), m_tail.clear(); }

private:
    std::vector<int16_t> m_in, m_tail;  // not played yet; what would follow the last piece, to fade from
};

/// --record-input: turns the pad mask of each emulated frame into --input-script lines.
class InputRecorder {
public:
    /// Pad mask in force on emulated frame `frame` (call once per frame, frames increasing).
    void Frame(uint64_t frame, uint16_t mask);
    /// "<frame> <button> <hold>" lines, ordered by frame then bit; buttons still held at `end_frame` are
    /// closed there (non-destructive, so it can be called again later).
    std::string Script(uint64_t end_frame) const;
private:
    struct Press { uint64_t frame, hold; int bit; };
    std::vector<Press> done_;
    uint64_t start_[16] = {};
    uint16_t held_ = 0;
};

} // namespace personarm::host
