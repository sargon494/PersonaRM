// The pause menu of personarm_ctr run --window (Native): Esc, the gamepad's Guide, or Start and Select together open
// the shared in-game menu (src/ui/ingame_menu.h) with this game's pages (menu_pages.h). While it is open the game
// stands still, hears nothing and gets no input (main.cpp). It is drawn by the window's present code over the
// screens, never into the game's picture or a frame dump. Changes apply at once and are saved to settings.toml and
// the cheat file, where the launcher reads them back after the run (docs/CTR_IO.md).
#pragma once
#include <SDL3/SDL.h>

#include <string>
#include <vector>

#include "ctr/settings.h"
#include "menu_pages.h"
#include "ui/ingame_menu.h"

namespace personarm::ctr {

class PauseMenu {
public:
    enum Act { kNone, kLayout, kLauncher, kQuit };
    /// settings_path / cheats_path: the files the launcher writes ("" = not saved); cheats: the ones main runs each
    /// frame, swapped when the enhancements change; mem: where a turned-off enhancement's control byte is cleared.
    PauseMenu(SDL_Renderer* r, const CtrSettings& s, std::string settings_path, std::string cheats_path, bool smt4,
              std::vector<Cheat>* cheats, Memory* mem);

    bool IsOpen() const { return menu_.IsOpen(); }
    /// The sound's gain while the game runs: the menu's volume, 0 when muted.
    float Gain() const { return page_.edit.mute ? 0.0f : page_.edit.volume; }
    /// An event of the window. True when the menu took it, so the game and the hotkeys must not see it.
    bool Event(const SDL_Event& e);
    /// Open, or just closed with the key or button that closed it still down: the game gets no input.
    bool Blocking() const { return menu_.Blocking(); }
    /// Over the screens, before the present: builds the page and carries out what the player chose. `layout` and
    /// `scale` are main's (F9 / F10 change them too); kLayout: the layout changed, main lays the screens out again.
    Act Draw(std::string& layout, int& scale);

private:
    void Save();
    SDL_Renderer* ren_;
    ui::Menu menu_;
    ui::Input in_;
    CtrMenu page_;
    std::string settings_path_, cheats_path_, saved_layout_;
    std::vector<Cheat>* cheats_;
    Memory* mem_;
    long qa_pictures_ = 0;
    size_t qa_nav_at_ = 0;
};

} // namespace personarm::ctr
