#include "pause_menu.h"

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>

#include "ctr/prepare.h"  // FindCtrTitle
#include "ctr/state.h"
#include "host/host_logic.h"  // AgoText
#include "ui/ingame_menu_sdl.h"

namespace personarm::ctr {

int SdlPadButton(const std::string& name);  // sdl_input.cpp
bool SdlPadDown(SDL_Gamepad* g, int button);
bool SdlInputOpen(const CtrSettings& s);

namespace {
std::string Get(const std::map<std::string, std::string>& m, const char* k) {
    const auto it = m.find(k);
    return it == m.end() ? std::string() : it->second;
}
std::string ReadFile(const std::string& path) {
    std::ifstream in(std::filesystem::u8path(path), std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}
bool WriteFile(const std::string& path, const std::string& text) {
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::u8path(path).parent_path(), ec);
    std::ofstream out(std::filesystem::u8path(path), std::ios::binary | std::ios::trunc);
    out << text;
    return bool(out);
}
bool IsWidescreen(const Cheat& c) { return c.name.rfind("Widescreen", 0) == 0; }
} // namespace

PauseMenu::PauseMenu(SDL_Renderer* r, const CtrSettings& s, std::string settings_path, std::string cheats_path, uint64_t title_id,
                     std::vector<Cheat>* cheats, Runtime* rt,
                     Autosaver* autosave)
    : ren_(r), settings_path_(std::move(settings_path)), cheats_path_(std::move(cheats_path)), cheats_(cheats), rt_(rt), autosave_(autosave) {
    const CtrTitle* title = FindCtrTitle(title_id);
    page_.title = title ? title->name : "3DS game";
    page_.how = "Native engine: running its recompiled code";
    page_.from_launcher = std::getenv("PRM_LAUNCHER") != nullptr;
    page_.enhancements = title && title->enhancements;
    page_.camera = rt && rt->camera.available;
    page_.autosave = GameSignOf(title_id).field != 0;
    page_.edit = s;
    page_.started_shape = s.top_shape;
    saved_layout_ = s.layout;
    if (!cheats_path_.empty()) page_.cheats = ReadFile(cheats_path_);
    page_.states = r && rt;
    if (page_.states) boot_ = SaveState(*rt);
    auto age = [](const std::string& path) -> int64_t {
        std::error_code ec;
        const auto t = std::filesystem::last_write_time(std::filesystem::u8path(path), ec);
        return ec ? -1 : std::chrono::duration_cast<std::chrono::seconds>(std::filesystem::file_time_type::clock::now() - t).count();
    };
    page_.slot_age = [this, age](int slot) { return age(SlotPath(slot)); };
    if (page_.states && page_.autosave) page_.autosave_age = [this, age] { return age(autosave_->path); };
}

std::string PauseMenu::SlotPath(int slot) const {
    return (std::filesystem::u8path(rt_->save_dir) / "states" / ("slot" + std::to_string(slot + 1) + ".state")).u8string();
}

void PauseMenu::Notify(const std::string& text) {  // the log and, for a few seconds, the window's title
    SDL_Log("%s", text.c_str());
    SDL_SetWindowTitle(SDL_GetRenderWindow(ren_), ("PersonaRM - " + text).c_str());
    title_until_ = SDL_GetTicksNS() + 3 * SDL_NS_PER_SECOND;
}

void PauseMenu::State(const std::string& action) {
    const bool automatic = action == "load_autosave";
    const std::string slot = automatic ? "the autosave" : "slot " + std::to_string(page_.slot + 1);
    const std::string path = automatic ? autosave_->path : SlotPath(page_.slot);
    if (action != "save_state") autosave_->trigger.Forget();
    if (automatic) autosave_->Wait();
    std::string err;
    if (action == "reset") {
        if (LoadState(*rt_, boot_, &err)) Notify("reset");
        else Notify("could not reset: " + err);
    } else if (action == "save_state") {
        if (SaveStateFile(*rt_, path, &err)) Notify("saved to " + slot);
        else Notify("could not save " + slot + ": " + err);
    } else if (!automatic && page_.slot_age(page_.slot) < 0) {
        Notify("could not load: " + slot + " is empty");
    } else {
        if (LoadStateFile(*rt_, path, &err)) Notify("loaded " + slot);
        else Notify("could not load " + slot + ": " + err);
    }
}

bool PauseMenu::Event(const SDL_Event& e) {
    const bool key = e.type == SDL_EVENT_KEY_DOWN, pad = e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN;
    if (!menu_.IsOpen()) {
        if (page_.states && key && !e.key.repeat && e.key.key >= SDLK_F5 && e.key.key <= SDLK_F8) {
            if (e.key.key == SDLK_F5) State("save_state");
            else if (e.key.key == SDLK_F8) State("load_state");
            else {
                page_.slot = (page_.slot + (e.key.key == SDLK_F7 ? 1 : 3)) % 4;
                const int64_t age = page_.slot_age(page_.slot);
                Notify("slot " + std::to_string(page_.slot + 1) + (age < 0 ? " - empty" : " - saved " + host::AgoText(age)));
            }
            return true;
        }
        const bool up = e.type == SDL_EVENT_KEY_UP || e.type == SDL_EVENT_GAMEPAD_BUTTON_UP;
        if (up && menu_.Blocking()) {  // the key or button that closed the menu, let go
            ui::AddEvent(e, ren_, &in_);
            return true;
        }
        if (!key && !pad) return false;
        const int button = pad ? int(e.gbutton.button) : -1;
        // Start and Select together, the player's (settings.toml's [pad])
        auto bound = [&](const char* name) { return pad && SdlPadButton(Get(page_.edit.pad, name)) == button; };
        bool combo = false;
        if (bound("start") || bound("select"))
            combo = SdlPadDown(SDL_GetGamepadFromID(e.gbutton.which), SdlPadButton(Get(page_.edit.pad, bound("start") ? "select" : "start")));
        const bool esc = key && e.key.scancode == SDL_SCANCODE_ESCAPE && !e.key.repeat;
        if (!(esc || button == SDL_GAMEPAD_BUTTON_GUIDE || combo)) return false;
        menu_.Open("paused");
        in_ = ui::Input();
        return true;
    }
    ui::AddEvent(e, ren_, &in_);
    return e.type != SDL_EVENT_QUIT && e.type != SDL_EVENT_WINDOW_FOCUS_LOST && e.type != SDL_EVENT_WINDOW_FOCUS_GAINED;
}

PauseMenu::Act PauseMenu::Draw(std::string& layout, int& scale) {
    Act act = kNone;
    // QA, as personarm_sdl's (docs/SETTINGS.md): PRM_MENU_AT=N[:settings/sound] opens it at the Nth picture, once;
    // PRM_MENU_NAV=.ddo feeds a move a picture; PRM_WINDOW_SHOT=file.bmp saves the window after the moves, then quits
    const char* qa_at = std::getenv("PRM_MENU_AT");
    const char* qa_nav = std::getenv("PRM_MENU_NAV");
    if (qa_at && ++qa_pictures_ == std::atol(qa_at)) {
        menu_.Open("paused");
        for (std::string rest = std::strchr(qa_at, ':') ? std::strchr(qa_at, ':') + 1 : ""; !rest.empty();) {
            const size_t slash = rest.find('/');
            menu_.Push(rest.substr(0, slash));
            menu_.Begin(ui::Input(), 640, 480), BuildCtrMenu(menu_, page_), menu_.End();
            rest = slash == std::string::npos ? "" : rest.substr(slash + 1);
        }
    }
    if (menu_.IsOpen() && qa_nav && qa_nav[qa_nav_at_]) {
        static const std::string kKeys = "udlrob";
        if (const size_t k = kKeys.find(qa_nav[qa_nav_at_++]); k != std::string::npos) in_.nav.push_back(ui::Nav(k));
    }
    if (title_until_ && SDL_GetTicksNS() > title_until_) SDL_SetWindowTitle(SDL_GetRenderWindow(ren_), "PersonaRM"), title_until_ = 0;
    if (!menu_.IsOpen()) {
        menu_.Feed(in_);
        in_ = ui::Input();
        return act;
    }
    SDL_Window* win = SDL_GetRenderWindow(ren_);
    float w = 0, h = 0;
    ui::OutputSize(ren_, &w, &h);
    page_.edit.layout = layout, page_.edit.scale = scale;
    page_.fullscreen = SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN;
    menu_.Begin(in_, w, h);
    BuildCtrMenu(menu_, page_);
    menu_.End();
    ui::Render(ren_, menu_.Commands());
    in_ = ui::Input();
    const char* shot = std::getenv("PRM_WINDOW_SHOT");
    if (qa_at && shot && !(qa_nav && qa_nav[qa_nav_at_]))
        if (SDL_Surface* s = SDL_RenderReadPixels(ren_, nullptr)) SDL_SaveBMP(s, shot), SDL_DestroySurface(s), act = kQuit;
    if (page_.action == "resume") menu_.Close();
    else if (page_.action == "reset" || page_.action == "save_state" || page_.action == "load_state" || page_.action == "load_autosave") {
        State(page_.action);
        if (page_.action != "save_state") menu_.Close();  // back in the game, at the moment loaded
    }
    else if (page_.action == "fullscreen") SDL_SetWindowFullscreen(win, !page_.fullscreen);
    else if (page_.action == "launcher") act = kLauncher;
    else if (page_.action == "quit") act = kQuit;
    bool save = false;
    for (const std::string& c : page_.changed) {
        save = true;
        if (c == "layout") layout = saved_layout_ = page_.edit.layout, act = kLayout;
        else if (c == "overlay") act = kOverlay;
        else if (c == "scale" && !page_.fullscreen) {
            scale = page_.edit.scale;
            const ScreenLayout l = LayoutScreens(layout, page_.started_shape);
            SDL_SetWindowSize(win, int(std::ceil(l.width)) * scale, int(l.height) * scale);
        } else if (c == "keys" || c == "pad") {
            SdlInputOpen(page_.edit);
        } else if (c == "enhancements" && cheats_ && rt_) {
            // the new ones run from this frame; one turned off has its control byte cleared (0 = off, the overrides'
            // x1). The widescreen ones stay as the run started: the screens' shape changes after a restart.
            std::vector<Cheat> next;
            for (const Cheat& n : ParseCheats(page_.cheats)) if (!IsWidescreen(n)) next.push_back(n);
            for (const Cheat& old : *cheats_) {
                if (IsWidescreen(old)) { next.push_back(old); continue; }
                bool still = false;
                for (const Cheat& n : next) still |= n.enabled && n.name == old.name;
                if (old.enabled && !still)
                    for (const auto& [first, value] : old.code) {
                        const uint32_t zero = 0;
                        (void)value;
                        rt_->mem.Write(first & 0x0FFFFFFF, &zero, 4u >> (first >> 28));
                    }
            }
            *cheats_ = next;
        }
    }
    if (save) Save();
    return act;
}

void PauseMenu::Save() {
    CtrSettings s = page_.edit;
    s.layout = saved_layout_;  // F9 / F10 change the layout until the run ends; the menu's Layout is kept
    if (!settings_path_.empty() && !WriteFile(settings_path_, WriteSettings(ReadFile(settings_path_), s)))
        SDL_Log("pause menu: cannot write %s", settings_path_.c_str());
    if (!cheats_path_.empty() && page_.enhancements && ReadFile(cheats_path_) != page_.cheats && !WriteFile(cheats_path_, page_.cheats))
        SDL_Log("pause menu: cannot write %s", cheats_path_.c_str());
}

} // namespace personarm::ctr
