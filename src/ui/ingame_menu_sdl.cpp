#include "ui/ingame_menu_sdl.h"

#include <cmath>

namespace personarm::ui {

void OutputSize(SDL_Renderer* r, float* w, float* h) {
    int ow = 0, oh = 0;
    SDL_GetRenderOutputSize(r, &ow, &oh);  // the window's pixels, not a letterboxed logical size (a maximized window)
    *w = float(ow), *h = float(oh);
}

void AddEvent(const SDL_Event& e, SDL_Renderer* r, Input* in) {
    // shortcut: one stick and trigger state for every controller; two pads pushing at once may miss a move
    static int stick[6];  // per axis: -1, 0, 1 past half way
    auto to_pixels = [&](float x, float y) {
        int ww = 0, wh = 0;
        float ow = 0, oh = 0;
        SDL_GetWindowSize(SDL_GetRenderWindow(r), &ww, &wh);
        OutputSize(r, &ow, &oh);
        in->mouse_x = ww ? x * ow / float(ww) : x, in->mouse_y = wh ? y * oh / float(wh) : y;
    };
    switch (e.type) {
        case SDL_EVENT_KEY_DOWN: {
            const SDL_Scancode sc = e.key.scancode;
            if (sc == SDL_SCANCODE_UP) in->nav.push_back(Nav::kUp);
            else if (sc == SDL_SCANCODE_DOWN) in->nav.push_back(Nav::kDown);
            else if (sc == SDL_SCANCODE_LEFT) in->nav.push_back(Nav::kLeft);
            else if (sc == SDL_SCANCODE_RIGHT) in->nav.push_back(Nav::kRight);
            if (e.key.repeat) break;
            in->key = int(sc), in->last_down = int(sc);
            if (sc == SDL_SCANCODE_RETURN || sc == SDL_SCANCODE_KP_ENTER || sc == SDL_SCANCODE_SPACE) in->nav.push_back(Nav::kOk);
            else if (sc == SDL_SCANCODE_ESCAPE || sc == SDL_SCANCODE_BACKSPACE) in->nav.push_back(Nav::kBack);
            break;
        }
        case SDL_EVENT_KEY_UP: in->released.push_back(int(e.key.scancode)); break;
        case SDL_EVENT_GAMEPAD_BUTTON_DOWN: {
            const int b = e.gbutton.button;
            in->button = b, in->last_down = -1 - b;
            if (b == SDL_GAMEPAD_BUTTON_DPAD_UP) in->nav.push_back(Nav::kUp);
            else if (b == SDL_GAMEPAD_BUTTON_DPAD_DOWN) in->nav.push_back(Nav::kDown);
            else if (b == SDL_GAMEPAD_BUTTON_DPAD_LEFT) in->nav.push_back(Nav::kLeft);
            else if (b == SDL_GAMEPAD_BUTTON_DPAD_RIGHT) in->nav.push_back(Nav::kRight);
            else if (b == SDL_GAMEPAD_BUTTON_SOUTH) in->nav.push_back(Nav::kOk);
            else if (b == SDL_GAMEPAD_BUTTON_EAST || b == SDL_GAMEPAD_BUTTON_GUIDE) in->nav.push_back(Nav::kBack);
            break;
        }
        case SDL_EVENT_GAMEPAD_BUTTON_UP: in->released.push_back(-1 - int(e.gbutton.button)); break;
        case SDL_EVENT_GAMEPAD_AXIS_MOTION: {
            const int a = e.gaxis.axis;
            if (a < 0 || a >= 6) break;
            const int now = e.gaxis.value > 16384 ? 1 : e.gaxis.value < -16384 ? -1 : 0;
            if (now == stick[a]) break;
            stick[a] = now;
            if (a == SDL_GAMEPAD_AXIS_LEFTX && now) in->nav.push_back(now > 0 ? Nav::kRight : Nav::kLeft);
            if (a == SDL_GAMEPAD_AXIS_LEFTY && now) in->nav.push_back(now > 0 ? Nav::kDown : Nav::kUp);
            if (a == SDL_GAMEPAD_AXIS_LEFT_TRIGGER || a == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) {
                const int code = Input::kTriggerBase + a;
                if (now > 0) in->button = code, in->last_down = -1 - code;
                else in->released.push_back(-1 - code);
            }
            break;
        }
        case SDL_EVENT_MOUSE_MOTION: to_pixels(e.motion.x, e.motion.y), in->mouse_moved = true; break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
            to_pixels(e.button.x, e.button.y);
            if (e.button.button == SDL_BUTTON_LEFT) in->click = true;
            else if (e.button.button == SDL_BUTTON_RIGHT) in->nav.push_back(Nav::kBack);
            break;
        case SDL_EVENT_MOUSE_WHEEL: in->wheel += e.wheel.y; break;
        default: break;
    }
}

void Render(SDL_Renderer* r, const std::vector<DrawCmd>& cmds) {
    int lw = 0, lh = 0;
    SDL_RendererLogicalPresentation mode = SDL_LOGICAL_PRESENTATION_DISABLED;
    SDL_GetRenderLogicalPresentation(r, &lw, &lh, &mode);
    SDL_SetRenderLogicalPresentation(r, 0, 0, SDL_LOGICAL_PRESENTATION_DISABLED);
    SDL_SetRenderScale(r, 1, 1);
    SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
    for (const DrawCmd& c : cmds) {
        SDL_SetRenderDrawColor(r, c.color.r, c.color.g, c.color.b, c.color.a);
        if (c.kind == DrawCmd::kFill) {
            const SDL_FRect f{std::floor(c.x), std::floor(c.y), std::ceil(c.w), std::ceil(c.h)};
            SDL_RenderFillRect(r, &f);
        } else if (c.kind == DrawCmd::kSlant) {  // the right end cut from the top corner down and back by half the height
            const SDL_FColor col{c.color.r / 255.f, c.color.g / 255.f, c.color.b / 255.f, c.color.a / 255.f};
            const float cut = c.h / 2;
            const SDL_Vertex v[4] = {{{c.x, c.y}, col, {0, 0}}, {{c.x + c.w, c.y}, col, {0, 0}},
                                     {{c.x + c.w - cut, c.y + c.h}, col, {0, 0}}, {{c.x, c.y + c.h}, col, {0, 0}}};
            const int idx[6] = {0, 1, 2, 0, 2, 3};
            SDL_RenderGeometry(r, nullptr, v, 4, idx, 6);
        } else {  // the 8x8 debug font the host overlay uses, scaled to the cell
            const float sx = c.w / 8, sy = c.h / 8;
            SDL_SetRenderScale(r, sx, sy);
            SDL_RenderDebugText(r, std::floor(c.x) / sx, std::floor(c.y) / sy, c.text.c_str());
            SDL_SetRenderScale(r, 1, 1);
        }
    }
    SDL_SetRenderLogicalPresentation(r, lw, lh, mode);
}

std::string KeyName(int scancode) { return SDL_GetScancodeName(SDL_Scancode(scancode)); }

} // namespace personarm::ui
