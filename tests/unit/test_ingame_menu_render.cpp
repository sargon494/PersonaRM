// The in-game menu drawn by SDL's software renderer into a surface (no window): its title block is red and its text
// is drawn. PRM_MENU_SHOTS=<dir> also writes each page as a PNG, the way to look at the design headlessly.
#undef NDEBUG
#include <SDL3/SDL.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "achievements/achievements.h"
#include "host/ingame_pages.h"
#include "loader/png_codec.h"
#include "menu_pages.h"
#include "ui/ingame_menu_sdl.h"

using namespace personarm;

#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); std::abort(); } } while (0)

// a stand-in for the game's picture: dark blue to orange bands
static void Backdrop(SDL_Renderer* r, int w, int h) {
    for (int y = 0; y < h; y += 8) {
        SDL_SetRenderDrawColor(r, Uint8(20 + 180 * y / h), Uint8(40 + 60 * y / h), Uint8(120 - 100 * y / h), 255);
        const SDL_FRect band{0, float(y), float(w), 8};
        SDL_RenderFillRect(r, &band);
    }
}

template <typename Build>
static void Shot(const char* name, int w, int h, ui::Menu& m, Build build, const ui::Input& in = ui::Input()) {
    SDL_Surface* s = SDL_CreateSurface(w, h, SDL_PIXELFORMAT_ABGR8888);
    SDL_Renderer* r = SDL_CreateSoftwareRenderer(s);
    CHECK(s && r);
    Backdrop(r, w, h);
    m.Begin(in, float(w), float(h));
    build();
    m.End();
    ui::Render(r, m.Commands());
    SDL_RenderPresent(r);
    // the title's block: red, a little in from the panel's top left
    const int sc = m.TextScale(), px = std::min((w - std::min(w, 46 * 8 * sc + 24 * sc)) / 2, 32 * sc) + 4 * sc, py = 18 * sc;
    const uint8_t* p = static_cast<const uint8_t*>(s->pixels) + size_t(py) * s->pitch + size_t(px) * 4;
    CHECK(p[0] == 0xd7 && p[1] == 0x17 && p[2] == 0x2a);
    if (const char* dir = std::getenv("PRM_MENU_SHOTS")) {
        const std::string path = std::string(dir) + "/" + name + ".png";
        CHECK(PngCodec::EncodeToFile(path, uint32_t(w), uint32_t(h), static_cast<const uint8_t*>(s->pixels)));
        std::printf("wrote %s\n", path.c_str());
    }
    SDL_DestroyRenderer(r);
    SDL_DestroySurface(s);
}

// The achievement pop-up (src/achievements) drawn by the same commands, offscreen: the card bottom-right, its red
// accent and the gold trophy where the layout puts them.
static void ToastShot(int w, int h) {
    SDL_Surface* s = SDL_CreateSurface(w, h, SDL_PIXELFORMAT_ABGR8888);
    SDL_Renderer* r = SDL_CreateSoftwareRenderer(s);
    CHECK(s && r);
    Backdrop(r, w, h);
    ach::Toaster t;
    t.Push("Into the Fray");
    t.Frame(0, float(w), float(h));
    ui::Render(r, t.Frame(1000, float(w), float(h)));  // fully in
    SDL_RenderPresent(r);
    const int u = std::max(1, h / 540), x = w - 8 * u - 240 * u, y = h - 8 * u - 40 * u;
    auto px = [&](int ax, int ay) { return static_cast<const uint8_t*>(s->pixels) + size_t(ay) * s->pitch + size_t(ax) * 4; };
    const uint8_t* accent = px(x + u / 2, y + 20 * u);
    CHECK(accent[0] == 0xd7 && accent[1] == 0x17 && accent[2] == 0x2a);
    const uint8_t* cup = px(x + 22 * u, y + 15 * u);
    CHECK(cup[0] == 0xe8 && cup[1] == 0xb8 && cup[2] == 0x4a);
    if (const char* dir = std::getenv("PRM_MENU_SHOTS")) {
        const std::string path = std::string(dir) + "/achievement_toast_" + std::to_string(h) + "p.png";
        CHECK(PngCodec::EncodeToFile(path, uint32_t(w), uint32_t(h), static_cast<const uint8_t*>(s->pixels)));
        std::printf("wrote %s\n", path.c_str());
    }
    SDL_DestroyRenderer(r);
    SDL_DestroySurface(s);
}

int main() {
    ToastShot(1920, 1080);
    ToastShot(1280, 720);
    host::P2Menu p;
    p.title = "Persona 2 (SLUS-01158)", p.how = "Running its recompiled code", p.serial = "SLUS-01158", p.from_launcher = true;
    p.edit = p.started = host::DefaultSettings();
    p.edit.video.renderer = "gpu";  // changed this run: "Applies after restart"
    p.slot = 2;
    p.slot_age = [](int) -> int64_t { return 4 * 60; };
    ui::Menu m;
    auto p2 = [&] { host::BuildP2Menu(m, p); };
    auto go = [&](const char* page) { m.Push(page), m.Begin(ui::Input(), 1280, 720), p2(), m.End(); };
    m.Open("paused");
    for (int i = 0; i < 2; ++i) m.Begin(ui::Input(), 1280, 720), p2(), m.End();
    ui::Input down;
    down.nav = {ui::Nav::kDown, ui::Nav::kDown, ui::Nav::kDown};
    Shot("p2_paused_720p", 1280, 720, m, p2, down);
    Shot("p2_paused_4k", 3840, 2160, m, p2);
    Shot("p2_paused_small", 640, 480, m, p2);
    go("settings");
    Shot("p2_settings_1080p", 1920, 1080, m, p2);
    go("video");
    m.Begin(ui::Input(), 1920, 1080), p2(), m.End();
    Shot("p2_video_1080p", 1920, 1080, m, p2);
    m.Pop(), m.Begin(ui::Input(), 1920, 1080), p2(), m.End();
    go("controls");
    ui::Input ok;
    ok.nav = {ui::Nav::kOk};
    m.Begin(ok, 1920, 1080), p2(), m.End();  // waits for a key
    Shot("p2_controls_capture_1080p", 1920, 1080, m, p2);

    ctr::CtrMenu c;
    c.title = "Shin Megami Tensei IV", c.how = "Native engine: running its recompiled code", c.enhancements = true, c.from_launcher = true;
    c.started_shape = c.edit.top_shape;
    c.states = true, c.slot_age = [](int) -> int64_t { return 300; };
    ui::Menu n;
    auto build = [&] { ctr::BuildCtrMenu(n, c); };
    n.Open("paused");
    n.Begin(ui::Input(), 800, 960), build(), n.End();
    Shot("ctr_paused_stacked_x2", 800, 960, n, build);
    n.Push("settings"), n.Begin(ui::Input(), 800, 960), build(), n.End();
    n.Push("enhancements"), n.Begin(ui::Input(), 800, 960), build(), n.End();
    Shot("ctr_enhancements_x2", 800, 960, n, build);
    n.Pop(), n.Begin(ui::Input(), 800, 960), build(), n.End();
    n.Push("controls"), n.Begin(ui::Input(), 800, 960), build(), n.End();
    Shot("ctr_controls_1080p", 1920, 1080, n, build);
    std::printf("ingame menu render: ok\n");
    return 0;
}
