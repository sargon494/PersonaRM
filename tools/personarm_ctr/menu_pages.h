// personarm_ctr's pages of the shared in-game menu (src/ui/ingame_menu.h, docs/CTR_IO.md "Pause menu"): Paused,
// Settings and its sections, over settings.toml and the SMT IV enhancements of the cheat file. Pure logic: the
// window side (pause_menu.cpp) carries out what the player chose. Unit-tested in tests/unit/test_ingame_menu.cpp.
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "ctr/settings.h"
#include "ui/ingame_menu.h"

namespace personarm::ctr {

struct CtrMenu {
    std::string title, how;
    bool from_launcher = false, fullscreen = false;
    bool enhancements = false;  // SMT IV: its enhancements are cheats of `cheats`
    bool camera = false;        // the free camera works in this game (FreeCamera::available)
    bool autosave = false;      // the autosave works in this game (GameSignOf)
    CtrSettings edit;           // settings.toml as the menu shows and changes it
    std::string started_shape;  // the top screen's shape this run started with
    std::string cheats;         // the cheat file's text as the menu changes it
    bool states = false;        // Reset and the save-state slots
    int slot = 0;               // the save-state slot (0-3, shown as 1-4); the menu may change it
    std::function<int64_t(int)> slot_age;  // seconds since slot N was saved, < 0 = empty
    std::function<int64_t()> autosave_age;  // the same for the autosave
    // what the player chose this frame
    std::string action;                // resume, reset, fullscreen, save_state, load_state, load_autosave, launcher, quit; "" none
    std::vector<std::string> changed;  // layout, overlay, top_shape, scale, volume, keys, pad, camera, enhancements, achievements, autosave
};

void BuildCtrMenu(ui::Menu& m, CtrMenu& p);

/// The SMT IV enhancements as cheats (the launcher's smt4_cheats): every name they use, and the code of each.
struct Enhancements { int exp = 1, macca = 1; bool easy_recruit = false; std::string widescreen = "off"; };
Enhancements ReadEnhancements(const std::string& cheats);
std::string WriteEnhancements(const std::string& cheats, const Enhancements& e);

} // namespace personarm::ctr
