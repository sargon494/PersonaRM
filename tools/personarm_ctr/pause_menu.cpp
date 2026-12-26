#include "pause_menu.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace personarm::ctr {

int SdlPadButton(const std::string& name);  // sdl_input.cpp
bool SdlPadDown(SDL_Gamepad* g, int button);

namespace {
const char* const kItems[] = {"Resume", "Controls", "Screens", "Volume", "Quit to launcher"};
constexpr int kCount = 5, kControls = 1, kScreensItem = 2, kVolume = 3, kQuitItem = 4;

std::string Get(const std::map<std::string, std::string>& m, const char* k) {
    const auto it = m.find(k);
    return it == m.end() ? std::string() : it->second;
}

std::string PadName(const std::string& b) {
    static const std::pair<const char*, const char*> kNames[] = {
        {"South", "A/Cross"}, {"East", "B/Circle"}, {"West", "X/Square"}, {"North", "Y/Triangle"},
        {"LeftTrigger", "LB/L1"}, {"RightTrigger", "RB/R1"}, {"LeftTrigger2", "LT/L2"}, {"RightTrigger2", "RT/R2"},
        {"LeftThumb", "L3"}, {"RightThumb", "R3"}, {"Select", "Back"}, {"Start", "Start"}, {"DPadUp", "D-pad up"},
        {"DPadDown", "D-pad down"}, {"DPadLeft", "D-pad left"}, {"DPadRight", "D-pad right"},
    };
    for (const auto& [n, label] : kNames)
        if (b == n) return label;
    return b.empty() ? "left stick" : b;
}

std::string Col(std::string s, size_t n) { return s.size() < n ? s + std::string(n - s.size(), ' ') : s.substr(0, n); }
} // namespace

bool PauseMenu::Event(const SDL_Event& e, Act* act) {
    *act = kNone;
    const bool key = e.type == SDL_EVENT_KEY_DOWN, pad = e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN;
    if (release_ && ((e.type == SDL_EVENT_KEY_UP && int(e.key.scancode) == release_) ||
                     (e.type == SDL_EVENT_GAMEPAD_BUTTON_UP && 1000 + int(e.gbutton.button) == release_))) {
        release_ = 0;
        return true;
    }
    if (!key && !pad) return false;
    const int sc = key ? int(e.key.scancode) : -1, button = pad ? int(e.gbutton.button) : -1;
    // an input of the player's (settings.toml's [keys] / [pad]) by its name, or a fixed key / button
    auto bound = [&](const char* name) {
        return (key && KeyScancode(Get(settings_.keys, name)) == sc) || (pad && SdlPadButton(Get(settings_.pad, name)) == button);
    };
    const bool guide = button == SDL_GAMEPAD_BUTTON_GUIDE, esc = sc == SDL_SCANCODE_ESCAPE;
    if (!open) {
        bool combo = false;  // Start and Select together, the player's
        if (pad && (bound("start") || bound("select")))
            combo = SdlPadDown(SDL_GetGamepadFromID(e.gbutton.which), SdlPadButton(Get(settings_.pad, bound("start") ? "select" : "start")));
        if (!((esc && !e.key.repeat) || guide || combo)) return false;
        open = true, sel_ = 0, controls_ = false;
        return true;
    }
    const int release = key ? sc : 1000 + button;
    const bool back = esc || guide || bound("b");
    const bool ok = sc == SDL_SCANCODE_RETURN || sc == SDL_SCANCODE_SPACE || bound("a");
    const bool up = sc == SDL_SCANCODE_UP || bound("up") || bound("circle_up");
    const bool down = sc == SDL_SCANCODE_DOWN || bound("down") || bound("circle_down");
    const int side = (sc == SDL_SCANCODE_RIGHT || bound("right") || bound("circle_right")) - (sc == SDL_SCANCODE_LEFT || bound("left") || bound("circle_left"));
    if (controls_) {
        if (back || ok) controls_ = false;
        return true;
    }
    if (back && !(key && e.key.repeat)) Close(release);
    else if (up) sel_ = (sel_ + kCount - 1) % kCount;
    else if (down) sel_ = (sel_ + 1) % kCount;
    else if (side && sel_ == kVolume) volume = std::clamp(std::round(volume * 10 + side) / 10, 0.0f, 1.0f);
    else if (ok && !(key && e.key.repeat)) {
        if (sel_ == 0) Close(release);
        else if (sel_ == kControls) controls_ = true;
        else if (sel_ == kScreensItem) *act = kScreens;
        else if (sel_ == kQuitItem) *act = kQuit;
    }
    return true;
}

void PauseMenu::Draw(SDL_Renderer* r, float w, float h) const {
    if (!open) return;
    std::vector<std::string> lines;
    if (controls_) {
        lines.push_back("CONTROLS");
        lines.push_back("");
        for (const CtrInput& i : kCtrInputs) {
            const char* name = SDL_GetScancodeName(SDL_Scancode(KeyScancode(Get(settings_.keys, i.name))));
            lines.push_back(Col(i.label, 17) + Col(*name ? name : "-", 10) + PadName(Get(settings_.pad, i.name)));
        }
        lines.push_back("Touch            left mouse button");
        lines.push_back("");
        lines.push_back("Change them in the launcher.");
    } else {
        lines.push_back("PAUSED");
        lines.push_back("");
        for (int i = 0; i < kCount; ++i)
            lines.push_back(i == kVolume ? std::string("Volume  < ") + std::to_string(int(std::lround(volume * 100))) + "% >" : kItems[i]);
        lines.push_back("");
        lines.push_back("Esc / Guide: back");
    }
    // 8 px glyphs at 10 px a line, the box in the middle of the layout; red marks the choice, as in the launcher
    size_t cols = 0;
    for (const std::string& l : lines) cols = std::max(cols, l.size());
    const float pad = 8, bw = float(cols) * 8 + 2 * pad, bh = float(lines.size()) * 10 + 2 * pad - 2;
    const float x = std::max(0.0f, (w - bw) / 2), y = std::max(0.0f, (h - bh) / 2);
    SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(r, 0, 0, 0, 150);
    const SDL_FRect all{0, 0, w, h}, box{x, y, bw, bh};
    SDL_RenderFillRect(r, &all);
    SDL_SetRenderDrawColor(r, 0x16, 0x15, 0x1a, 235);
    SDL_RenderFillRect(r, &box);
    SDL_SetRenderDrawColor(r, 0xd7, 0x17, 0x2a, 255);
    SDL_RenderRect(r, &box);
    for (size_t i = 0; i < lines.size(); ++i) {
        const float ly = y + pad + float(i) * 10;
        const bool chosen = !controls_ && int(i) == sel_ + 2;
        if (chosen) {
            const SDL_FRect bar{x + 2, ly - 1, bw - 4, 10};
            SDL_SetRenderDrawColor(r, 0xd7, 0x17, 0x2a, 255);
            SDL_RenderFillRect(r, &bar);
        }
        const bool dim = i + 1 == lines.size();
        SDL_SetRenderDrawColor(r, i == 0 ? 0xff : dim ? 0x9b : 0xf0, i == 0 ? 0x33 : dim ? 0x98 : 0xee, i == 0 ? 0x47 : dim ? 0xa3 : 0xf2, 255);
        if (chosen) SDL_SetRenderDrawColor(r, 255, 255, 255, 255);
        SDL_RenderDebugText(r, x + pad, ly, lines[i].c_str());
    }
}

} // namespace personarm::ctr
