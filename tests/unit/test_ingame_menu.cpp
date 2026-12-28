// The shared in-game menu (src/ui/ingame_menu.h) and both hosts' pages: navigation, choosing, key capture, the
// release guard, mouse, and each host's settings written back and read again. Headless, synthetic settings only.
#undef NDEBUG
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>

#include "ctr/settings.h"
#include "host/ingame_pages.h"
#include "host/settings.h"
#include "menu_pages.h"
#include "ui/ingame_menu.h"

using namespace personarm;

static int g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); std::abort(); } } while (0)

static ui::Input Nav(std::initializer_list<ui::Nav> n) { ui::Input in; in.nav = n; return in; }

// One frame of a P2 menu: the input, the page built, the menu closed by End if it was popped.
static void Frame(ui::Menu& m, host::P2Menu& p, const ui::Input& in = ui::Input()) {
    m.Begin(in, 1280, 720);
    host::BuildP2Menu(m, p);
    m.End();
}

static bool Drew(const ui::Menu& m, const std::string& text) {
    for (const ui::DrawCmd& c : m.Commands())
        if (c.kind == ui::DrawCmd::kText && c.text.find(text) != std::string::npos) return true;
    return false;
}

static host::P2Menu P2() {
    host::P2Menu p;
    p.title = "Persona 2 (SLUS-01158)";
    p.serial = "SLUS-01158";
    p.edit = p.started = host::DefaultSettings();
    p.key_name = [](int sc) { return sc == 26 ? std::string("W") : std::string("?"); };
    p.pad_name = [](int code) { return code == 3 ? std::string("y") : std::string("?"); };
    p.slot_age = [](int slot) -> int64_t { return slot == 1 ? 120 : -1; };
    return p;
}

static void TestNavigation() {
    ui::Menu m;
    host::P2Menu p = P2();
    CHECK(!m.IsOpen() && !m.Blocking());
    m.Open("paused");
    Frame(m, p);
    CHECK(m.Focus() == 0 && Drew(m, "PAUSED") && Drew(m, "Resume") && Drew(m, "Empty"));
    CHECK(m.TextScale() == 2);  // 720p: glyphs twice their size
    Frame(m, p, Nav({ui::Nav::kUp}));  // wraps to the last row (Quit)
    CHECK(m.Focus() > 5);
    Frame(m, p, Nav({ui::Nav::kOk}));
    CHECK(p.action == "quit");
    Frame(m, p, Nav({ui::Nav::kDown, ui::Nav::kDown}));
    CHECK(m.Focus() == 1);
    Frame(m, p, Nav({ui::Nav::kOk}));
    CHECK(p.action == "reset");
    // the slot: left / right, and its note
    Frame(m, p, Nav({ui::Nav::kDown, ui::Nav::kDown}));
    Frame(m, p, Nav({ui::Nav::kRight}));
    CHECK(p.slot == 1);
    Frame(m, p);
    CHECK(Drew(m, "Saved 2 min ago"));
    // Settings, then a section, then back twice
    while (!Drew(m, "Settings") || m.Focus() != 6) Frame(m, p, Nav({ui::Nav::kDown}));
    Frame(m, p, Nav({ui::Nav::kOk}));
    CHECK(m.Page() == "settings");
    Frame(m, p);  // a page's first frame counts its rows: up / down move from the next
    Frame(m, p, Nav({ui::Nav::kDown, ui::Nav::kDown, ui::Nav::kOk}));  // Video, Gameplay, Sound
    CHECK(m.Page() == "sound");
    Frame(m, p);
    CHECK(Drew(m, "SOUND") && Drew(m, "< Back"));
    Frame(m, p, Nav({ui::Nav::kBack}));
    CHECK(m.Page() == "settings");
    Frame(m, p, Nav({ui::Nav::kBack}));
    CHECK(m.Page() == "paused");
    // Back from the first page closes; the key that did it holds the game's input until let go
    ui::Input esc = Nav({ui::Nav::kBack});
    esc.last_down = ui::Input::kEscape;
    Frame(m, p, esc);
    CHECK(!m.IsOpen() && m.Blocking());
    ui::Input up;
    up.released = {ui::Input::kEscape};
    m.Feed(up);
    CHECK(!m.Blocking());
}

static void TestMouse() {
    ui::Menu m;
    host::P2Menu p = P2();
    m.Open("paused");
    Frame(m, p);
    // the "Load state" row: hover focuses it, a click chooses it
    float y = -1;
    for (const ui::DrawCmd& c : m.Commands())
        if (c.kind == ui::DrawCmd::kText && c.text == "Load state") y = c.y + 2;
    CHECK(y > 0);
    ui::Input in;
    in.mouse_x = 200, in.mouse_y = y, in.mouse_moved = true;
    Frame(m, p, in);
    CHECK(m.Focus() == 5);
    in.click = true, in.mouse_moved = false;
    Frame(m, p, in);
    CHECK(p.action == "load_state");
}

static void TestCaptureAndP2Settings() {
    ui::Menu m;
    host::P2Menu p = P2();
    m.Open("paused");
    m.Push("settings");
    Frame(m, p);
    m.Push("controls");
    Frame(m, p);
    CHECK(m.Page() == "controls");
    Frame(m, p, Nav({ui::Nav::kOk}));  // "Up": waits for a key
    CHECK(m.Capturing());
    Frame(m, p);
    CHECK(Drew(m, "PRESS A KEY"));
    ui::Input w;
    w.key = 26, w.nav = {ui::Nav::kUp};  // W, also an arrow-like move: the capture takes it, the menu does not move
    Frame(m, p, w);
    CHECK(!m.Capturing() && p.edit.keyboard["up"] == std::vector<std::string>{"W"} && p.changed == std::vector<std::string>{"input.keyboard"});
    CHECK(m.Focus() == 0);
    Frame(m, p, Nav({ui::Nav::kDown, ui::Nav::kOk}));  // "Down": Esc cancels
    ui::Input esc;
    esc.key = ui::Input::kEscape, esc.nav = {ui::Nav::kBack};
    Frame(m, p, esc);
    CHECK(!m.Capturing() && m.Page() == "controls" && p.edit.keyboard["down"] == host::DefaultSettings().keyboard["down"]);
    // the controller page takes a button
    Frame(m, p, Nav({ui::Nav::kBack}));
    m.Push("controller");
    Frame(m, p);
    Frame(m, p);
    Frame(m, p, Nav({ui::Nav::kDown, ui::Nav::kDown, ui::Nav::kDown, ui::Nav::kDown, ui::Nav::kDown, ui::Nav::kDown, ui::Nav::kDown, ui::Nav::kOk}));
    ui::Input y;
    y.button = 3;
    Frame(m, p, y);
    CHECK(p.edit.gamepad["triangle"] == std::vector<std::string>{"y"} && p.changed == std::vector<std::string>{"input.gamepad"});
    // Sound: the volume slider by D-pad, then written back onto the file as it is on disk and read again
    Frame(m, p, Nav({ui::Nav::kBack}));
    m.Push("sound");
    Frame(m, p);
    Frame(m, p, Nav({ui::Nav::kLeft, ui::Nav::kLeft}));
    CHECK(p.edit.audio.master_volume == 90 && p.changed.back() == "audio.master_volume");
    Frame(m, p, Nav({ui::Nav::kDown, ui::Nav::kOk}));
    CHECK(p.edit.audio.mute);
    // Video: a renderer change applies after restart, the note says so
    Frame(m, p, Nav({ui::Nav::kBack}));
    m.Push("video");
    Frame(m, p);
    Frame(m, p, Nav({ui::Nav::kRight}));
    CHECK(p.edit.video.renderer == "gpu");
    Frame(m, p);
    CHECK(Drew(m, "Applies after restart"));
    // Gameplay: per disc
    Frame(m, p, Nav({ui::Nav::kBack}));
    m.Push("gameplay");
    Frame(m, p);
    Frame(m, p, Nav({ui::Nav::kRight, ui::Nav::kRight}));
    CHECK(p.edit.games["SLUS-01158"].text_speed == "instant");

    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "prm_ingame_menu_test";
    fs::create_directories(dir);
    const std::string path = (dir / "settings.json").string();
    // the launcher's file: a key the host does not know, and a window scale the menu never touched
    std::ofstream(path) << R"({"video":{"window_scale":5,"future_key":1},"launcher_only":{"x":2}})";
    host::Settings disk = host::LoadSettings(path, nullptr);
    for (const char* k : {"audio.master_volume", "audio.mute", "video.renderer", "input.keyboard", "game.text_speed"})
        host::CopySetting(p.edit, disk, p.serial, k);
    CHECK(host::SaveSettings(path, disk));
    const host::Settings back = host::LoadSettings(path, nullptr);
    CHECK(back.audio.master_volume == 90 && back.audio.mute && back.video.renderer == "gpu" && back.video.window_scale == 5);
    CHECK(back.keyboard.at("up") == std::vector<std::string>{"W"} && back.games.at("SLUS-01158").text_speed == "instant");
    {
        std::ifstream in(path);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        CHECK(text.find("launcher_only") != std::string::npos && text.find("future_key") != std::string::npos);
    }
    std::error_code ec;
    fs::remove_all(dir, ec);
}

static void TestCtr() {
    ui::Menu m;
    ctr::CtrMenu p;
    p.title = "Shin Megami Tensei IV";
    p.enhancements = true;
    p.started_shape = p.edit.top_shape;
    auto frame = [&](const ui::Input& in = ui::Input()) { m.Begin(in, 800, 960), ctr::BuildCtrMenu(m, p), m.End(); };
    m.Open("paused");
    frame();
    CHECK(Drew(m, "PAUSED") && !Drew(m, "Reset") && !Drew(m, "Slot"));  // no runtime to reset or save (headless)
    p.states = true;
    p.slot_age = [](int slot) -> int64_t { return slot == 1 ? 120 : -1; };
    frame();
    CHECK(Drew(m, "Reset") && Drew(m, "SLOT 1") && Drew(m, "Empty"));
    frame(Nav({ui::Nav::kDown, ui::Nav::kDown, ui::Nav::kDown, ui::Nav::kRight}));  // Slot: 2
    frame();
    CHECK(p.slot == 1 && Drew(m, "SLOT 2") && Drew(m, "Saved 2 min ago"));
    frame(Nav({ui::Nav::kDown, ui::Nav::kOk}));
    CHECK(p.action == "save_state");
    frame(Nav({ui::Nav::kDown, ui::Nav::kOk}));
    CHECK(p.action == "load_state");
    frame(Nav({ui::Nav::kUp, ui::Nav::kUp, ui::Nav::kUp, ui::Nav::kUp, ui::Nav::kOk}));
    CHECK(p.action == "reset");
    m.Push("settings");
    frame();
    m.Push("controls");
    frame();
    frame(Nav({ui::Nav::kOk}));  // A
    ui::Input k;
    k.key = 13;  // J
    frame(k);
    CHECK(p.edit.keys["a"] == "KeyJ" && p.changed == std::vector<std::string>{"keys"});
    frame(Nav({ui::Nav::kBack}));
    m.Push("controller");
    frame();
    frame(Nav({ui::Nav::kOk}));
    ui::Input b;
    b.button = ui::Input::kTriggerBase + 5;  // the right trigger
    frame(b);
    CHECK(p.edit.pad["a"] == "RightTrigger2");
    frame(Nav({ui::Nav::kBack}));
    m.Push("enhancements");
    frame();
    frame(Nav({ui::Nav::kRight, ui::Nav::kRight}));  // EXP x3
    CHECK(p.changed.back() == "enhancements" && p.cheats.find("[Hero EXP x3]\n*citra_enabled") != std::string::npos);
    CHECK(ctr::ReadEnhancements(p.cheats).exp == 3);
    frame(Nav({ui::Nav::kBack}));
    CHECK(!Drew(m, "Camera"));  // only where the free camera works
    p.camera = true;
    m.Push("camera");
    frame();
    frame(Nav({ui::Nav::kOk}));
    CHECK(!p.edit.camera.on && p.changed == std::vector<std::string>{"camera"});
    frame(Nav({ui::Nav::kDown, ui::Nav::kRight}));
    CHECK(p.edit.camera.stick == 125 && p.edit.camera.mouse == 100);
    frame(Nav({ui::Nav::kBack}));
    frame();
    CHECK(Drew(m, "Camera"));
    m.Push("sound");
    frame();
    frame(Nav({ui::Nav::kLeft}));
    CHECK(p.edit.volume == 0.95f);
    frame(Nav({ui::Nav::kBack}));
    m.Push("screens");
    frame();
    frame(Nav({ui::Nav::kRight}));
    CHECK(p.edit.layout == "side_by_side");
    frame(Nav({ui::Nav::kDown, ui::Nav::kDown, ui::Nav::kRight}));  // Widescreen 16:9
    CHECK(p.edit.top_shape == "wide16x9" && ctr::ReadEnhancements(p.cheats).widescreen == "16:9" && ctr::ReadEnhancements(p.cheats).exp == 3);
    frame();
    CHECK(Drew(m, "Applies after restart"));

    // single's bottom screen: size and corner, only with that layout
    CHECK(!Drew(m, "Bottom screen corner"));
    p.edit.layout = "single";
    frame();
    CHECK(Drew(m, "Bottom screen corner"));
    frame(Nav({ui::Nav::kUp, ui::Nav::kRight}));  // the third row is the corner now
    CHECK(p.edit.overlay_size == "large" && p.changed == std::vector<std::string>{"overlay"});
    p.edit.layout = "side_by_side";

    // written back: the player's other lines and cheats stay; read again, the same settings
    const std::string old = "language = \"english\"\nlayout = \"stacked\"\n\n[keys]\na = \"KeyL\"\nmenu = \"F1\"\n";
    const std::string toml = ctr::WriteSettings(old, p.edit);
    const ctr::CtrSettings back = ctr::ParseSettings(toml);
    CHECK(back.layout == "side_by_side" && back.top_shape == "wide16x9" && back.volume == 0.95f && back.keys.at("a") == "KeyJ" &&
          back.pad.at("a") == "RightTrigger2");
    CHECK(toml.find("language = \"english\"") != std::string::npos && toml.find("menu = \"F1\"") != std::string::npos);
    CHECK(ctr::WriteSettings(toml, p.edit) == toml);
    const std::string mine = "[Infinite HP]\n*citra_enabled\n0012AB00 0000FFFF\n\n";
    const std::string merged = ctr::WriteEnhancements(mine, ctr::ReadEnhancements(p.cheats));
    CHECK(merged.rfind(mine, 0) == 0 && ctr::ReadEnhancements(merged).exp == 3);
    CHECK(ctr::WriteEnhancements(merged, ctr::Enhancements()) == mine);
    CHECK(ctr::KeyCode(26) == "KeyW" && ctr::KeyCode(82) == "ArrowUp" && ctr::KeyCode(0).empty());
}

/// The unplugged controller's notice stays inside the window at every size, below the full-window dimming.
void TestControllerLost() {
    for (const auto& [w, h] : {std::pair{320.f, 240.f}, {800.f, 480.f}, {1920.f, 1080.f}, {3840.f, 2160.f}}) {
        const std::vector<ui::DrawCmd> cmds = ui::ControllerLost(w, h);
        bool inside = true;
        for (const ui::DrawCmd& c : cmds)
            inside &= c.x >= 0 && c.y >= 0 && c.x + c.w * (c.kind == ui::DrawCmd::kText ? float(c.text.size()) : 1.f) <= w && c.y + c.h <= h;
        CHECK(inside && cmds.front().w == w && cmds.front().h == h);
    }
}

int main() {
    TestControllerLost();
    TestNavigation();
    TestMouse();
    TestCaptureAndP2Settings();
    TestCtr();
    std::printf("ingame menu: %d checks passed\n", g_checks);
    return 0;
}
