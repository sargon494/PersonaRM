// Tests for src/ctr/camera: the stick's dead zone and rate, the mouse, the clamps, and that the game's memory is not
// written without camera input. The guest side is a page of synthetic values at the addresses the camera reads.
#undef NDEBUG
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>

#include "ctr/camera.h"
#include "ctr/runtime/memory.h"

using namespace personarm::ctr;

static int g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); std::abort(); } } while (0)

namespace {
constexpr uint32_t kBase = 0x00400000, kSize = 0x00100000, kCam = 0x00480000, kWalk = 0x00481000;

struct Game {
    std::unique_ptr<Memory> mem = std::make_unique<Memory>();
    FreeCamera cam;
    CameraSettings set;
    Game() {
        uint32_t pa = 0;
        CHECK(mem->Allocate(Region::Application, kSize, false, &pa));
        mem->Map(kBase, pa, kSize, true);
        mem->Write32(0x004474F4, kCam);
        mem->Write32(0x00447060, kWalk);
        mem->Write32(kCam + 0x208, ~0u);
        Put(kCam + 0xC8, 150), Put(kCam + 0x108, 170), Put(kCam + 0x188, 420);  // the first distance
        Put(kCam + 0x18, 90);
        Put(kCam + 0x54, -420);  // the eye behind the player
        cam.available = true;
    }
    void Put(uint32_t at, float v) { mem->Write(at, &v, 4); }
    float Get(uint32_t at) { float v = 0; mem->Read(at, &v, 4); return v; }
    std::vector<uint8_t> All() { std::vector<uint8_t> v(kSize); mem->Read(kBase, v.data(), kSize); return v; }
    // a logic step: the controls, the camera's height back to the game's own, its placing
    void Step(bool walk = false) {
        if (!walk) cam.Step(*mem, kCameraControl);
        cam.Step(*mem, walk ? kCameraWalkEnd : kCameraControlEnd);
        Put(kCam + 0x214, 0);
        cam.Step(*mem, kCameraPlace);
    }
    void Run(const CameraInput& in, int steps) {  // two frames for each logic step
        for (int i = 0; i < steps; ++i) cam.Frame(set, in), cam.Frame(set, in), Step();
    }
    // degrees turned to the right by `steps` steps of a stick
    float Turned(const CameraInput& in, int steps) {
        float sum = 0;
        for (int i = 0; i < steps; ++i) {
            const float from = Get(kCam + 0x18);
            Run(in, 1);
            sum += std::remainder(from - Get(kCam + 0x18), 360.0f);
        }
        return sum;
    }
};
CameraInput Stick(float x, float y) { CameraInput in; in.stick_x = x, in.stick_y = y; return in; }
CameraInput Mouse(float x, float y) { CameraInput in; in.looking = true, in.mouse_x = x, in.mouse_y = y; return in; }
} // namespace

static void TestNoInputNoWrites() {
    Game g;
    g.Step();
    const auto before = g.All();
    g.Run({}, 200);
    g.Run(Stick(0.12f, -0.12f), 200);  // inside the dead zone
    CameraInput b;
    b.back = true;
    g.Run(b, 10);
    CHECK(g.cam.Field() && g.All() == before);
    // turned off: a stick at the rim and the mouse do nothing
    g.set.on = false;
    g.Run(Stick(1, 1), 60);
    g.Run(Mouse(50, 50), 60);
    CHECK(g.All() == before);
    // another game or version: not even read
    Game other;
    other.cam.available = false;
    const auto was = other.All();
    other.Run(Stick(1, 1), 60);
    CHECK(!other.cam.Field() && other.All() == was);
}

static void TestStick() {
    Game g;
    g.Step();
    const float full = g.Turned(Stick(1, 0), 90);  // 3 s at 165 degrees a second
    CHECK(std::fabs(full / 3 - 165) < 5);
    Game h;
    h.Step();
    const float half = h.Turned(Stick(0.5f, 0), 90);
    CHECK(half > 0.1f * full && half < 0.5f * full);
    Game d;
    d.set.stick = 200;
    d.Step();
    CHECK(std::fabs(d.Turned(Stick(-1, 0), 90) + 2 * full) < 10);
    // the walk's controller turns the character with it
    Game w;
    w.Step(true);
    for (int i = 0; i < 10; ++i) w.cam.Frame(w.set, Stick(1, 0)), w.Step(true);
    CHECK(w.Get(kCam + 0x18) < 89 && w.Get(kWalk + 0x50) == w.Get(kCam + 0x18));
    // the yaw stays in 0..360, and a step the game skipped does not pile up more than a moment's turn
    Game z;
    z.Put(kCam + 0x18, 0.5f);
    z.Step();
    z.Run(Stick(1, 0), 10);
    CHECK(z.Get(kCam + 0x18) > 300 && z.Get(kCam + 0x18) < 360);
}

static void TestTiltAndClamps() {
    Game g;
    g.Step();
    g.Run(Stick(0, 1), 200);  // up: the eye goes down, to the game's own limit
    const float up = g.Get(kCam + 0x214);
    CHECK(up < -100 && 150 + 20 + up >= 5);
    g.Run(Stick(0, -1), 200);
    const float down = g.Get(kCam + 0x214);
    CHECK(down > 100 && 150 + 20 + down <= 350);
    // let go, the tilt stays; B levels it, and then nothing more is written
    g.Run({}, 100);
    CHECK(std::fabs(g.Get(kCam + 0x214) - down) < 1);
    CameraInput b;
    b.back = true;
    g.Run(b, 1);
    g.Run({}, 60);
    CHECK(g.Get(kCam + 0x214) == 0);
    const auto level = g.All();
    g.Run({}, 60);
    CHECK(g.All() == level);
    // inverted
    Game i;
    i.set.invert_y = true;
    i.Step();
    i.Run(Stick(0, 1), 60);
    CHECK(i.Get(kCam + 0x214) > 50);
    for (float distance : {420.0f, 380.0f, 150.0f}) {
        CHECK(std::fabs(RaiseFor(0, distance, 150, 170, 0).height) < 0.01f);
        const CameraRaise high = RaiseFor(90, distance, 150, 170, 0);
        CHECK(std::fabs(RaiseFor(high.pitch, distance, 150, 170, 0).pitch - high.pitch) < 0.01f);
    }
}

static void TestMouse() {
    Game g;
    g.Step();
    g.cam.Frame(g.set, Mouse(100, 0));
    g.cam.Frame(g.set, Mouse(0, 0));  // a frame without motion or step loses nothing
    g.Step();
    CHECK(std::fabs(g.Get(kCam + 0x18) - 78) < 0.01f);  // 100 counts, 12 degrees
    g.Run(Mouse(0, 0), 5);
    CHECK(std::fabs(g.Get(kCam + 0x18) - 78) < 0.01f);  // once
    g.set.mouse = 50;
    g.Run(Mouse(50, 0), 1);  // two frames of 50
    CHECK(std::fabs(g.Get(kCam + 0x18) - 72) < 0.01f);
}

static void TestLocked() {
    // a scene, a menu or a lock: nothing is written, and the field ends for the stick and the pointer
    for (const auto& [at, size] : {std::pair<uint32_t, int>{0x0049FC64, 1}, {0x0049F934, 1}, {0x0049F938, 4}}) {
        Game g;
        g.Step();
        g.cam.Frame(g.set, {});
        CHECK(g.cam.Field());
        const uint32_t one = 1;
        g.mem->Write(at, &one, uint32_t(size));
        g.Run({}, 5);
        CHECK(!g.cam.Field());
        const auto before = g.All();
        g.Run(Stick(1, 1), 30);
        g.Run(Mouse(30, 30), 30);
        CHECK(g.All() == before);
    }
    // the controls no longer run (a battle)
    Game g;
    g.Step();
    for (int i = 0; i < 10; ++i) g.cam.Frame(g.set, Stick(1, 0));
    CHECK(!g.cam.Field());
    const auto before = g.All();
    g.cam.Step(*g.mem, kCameraPlace);
    CHECK(g.All() == before);
    // a loaded state begins level
    Game s;
    s.Step();
    s.Run(Stick(0, 1), 30);
    s.cam.Reset();
    s.Put(kCam + 0x214, 0);
    const auto level = s.All();
    s.Run({}, 30);
    CHECK(s.cam.available && s.All() == level);
}

int main() {
    TestNoInputNoWrites();
    TestStick();
    TestTiltAndClamps();
    TestMouse();
    TestLocked();
    std::printf("ctr camera: %d checks passed\n", g_checks);
    return 0;
}
