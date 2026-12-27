// Achievements (docs/ACHIEVEMENTS.md): the definitions shipped in data/achievements/<game>.json, the unlocks the game
// writes to achievements-<game>.json in its save folder (merged with the file, written atomically, never one lost), the
// detectors that read each game's memory, and the Steam-style toast both game windows draw with the in-game menu's
// commands. No SDL here: the hosts read the game and draw the commands.
#pragma once

#include <cstdint>
#include <deque>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

#include "ui/ingame_menu.h"  // DrawCmd

namespace personarm::ach {

struct Def {
    std::string id, title, description, icon;
    bool hidden = false;
};

/// A definitions file. False (and *err) when it is not JSON, has no "game" or an achievement lacks an id or title.
bool ParseDefs(const std::string& json, std::string* game, std::vector<Def>* defs, std::string* err = nullptr);

/// data/achievements/<game>.json in each start folder or above it (the program's folder, then the current one); empty
/// when there is none.
std::filesystem::path FindDefs(const std::string& game, const std::vector<std::filesystem::path>& starts);
/// FindDefs + ParseDefs, checking the file is this game's. False (and *err) when there is none or it is wrong.
bool LoadDefs(const std::string& game, const std::vector<std::filesystem::path>& starts, std::vector<Def>* defs, std::string* err);

/// The setting (P2 settings.json general.achievements, 3DS settings.toml achievements): "on" (default), "quiet"
/// (unlocked without the pop-up) or "off" (nothing tracked).
enum class Mode { kOn, kQuiet, kOff };
Mode ParseMode(const std::string& s);

/// One game's unlocks: what the store file holds plus this session's.
class Tracker {
public:
    /// Loads the store (a missing file is an empty one). `defs` empty: nothing ever unlocks.
    void Open(const std::string& game, std::vector<Def> defs, const std::filesystem::path& store);
    bool Active() const { return !defs_.empty(); }
    bool Unlocked(const std::string& id) const { return unlocked_.count(id) != 0; }
    /// Unlocks a defined achievement still locked: written at once, its title queued in `toasts`. True when it was.
    bool Unlock(const std::string& id, int64_t now_s);
    /// Adds played time (the game running, not paused): unlocks play_1h / play_10h when defined, and writes the total
    /// once a minute. Returns the total.
    double Play(double seconds, int64_t now_s);
    /// Merges with the file as it is now (the earliest time of each unlock, the play time added) and replaces it
    /// atomically. A file that does not parse is kept beside it with .bad added to its name, never overwritten blind.
    bool Save(std::string* err = nullptr);
    std::deque<std::string> toasts;  // titles of the unlocks not shown yet (the host moves them to its Toaster)

private:
    std::string game_;
    std::vector<Def> defs_;
    std::filesystem::path store_;
    std::map<std::string, int64_t> unlocked_;
    double play_ = 0, unsaved_play_ = 0;  // total, and the part not in the file yet
};

/// The pop-ups, one at a time: bottom-right, slides in, ~5 s, slides out; the next waits.
class Toaster {
public:
    static constexpr uint64_t kShowMs = 5000, kSlideMs = 250;
    void Push(std::string title) { queue_.push_back(std::move(title)); }
    bool Busy() const { return !queue_.empty(); }
    /// The commands to draw over the picture at `now_ms` in an output of w x h pixels (ui::Render); none when idle.
    std::vector<ui::DrawCmd> Frame(uint64_t now_ms, float w, float h);

private:
    std::deque<std::string> queue_;
    uint64_t start_ = 0;
    bool started_ = false;
};

/// Persona 2 (both games): the scene mode word (gameplay_patches.h SceneModeAddress) and whether the game wrote its
/// memory card this frame.
struct P2Detector {
    void Step(Tracker& t, uint32_t scene_mode, bool card_written, int64_t now_s);
};

/// Shin Megami Tensei IV (USA): the hero's EXP and Macca in the save block the game keeps in memory. Only changes
/// between two loaded values count: loading a save moves them from 0, which is never taken for a battle or a purchase.
struct Smt4Detector {
    static constexpr uint32_t kHeroExp = 0x08291CC0u, kMacca = 0x08291C8Cu;
    void Step(Tracker& t, uint32_t hero_exp, uint32_t macca, int64_t now_s);
    uint32_t exp = 0, macca = 0;  // last frame's
};

}  // namespace personarm::ach
