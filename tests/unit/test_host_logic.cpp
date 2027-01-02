// SDL3 host pure logic: 4:3 letterbox, 15/24bpp display conversion, key/gamepad -> pad bits.
#undef NDEBUG
#include <cmath>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <cstdlib>
#include <cstdio>
#include <cstdlib>
#include <utility>
#include <vector>

#include "host/host_logic.h"

using namespace personarm::host;

#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); std::abort(); } } while (0)

int main() {
    // Letterbox: pillarbox on 16:9, letterbox on tall windows, exact fit on 4:3, degenerate sizes.
    Rect r = Letterbox4x3(1920, 1080);
    CHECK(r.x == 240 && r.y == 0 && r.w == 1440 && r.h == 1080);
    r = Letterbox4x3(800, 1000);
    CHECK(r.x == 0 && r.y == 200 && r.w == 800 && r.h == 600);
    r = Letterbox4x3(640, 480);
    CHECK(r.x == 0 && r.y == 0 && r.w == 640 && r.h == 480);
    r = Letterbox4x3(0, 480);
    CHECK(r.w == 0 && r.h == 0);
    // Auto scale: lines, and columns at W:H (16:9 stretches the 320-px frame to 1920 at 1080p).
    CHECK(AutoScale(1080, 4, 3) == 5 && AutoScale(1080, 16, 9) == 6 && AutoScale(1440, 16, 9) == 8);
    CHECK(AutoScale(2160, 16, 9) == 9 && AutoScale(720, 4, 3) == 3 && AutoScale(100, 4, 3) == 1);
    // Left stick -> d-pad: centre and small tilts press nothing; diagonals press two directions.
    CHECK(StickToDpad(0, 0) == 0 && StickToDpad(10000, -10000) == 0);
    CHECK(StickToDpad(-32768, 0) == (1u << 7) && StickToDpad(32767, 0) == (1u << 5));
    CHECK(StickToDpad(0, -32768) == (1u << 4) && StickToDpad(0, 32767) == (1u << 6));
    CHECK(StickToDpad(32767, 32767) == ((1u << 5) | (1u << 6)));

    // The pad's motors -> SDL rumble: large = low frequency, small = high, scaled by input.vibration.
    CHECK(RumbleStrength(1, 255, 100) == std::make_pair(uint16_t(65535), uint16_t(65535)));
    CHECK(RumbleStrength(0, 128, 50) == std::make_pair(uint16_t(16448), uint16_t(0)));
    CHECK(RumbleStrength(1, 255, 0) == std::make_pair(uint16_t(0), uint16_t(0)));

    std::vector<uint16_t> vram(1024 * 512, 0);
    std::vector<uint32_t> out;
    // 15bpp: pure red, green, blue (BGR555) -> 0xAABBGGRR.
    vram[10 * 1024 + 4] = 0x001F;
    vram[10 * 1024 + 5] = 0x03E0;
    vram[10 * 1024 + 6] = 0x7C00;
    DisplayToRgba(vram, 4, 10, 3, 1, false, out);
    CHECK(out.size() == 3);
    CHECK(out[0] == 0xFF0000F8u && out[1] == 0xFF00F800u && out[2] == 0xFFF80000u);
    // 15bpp wraps at the right VRAM edge.
    vram[0] = 0x001F;
    DisplayToRgba(vram, 1023, 0, 2, 1, false, out);
    CHECK(out[0] == 0xFF000000u && out[1] == 0xFF0000F8u);
    // 24bpp: bytes R0 G0 B0 R1 G1 B1 packed little-endian over 3 halfwords.
    vram[20 * 1024 + 100] = 0x2211;  // R0=11 G0=22
    vram[20 * 1024 + 101] = 0x4433;  // B0=33 R1=44
    vram[20 * 1024 + 102] = 0x6655;  // G1=55 B1=66
    DisplayToRgba(vram, 100, 20, 2, 1, true, out);
    CHECK(out[0] == 0xFF332211u && out[1] == 0xFF665544u);
    // Short VRAM: black, no crash.
    DisplayToRgba(std::vector<uint16_t>(16), 0, 0, 2, 2, false, out);
    CHECK(out.size() == 4 && out[3] == 0xFF000000u);

    // Pad mapping (psx-spx bits): keyboard and gamepad agree on every button, no duplicates per bit.
    CHECK(PadBitForName(KeyboardMap(), "X") == (1u << 14));       // Cross
    CHECK(PadBitForName(KeyboardMap(), "Return") == (1u << 3));   // Start
    CHECK(PadBitForName(KeyboardMap(), "Up") == (1u << 4));
    CHECK(PadBitForName(KeyboardMap(), "F12") == 0);
    CHECK(PadBitForName(GamepadMap(), "a") == (1u << 14));        // south = Cross
    CHECK(PadBitForName(GamepadMap(), "b") == (1u << 13));        // east = Circle
    CHECK(PadBitForName(GamepadMap(), "lefttrigger") == (1u << 8));
    CHECK(PadBitForName(GamepadMap(), "back") == (1u << 0));
    uint32_t kb = 0, gp = 0;
    for (const NamedBit& m : KeyboardMap()) kb |= m.bit;
    for (const NamedBit& m : GamepadMap()) gp |= m.bit;
    const uint32_t all = 0xFFF9u;  // all 14 digital buttons (bits 1-2 are unused on a digital pad)
    CHECK(kb == all && gp == all);

    // Command line: cards, recomp, values; errors on unknown options, missing values, no disc, bad --interp.
    HostOptions o;
    const char* full[] = {"personarm_sdl", "d.cue", "--memcard1", "a.mcd", "--memcard2", "b.mcd", "--recomp",
                          "--recomp-quantum", "64", "--interp", "120", "--frames", "100", "--hidden"};
    CHECK(ParseHostArgs(14, full, o));
    CHECK(o.disc == "d.cue" && o.memcard[0] == "a.mcd" && o.memcard[1] == "b.mcd" && o.recomp &&
          o.recomp_quantum == 64 && o.interp_hz == 120 && o.max_frames == 100 && o.hidden && !o.stats);
    const char* plain[] = {"personarm_sdl", "d.cue"};
    CHECK(ParseHostArgs(2, plain, o) && o.memcard[0].empty() && o.memcard[1].empty() && !o.recomp && o.recomp_quantum == 1);
    const char* tex[] = {"personarm_sdl", "d.cue", "--texture-dump", "dd", "--mods", "mm"};
    CHECK(ParseHostArgs(6, tex, o) && o.texture_dump == "dd" && o.mods == "mm");
    CHECK(ParseHostArgs(2, plain, o) && o.texture_dump.empty() && o.mods.empty());
    const char* ts[] = {"personarm_sdl", "d.cue", "--text-speed", "fast"};
    CHECK(ParseHostArgs(4, ts, o) && o.text_speed == "fast");
    const char* tsbad[] = {"personarm_sdl", "d.cue", "--text-speed", "warp"};
    CHECK(!ParseHostArgs(4, tsbad, o));
    CHECK(ParseHostArgs(2, plain, o) && o.text_speed.empty());
    const char* enc[] = {"personarm_sdl", "d.cue", "--encounters", "none"};
    CHECK(ParseHostArgs(4, enc, o) && o.encounters == "none");
    const char* encbad[] = {"personarm_sdl", "d.cue", "--encounters", "half"};
    CHECK(!ParseHostArgs(4, encbad, o));
    const char* bs[] = {"personarm_sdl", "d.cue", "--battle-speed", "3"};
    CHECK(ParseHostArgs(4, bs, o) && o.battle_speed == 3);
    const char* bsbad[] = {"personarm_sdl", "d.cue", "--battle-speed", "4"};
    CHECK(!ParseHostArgs(4, bsbad, o));
    CHECK(ParseHostArgs(2, plain, o) && o.battle_speed == 0);
    // Battle-speed scheduling: fast-forward wins, battle_speed only in battle, field always 1.
    CHECK(FrameSpeed(false, 4, false, 3) == 1);
    CHECK(FrameSpeed(false, 4, true, 3) == 3 && FrameSpeed(false, 4, true, 2) == 2 && FrameSpeed(false, 4, true, 1) == 1);
    CHECK(FrameSpeed(true, 4, false, 1) == 4 && FrameSpeed(true, 8, true, 3) == 8);
    CHECK(FrameSpeed(false, 4, true, 0) == 1 && FrameSpeed(false, 4, true, 9) == 3);  // out of range clamped
    const char* sk[] = {"personarm_sdl", "d.cue", "--skip-fmv"};
    CHECK(ParseHostArgs(3, sk, o) && o.skip_fmv);
    CHECK(ParseHostArgs(2, plain, o) && !o.skip_fmv);
    const char* fl[] = {"personarm_sdl", "d.cue", "--fast-loading"};
    CHECK(ParseHostArgs(3, fl, o) && o.fast_loading);
    CHECK(ParseHostArgs(2, plain, o) && !o.fast_loading);
    const char* pg[] = {"personarm_sdl", "d.cue", "--pgxp"};
    CHECK(ParseHostArgs(3, pg, o) && o.pgxp);
    CHECK(ParseHostArgs(2, plain, o) && !o.pgxp);
    const char* missing[] = {"personarm_sdl", "d.cue", "--memcard1"};
    CHECK(!ParseHostArgs(3, missing, o));
    const char* unknown[] = {"personarm_sdl", "d.cue", "--bogus", "1"};
    CHECK(!ParseHostArgs(4, unknown, o));
    const char* nodisc[] = {"personarm_sdl", "--recomp"};
    CHECK(!ParseHostArgs(2, nodisc, o));
    const char* interp[] = {"personarm_sdl", "d.cue", "--interp", "100"};
    CHECK(!ParseHostArgs(4, interp, o));
    for (const char* hz : {"30", "90", "120", "0"}) {
        const char* ok[] = {"personarm_sdl", "d.cue", "--interp", hz};
        CHECK(ParseHostArgs(4, ok, o) && o.interp_hz == std::atoi(hz));
    }
    // Present schedule: which game frame (time = frame + phase) each picture shows, per 60 game frames.
    auto near = [](double a, double b) { return std::fabs(a - b) < 1e-9; };
    for (int hz : {30, 60, 90, 120}) {
        size_t total = 0;
        for (uint64_t f = 0; f < 60; ++f) total += PresentPhases(hz, f).size();
        CHECK(total == size_t(hz));  // exactly hz pictures per second, any start frame
    }
    CHECK(PresentPhases(60, 7).size() == 1 && near(PresentPhases(60, 7)[0], 0));
    CHECK(PresentPhases(30, 6).size() == 1 && near(PresentPhases(30, 6)[0], 0) && PresentPhases(30, 7).empty());
    for (uint64_t f : {0, 2, 100}) {  // 90: {0, 2/3} on the even frame, {1/3} on the odd one
        const auto e = PresentPhases(90, f), od = PresentPhases(90, f + 1);
        CHECK(e.size() == 2 && near(e[0], 0) && near(e[1], 2.0 / 3) && od.size() == 1 && near(od[0], 1.0 / 3));
    }
    CHECK(PresentPhases(120, 5).size() == 2 && near(PresentPhases(120, 5)[1], 0.5));
    // Vsync with interpolation: paced to the display when the present rate is the display's.
    CHECK(VsyncPaced(true, kFpsDisplay, false, 165, 165) && !VsyncPaced(true, 120, false, 120, 165));
    CHECK(VsyncPaced(true, kFpsDisplay, false, 60, 60) && VsyncPaced(true, 120, false, 120, 119.9));
    CHECK(!VsyncPaced(true, 120, false, 120, 60) && !VsyncPaced(false, kFpsDisplay, false, 200, 200));
    CHECK(!VsyncPaced(true, kFpsDisplay, true, 200, 200) && !VsyncPaced(true, 0, false, 60, 200));
    // Swap-chain vsync (tear-free) whenever the pictures come no faster than the display: 60 or 120 on 200 Hz, 60 on
    // 59.94 Hz; not 120 on a 60 Hz display (every present would block), never unthrottled or when turned off.
    CHECK(VsyncOn(true, false, 60, 200) && VsyncOn(true, false, 120, 200) && VsyncOn(true, false, 60, 59.94));
    CHECK(!VsyncOn(true, false, 120, 60) && !VsyncOn(true, true, 60, 60) && !VsyncOn(false, false, 60, 60));
    // Timer pacing: a late in-between picture is dropped (game time kept), never the frame's first one.
    CHECK(!DropLatePicture(0, 50'000'000, 10'000'000, 5'000'000));
    CHECK(DropLatePicture(1, 12'600'000, 10'000'000, 5'000'000) && !DropLatePicture(1, 12'400'000, 10'000'000, 5'000'000));
    // Display rates (fps_target "display", timer paced): every present once, evenly spaced in game time, over an
    // hour of frames (60 Hz game; a 30 Hz game flips every other frame, the interpolator divides by 2 itself).
    for (double hz : {144.0, 143.96, 59.94, 165.0, 75.0, 239.76}) {
        const uint64_t frames = 60 * 3600;
        uint64_t total = 0;
        double prev = -1, worst = 0;
        for (uint64_t f = 0; f < frames; ++f)
            for (double p : PresentPhases(hz, f)) {
                CHECK(p >= 0 && p < 1);
                if (prev >= 0) worst = std::max(worst, std::fabs(double(f) + p - prev - 60 / hz));
                prev = double(f) + p, ++total;
            }
        CHECK(total == uint64_t(std::ceil(double(frames) * hz / 60)) && worst < 1e-6);  // one hour: no drift
    }
    {   // 144 over 60: 2.4 per frame, 5/12 frame apart: {0, 5/12, 10/12}, {1/4, 2/3}, ... repeating every 5 frames
        const auto a = PresentPhases(144, 0), b = PresentPhases(144, 1), c = PresentPhases(144, 5);
        CHECK(a.size() == 3 && near(a[1], 5.0 / 12) && near(a[2], 10.0 / 12) && b.size() == 2 && near(b[0], 0.25) &&
              near(b[1], 2.0 / 3) && c.size() == 3 && near(c[1], 5.0 / 12));
    }
    // Vsync pacing: personarm_sdl's loop against a simulated swap queue (`queue` pictures deep: a present blocks while
    // it is full and returns 0-0.5 ms after the vblank that frees a slot; 0 = no vsync, shown at once). Emulation
    // 5.7 ms per game frame and 2.7 ms per picture, so the picture after an emulated frame is presented later than a
    // period after the one before (the queue absorbs it). Over an hour: game speed exact (frames = wall time / 1/60
    // s), every vblank gets a new picture, and each picture's game time minus its real vblank stays constant (even
    // motion). Last vsync case: the driver reports 144 Hz while the panel runs at 143.85.
    struct VsyncCase { double nominal, hz; size_t queue; };
    for (const VsyncCase c : {VsyncCase{144, 144, 2}, {143.96, 143.96, 2}, {59.94, 59.94, 2}, {60, 60, 3}, {120, 120, 2},
                              {165, 165, 2}, {144, 143.85, 2}, {144, 144, 0}}) {
        VsyncPacer pacer;
        pacer.SetRefresh(c.nominal);
        const double period = 1e9 / c.hz, emu = 5.7e6, render = 2.7e6, t0 = 1e9, end = t0 + 3600e9, warm = t0 + 10e9;
        const uint64_t slot = 1000000000ull / 60;
        uint64_t start = uint64_t(t0), frame = 0, repeats = 0, shown = 0;
        double t = t0, err_sum = 0, err_sq = 0, err_min = 1e18, err_max = -1e18;
        uint64_t j = 1;  // next vblank: t0 + j * period
        std::deque<double> q;  // game time (ns) of the queued pictures
        uint32_t rng = 1;
        auto jitter = [&] { rng = rng * 1103515245u + 12345u; return double(rng >> 16 & 1023) / 1023 * 5e5; };
        auto shown_at = [&](double label, double when) {
            if (when < warm) return;
            const double e = label - when;
            err_sum += e, err_sq += e * e, err_min = std::min(err_min, e), err_max = std::max(err_max, e), ++shown;
        };
        auto vblanks_until = [&](double until) {  // the display takes one queued picture per vblank
            for (; t0 + double(j) * period <= until; ++j) {
                const double v = t0 + double(j) * period;
                if (q.empty()) { repeats += v >= warm; continue; }
                shown_at(q.front(), v);
                q.pop_front();
            }
        };
        while (t < end) {
            double p;
            while ((p = pacer.Phase(uint64_t(t), start, slot)) < 0) ++frame, t += emu;  // emulate the next frame
            const double label = double(start) + p * double(slot);
            t += render;
            t += double(pacer.Wait(uint64_t(t)));
            vblanks_until(t);
            if (!c.queue) shown_at(label, t);  // no vsync: on screen at once
            else {
                if (q.size() >= c.queue) t = t0 + double(j) * period + jitter(), vblanks_until(t);  // blocks
                q.push_back(label);
            }
            pacer.Presented();
            t += 5e4;
            vblanks_until(t);
        }
        const double mean = err_sum / double(shown), sd = std::sqrt(std::max(0.0, err_sq / double(shown) - mean * mean));
        CHECK(std::fabs(double(frame) - 3600.0 * 1e9 / double(slot)) < 8);  // game speed exact: 60 frames/s of wall time
        if (c.queue) CHECK(repeats == 0 && shown > uint64_t(3589 * c.hz) && sd < 0.15e6 && err_max - err_min < 1e6);
        else CHECK(shown > uint64_t(3589 * c.hz) && shown < uint64_t(3601 * c.hz));  // a picture a period, no spin
    }
    {   // a stall (debugger, dialog): more than 6 frames behind drops the debt instead of racing
        VsyncPacer pacer;
        pacer.SetRefresh(144);
        uint64_t start = 0;
        CHECK(pacer.Phase(10 * 1000000000ull, start, 16666666) == 0 && start == 10 * 1000000000ull);
    }
    const char* gpu9[] = {"personarm_sdl", "d.cue", "--renderer", "gpu", "--resolution-scale", "9"};
    CHECK(ParseHostArgs(6, gpu9, o) && o.renderer == "gpu" && o.resolution_scale == 9);
    const char* gpuauto[] = {"personarm_sdl", "d.cue", "--resolution-scale", "auto", "--renderer", "gpu"};
    CHECK(ParseHostArgs(6, gpuauto, o) && o.resolution_scale == 0);
    const char* sw9[] = {"personarm_sdl", "d.cue", "--renderer", "software", "--resolution-scale", "9"};
    CHECK(!ParseHostArgs(6, sw9, o));
    const char* swauto[] = {"personarm_sdl", "d.cue", "--renderer", "software", "--resolution-scale", "auto"};
    CHECK(!ParseHostArgs(6, swauto, o));
    const char* file9[] = {"personarm_sdl", "d.cue", "--resolution-scale", "9"};  // renderer from the settings file
    CHECK(ParseHostArgs(4, file9, o) && o.resolution_scale == 9 && o.renderer.empty());
    const char* sw10[] = {"personarm_sdl", "d.cue", "--resolution-scale", "10"};
    CHECK(!ParseHostArgs(4, sw10, o));
    const char* badr[] = {"personarm_sdl", "d.cue", "--renderer", "vulkan"};
    CHECK(!ParseHostArgs(4, badr, o));
    CHECK(ParseHostArgs(2, plain, o) && o.renderer.empty());
    const char* two[] = {"personarm_sdl", "d.cue", "e.cue"};
    CHECK(!ParseHostArgs(3, two, o));

    // Recorder: simultaneous presses, a re-press, a button still held at the end, an idle gap.
    {
        InputRecorder rec;
        const uint16_t cross = 1u << 14, up = 1u << 4, start = 1u << 3;
        const uint16_t seq[] = {0, cross | up, cross | up, up, 0, 0, start, 0, cross, cross};
        for (uint64_t f = 0; f < 10; ++f) rec.Frame(f, seq[f]);
        CHECK(rec.Script(10) == "1 up 3\n1 cross 2\n6 start 1\n8 cross 2\n");
        CHECK(rec.Script(12) == "1 up 3\n1 cross 2\n6 start 1\n8 cross 4\n");
        CHECK(InputRecorder().Script(5).empty());
    }

    // Status badges and toast fade.
    CHECK(StatusBadges("normal", 1, false, "normal", false).empty());
    CHECK(StatusBadges("", 0, false, "", false).empty());
    {
        const auto b = StatusBadges("none", 3, true, "instant", true);
        CHECK(b.size() == 5 && b[0] == "ENC OFF" && b[1] == "BTL x3" && b[2] == "FMV >>" && b[3] == "TXT >>>" && b[4] == "FF >>");
        const auto c = StatusBadges("reduced", 2, false, "fast", false);
        CHECK(c.size() == 3 && c[0] == "ENC 1/2" && c[1] == "BTL x2" && c[2] == "TXT >>");
    }
    CHECK(ToastAlpha(2000) == 1.f && ToastAlpha(500) == 1.f && ToastAlpha(250) == 0.5f && ToastAlpha(0) == 0.f && ToastAlpha(-5) == 0.f);

    // Key chords.
    {
        std::string k; unsigned m;
        CHECK(ParseKeyChord("F5", k, m) && k == "F5" && m == 0);
        CHECK(ParseKeyChord("Ctrl+S", k, m) && k == "S" && m == kModCtrl);
        CHECK(ParseKeyChord("shift+CTRL+Alt+Return", k, m) && k == "Return" && m == (kModCtrl | kModShift | kModAlt));
        CHECK(ParseKeyChord("Keypad +", k, m) && k == "Keypad +" && m == 0);
        CHECK(ParseKeyChord("Ctrl++", k, m) && k == "+" && m == kModCtrl);
        CHECK(ParseKeyChord("Cmd+Q", k, m) && m == kModGui);
        CHECK(!ParseKeyChord("", k, m));
        CHECK(FormatKeyChord("S", kModShift | kModCtrl) == "Ctrl+Shift+S" && FormatKeyChord("F5", 0) == "F5");
    }
    // Pad buttons by name; the table matches SDL's enum values (south=0 ... touchpad=20).
    CHECK(PadButtonId("a") == 0 && PadButtonId("guide") == 5 && PadButtonId("touchpad") == 20 && PadButtonId("righttrigger") == 31 &&
          PadButtonId("nope") == -1 && std::string(PadButtonName(10)) == "rightshoulder");
    // Pad combos: modifier (guide) + R1 saves once; the combo buttons are held back from the game while the modifier is
    // held and until they are released; without the modifier nothing fires and nothing is swallowed.
    {
        const int G = PadButtonId("guide"), R1 = PadButtonId("rightshoulder"), R2 = PadButtonId("righttrigger"), X = PadButtonId("a");
        PadHotkeys pk;
        pk.Configure(G, {{"save_state", R1}, {"fast_forward", R2}, {"text_speed", X}, {"quit", -1}});
        auto bit = [](int id) { return 1u << id; };
        auto r = pk.Step(bit(R1));  // no modifier: the game gets R1
        CHECK(r.pressed.empty() && r.swallow == 0 && !r.fast_forward);
        r = pk.Step(0);
        r = pk.Step(bit(G));
        CHECK(r.pressed.empty() && r.swallow == 0);
        r = pk.Step(bit(G) | bit(R1));
        CHECK(r.pressed == std::vector<std::string>{"save_state"} && r.swallow == bit(R1));
        r = pk.Step(bit(G) | bit(R1));  // held: no repeat
        CHECK(r.pressed.empty() && r.swallow == bit(R1));
        r = pk.Step(bit(R1));  // modifier let go first: R1 stays held back until released
        CHECK(r.pressed.empty() && r.swallow == bit(R1));
        r = pk.Step(0);
        CHECK(r.swallow == 0);
        r = pk.Step(bit(G) | bit(R2) | bit(X));  // two at once; fast-forward is a hold
        CHECK(r.fast_forward && r.swallow == (bit(R2) | bit(X)) && r.pressed.size() == 2);
        r = pk.Step(bit(G));
        CHECK(!r.fast_forward && r.swallow == 0);
        // A button already held before the modifier is not taken over.
        pk.Configure(G, {{"save_state", R1}});
        r = pk.Step(bit(R1));
        r = pk.Step(bit(R1) | bit(G));
        CHECK(r.pressed.empty() && r.swallow == 0);
        pk.Configure(-1, {{"save_state", R1}});  // no modifier configured: inert
        CHECK(pk.Step(bit(R1)).pressed.empty());
    }
    CHECK(AgoText(0) == "just now" && AgoText(30) == "30 s ago" && AgoText(120) == "2 min ago" && AgoText(7300) == "2 h ago" &&
          AgoText(200000) == "2 d ago");

    // Autosave: a change of area with a game in memory, at most once every 60 s; the first area seen is not a change.
    {
        AutosaveClock a;
        CHECK(!a.Due(0, 0, 0, 0) && !a.Due(4, 0, 1, 1));  // boot, title screen
        CHECK(!a.Due(1, 0, 1, 2) && a.Due(1, 6, 1, 3));    // 0 is an area: the first seen, then a change
        CHECK(!a.Due(1, 7, 1, 62) && !a.Due(1, 7, 1, 100));  // too soon: dropped
        CHECK(!a.Due(1, 0xFFFF, 1, 101) && a.Due(0, 0, 1, 102));  // loading; a dungeon
        a.Forget();                                                             // a state was loaded
        CHECK(!AutosaveClock::InGame(1, 209, 1, 209) && AutosaveClock::InGame(1, 208, 1, 209));  // after a lost battle
        CHECK(!a.Due(1, 9, 1, 500) && a.Due(0x1002, 10, 1, 501) && !a.Due(1, 11, 200, 900));
    }
    // Timed: a dungeon whose area stays 0 saves after 5 minutes of played frames; time without frames (paused) and
    // frames outside the game do not count, and a loaded state starts the count again.
    {
        AutosaveClock a;
        auto play = [&](uint32_t frames, int64_t now_s, uint32_t mode = 0) {
            int saves = 0;
            while (frames--) saves += a.Due(mode, 0, 1, now_s);
            return saves;
        };
        CHECK(play(AutosaveClock::kTimed, 0, 4) == 0);  // title screen
        CHECK(play(AutosaveClock::kTimed - 1, 0) == 0 && play(1, 0) == 1);
        CHECK(play(AutosaveClock::kTimed - 1, 10) == 0 && play(1, 100000) == 1);
        CHECK(play(AutosaveClock::kTimed - 1, 0) == 0);
        a.Forget();
        CHECK(play(AutosaveClock::kTimed - 1, 0) == 0 && play(1, 0) == 1);
    }
    // Atomic write: the old file survives a write that fails, and the slot files beside it are untouched.
    {
        namespace fs = std::filesystem;
        const fs::path dir = fs::temp_directory_path() / "prm_test_autosave";
        fs::remove_all(dir);
        const std::string slot = (dir / "X.state0").string(), autosave = (dir / "X.autosave").string();
        auto read = [](const std::string& p) {
            std::ifstream f(p, std::ios::binary);
            return std::string(std::istreambuf_iterator<char>(f), {});
        };
        CHECK(WriteFileAtomic(slot, {'s'}) && WriteFileAtomic(autosave, {'o', 'l', 'd'}));
        fs::create_directories(autosave + ".tmp");  // the temporary file cannot be written
        fs::create_directories(autosave + ".tmp/x");
        CHECK(!WriteFileAtomic(autosave, {'n', 'e', 'w'}) && read(autosave) == "old");
        fs::remove_all(autosave + ".tmp");
        CHECK(WriteFileAtomic(autosave, {'n', 'e', 'w'}) && read(autosave) == "new" && read(slot) == "s");
        CHECK(!fs::exists(autosave + ".tmp"));
        fs::remove_all(dir);
    }

    // Battle speed keeps the sound: a 441 Hz tone at x3 lasts a third, at the same pitch and volume and without clicks,
    // going in and out of it included; normal speed passes the sound on untouched.
    for (double speed : {1.01, 1.6, 2.0, 3.0}) {
        SpeedUpAudio s;
        std::vector<int16_t> out;
        int t = 0;
        const auto frames = [&](int n, double sp) {
            const size_t before = out.size() / 2;
            while (n--) {
                std::vector<int16_t> pcm;
                for (int i = 0; i < 735; ++i, ++t) pcm.insert(pcm.end(), 2, int16_t(10000 * std::sin(t * 6.283185307 / 100)));
                s.Process(pcm, sp);
                out.insert(out.end(), pcm.begin(), pcm.end());
            }
            return int(out.size() / 2 - before);
        };
        CHECK(frames(10, 1) == 7350);
        const int fast = frames(300, speed);
        CHECK(std::abs(fast - 300 * 735 / speed) < 4000);
        CHECK(frames(10, 1) >= 7350 - 2000 && frames(10, 1) == 7350);
        int ups = 0, jump = 0, peak = 0;
        for (size_t i = 2; i < out.size(); i += 2) {
            ups += out[i - 2] < 0 && out[i] >= 0;
            jump = std::max(jump, std::abs(out[i] - out[i - 2]));
            if (i > out.size() / 4 && i < out.size() / 2) peak = std::max(peak, std::abs(int(out[i])));
        }
        CHECK(std::abs(ups - int(out.size() / 200)) <= 2 && jump < 800 && peak > 9000);
    }

    std::puts("test_host_logic: OK");
    return 0;
}
