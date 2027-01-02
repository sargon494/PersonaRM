// Host settings file: round trip keeping unknown keys, precedence, validation, per-game section,
// atomic write, key remap, present rect. No SDL.
#undef NDEBUG
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "host/settings.h"

using namespace personarm;
using namespace personarm::host;

#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); std::abort(); } } while (0)

static std::string Slurp(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}
static HostOptions Args(std::vector<const char*> a) {
    a.insert(a.begin(), "prog");
    HostOptions o;
    CHECK(ParseHostArgs(int(a.size()), a.data(), o));
    return o;
}

int main() {
    // Defaults: the old hard-coded behaviour.
    Settings d = DefaultSettings();
    CHECK(d.video.window_mode == "windowed" && d.video.window_scale == 3 && !d.video.vsync && d.pause_on_focus_loss);
    CHECK(d.audio.master_volume == 100 && !d.audio.mute);
    CHECK(d.keyboard["cross"] == std::vector<std::string>{"X"});
    CHECK(d.keyboard["select"].size() == 2);
    CHECK(FlattenBindings(d.keyboard).size() == KeyboardMap().size());
    CHECK(FlattenBindings(d.gamepad).size() == GamepadMap().size());

    // Parse + validation: bad values warn and keep the default, nothing throws.
    std::vector<std::string> w;
    Settings s = ParseSettings(R"({
        "version": 1, "launcher": {"theme": "dark"},
        "video": {"window_mode": "borderless", "window_scale": 99, "vsync": "yes", "aspect": "stretch",
                  "fps_target": 120, "resolution_scale": 2, "future_key": [1, 2]},
        "audio": {"master_volume": 55.5, "mute": true},
        "general": {"pause_on_focus_loss": false},
        "input": {"keyboard": {"cross": ["Space", "X"], "bogus": ["A"], "start": "Return", "up": ["Up", 3]}},
        "game": {"SLPS-02192": {"memcard1": "a.mcd", "text_speed": "fast", "encounter_rate": "reduced", "skip_fmv": true, "battle_speed": 3, "recomp": true, "fast_loading": true, "note": "x"},
                 "SLPS-02193": {"text_speed": "warp", "encounter_rate": "rare", "skip_fmv": "yes", "battle_speed": 5, "fast_loading": 1}, "SLPS-1": 5}})", &w);
    CHECK(w.size() == 12);
    CHECK(s.video.window_mode == "borderless" && s.video.window_scale == 3 && !s.video.vsync);
    CHECK(s.video.aspect == "stretch" && InterpHz(s.video) == 120 && s.video.resolution_scale == 2);
    CHECK(s.audio.master_volume == 100 && s.audio.mute && !s.pause_on_focus_loss);
    CHECK((s.keyboard["cross"] == std::vector<std::string>{"Space", "X"}));
    CHECK((s.keyboard["start"] == std::vector<std::string>{"Return"}));  // bad type: default kept
    CHECK((s.keyboard["up"] == std::vector<std::string>{"Up"}));
    CHECK(!s.keyboard.count("bogus"));
    // Key remap -> pad bits.
    bool space_is_cross = false;
    for (const Binding& b : FlattenBindings(s.keyboard)) space_is_cross |= b.name == "Space" && b.bit == (1u << 14);
    CHECK(space_is_cross);
    // Per-game section by serial.
    CHECK(GameFor(s, "SLPS-02192").memcard[0] == "a.mcd" && GameFor(s, "SLPS-02192").recomp == true);
    CHECK(GameFor(s, "SLPS-02192").text_speed == "fast" && GameFor(s, "SLPS-02193").text_speed.empty());
    CHECK(GameFor(s, "SLPS-02192").encounter_rate == "reduced" && GameFor(s, "SLPS-02193").encounter_rate.empty());
    CHECK(GameFor(s, "SLPS-02192").skip_fmv == true && !GameFor(s, "SLPS-02193").skip_fmv);
    CHECK(GameFor(s, "SLPS-02192").fast_loading == true && !GameFor(s, "SLPS-02193").fast_loading);
    CHECK(GameFor(s, "SLPS-02192").battle_speed == 3 && GameFor(s, "SLPS-02193").battle_speed == 0);
    CHECK(GameFor(s, "SLPS-02194").Empty());

    // general.autosave: on for a file that lacks it, kept when off.
    CHECK(d.autosave && s.autosave && !ParseSettings(R"({"general": {"autosave": false}})", &w).autosave);

    // Garbage never crashes.
    for (const char* bad : {"", "{", "[1,2]", "null", "{\"video\": 5, \"input\": []}", "{\"version\": \"x\"}"}) {
        w.clear();
        Settings b = ParseSettings(bad, &w);
        CHECK(b.video.window_scale == 3);
        CHECK(w.empty() == (std::string(bad).find("video") != std::string::npos));
    }
    w.clear();
    CHECK(ParseSettings("{\"version\": 7}", &w).version == 7 && w.size() == 1);

    // Round trip keeps unknown keys at every level and the known values.
    const std::string out = DumpSettings(s);
    w.clear();
    Settings r = ParseSettings(out, &w);
    CHECK(w.size() == 7);  // the preserved bad entries: action "bogus", game "SLPS-1", text_speed "warp", encounter_rate "rare", skip_fmv "yes", battle_speed 5, fast_loading 1
    CHECK(r.raw.Find("launcher")->Find("theme")->AsString() == "dark");
    CHECK(r.raw.Find("video")->Has("future_key"));
    CHECK(r.raw.Find("game")->Find("SLPS-02192")->Has("note"));
    CHECK(r.raw.Find("input")->Find("keyboard")->Has("bogus"));
    CHECK(r.video.window_mode == "borderless" && r.video.fps_target == 120 && r.audio.mute);
    CHECK(GameFor(r, "SLPS-02192").memcard[0] == "a.mcd" && r.keyboard["cross"] == s.keyboard["cross"]);
    CHECK(GameFor(r, "SLPS-02192").fast_loading == true && !GameFor(r, "SLPS-02193").fast_loading);
    // A launcher-style edit on top (modify one value, write): other host keys untouched.
    r.audio.master_volume = 30;
    Settings r2 = ParseSettings(DumpSettings(r), nullptr);
    CHECK(r2.audio.master_volume == 30 && r2.video.window_mode == "borderless" && r2.raw.Has("launcher"));

    // Precedence: defaults < file < CLI.
    Settings file = ParseSettings(R"({"video": {"window_scale": 2, "fps_target": 120},
        "audio": {"master_volume": 40}, "game": {"SLPS-02192": {"memcard1": "file.mcd", "text_speed": "fast", "mods": "m"}}})", nullptr);
    Settings none = ApplyCli(file, Args({"d.cue"}), "SLPS-02192");
    CHECK(none.video.window_scale == 2 && none.video.fps_target == 120 && none.audio.master_volume == 40);
    CHECK(GameFor(none, "SLPS-02192").memcard[0] == "file.mcd" && !GameFor(none, "SLPS-02192").fast_loading);
    CHECK(none.video.window_mode == "windowed");  // default under the file
    Settings cli = ApplyCli(file, Args({"d.cue", "--window-scale", "4", "--interp", "0", "--volume", "0", "--mute",
                                        "--memcard1", "cli.mcd", "--text-speed", "instant", "--encounters", "none", "--skip-fmv", "--battle-speed", "2", "--window-mode", "fullscreen",
                                        "--recomp", "--fast-loading"}), "SLPS-02192");
    CHECK(cli.video.window_scale == 4 && cli.video.fps_target == 60 && InterpHz(cli.video) == 0 && cli.audio.master_volume == 0 && cli.audio.mute);
    CHECK(cli.video.window_mode == "fullscreen");
    const GameSettings g = GameFor(cli, "SLPS-02192");
    CHECK(g.memcard[0] == "cli.mcd" && g.text_speed == "instant" && g.mods == "m" && g.recomp == true);
    CHECK(g.encounter_rate == "none" && g.skip_fmv == true && g.battle_speed == 2 && g.fast_loading == true);
    CHECK(GameFor(cli, "OTHER").memcard[0].empty());  // CLI game options belong to this disc only
    // Empty CLI + unknown disc adds no empty game entry.
    CHECK(ApplyCli(file, Args({"d.cue"}), "NEW").games.count("NEW") == 0);

    // New launcher fields: fps_target, resolution_scale 1..4, save_dir, language.
    w.clear();
    Settings n = ParseSettings(R"({"video": {"fps_target": 45, "resolution_scale": 10}, "general": {"language": "en", "save_dir": "D:/cards"}})", &w);
    CHECK(w.size() == 2 && n.video.fps_target == 60 && n.video.resolution_scale == 1);
    // Renderer and resolution scale 1..9 / "auto" (gpu): round trip, CLI over file.
    w.clear();
    Settings gs = ParseSettings(R"({"video": {"renderer": "gpu", "resolution_scale": "auto"}})", &w);
    CHECK(w.empty() && gs.video.renderer == "gpu" && gs.video.resolution_scale == 0);
    const Settings g2 = ParseSettings(DumpSettings(gs), nullptr);
    CHECK(g2.video.resolution_scale == 0 && g2.video.renderer == "gpu");
    CHECK(ParseSettings(R"({"video": {"resolution_scale": 9}})", nullptr).video.resolution_scale == 9);
    w.clear();
    CHECK(ParseSettings(R"({"video": {"renderer": "vulkan", "resolution_scale": "max"}})", &w).video.renderer == "software" &&
          w.size() == 2);
    CHECK(ParseSettings("{}", nullptr).video.renderer == "software");
    CHECK(ApplyCli(gs, Args({"d.cue", "--renderer", "software", "--resolution-scale", "2"}), "").video.renderer == "software");
    CHECK(ApplyCli(gs, Args({"d.cue"}), "").video.renderer == "gpu");
    CHECK(n.language == "en" && ParseSettings("{}", nullptr).language == "ja");
    CHECK(ParseSettings("{\"video\": {\"fps_target\": 30}}", nullptr).video.fps_target == 30);
    CHECK(InterpHz(n.video) == 0 && PresentHz(n.video) == 60 && ParseSettings("{\"video\": {\"fps_target\": 90}}", nullptr).video.fps_target == 90);
    VideoSettings v30, v90;
    v30.fps_target = 30, v90.fps_target = 90;
    CHECK(PresentHz(v30) == 30 && InterpHz(v30) == 0 && PresentHz(v90) == 90 && InterpHz(v90) == 90);
    // fps_target "display": the monitor's rate, interpolated; round trip as the string; --interp display.
    w.clear();
    const Settings disp = ParseSettings(R"({"video": {"fps_target": "display"}})", &w);
    CHECK(w.empty() && disp.video.fps_target == kFpsDisplay && InterpHz(disp.video) != 0);
    CHECK(DumpSettings(disp).find("\"display\"") != std::string::npos &&
          ParseSettings(DumpSettings(disp), nullptr).video.fps_target == kFpsDisplay);
    CHECK(ApplyCli(file, Args({"d.cue", "--interp", "display"}), "").video.fps_target == kFpsDisplay);
    w.clear();
    CHECK(ParseSettings(R"({"video": {"fps_target": "monitor"}})", &w).video.fps_target == 60 && w.size() == 1);
    CHECK(MemcardFor(n, GameSettings{}, "SLPS-02192", 0).find("SLPS-02192-1.mcd") != std::string::npos);  // bare serial
    CHECK(MemcardFor(n, GameSettings{}, "SLPS-02192#0123456789abcdef", 0).find("SLPS-02192-0123456789abcdef-1.mcd") != std::string::npos);
    CHECK(MemcardFor(n, GameSettings{}, "SLPS-02192", 1).empty() && MemcardFor(n, GameSettings{}, "", 0).empty());
    GameSettings gx; gx.memcard[0] = "mine.mcd";
    CHECK(MemcardFor(n, gx, "SLPS-02192", 0) == "mine.mcd");
    CHECK(ParseSettings(DumpSettings(n), nullptr).save_dir == "D:/cards");

    // CLI validation.
    HostOptions o;
    const char* bad1[] = {"p", "d.cue", "--volume", "101"};
    const char* bad2[] = {"p", "d.cue", "--window-mode", "full"};
    const char* bad3[] = {"p", "d.cue", "--window-scale", "0"};
    CHECK(!ParseHostArgs(4, bad1, o) && !ParseHostArgs(4, bad2, o) && !ParseHostArgs(4, bad3, o));

    // Atomic write: new dir created, no temp left, replaces an existing file, failure leaves it intact.
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "prm_settings_test";
    fs::remove_all(dir);
    const fs::path f = dir / "sub" / "settings.json";
    std::string err;
    CHECK(SaveSettings(f.string(), s, &err));
    CHECK(fs::exists(f) && !fs::exists(f.string() + ".tmp"));
    CHECK(Slurp(f) == DumpSettings(s));
    CHECK(SaveSettings(f.string(), r, &err) && Slurp(f) == DumpSettings(r));
    CHECK(LoadSettings(f.string(), nullptr).audio.master_volume == 30);
    CHECK(!SaveSettings((f / "x" / "y.json").string(), s, &err) && !err.empty());  // parent is a file
    CHECK(Slurp(f) == DumpSettings(r));
    CHECK(LoadSettings((dir / "missing.json").string(), &w).video.window_scale == 3);
    fs::remove_all(dir);

    // Memory cards per image: <serial>-<exe hash>-1.mcd; a pre-per-image <serial>-1.mcd is copied, never moved.
    {
        Settings cs = DefaultSettings();
        cs.save_dir = (dir / "cards").string();
        fs::create_directories(cs.save_dir);
        const std::string id = "SLPS-02100#a031cd51abc89649";
        const fs::path card = fs::path(cs.save_dir) / "SLPS-02100-a031cd51abc89649-1.mcd";
        const fs::path legacy = fs::path(cs.save_dir) / "SLPS-02100-1.mcd";
        CHECK(MemcardFor(cs, GameSettings{}, id, 0) == card.string());
        CHECK(AdoptLegacyMemcard(cs, GameSettings{}, id, 0).empty());  // nothing to copy
        { std::ofstream(legacy, std::ios::binary) << "old save"; }
        CHECK(AdoptLegacyMemcard(cs, GameSettings{}, id, 0) == legacy.string());
        CHECK(Slurp(card) == "old save" && Slurp(legacy) == "old save" && !fs::exists(card.string() + ".tmp"));
        { std::ofstream(card, std::ios::binary) << "this image"; }
        CHECK(AdoptLegacyMemcard(cs, GameSettings{}, id, 0).empty() && Slurp(card) == "this image");  // never overwritten
        CHECK(AdoptLegacyMemcard(cs, GameSettings{}, "SLPS-02100#345e424d62828ac2", 0) == legacy.string());  // other image: own copy
        GameSettings ge; ge.memcard[0] = (dir / "explicit.mcd").string();
        CHECK(MemcardFor(cs, ge, id, 0) == ge.memcard[0]);
        CHECK(AdoptLegacyMemcard(cs, ge, id, 0).empty() && !fs::exists(ge.memcard[0]));  // explicit path untouched
        CHECK(MemcardFor(cs, GameSettings{}, id, 1).empty());
        fs::remove_all(dir);
    }

    // Present rect: stretch, integer scaling, fallback.
    Rect p = PresentRect(1920, 1080, true, false, 240);
    CHECK(p.x == 0 && p.w == 1920 && p.h == 1080);
    p = PresentRect(1920, 1080, false, true, 240);  // 320x240 -> x4 = 1280x960
    CHECK(p.w == 1280 && p.h == 960 && p.x == 320 && p.y == 60);
    p = PresentRect(300, 200, false, true, 240);    // 1x does not fit: plain 4:3 fit
    CHECK(p.h == 200 && p.w == 266);
    p = PresentRect(1920, 1080, false, false, 240);
    CHECK(p.w == 1440 && p.h == 1080);

    // Widescreen: aspect parsing, settings fallback, presentation at W:H.
    int aw = 0, ah = 0;
    CHECK(ParseWidescreen("16:9", aw, ah) && aw == 16 && ah == 9);
    CHECK(ParseWidescreen("off", aw, ah) && aw == 4 && ah == 3);
    CHECK(!ParseWidescreen("3:4", aw, ah) && !ParseWidescreen("16:9x", aw, ah) && !ParseWidescreen("wide", aw, ah));
    CHECK(DefaultSettings().video.widescreen == "off");
    w.clear();
    CHECK(ParseSettings(R"({"video":{"widescreen":"21:9"}})", &w).video.widescreen == "21:9" && w.empty());
    CHECK(ParseSettings(R"({"video":{"widescreen":"9:16"}})", &w).video.widescreen == "off" && w.size() == 1);
    w.clear();
    CHECK(!DefaultSettings().video.pgxp);  // PGXP: off by default, file key video.pgxp, --pgxp turns it on
    const Settings pgs = ParseSettings(R"({"video":{"pgxp":true}})", &w);
    CHECK(pgs.video.pgxp && w.empty() && ParseSettings(DumpSettings(pgs), &w).video.pgxp);
    HostOptions pgo;
    pgo.pgxp = true;
    CHECK(ApplyCli(DefaultSettings(), pgo, "").video.pgxp && !ApplyCli(DefaultSettings(), HostOptions{}, "").video.pgxp);
    p = PresentRect(1920, 1080, false, false, 240, 16, 9);
    CHECK(p.x == 0 && p.w == 1920 && p.h == 1080);
    p = PresentRect(1920, 1080, false, true, 240, 16, 9);  // 426x240 x4 = 1704x960
    CHECK(p.w == 1704 && p.h == 960);
    // Controller glyphs (input.glyphs): setting, flag, layout by gamepad type, glyph by mapped button, placement.
    CHECK(DefaultSettings().glyphs == "auto");
    {
        std::vector<std::string> vw;
        CHECK(DefaultSettings().vibration == 50);
        const Settings v = ParseSettings(R"({"input":{"vibration":0}})", &vw);
        CHECK(v.vibration == 0 && ParseSettings(DumpSettings(v), &vw).vibration == 0 && vw.empty());
    }
    w.clear();
    {
        const Settings gx = ParseSettings(R"({"input":{"glyphs":"xbox"}})", &w);
        CHECK(gx.glyphs == "xbox" && w.empty() && ParseSettings(DumpSettings(gx), &w).glyphs == "xbox");
        CHECK(ParseSettings(R"({"input":{"glyphs":"sega"}})", &w).glyphs == "auto" && w.size() == 1);
        w.clear();
        const char* ok[] = {"p", "d.cue", "--glyphs", "nintendo"};
        const char* off[] = {"p", "d.cue", "--glyphs", "off"};
        const char* bad[] = {"p", "d.cue", "--glyphs", "dreamcast"};
        HostOptions go;
        CHECK(ParseHostArgs(4, ok, go) && ApplyCli(DefaultSettings(), go, "").glyphs == "nintendo");
        go = HostOptions{};
        CHECK(ParseHostArgs(4, off, go) && ApplyCli(gx, go, "").glyphs == "off");
        go = HostOptions{};
        CHECK(!ParseHostArgs(4, bad, go) && ApplyCli(gx, HostOptions{}, "").glyphs == "xbox");
    }
    CHECK(GlyphLayout("auto", "xbox360") == "xbox" && GlyphLayout("auto", "xboxone") == "xbox");
    CHECK(GlyphLayout("auto", "ps3") == "playstation" && GlyphLayout("auto", "ps4") == "playstation" && GlyphLayout("auto", "ps5") == "playstation");
    CHECK(GlyphLayout("auto", "switchpro") == "nintendo" && GlyphLayout("auto", "joyconpair") == "nintendo");
    CHECK(GlyphLayout("auto", "").empty() && GlyphLayout("auto", "unknown").empty() && GlyphLayout("auto", "gamecube").empty());
    CHECK(GlyphLayout("off", "ps5").empty() && GlyphLayout("xbox", "") == "xbox" && GlyphLayout("playstation", "xboxone") == "playstation");
    // The glyph shows the host button mapped to the PS1 button: by default circle = east = Xbox B, Nintendo A.
    const Settings gd = DefaultSettings();
    CHECK(PadButtonFor(gd.gamepad, "circle") == "b" && PadButtonFor(gd.gamepad, "cross") == "a" && PadButtonFor(gd.gamepad, "l1") == "leftshoulder");
    CHECK(GlyphFile("xbox", PadButtonFor(gd.gamepad, "circle")) == "xbox_button_color_b");
    CHECK(GlyphFile("nintendo", PadButtonFor(gd.gamepad, "circle")) == "switch_button_a");
    CHECK(GlyphFile("nintendo", PadButtonFor(gd.gamepad, "cross")) == "switch_button_b");
    CHECK(GlyphFile("playstation", PadButtonFor(gd.gamepad, "triangle")) == "playstation_button_color_triangle");
    CHECK(GlyphFile("xbox", PadButtonFor(gd.gamepad, "r1")) == "xbox_rb" && GlyphFile("nintendo", "lefttrigger") == "switch_button_zl");
    {   // remapped: circle on the south button shows A on an Xbox pad
        const Settings rm = ParseSettings(R"({"input":{"gamepad":{"circle":["a"],"cross":["b"]}}})", &w);
        CHECK(GlyphFile("xbox", PadButtonFor(rm.gamepad, "circle")) == "xbox_button_color_a");
        CHECK(GlyphFile("xbox", PadButtonFor(rm.gamepad, "cross")) == "xbox_button_color_b");
        const Settings un = ParseSettings(R"({"input":{"gamepad":{"circle":[]}}})", &w);
        CHECK(PadButtonFor(un.gamepad, "circle").empty() && GlyphFile("xbox", "").empty());
    }
    CHECK(GlyphFile("xbox", "leftstick").empty() && GlyphFile("", "a").empty());
    {   // a 96/128 round glyph covers a 16x16 icon: 21.33 px square centred on it
        float o[4];
        GlyphCover(100, 50, 16, 16, 0.125f, 0.125f, 0.875f, 0.875f, o);
        CHECK(std::fabs(o[2] - 64.f / 3) < 1e-3f && o[2] == o[3] && std::fabs(o[0] - (108 - 32.f / 3)) < 1e-3f);
        GlyphCover(0, 0, 18, 10, 0.125f, 0.25f, 0.875f, 0.75f, o);  // a wide label: the glyph's box 18 wide, 12 high
        CHECK(std::fabs(o[2] - 24) < 1e-3f && std::fabs(o[0] + 3) < 1e-3f && std::fabs(o[1] + 7) < 1e-3f);
    }
    // Movies under video.fmv_fill: setting, flag, and the part of the 320x240 picture shown at 16:9 / 21:9.
    CHECK(DefaultSettings().video.fmv_fill == "off");
    w.clear();
    const Settings fz = ParseSettings(R"({"video":{"fmv_fill":"zoom"}})", &w);
    CHECK(fz.video.fmv_fill == "zoom" && w.empty() && ParseSettings(DumpSettings(fz), &w).video.fmv_fill == "zoom");
    CHECK(ParseSettings(R"({"video":{"fmv_fill":"crop"}})", &w).video.fmv_fill == "off" && w.size() == 1);
    w.clear();
    {
        const char* ok[] = {"p", "d.cue", "--fmv-fill", "stretch"};
        const char* bad[] = {"p", "d.cue", "--fmv-fill", "fill"};
        HostOptions fo;
        CHECK(ParseHostArgs(4, ok, fo) && fo.fmv_fill == "stretch" && ApplyCli(DefaultSettings(), fo, "").video.fmv_fill == "stretch");
        CHECK(!ParseHostArgs(4, bad, fo) && ApplyCli(fz, HostOptions{}, "").video.fmv_fill == "zoom");
    }
    // video.widescreen_edges: setting, round trip, flag.
    CHECK(DefaultSettings().video.widescreen_edges == "off");
    {
        const Settings we = ParseSettings(R"({"video":{"widescreen_edges":"glow"}})", &w);
        CHECK(we.video.widescreen_edges == "glow" && w.empty() && ParseSettings(DumpSettings(we), &w).video.widescreen_edges == "glow");
        const char* ok[] = {"p", "d.cue", "--widescreen-edges", "glow"};
        const char* bad[] = {"p", "d.cue", "--widescreen-edges", "blur"};
        HostOptions fo;
        CHECK(ParseHostArgs(4, ok, fo) && ApplyCli(DefaultSettings(), fo, "").video.widescreen_edges == "glow" && !ParseHostArgs(4, bad, fo));
    }
    // video.fmv_quality: setting, round trip, flag.
    CHECK(DefaultSettings().video.fmv_quality == "enhanced");
    {
        const Settings fq = ParseSettings(R"({"video":{"fmv_quality":"original"}})", &w);
        CHECK(fq.video.fmv_quality == "original" && w.empty() && ParseSettings(DumpSettings(fq), &w).video.fmv_quality == "original");
        CHECK(ParseSettings(R"({"video":{"fmv_quality":"hd"}})", &w).video.fmv_quality == "enhanced" && w.size() == 1);
        w.clear();
        const char* ok[] = {"p", "d.cue", "--fmv-quality", "original"};
        const char* bad[] = {"p", "d.cue", "--fmv-quality", "best"};
        HostOptions fo;
        CHECK(ParseHostArgs(4, ok, fo) && ApplyCli(DefaultSettings(), fo, "").video.fmv_quality == "original");
        CHECK(!ParseHostArgs(4, bad, fo) && ApplyCli(fq, HostOptions{}, "").video.fmv_quality == "original");
    }
    // video.texture_filter and video.true_color: settings, round trip, flags.
    CHECK(DefaultSettings().video.texture_filter == "off" && !DefaultSettings().video.true_color);
    {
        const Settings tf = ParseSettings(R"({"video":{"texture_filter":"smooth_mip","true_color":true}})", &w);
        CHECK(tf.video.texture_filter == "smooth_mip" && tf.video.true_color && w.empty());
        const Settings rt = ParseSettings(DumpSettings(tf), &w);
        CHECK(rt.video.texture_filter == "smooth_mip" && rt.video.true_color && w.empty());
        CHECK(ParseSettings(R"({"video":{"texture_filter":"linear"}})", &w).video.texture_filter == "off" && w.size() == 1);
        w.clear();
        const char* ok[] = {"p", "d.cue", "--texture-filter", "smooth", "--true-color"};
        const char* bad[] = {"p", "d.cue", "--texture-filter", "bilinear"};
        HostOptions fo;
        CHECK(ParseHostArgs(5, ok, fo));
        const Settings cli = ApplyCli(DefaultSettings(), fo, "");
        CHECK(cli.video.texture_filter == "smooth" && cli.video.true_color);
        HostOptions bo;
        CHECK(!ParseHostArgs(4, bad, bo));
    }
    Rect fr = FmvSourceRect("off", 320, 240, 16, 9);
    CHECK(fr.x == 0 && fr.y == 0 && fr.w == 320 && fr.h == 240);
    fr = FmvSourceRect("stretch", 320, 240, 16, 9);
    CHECK(fr.y == 0 && fr.h == 240);
    fr = FmvSourceRect("zoom", 320, 240, 16, 9);  // 3/4 of the rows, 30 cut at the top and the bottom
    CHECK(fr.x == 0 && fr.y == 30 && fr.w == 320 && fr.h == 180);
    fr = FmvSourceRect("zoom", 320, 240, 21, 9);  // 240 * 36 / 63 = 137.1
    CHECK(fr.y == 51 && fr.h == 137);
    CHECK(FmvSourceRect("zoom", 320, 240, 4, 3).h == 240);
    CHECK(FmvSourceRect("zoom", 320, 240, 16, 9, 8, 232).y == 30);     // full-frame movie: centred
    CHECK(FmvSourceRect("zoom", 320, 240, 16, 9, 58, 182).y == 30);    // letterboxed inside the centre: centred
    CHECK(FmvSourceRect("zoom", 320, 240, 16, 9, 94, 225).y == 45);    // subtitle low in the frame: least shift keeps it
    CHECK(FmvSourceRect("zoom", 320, 240, 16, 9, 198, 240).y == 60);   // clamped to the picture
    CHECK(FmvSourceRect("zoom", 320, 240, 16, 9, 0, 40).y == 0);
    // Integer scaling of a zoomed movie: whole multiples of the 180 shown rows (320x180 x6 = 1920x1080).
    p = PresentRect(1920, 1080, false, true, 180, 16, 9);
    CHECK(p.w == 1920 && p.h == 1080);
    {
        std::vector<uint32_t> pic(4 * 6, 0xFF000000u);
        int t = -1, b = -1;
        ContentRows(pic, 4, 6, t, b);
        CHECK(t == b);
        pic[1 * 4 + 2] = 0xFF101010u;  // MDEC noise in a black band: ignored
        pic[2 * 4 + 1] = 0xFF0000FFu;
        pic[4 * 4 + 3] = 0xFF00FF00u;
        ContentRows(pic, 4, 6, t, b);
        CHECK(t == 2 && b == 5);
    }
    // Hotkeys: cycling (unset = default), defaults F1..F4, rebinding round trip, bad entries warn.
    GameSettings cg;
    CHECK(CycleGameOption(cg, Hotkey::EncounterRate) == "reduced" && CycleGameOption(cg, Hotkey::EncounterRate) == "none" &&
          CycleGameOption(cg, Hotkey::EncounterRate) == "normal" && CycleGameOption(cg, Hotkey::EncounterRate) == "reduced");
    CHECK(CycleGameOption(cg, Hotkey::BattleSpeed) == "2" && CycleGameOption(cg, Hotkey::BattleSpeed) == "3" &&
          CycleGameOption(cg, Hotkey::BattleSpeed) == "1" && cg.battle_speed == 1);
    CHECK(CycleGameOption(cg, Hotkey::SkipFmv) == "on" && *cg.skip_fmv && CycleGameOption(cg, Hotkey::SkipFmv) == "off" && !*cg.skip_fmv);
    CHECK(CycleGameOption(cg, Hotkey::TextSpeed) == "fast" && CycleGameOption(cg, Hotkey::TextSpeed) == "instant" &&
          CycleGameOption(cg, Hotkey::TextSpeed) == "normal" && cg.text_speed == "normal");
    const Settings hd = DefaultSettings();
    CHECK(hd.hotkeys.size() == HostActions().size() && hd.hotkeys.at("encounter_rate") == "F1" && hd.hotkeys.at("battle_speed") == "F2" &&
          hd.hotkeys.at("skip_fmv") == "F3" && hd.hotkeys.at("text_speed") == "F4");
    // Every host action has a default key and pad button; all key defaults parse; pad defaults are valid.
    CHECK(hd.hotkeys.at("save_state") == "F5" && hd.hotkeys.at("load_state") == "F8" && hd.hotkeys.at("prev_slot") == "F6" &&
          hd.hotkeys.at("next_slot") == "F7" && hd.hotkeys.at("fast_forward") == "Tab" &&
          hd.hotkeys.at("toggle_fullscreen") == "Alt+Return" && hd.hotkeys.at("quit") == "Escape");
    CHECK(hd.pad_modifier == "guide" && hd.pad_hotkeys.at("save_state") == "rightshoulder" && hd.pad_hotkeys.at("load_state") == "leftshoulder" &&
          hd.pad_hotkeys.at("fast_forward") == "righttrigger" && hd.pad_hotkeys.at("fast_forward_alone") == "rightstick" &&
          hd.pad_hotkeys.at("encounter_rate") == "y" && hd.pad_hotkeys.at("quit").empty());
    for (const HostAction& a : HostActions()) {
        std::string k; unsigned m;
        CHECK(ParseKeyChord(hd.hotkeys.at(a.name), k, m));
        CHECK(a.pad[0] == 0 || PadButtonId(a.pad) >= 0);
    }
    w.clear();
    // gamepad_hotkeys: modifier + buttons round trip; bad names warn and keep the default; "" unbinds; key chords.
    Settings pads = ParseSettings(R"({"input":{"gamepad_hotkeys":{"modifier":"touchpad","save_state":"x","load_state":"",
        "next_slot":"nope","modifier2":"a"},"hotkeys":{"save_state":"Ctrl+S","quit":"Ctrl+"}}})", &w);
    CHECK(w.size() == 3);  // next_slot name, modifier2 unknown, quit chord
    CHECK(pads.pad_modifier == "touchpad" && pads.pad_hotkeys.at("save_state") == "x" && pads.pad_hotkeys.at("load_state").empty() &&
          pads.pad_hotkeys.at("next_slot") == "dpright" && pads.hotkeys.at("save_state") == "Ctrl+S" && pads.hotkeys.at("quit") == "Escape");
    const Settings pads2 = ParseSettings(DumpSettings(pads), &w);
    CHECK(pads2.pad_modifier == "touchpad" && pads2.pad_hotkeys == pads.pad_hotkeys && pads2.hotkeys == pads.hotkeys);
    w.clear();
    Settings hk = ParseSettings(R"({"input":{"hotkeys":{"skip_fmv":"F9","bogus":"F1","text_speed":3}}, "launcher":{"x":1}})", &w);
    CHECK(w.size() == 2 && hk.hotkeys.at("skip_fmv") == "F9" && hk.hotkeys.at("text_speed") == "F4");
    const Settings hk2 = ParseSettings(DumpSettings(hk), &w);
    CHECK(hk2.hotkeys.at("skip_fmv") == "F9" && DumpSettings(hk2).find("\"launcher\"") != std::string::npos);
    // Live toggle persistence: change one game key on the file as it is, everything else stays.
    {
        const fs::path d2 = fs::temp_directory_path() / "prm_hotkey_test";
        fs::remove_all(d2);
        fs::create_directories(d2);
        const std::string f2 = (d2 / "settings.json").string();
        std::ofstream(f2) << R"({"launcher":{"a":1},"game":{"SLPS-02785":{"mods":"m","note":"keep"}}})";
        Settings disk = LoadSettings(f2, nullptr);
        GameSettings& dg = disk.games["SLPS-02785"];
        CycleGameOption(dg, Hotkey::EncounterRate);
        CycleGameOption(dg, Hotkey::BattleSpeed);
        CHECK(SaveSettings(f2, disk, nullptr));
        const Settings back = LoadSettings(f2, nullptr);
        const GameSettings bg = GameFor(back, "SLPS-02785");
        CHECK(bg.encounter_rate == "reduced" && bg.battle_speed == 2 && bg.mods == "m");
        const std::string text = Slurp(f2);
        CHECK(text.find("\"launcher\"") != std::string::npos && text.find("\"note\": \"keep\"") != std::string::npos);
        fs::remove_all(d2);
    }
    std::printf("host settings tests passed\n");
    return 0;
}
