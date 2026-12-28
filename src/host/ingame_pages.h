#pragma once
// personarm_sdl's pages of the shared in-game menu (src/ui/ingame_menu.h, docs/SETTINGS.md "In-game menu"): Paused,
// Settings and its sections, over the options settings.json has. Pure logic: the host carries out what the player
// chose (P2Menu::action, ::changed). Unit-tested in tests/unit/test_ingame_menu.cpp.

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "host/settings.h"
#include "ui/ingame_menu.h"

namespace personarm::host {

struct P2Menu {
    std::string title, how;      // the game, and how it runs ("Running its recompiled code")
    bool from_launcher = false;  // started by the launcher: "Back to the launcher" is offered
    bool fullscreen = false;
    int slot = 0;                // the save-state slot (0-9); the menu may change it
    std::function<int64_t(int)> slot_age;      // seconds since slot N was saved, < 0 = empty
    std::function<int64_t()> autosave_age;     // the same for the autosave
    std::function<std::string(int)> key_name;  // scancode -> key name as settings.json writes it (SDL's)
    std::function<std::string(int)> pad_name;  // ui::Input button code -> button name as settings.json writes it
    Settings edit;     // the settings as the menu shows and changes them
    Settings started;  // what this run started with: an option that differs and is not live "applies after restart"
    std::string serial;  // the game's section of edit.games
    // what the player chose this frame
    std::string action;                // resume, reset, fullscreen, save_state, load_state, load_autosave, launcher, quit; "" none
    std::vector<std::string> changed;  // settings keys changed: "audio.master_volume", "game.text_speed", "input.keyboard"...
};

void BuildP2Menu(ui::Menu& m, P2Menu& p);

/// Copies one key P2Menu::changed names from `from` onto `to` (the settings file as it is now: the launcher may
/// have changed other keys meanwhile).
void CopySetting(const Settings& from, Settings& to, const std::string& serial, const std::string& key);

} // namespace personarm::host
