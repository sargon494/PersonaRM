#pragma once
// Per-game gameplay options (text speed, ...) as GamePatch lists for Engine::SetGamePatches.
// Options come from mod manifests ("gameplay": {"text_speed": "fast"}) and from the host command line.

#include <functional>
#include <string>
#include <vector>

#include "engine/engine.h"

namespace personarm {

/// Message text: the game's pace, the game's own accelerated reveal (as with a button held), or a whole page at once.
enum class TextSpeed { Normal, Fast, Instant };

/// Random field encounters: the game's rate, about half as many, or none (scripted and boss battles stay).
enum class EncounterRate { Normal, Reduced, None };

struct GameplayOptions {
    TextSpeed text_speed = TextSpeed::Normal;
    EncounterRate encounter_rate = EncounterRate::Normal;
    bool skip_fmv = false;   // every movie ends on its first frame (the game's own skip exit)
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

/// Message windows of both games (the message state's table of 10 window pointers, open bytes at +0x28): the flag bits
/// (window +0x18) to keep set on every open window. 0x20 = the game's accelerated reveal (4 / delay glyphs a tick, text
/// pauses skipped), 0x40 = a whole page at once. EP's messages carry their own delay (a control code writes window
/// +0x36), so the global alone changes nothing there. bits 0 = nothing to do (normal, unknown disc).
struct TextWindowForce { uint32_t table = 0, bits = 0; };
TextWindowForce TextWindowFlags(const std::string& image, TextSpeed speed);
/// Once per frame: ORs `f.bits` into the flags of each open window (the game clears them as pages turn).
void ForceTextWindows(const TextWindowForce& f, const std::function<uint32_t(uint32_t, int)>& read,
                      const std::function<void(uint32_t, uint32_t, int)>& write);

/// RAM word holding the scene mode of the disc (game state +0x10B0: 0x8007E298 JP disc 1, 0x8007F9B8 US; Innocent
/// Sin +0x1098: 0x80079A18 Rev 1, 0x8007CAE8 translated), 0 when unknown. `image` as for BuildGamePatches. The scene
/// loop loads the overlay of table entry (mode & 0xFF); 2 = the battle overlay (F0789, IS F1; field encounters
/// store 0x1002).
uint32_t SceneModeAddress(const std::string& image);
inline bool IsBattleScene(uint32_t mode) { return (mode & 0xFFu) == 2u; }

/// What the achievements read of a Persona 2 disc's game state (docs/ACHIEVEMENTS.md), all 0 when unknown: money (u32
/// yen), the first character record (the protagonist; records of 0x54 bytes: +9 level u8, +0x18 EXP u32) and the field
/// area word (s16, MAP_TOUR.md). `image` as for SceneModeAddress.
/// `game_over`: the area of the scene that follows a lost battle, before the title screen.
struct P2StateAddrs { uint32_t money = 0, party = 0, area = 0, game_over = 0; };
P2StateAddrs P2StateAddresses(const std::string& image);

} // namespace personarm
