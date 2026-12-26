// The pause menu of personarm_ctr run --window (Native): Esc, the gamepad's Guide, or Start and Select together open
// it over the screens. While it is open the game stands still, hears nothing and gets no input (main.cpp). It is drawn
// by the window's present code over the screens, never into the game's picture or a frame dump.
#pragma once
#include <SDL3/SDL.h>

#include "ctr/settings.h"

namespace personarm::ctr {

class PauseMenu {
public:
    enum Act { kNone, kScreens, kQuit };
    explicit PauseMenu(const CtrSettings& s) : volume(s.volume), settings_(s) {}

    bool open = false;
    float volume;  // 0 to 1, what the menu's Volume shows; the sound's gain while the game runs

    /// An event of the window. True when the menu took it, so the game and the hotkeys must not see it; *act says
    /// what the caller does (the next screen layout, quit).
    bool Event(const SDL_Event& e, Act* act);
    /// Open, or just closed with the key or button that closed it still down: the game gets no input.
    bool Blocking() const { return open || release_ != 0; }
    /// Over the screens, in the renderer's coordinates (the layout's w x h).
    void Draw(SDL_Renderer* r, float w, float h) const;

private:
    void Close(int release) { open = false, controls_ = false, release_ = release; }
    const CtrSettings& settings_;
    int sel_ = 0;
    bool controls_ = false;  // the Controls page
    int release_ = 0;        // the key (scancode) or button (1000 + SDL button) that closed the menu, until let go
};

} // namespace personarm::ctr
