#pragma once
// SMT IV's free camera: the right stick or the mouse turn and tilt the field camera (docs/CTR_RUNTIME.md, "Free
// camera"). Adapted from the camera rig of mido, SMT4A Recomp's framework (MIT, see THIRD_PARTY_NOTICES.md), itself
// adapted from devberry-m's Masakado camera (K1ngst0m/Masakado#14).
//
// The game orbits the player at a yaw angle, tests that position against the walls and eases the view towards it; L
// and R add to the yaw at each logic step. This adds an analogue rate at the same point, and a pitch through the
// height the game already adds on sloping ground. Orbit, walls, easing and the walking direction stay the game's own.
#include <cstdint>

namespace personarm::ctr {

class Memory;

/// Where the game's code calls FreeCamera::Step (kCodePatches in prepare.cpp): the field's controls, before and
/// after; the smaller character controller's, after; the camera's placing, before.
constexpr uint32_t kCameraControl = 0x002D1DA0, kCameraControlEnd = 0x002D27EC, kCameraWalkEnd = 0x00264638,
                   kCameraPlace = 0x00276CAC;
/// The code of the only version those addresses are for, SMT IV USA 1.0 (Runtime::code_hash).
constexpr uint64_t kCameraCodeHash = 0x597F5E595BB352EFull;

/// settings.toml's [native] camera keys.
struct CameraSettings {
    bool on = true;
    int stick = 100, mouse = 100;  // sensitivity, 25-300 %
    bool invert_y = false;
};

/// One frame's input.
struct CameraInput {
    float stick_x = 0, stick_y = 0;  // -1..1, right and up positive
    bool looking = false;            // the mouse directs the camera
    float mouse_x = 0, mouse_y = 0;  // its motion since the last frame, right and down positive
    bool back = false;               // the console's B, which centres the camera
};

class FreeCamera {
public:
    bool available = false;  // this game and version, and a library with the hooks (Runtime::Load)

    /// Once a frame, before it runs.
    void Frame(const CameraSettings& s, const CameraInput& in);
    /// The game's code reached one of the addresses above. Writes nothing to the game's memory unless the player
    /// has turned or tilted the camera.
    void Step(Memory& mem, uint32_t address);
    /// The player directs the camera now: the field's controls ran in the last frames, and nothing locked them.
    bool Field() const { return available && since_ <= 4; }
    /// Level, no motion pending: a new game, a loaded state.
    void Reset() { const bool a = available; *this = FreeCamera(); available = a; }

private:
    bool Idle() const { return !held_ && turn_ == 0 && tilt_ == 0 && pitch_ == 0; }
    void Apply(Memory& mem, uint32_t camera, bool walk);
    void Place(Memory& mem, uint32_t camera);

    bool active_ = false;         // on, and in the field
    int since_ = 1000;            // frames since the game took the player's camera controls
    float turn_ = 0, tilt_ = 0;   // degrees to turn right and look up that no logic step has used yet
    bool held_ = false;           // the player directs the camera, so the game must not
    float pitch_ = 0;             // degrees from the game's own, down positive
    bool level_ = false;          // the pitch is on its way back to 0
    float turned_ = 0;            // applied in this step, for the eased view
    float before_ = 0;            // the yaw when the controls' step began
    float raised_ = 0, slope_ = 0;  // the height last written, and the game's own it replaced
    // the stick
    float turn_rate_ = 0, tilt_rate_ = 0;  // degrees a second
    int rest_ = 0;                // frames held_ lasts after the stick returns
    bool back_down_ = false;
};

/// The height that gives the wanted pitch (degrees, up positive), and the pitch after the limits of the game's own
/// clamp on the height of the camera.
struct CameraRaise { float height, pitch; };
CameraRaise RaiseFor(float pitch, float distance, float target, float eye, float slope);

} // namespace personarm::ctr
