#pragma once
// Host settings file (JSON, see docs/SETTINGS.md). Pure logic, no SDL: unit-tested in
// tests/unit/test_host_settings.cpp. Precedence: defaults < settings file < command line.

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "core/json_lite.h"
#include "host/host_logic.h"

namespace personarm::host {

constexpr int kSettingsVersion = 1;

struct VideoSettings {
    std::string window_mode = "windowed";  // windowed | fullscreen | borderless
    int window_scale = 3;                  // windowed client size = 320x240 * scale (1..8)
    bool integer_scaling = false;
    bool show_status_icons = true;         // top-right badges for the active gameplay tricks (F1-F4, fast-forward)
    std::string aspect = "4:3";            // 4:3 | stretch
    bool vsync = false;
    int fps_target = 60;                   // 30 | 60 | 90 | 120 | kFpsDisplay ("display"); >60 = --interp, 30 = every other frame
    std::string renderer = "software";     // software | gpu (host GPU, docs/GPU_RENDERER.md)
    int resolution_scale = 1;              // internal resolution (display only): software 1..4, gpu 1..9; 0 = "auto" (gpu)
    int fast_forward_max = 4;              // 2..16: fast-forward speed cap (x real time)
    std::string widescreen = "off";        // off | W:H wider than 4:3 (16:9, 21:9...): GTE widescreen, docs/WIDESCREEN.md
    std::string widescreen_edges = "off";  // off | glow: the void beside a set in widescreen, docs/WIDESCREEN.md
    std::string fmv_fill = "off";          // off | zoom | stretch: movies in a widescreen window, docs/WIDESCREEN.md
    std::string fmv_quality = "enhanced";  // original | enhanced: display-only movie decode and upscale, docs/MOVIES.md
    bool pgxp = false;                     // PGXP-style vertex precision (2x or more), docs/PGXP.md
    bool true_color = false;               // 24-bit colour without dithering (gpu renderer, 2x or more), docs/GPU_RENDERER.md
    std::string texture_filter = "off";    // off | smooth | smooth_mip: 3D textures at 2x or more, docs/GPU_RENDERER.md
};
/// --interp value behind fps_target: 90, 120... (above 60), kFpsDisplay (the display's rate), else 0 (off).
inline int InterpHz(const VideoSettings& v) { return v.fps_target > 60 || v.fps_target == kFpsDisplay ? v.fps_target : 0; }
/// Pictures presented per second: fps_target 30 (every other frame), 60 (native) or the interpolated rate
/// (kFpsDisplay: the display's, known once the window is).
inline int PresentHz(const VideoSettings& v) { return v.fps_target == 30 ? 30 : InterpHz(v) ? InterpHz(v) : 60; }
struct AudioSettings { int master_volume = 100; bool mute = false; };
/// One game, keyed by disc serial. Empty string / nullopt = not set.
struct GameSettings {
    std::string memcard[2], text_speed, encounter_rate, mods;
    std::optional<bool> recomp, skip_fmv, fast_loading;
    int battle_speed = 0;  // 1..3, 0 = not set
    bool Empty() const {
        return memcard[0].empty() && memcard[1].empty() && text_speed.empty() && encounter_rate.empty() && mods.empty() &&
               !recomp && !skip_fmv && !fast_loading && !battle_speed;
    }
};

/// Every host action that can be bound (input.hotkeys = keyboard chord, input.gamepad_hotkeys = button held with the
/// hotkey button): name, default key, default pad button ("" = none). The four gameplay tricks are the `Hotkey` enum.
struct HostAction { const char* name; const char* key; const char* pad; };
const std::vector<HostAction>& HostActions();

/// In-game hotkeys that cycle a gameplay option. The action names are the keys of input.hotkeys.
enum class Hotkey { EncounterRate, BattleSpeed, SkipFmv, TextSpeed };
constexpr Hotkey kHotkeys[] = {Hotkey::EncounterRate, Hotkey::BattleSpeed, Hotkey::SkipFmv, Hotkey::TextSpeed};
const char* HotkeyAction(Hotkey h);  // "encounter_rate", "battle_speed", "skip_fmv", "text_speed"
const char* HotkeyDefaultKey(Hotkey h);  // "F1".."F4"

struct Settings {
    int version = kSettingsVersion;
    VideoSettings video;
    AudioSettings audio;
    bool pause_on_focus_loss = true;
    std::string language = "ja";  // stored only, no effect yet
    std::string save_dir;         // memory card directory (see MemcardFor)
    bool autosave = true;              // its own state file on map change and quit (docs/SETTINGS.md "Autosave")
    std::string achievements = "on";  // on, quiet (no pop-up) or off (docs/ACHIEVEMENTS.md)
    /// action -> key/button names (SDL spelling). Always the full set: defaults, overridden per action.
    std::map<std::string, std::vector<std::string>> keyboard, gamepad;
    /// HostActions() name -> key chord ("F5", "Ctrl+S", "Alt+Return"; SDL key names); always all of them.
    std::map<std::string, std::string> hotkeys;
    /// input.gamepad_hotkeys: `pad_modifier` (button name, default "guide") held + the action's button; "" = unbound.
    /// Also "fast_forward_alone" (default "rightstick"): held on its own, no modifier.
    std::string pad_modifier = "guide";
    std::map<std::string, std::string> pad_hotkeys;
    /// input.glyphs: the games' PS1 button icons drawn as the player's controller buttons (docs/CONTROLLER_GLYPHS.md):
    /// auto (from the connected gamepad; keyboard or unknown = the original icons) | playstation | xbox | nintendo | off.
    std::string glyphs = "auto";
    /// input.vibration: strength of the game's controller vibration, percent; 0 = off. The game has its own
    /// Config "Vibration" switch (on by default), which this does not override.
    int vibration = 50;
    std::map<std::string, GameSettings> games;
    JsonValue raw = JsonValue::MakeObject();  // the document as read: unknown keys survive a write
};

/// Defaults (keyboard/gamepad filled from KeyboardMap()/GamepadMap()).
Settings DefaultSettings();
/// Parse a document. Never fails: a bad document or value gives a warning and the default.
Settings ParseSettings(const std::string& text, std::vector<std::string>* warnings);
/// Read `path`. A missing file is not an error (defaults, no warning).
Settings LoadSettings(const std::string& path, std::vector<std::string>* warnings);
std::string DumpSettings(const Settings& s);
/// Temp file + rename, creates the directory. False (and *err) if the file could not be replaced.
bool SaveSettings(const std::string& path, const Settings& s, std::string* err = nullptr);

/// Command line over file: returns `s` with every option the user gave folded in (game options under
/// `serial`, "" = not known yet), so it can also be written back (--save-settings).
Settings ApplyCli(Settings s, const HostOptions& o, const std::string& serial);
GameSettings GameFor(const Settings& s, const std::string& serial);

/// Advances one option to its next value (encounter_rate normal>reduced>none, battle_speed 1>2>3,
/// skip_fmv off>on, text_speed normal>fast>instant; unset counts as the default) and returns the new
/// value as text ("reduced", "2", "on").
std::string CycleGameOption(GameSettings& g, Hotkey h);

/// Card path for a slot: the game's explicit memcard, else (slot 0, known disc, save_dir set) the image's
/// own card <save_dir>/<serial>-<boot EXE hash>-1.mcd, else "" (no card). `image` is Engine::StateDiscId()
/// ("<serial>#<hash>"; a bare serial gives the pre-per-image name <serial>-1.mcd). Per image, because two
/// images of one game can write saves the other cannot read (Innocent Sin translated vs Rev 1).
std::string MemcardFor(const Settings& s, const GameSettings& g, const std::string& image, int slot);

/// Before opening the default card of MemcardFor: when it does not exist and the pre-per-image card
/// <save_dir>/<serial>-<slot>.mcd does, copy that one to it (never move or delete it) and return the old
/// path ("" when nothing was copied). Explicit memcard paths are never touched.
std::string AdoptLegacyMemcard(const Settings& s, const GameSettings& g, const std::string& image, int slot);

struct Binding { std::string name; uint16_t bit; };
/// Flat name -> pad bit list of a keyboard/gamepad map (several names per action are fine).
std::vector<Binding> FlattenBindings(const std::map<std::string, std::vector<std::string>>& m);

} // namespace personarm::host
