// Tests for src/ctr/settings: settings.toml keys, the cheat file the launcher writes (the SMT IV enhancements turned
// on as cheats that write control bytes each frame), and the screen layouts. Synthetic text only, no game data.
#undef NDEBUG
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <utility>

#include "ctr/autosave.h"
#include "ctr/runtime/memory.h"
#include "ctr/settings.h"

using namespace personarm::ctr;

static int g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); std::abort(); } } while (0)

// The autosave: on unless turned off, and due only once the field was walked in (docs/CTR_RUNTIME.md "Autosave").
static void TestAutosave() {
    CHECK(ParseSettings("").autosave && !ParseSettings("[native]\nautosave = false\n").autosave);
    CtrSettings off;
    off.autosave = false;
    CHECK(!ParseSettings(WriteSettings("", off)).autosave);
    const GameSign usa = GameSignOf(0x00040000000E5C00ull);
    CHECK(usa.field && usa.hp && usa.session);
    constexpr uint32_t kPointer = 0x1000, kBattle = 0x1004, kHp = 0x1008, kSession = 0x100C, kObject = 0x2000;
    uint32_t object = 0, battle = 0, hp = 68, session = 0, state = 0x57, map = 10;
    auto read = [&](uint32_t a) {
        return a == kPointer ? object : a == kBattle ? battle : a == kHp ? hp : a == kSession ? session
             : a == kObject + 0x24 ? state : a == kObject + 0x2C ? map : 0u;
    };
    AutosaveTrigger t;
    t.sign = {kPointer, kBattle, kHp, kSession};
    const uint32_t every = personarm::host::AutosaveClock::kTimed;
    int64_t now = 1000;
    auto frames = [&](uint32_t n) { int due = 0; while (n--) due += t.Due(read, now); return due; };
    CHECK(frames(every + 1) == 0 && !t.InGame());                     // the title menu
    object = kObject;
    CHECK(frames(every + 1) == 0 && !t.InGame());                     // a field that has not been walked yet
    state = 0x15, session = 1;
    CHECK(frames(every - 1) == 0 && t.InGame() && frames(1) == 0 && t.pending >= 0);  // due, but walking: it waits
    state = 0x18;
    CHECK(frames(1) == 1 && frames(10) == 0);                         // written at the field's menu
    state = 0x15, frames(every), now += AutosaveTrigger::kPatience - 1;
    CHECK(frames(1) == 0);
    now += 1;
    CHECK(frames(1) == 1);                                            // or, still walking, 30 s later
    frames(every);
    CHECK(t.Take() && !t.Take());                                     // or under the pause menu
    now += 100, state = 0x54, map = 11;
    CHECK(frames(1) == 1);                                            // a new map, written while it loads
    state = 0x15;
    CHECK(frames(10) == 0);
    object = 0, battle = 0x3000;
    CHECK(frames(every) == 0 && t.InGame() && t.pending >= 0);        // a battle counts, and is not a quiet moment
    battle = 0;
    CHECK(frames(1) == 1 && t.InGame());                              // a town: counted, written at once
    hp = 0;
    CHECK(frames(every + 1) == 0 && !t.InGame() && !t.Take());        // the game over
    hp = 1;
    CHECK(frames(every + 1) == 0 && !t.InGame());                     // the title menu after it
    t.Forget();
    CHECK(frames(1) == 0 && !t.InGame());                             // also from a state made there
    object = kObject, hp = 110;
    CHECK(frames(1) == 0 && t.InGame());                              // revived, in the field
    object = 0, t.Forget();
    CHECK(frames(1) == 0 && t.InGame());                              // a state loaded in a town
    // Japan: no hp or session word, the field and battles only
    const GameSign jp = GameSignOf(0x0004000000088A00ull);
    CHECK(jp.battle && !jp.hp && !jp.session && !GameSignOf(0x00040000001A6B00ull).field);  // none for Apocalypse Europe
    AutosaveTrigger j;
    j.sign = {kPointer, kBattle};
    object = kObject, state = 0x15;
    CHECK(!j.Due(read, now) && j.InGame());
    object = 0;
    CHECK(!j.Due(read, now) && !j.InGame());
    // Apocalypse USA: the same rules over its own offsets and loading states
    AutosaveTrigger a;
    a.sign = GameSignOf(0x000400000019A200ull);
    CHECK(a.sign.field && a.sign.hp && a.sign.session);
    uint32_t astate = 0x15, asub = 1;
    auto aread = [&](uint32_t at) {
        return at == a.sign.field ? kObject : at == a.sign.hp ? 100u : at == kObject + 0x28 ? astate
             : at == kObject + 0x30 ? 25u : at == kObject + 0x34 ? asub : 0u;
    };
    CHECK(!a.Due(aread, now) && a.InGame());
    astate = 0x88;
    CHECK(!a.Due(aread, now));
    astate = 0x8A, asub = 2;
    CHECK(a.Due(aread, now));  // the next map, written as it loads
}

static void TestSettings() {
    const CtrSettings d = ParseSettings("");
    CHECK(d.layout == "stacked" && d.top_shape == "console" && d.scale == 0 && d.volume == 1.0f && !d.mute);
    // what the launcher writes (toml_set: top-level keys before the first table), plus keys of the runtime's own
    const CtrSettings s = ParseSettings("\xEF\xBB\xBFlanguage = \"english\"\r\nlayout = \"top_only\"\r\ntop_shape = \"wide16x9\"  # a note\r\n"
                                        "resolution = 3\r\nscale = 3\r\nvolume = 0.25\r\nmute = true\r\n\r\n[keys]\r\nlayout = \"side_by_side\"\r\n");
    CHECK(s.layout == "top_only" && s.top_shape == "wide16x9" && s.resolution == 3 && s.scale == 3 && s.volume == 0.25f && s.mute);
    const CtrSettings bad = ParseSettings("scale = lots\nvolume = 7\nresolution = 99\n");
    CHECK(bad.scale == 0 && bad.volume == 1.0f && bad.resolution == 8);
    // the renderer: Native's own key (Classic's "renderer" names its Vulkan or OpenGL), gpu unless it says software
    CHECK(d.renderer == "gpu" && ParseSettings("renderer = \"OpenGl\"\n").renderer == "gpu");
    CHECK(ParseSettings("native_renderer = \"software\"\n").renderer == "software" && ParseSettings("native_renderer = \"x\"\n").renderer == "gpu");
    // HD textures: on unless the file says false (Classic's key, its default true); dumping off unless true
    CHECK(d.texture_packs && !d.dump_textures);
    const CtrSettings hd = ParseSettings("texture_packs = false\ndump_textures = true\n");
    CHECK(!hd.texture_packs && hd.dump_textures);
    // movies: sharp unless the file names another filter
    CHECK(d.movie_filter == "sharp" && ParseSettings("movie_filter = \"off\"\n").movie_filter == "off");
    CHECK(ParseSettings("movie_filter = \"smooth\"\n").movie_filter == "smooth" && ParseSettings("movie_filter = \"blur\"\n").movie_filter == "sharp");
}

static void TestControls() {
    // the defaults: the launcher's (CTR_INPUTS in launcher/src/model.rs), W A S D on the circle pad
    const CtrSettings d;
    CHECK(d.keys.size() == 16 && d.pad.size() == 12);
    CHECK(d.keys.at("circle_up") == "KeyW" && d.keys.at("circle_left") == "KeyA" && d.keys.at("a") == "KeyL" && d.pad.at("a") == "South");
    for (const CtrInput& i : kCtrInputs) CHECK(KeyScancode(i.key) > 0 && KeyScancode(i.key) != KeyScancode("Escape"));
    CHECK(KeyScancode("KeyA") == 4 && KeyScancode("KeyZ") == 29 && KeyScancode("Digit1") == 30 && KeyScancode("Digit0") == 39);
    CHECK(KeyScancode("Enter") == 40 && KeyScancode("ArrowUp") == 82 && KeyScancode("F1") == 58 && KeyScancode("F12") == 69 && KeyScancode("F13") == 104);
    CHECK(KeyScancode("ShiftLeft") == 225 && KeyScancode("Numpad0") == 98 && KeyScancode("KeyAA") == 0 && KeyScancode("F0") == 0 && KeyScancode("") == 0);

    // what the launcher writes into Classic's file at PLAY (its test ctr_controls_reach_the_settings_file makes this
    // fixture): A on Space and on the controller's top button, Y on the bottom one, the rest the defaults
    std::ifstream in(PRM_CTR_CONTROLS_FIXTURE, std::ios::binary);
    CHECK(in.is_open());
    const CtrSettings s = ParseSettings(std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()));
    CHECK(s.layout == "stacked" && s.keys.at("a") == "Space" && s.pad.at("a") == "North" && s.pad.at("y") == "South");
    CHECK(!s.keys.count("zl"));  // Classic's own, not an input here
    CHECK(s.fast_forward_max == 8 && s.fast_forward_key == "KeyF" && s.fast_forward_pad == "RightTrigger2" && s.touch_pad == "RightThumb");
    CHECK(s.cursor_pad == "LeftTrigger2" && s.camera.on && s.camera.stick == 150 && s.camera.mouse == 100 && s.camera.invert_y);
    CHECK(d.camera.on && d.camera.stick == 100 && !d.camera.invert_y);
    const CtrSettings cam = ParseSettings("free_camera = false\n[native]\ncamera_stick = 9999\ncamera_mouse = 1\n");
    CHECK(cam.camera.on && cam.camera.stick == 300 && cam.camera.mouse == 25 && !ParseSettings("[native]\nfree_camera = false\n").camera.on);
    // what the pause menu writes reads back the same, the launcher's own lines of the table kept
    CtrSettings off = s;
    off.camera = {false, 75, 225, false};
    const CtrSettings again = ParseSettings(WriteSettings("[native]\nfast_forward_max = 8\n", off));
    CHECK(!again.camera.on && again.camera.stick == 75 && again.camera.mouse == 225 && !again.camera.invert_y && again.fast_forward_max == 8);
    for (const CtrInput& i : kCtrInputs) {
        if (!std::strcmp(i.name, "a")) continue;
        CHECK(s.keys.at(i.name) == i.key);
        if (*i.pad && std::strcmp(i.name, "y")) CHECK(s.pad.at(i.name) == i.pad);
    }
    // a table of its own or an empty value changes nothing
    const CtrSettings t = ParseSettings("[keys]\na = \"\"\n[enhancements]\nb = \"KeyX\"\n[pad]\nb = \"West\"\n");
    CHECK(t.keys.at("a") == "KeyL" && t.keys.at("b") == "KeyK" && t.pad.at("b") == "West");
}

static void TestCheats() {
    // the launcher's format (cheats_merge): a player's cheat that is off, then the enhancements it turned on
    const char* text =
        "[Infinite HP]\n*A note\n10123456 0000FFFF\n\n"
        "[Widescreen 16:9]\n*citra_enabled\n*Set by the PersonaRM launcher at each PLAY.\n204EFF04 00000001\n\n"
        "[Hero EXP x3]\n*citra_enabled\n*Set by the PersonaRM launcher at each PLAY.\n204EFF01 00000003\n\n"
        "[Demon EXP x3]\n*citra_enabled\n204EFF03 00000003\n\n"
        "[Big]\n*citra_enabled\n004EFF08 11223344\n104EFF0C 0000BEEF\n\n"
        "[Conditional]\n*citra_enabled\nD3000000 00000000\n204EFF0E 00000001\n";
    const std::vector<Cheat> c = ParseCheats(text);
    CHECK(c.size() == 6);
    CHECK(c[0].name == "Infinite HP" && !c[0].enabled && c[0].code.size() == 1);
    CHECK(c[1].name == "Widescreen 16:9" && c[1].enabled && c[1].supported && c[1].code[0].first == 0x204EFF04 && c[1].code[0].second == 1);
    CHECK(c[5].enabled && !c[5].supported);

    Memory m;
    uint32_t pa = 0;
    CHECK(m.Allocate(Region::Application, 0x1000, false, &pa));
    m.Map(0x004EF000, pa, 0x1000, true);  // the last page of SMT IV's .bss, where the control bytes are
    CHECK(ApplyCheats(c, m) == 4);  // the plain ones that are on; not the conditional one
    uint8_t b[16] = {};
    CHECK(m.Read(0x004EFF00, b, 16));
    CHECK(b[4] == 1 && b[1] == 3 && b[3] == 3 && b[0] == 0);  // widescreen 16:9, hero and demon EXP x3, Macca off
    CHECK(m.Read32(0x004EFF08) == 0x11223344 && b[12] == 0xEF && b[13] == 0xBE && b[14] == 0);
    // the overrides clear a byte after reading it; the next frame writes it again
    const uint8_t zero = 0;
    m.Write(0x004EFF01, &zero, 1);
    ApplyCheats(c, m);
    CHECK(m.Read(0x004EFF01, b, 1) && b[0] == 3);
}

static void TestLayouts() {
    ScreenLayout l = LayoutScreens("stacked", "console");
    CHECK(l.width == 400 && l.height == 480 && l.top.x == 0 && l.bottom.x == 40 && l.bottom.y == 240);
    l = LayoutScreens("top_only", "wide16x9");
    CHECK(l.height == 240 && l.width > 426.6f && l.width < 426.7f && l.bottom.w == 0);
    l = LayoutScreens("side_by_side", "console");
    CHECK(l.width == 720 && l.bottom.x == 400);
    l = LayoutScreens("large_top", "wide21x9");
    CHECK(l.width == 720 && l.bottom.x == 560 && l.bottom.y == 120 && l.bottom.w == 160);
    l = LayoutScreens("bottom_only", "console");
    CHECK(l.top.w == 0 && l.width == 320);
    CHECK(NextLayout("stacked") == "side_by_side" && NextLayout("bottom_only") == "stacked" && NextLayout("?") == "stacked");
    CHECK(OtherScreen("top_only") == "bottom_only" && OtherScreen("stacked") == "stacked");

    CHECK(NextLayout("large_top") == "single" && NextLayout("single") == "top_only" && OtherScreen("single") == "single");

    // single: the top screen as large as the window lets it, at its own shape, and the overlay in the window's corners
    l = LayoutScreens("single", "console");
    CHECK(l.width == 400 && l.height == 240 && l.top.w == 400 && l.bottom.w == 0);  // hidden unless shown
    const std::pair<float, float> kWindows[] = {{1920, 1080}, {800, 480}, {1024, 768}, {2560, 1080}, {500, 900}, {1, 1}, {0, 0}};
    for (const char* shape : {"console", "wide16x9", "wide21x9"})
        for (const auto& [ww, wh] : kWindows)
            for (const char* size : {"small", "medium", "large"})
                for (const char* corner : {"bottom_right", "bottom_left", "top_right", "top_left"}) {
                    l = LayoutScreens("single", shape, {ww, wh, true, size, corner});
                    const Rect &t = l.top, &b = l.bottom;
                    CHECK(t.w == TopWidth(shape) && t.h == 240 && (l.width - t.w < 1 || l.height == 240));  // it fills one way
                    CHECK(t.x >= 0 && std::fabs(t.x * 2 + t.w - l.width) < 0.01f && std::fabs(t.y * 2 + 240 - l.height) < 0.01f);
                    if (wh > 0) CHECK(std::fabs(l.width - l.height * ww / wh) <= std::max(1.0f, ww / wh) + 0.01f);  // the window's shape
                    CHECK(b.h == (size[0] == 's' ? 80 : size[0] == 'm' ? 120 : 160) && std::fabs(b.w * 3 - b.h * 4) < 0.01f);
                    const bool left = std::strstr(corner, "left"), up = !std::strncmp(corner, "top", 3);
                    CHECK(std::fabs((left ? b.x : l.width - b.x - b.w) - 4) < 0.01f && std::fabs((up ? b.y : l.height - b.y - b.h) - 4) < 0.01f);
                    // its corner pixels, and just outside: nothing
                    uint16_t x = 9999, y = 9999;
                    CHECK(BottomPixel(l, b.x, b.y, &x, &y) && x == 0 && y == 0);
                    CHECK(BottomPixel(l, b.x + b.w - 0.01f, b.y + b.h - 0.01f, &x, &y) && x == 319 && y == 239);
                    CHECK(BottomPixel(l, b.x + b.w / 2 + 0.01f, b.y + b.h / 2 + 0.01f, &x, &y) && x == 160 && y == 120);
                    CHECK(!BottomPixel(l, b.x - 0.01f, b.y, &x, &y) && !BottomPixel(l, b.x + b.w + 0.01f, b.y, &x, &y));
                    CHECK(!BottomPixel(l, b.x, b.y - 0.01f, &x, &y) && !BottomPixel(l, b.x, b.y + b.h + 0.01f, &x, &y));
                }
    uint16_t bx = 0, by = 0;
    CHECK(!BottomPixel(LayoutScreens("single", "console", {800, 480, false, "large", "top_left"}), 10, 10, &bx, &by));  // hidden: no touch
    CHECK(BottomPixel(LayoutScreens("stacked", "console"), 40, 240, &bx, &by) && bx == 0 && by == 0);
    ScreenPress press;  // a press belongs to the screen it began on until it is let go
    CHECK(!press.Step(true, false) && !press.Step(true, true) && !press.Step(false, true));
    CHECK(press.Step(true, true) && press.Step(true, false) && !press.Step(false, false));

    // the picture: a top screen with a red left half, the bottom one blue
    std::vector<uint32_t> top(400 * 240), bottom(320 * 240, 0xFFFF0000);
    for (int y = 0; y < 240; ++y)
        for (int x = 0; x < 400; ++x) top[y * 400 + x] = x < 200 ? 0xFF0000FF : 0xFF00FF00;
    int w = 0, h = 0;
    std::vector<uint32_t> px = ComposeScreens(LayoutScreens("stacked", "console"), top, bottom, &w, &h);
    CHECK(w == 400 && h == 480 && px[0] == 0xFF0000FF && px[240 * 400] == 0xFF000000 && px[240 * 400 + 40] == 0xFFFF0000);
    px = ComposeScreens(LayoutScreens("top_only", "wide16x9"), top, bottom, &w, &h);
    CHECK(w == 427 && h == 240 && px[212] == 0xFF0000FF && px[215] == 0xFF00FF00 && px[426] == 0xFF00FF00);  // stretched, middle at 213
    px = ComposeScreens(LayoutScreens("large_top", "console"), top, bottom, &w, &h);
    CHECK(w == 560 && px[0 * 560 + 450] == 0xFF000000 && px[200 * 560 + 450] == 0xFFFF0000);
}

// Native's window: fast-forward and the controller's touch cursor ([native] table), and the cursor's moves
static void TestNativeInput() {
    const CtrSettings d = ParseSettings("");
    CHECK(d.fast_forward_max == 4 && d.fast_forward_key == "Tab" && d.fast_forward_pad == "RightTrigger2" && d.touch_pad == "RightThumb");
    const CtrSettings s = ParseSettings("fast_forward_max = 9\n[native]\nfast_forward_max = 8\nfast_forward_key = \"KeyF\"\n"
                                        "fast_forward_pad = \"LeftThumb\"\ntouch_pad = \"West\"\n[keys]\nfast_forward_max = 3\n");
    CHECK(s.fast_forward_max == 8 && s.fast_forward_key == "KeyF" && s.fast_forward_pad == "LeftThumb" && s.touch_pad == "West");
    const CtrSettings bad = ParseSettings("[native]\nfast_forward_max = 99\nfast_forward_key = \"NoSuchKey\"\ntouch_pad = \"\"\n");
    CHECK(bad.fast_forward_max == 16 && bad.fast_forward_key == "Tab" && bad.touch_pad == "RightThumb");
    CHECK(ParseSettings("[native]\nfast_forward_max = 1\n").fast_forward_max == 2);

    // single's bottom screen: the input that shows it, its size and corner; what the menu writes reads back
    CHECK(d.layout == "stacked" && d.overlay_key == "KeyT" && d.overlay_pad == "LeftThumb" && d.overlay_size == "medium" && d.overlay_corner == "bottom_right");
    CtrSettings o = ParseSettings("layout = \"single\"\n[native]\noverlay_key = \"KeyO\"\noverlay_pad = \"West\"\noverlay_size = \"large\"\noverlay_corner = \"top_left\"\n");
    CHECK(o.layout == "single" && o.overlay_key == "KeyO" && o.overlay_pad == "West" && o.overlay_size == "large" && o.overlay_corner == "top_left");
    o = ParseSettings(WriteSettings("[native]\noverlay_key = \"KeyO\"\n", o));
    CHECK(o.layout == "single" && o.overlay_key == "KeyO" && o.overlay_size == "large" && o.overlay_corner == "top_left");
    o = ParseSettings("[native]\noverlay_key = \"NoSuchKey\"\noverlay_size = \"huge\"\noverlay_corner = \"middle\"\n");
    CHECK(o.overlay_key == "KeyT" && o.overlay_size == "medium" && o.overlay_corner == "bottom_right");

    TouchCursor c;
    CHECK(!c.Shown() && c.x == 160 && c.y == 120);
    CHECK(!c.Step(0.1f, -0.1f, false) && !c.Shown() && c.x == 160);  // in the dead zone: nothing
    CHECK(!c.Step(1, 0, false) && c.Shown() && c.x == 166 && c.y == 120);  // full right: 6 pixels
    for (int i = 0; i < 100; ++i) c.Step(1, 1, false);
    CHECK(c.x == 319 && c.y == 239);  // kept on the screen
    CHECK(c.Step(0, 0, true) && c.idle == 0);  // a tap touches where the cursor is, and shows it
    for (int i = 0; i < 120; ++i) c.Step(0, 0, false);
    CHECK(!c.Shown());  // hidden two seconds after the last use
}

int main() {
    TestNativeInput();
    TestSettings();
    TestAutosave();
    TestControls();
    TestCheats();
    TestLayouts();
    std::printf("test_ctr_settings: %d checks passed\n", g_checks);
    return 0;
}
