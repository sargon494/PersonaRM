// The in-game menu's SDL side (ingame_menu.h): window events into its Input, its commands onto the window.
#pragma once
#include <SDL3/SDL.h>

#include <string>

#include "ui/ingame_menu.h"

namespace personarm::ui {

/// Adds a window event to `in` (pointer positions in the renderer's output pixels): arrows / D-pad / left stick
/// move, Enter / Space / A choose, Esc / Backspace / B / Guide / the right mouse button go back.
void AddEvent(const SDL_Event& e, SDL_Renderer* r, Input* in);
/// The renderer's output size in pixels.
void OutputSize(SDL_Renderer* r, float* w, float* h);
/// Draws the commands over what the renderer holds, in output pixels (its logical size and scale set aside, then
/// put back). Call before SDL_RenderPresent and after any screenshot read: the menu is never in one.
void Render(SDL_Renderer* r, const std::vector<DrawCmd>& cmds);
/// A key by scancode, as SDL names it ("W", "Left Shift").
std::string KeyName(int scancode);

} // namespace personarm::ui
