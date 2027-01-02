// The pause menu of personarm_ctr run --window (Native): Esc, the gamepad's Guide, or Start and Select together open
// the shared in-game menu (src/ui/ingame_menu.h) with this game's pages (menu_pages.h). While it is open the game
// stands still, hears nothing and gets no input (main.cpp). It is drawn by the window's present code over the
// screens, never into the game's picture or a frame dump. Changes apply at once and are saved to settings.toml and
// the cheat file, where the launcher reads them back after the run (docs/CTR_IO.md). Reset and the save states
// (src/ctr/state.h) are here too, with their keys: F5 saves to the slot, F8 loads it, F6 / F7 pick the slot (1-4),
// files <save dir>/states/slotN.state. "Load autosave" loads autosaver.h's.
#pragma once
#include <SDL3/SDL.h>

#include <cstdint>
#include <string>
#include <vector>

#include "autosaver.h"
#include "ctr/runtime/runtime.h"
#include "ctr/settings.h"
#include "menu_pages.h"
#include "ui/ingame_menu.h"

namespace personarm::ctr {

class PauseMenu {
public:
    enum Act { kNone, kLayout, kOverlay, kLauncher, kQuit };
    /// settings_path / cheats_path: the files the launcher writes ("" = not saved); cheats: the ones main runs each
    /// frame, swapped when the enhancements change; rt: the run, whose memory has a turned-off enhancement's control
    /// byte cleared and whose state the save states and Reset (back to this moment, before the first frame) take.
    PauseMenu(SDL_Renderer* r, const CtrSettings& s, std::string settings_path, std::string cheats_path, uint64_t title_id,
              std::vector<Cheat>* cheats, Runtime* rt, Autosaver* autosave);

    bool IsOpen() const { return menu_.IsOpen(); }
    /// The sound's gain while the game runs: the menu's volume, 0 when muted.
    float Gain() const { return page_.edit.mute ? 0.0f : page_.edit.volume; }
    /// The free camera's settings, as the menu has them now.
    const CameraSettings& Camera() const { return page_.edit.camera; }
    /// The settings as the menu has them now (single's overlay_size and overlay_corner).
    const CtrSettings& Settings() const { return page_.edit; }
    /// The achievements setting as the menu has it now (on, quiet, off).
    const std::string& Achievements() const { return page_.edit.achievements; }
    /// An event of the window, between frames. True when the menu took it (or its F5-F8), so the game and the other
    /// hotkeys must not see it.
    bool Event(const SDL_Event& e);
    /// Open, or just closed with the key or button that closed it still down: the game gets no input.
    bool Blocking() const { return menu_.Blocking(); }
    /// Over the screens, before the present: builds the page and carries out what the player chose. `layout` and
    /// `scale` are main's (F9 / F10 change them too); kLayout: the layout changed, main lays the screens out again;
    /// kOverlay: single's bottom screen has another size or corner.
    Act Draw(std::string& layout, int& scale);

private:
    void Save();
    void State(const std::string& action);  // save_state, load_state, reset
    void Notify(const std::string& text);
    std::string SlotPath(int slot) const;
    SDL_Renderer* ren_;
    ui::Menu menu_;
    ui::Input in_;
    CtrMenu page_;
    std::string settings_path_, cheats_path_, saved_layout_;
    std::vector<Cheat>* cheats_;
    Runtime* rt_;
    Autosaver* autosave_;
    std::vector<uint8_t> boot_;  // Reset's state
    uint64_t title_until_ = 0;   // the window's title shows a notice until then
    long qa_pictures_ = 0;
    size_t qa_nav_at_ = 0;
};

} // namespace personarm::ctr
