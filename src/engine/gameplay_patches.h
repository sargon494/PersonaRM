#pragma once
// Per-game gameplay options (text speed, ...) as GamePatch lists for Engine::SetGamePatches.
// Options come from mod manifests ("gameplay": {"text_speed": "fast"}) and from the host command line.

#include <string>
#include <vector>

#include "engine/engine.h"

namespace personarm {

/// Delay per glyph of the message windows: the game's own value, 1, or 0 (whole message at once).
enum class TextSpeed { Normal, Fast, Instant };

/// Random field encounters: the game's rate, about half as many, or none (scripted and boss battles stay).
enum class EncounterRate { Normal, Reduced, None };

struct GameplayOptions {
    TextSpeed text_speed = TextSpeed::Normal;
    EncounterRate encounter_rate = EncounterRate::Normal;
    bool skip_fmv = false;   // Start ends every movie (the game's own skip, otherwise only on some movies)
};

/// "normal" | "fast" | "instant" (case-insensitive). False for anything else (`out` untouched).
bool ParseTextSpeed(const std::string& text, TextSpeed& out);
const char* TextSpeedName(TextSpeed s);
/// "normal" | "reduced" | "none" (case-insensitive). False for anything else (`out` untouched).
bool ParseEncounterRate(const std::string& text, EncounterRate& out);
const char* EncounterRateName(EncounterRate r);

/// Reads "gameplay" of one manifest.json text into `out`; fields that are absent stay as they are.
/// False (and `err`) on invalid JSON or an invalid value.
bool ParseGameplayManifest(const std::string& manifest_json, GameplayOptions& out, std::string* err = nullptr);

/// Gameplay options of the mods under `mods_dir` (<dir>/<mod>/manifest.json, as VramTextureHook::LoadMods):
/// mods whose "serial" list excludes `serial` are ignored; for each option the mod with the highest
/// "priority" that sets it wins, ties by folder name.
GameplayOptions LoadGameplayMods(const std::string& mods_dir, const std::string& serial);

/// Patches implementing `options` for the disc `image`: Engine::StateDiscId ("<serial>#<boot EXE hash>") or a
/// bare serial ("SLPS-02785", any punctuation). EP sites match every image of their serial; Innocent Sin's
/// (SLPS-02100) only their own boot EXE, since its Rev 1 and fan-translated images differ in layout. Empty when
/// every option is at its default or the game has no patch for it: the engine then runs untouched.
/// An option the disc has no patch for is logged and left out.
std::vector<GamePatch> BuildGamePatches(const std::string& image, const GameplayOptions& options);

/// For live toggles: patches that undo `applied` ones whose written bytes lie inside one of their `expect`
/// ranges (the encounter and movie code rewrites). Each guards on the patched bytes being in RAM. Text speed
/// has no such range (its original value is only known at run time) and gets no revert.
std::vector<GamePatch> BuildRevertPatches(const std::vector<GamePatch>& applied);

/// RAM word holding the per-glyph text delay (0 = unknown disc); the game's own value is what "normal" means.
uint32_t TextSpeedGlobal(const std::string& image);

/// RAM word holding the scene mode of the disc (game state +0x10B0: 0x8007E298 JP disc 1, 0x8007F9B8 US; Innocent
/// Sin +0x1098: 0x80079A18 Rev 1, 0x8007CAE8 translated), 0 when unknown. `image` as for BuildGamePatches. The scene
/// loop loads the overlay of table entry (mode & 0xFF); 2 = the battle overlay (F0789, IS F1; field encounters
/// store 0x1002).
uint32_t SceneModeAddress(const std::string& image);
inline bool IsBattleScene(uint32_t mode) { return (mode & 0xFFu) == 2u; }

} // namespace personarm
