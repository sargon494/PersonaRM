// personarm_ctr's pages of the shared in-game menu (src/ui/ingame_menu.h, docs/CTR_IO.md "Pause menu"): Paused,
// Settings and its sections, over settings.toml and the SMT IV enhancements of the cheat file. Pure logic: the
// window side (pause_menu.cpp) carries out what the player chose. Unit-tested in tests/unit/test_ingame_menu.cpp.
#pragma once
#include <string>
#include <vector>

#include "ctr/settings.h"
#include "ui/ingame_menu.h"

namespace personarm::ctr {

struct CtrMenu {
    std::string title, how;
    bool from_launcher = false, fullscreen = false;
    bool enhancements = false;  // SMT IV: its enhancements are cheats of `cheats`
    CtrSettings edit;           // settings.toml as the menu shows and changes it
    std::string started_shape;  // the top screen's shape this run started with
    std::string cheats;         // the cheat file's text as the menu changes it
    // what the player chose this frame
    std::string action;                // resume, fullscreen, launcher, quit; "" none
    std::vector<std::string> changed;  // layout, top_shape, scale, volume, keys, pad, enhancements
};

void BuildCtrMenu(ui::Menu& m, CtrMenu& p);

/// The SMT IV enhancements as cheats (the launcher's smt4_cheats): every name they use, and the code of each.
struct Enhancements { int exp = 1, macca = 1; bool easy_recruit = false; std::string widescreen = "off"; };
Enhancements ReadEnhancements(const std::string& cheats);
std::string WriteEnhancements(const std::string& cheats, const Enhancements& e);

} // namespace personarm::ctr
