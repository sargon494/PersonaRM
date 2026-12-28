#include "ctr/camera.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "ctr/runtime/memory.h"

namespace personarm::ctr {

namespace {
// the game's variables, and fields of its camera
constexpr uint32_t kFollow = 0x004474F0;   // turning towards the walk: on (byte), the camera, speed
constexpr uint32_t kWalker = 0x00447060;   // the smaller controller's character
constexpr uint32_t kScene = 0x0049F91C, kLock = 0x0049FC64;
constexpr uint32_t kOptions = 0x0043E2A8, kZoom = 0xA8DD;  // the distance chosen with the directional buttons
constexpr uint32_t kYaw = 0x18, kEye = 0x4C, kTarget = 0x58, kMode = 0xAC, kCentering = 0xB0, kPreset = 0xC4,
                   kTargetHeight = 0xC8, kEyeHeight = 0x108, kDistance = 0x188, kSpecial = 0x208, kLrSpeed = 0x20C,
                   kRaise = 0x214;

constexpr float kTurn = 165, kTilt = 85;  // degrees a second at full deflection
constexpr int kRest = 120;                // frames the camera keeps its direction after the stick returns
constexpr float kDead = 0.18f;
constexpr float kPerCount = 0.12f;        // degrees for a unit of mouse motion: 3000 to turn around
constexpr float kDegree = 3.14159265358979f / 180;

float Float(const Memory& m, uint32_t at) {
    const uint32_t v = m.Read32(at);
    float f;
    std::memcpy(&f, &v, 4);
    return f;
}
void Store(Memory& m, uint32_t at, float f) {
    if (std::isfinite(f)) m.Write(at, &f, 4);
}
uint8_t Byte(const Memory& m, uint32_t at) {
    uint8_t v = 0;
    m.Read(at, &v, 1);
    return v;
}
uint32_t Pointer(const Memory& m, uint32_t at) {  // 0 when it is not one
    const uint32_t p = m.Read32(at);
    return p & 3 || p < 0x100000 || p >= 0x40000000 ? 0 : p;
}
float Wrap(float degrees) {
    const float r = std::fmod(degrees, 360.0f);
    return r < 0 ? r + 360 : r;
}
float Curve(float v) {  // fine control near the centre, full speed at the rim
    v = std::clamp(v, -1.0f, 1.0f);
    return v * (0.35f + 0.65f * std::fabs(v));
}
float Ease(float now, float goal) {
    const float next = now + (goal - now) * 0.3f;
    return std::fabs(goal - next) < 0.5f ? goal : next;
}
} // namespace

void FreeCamera::Frame(const CameraSettings& s, const CameraInput& in) {
    const bool field = Field();
    since_ = std::min(since_ + 1, 1000);
    active_ = s.on && field;
    // B centres the view: level it too. Its press only, not a B still held from a menu; the stick's tail is dropped
    // so that it cannot cancel the levelling.
    level_ |= !s.on || (field && in.back && !back_down_);
    if (!active_ || in.back) {
        turned_ = turn_ = tilt_ = turn_rate_ = tilt_rate_ = 0;
        rest_ = 0;
        held_ = false;
        back_down_ = in.back;
        return;
    }
    back_down_ = false;
    const float up = s.invert_y ? -1.0f : 1.0f;
    if (in.looking) {  // a distance, not a speed: kept whole until the game's next step takes it
        const float k = kPerCount * float(s.mouse) / 100;
        turn_rate_ = tilt_rate_ = 0;
        rest_ = 0;
        turn_ = std::fmod(turn_ + in.mouse_x * k, 360.0f);
        tilt_ = std::clamp(tilt_ - in.mouse_y * k * up, -120.0f, 120.0f);
        held_ = true;
        return;
    }
    const float len = std::hypot(in.stick_x, in.stick_y);
    const float gain = std::isfinite(len) && len > kDead ? (std::min(len, 1.0f) - kDead) / (1 - kDead) / len : 0;
    const float turn = kTurn * float(s.stick) / 100, tilt = kTilt * float(s.stick) / 100;
    // a short ramp takes the edge off a flick and off the release
    turn_rate_ = Ease(turn_rate_, gain > 0 ? Curve(in.stick_x * gain) * turn : 0);
    tilt_rate_ = Ease(tilt_rate_, gain > 0 ? Curve(in.stick_y * gain) * tilt * up : 0);
    rest_ = turn_rate_ != 0 || tilt_rate_ != 0 ? kRest : std::max(rest_ - 1, 0);
    // no more than four frames' worth waits for a step
    turn_ = std::clamp(turn_ + turn_rate_ / 60, -turn / 15, turn / 15);
    tilt_ = std::clamp(tilt_ + tilt_rate_ / 60, -tilt / 15, tilt / 15);
    held_ = rest_ > 0;
}

void FreeCamera::Step(Memory& mem, uint32_t address) {
    if (!available || (address != kCameraControl && address != kCameraControlEnd && address != kCameraWalkEnd && address != kCameraPlace)) return;
    const uint32_t camera = Pointer(mem, kFollow + 4);
    if (!camera) return;
    if (address == kCameraControl) before_ = Float(mem, camera + kYaw);
    else if (address == kCameraPlace) Place(mem, camera);
    else Apply(mem, camera, address == kCameraWalkEnd);
}

void FreeCamera::Apply(Memory& mem, uint32_t camera, bool walk) {
    const uint32_t walker = walk ? Pointer(mem, kWalker) : 0;
    if (walk && !walker) return;
    // the states in which the game reads L and R itself
    const bool free = Byte(mem, kScene + 0x18) == 0 && mem.Read32(kScene + 0x1C) == 0 && (walk || Byte(mem, kLock) == 0);
    if (free) since_ = 0;
    if (Idle()) return;
    const float turn = turn_, tilt = tilt_;
    turn_ = tilt_ = turned_ = 0;
    const bool centering = Byte(mem, camera + kCentering) != 0;
    level_ = (level_ || (centering && !walk)) && tilt == 0;  // centring brings the view back level too
    if (level_) {
        pitch_ *= 0.75f;
        if (std::fabs(pitch_) < 0.05f) pitch_ = 0;
    }
    if (!active_ || !free || centering) return;
    float yaw = Float(mem, camera + kYaw);
    if (!walk && held_ && Float(mem, camera + kLrSpeed) == 0) {  // drop the game's turn towards the walk
        yaw = before_;
        const uint8_t off = 0;
        mem.Write(kFollow, &off, 1);
        mem.Write32(kFollow + 8, 0);
    }
    turned_ = -turn;
    pitch_ = std::clamp(pitch_ - tilt, -60.0f, 60.0f);
    Store(mem, camera + kYaw, Wrap(yaw - turn));
    if (walk) Store(mem, walker + 0x50, Wrap(yaw - turn));
}

CameraRaise RaiseFor(float pitch, float distance, float target, float eye, float slope) {
    const float rest = std::atan2(eye + slope - target, distance) / kDegree;
    const float low = std::max(std::atan2(10 - target, distance) / kDegree, -40.0f);
    const float high = std::min(std::atan2(345 - target, distance) / kDegree, 55.0f);
    const float angle = std::clamp(rest + pitch, std::min(low, rest), std::max(high, rest));
    return {distance * std::tan(angle * kDegree) - (eye - target), angle - rest};
}

void FreeCamera::Place(Memory& mem, uint32_t camera) {
    if (!active_ || (pitch_ == 0 && turned_ == 0)) return;
    // the ordinary camera behind the player, not one of a scene
    if (mem.Read32(camera) == 0 && mem.Read32(camera + kSpecial) == ~0u && mem.Read32(camera + kMode) == 0) {
        if (pitch_ != 0) {
            const uint32_t options = Pointer(mem, kOptions + 4);
            const uint32_t zoom = options ? Byte(mem, options + kZoom) : 0;
            const uint32_t at = camera + std::min(std::min(mem.Read32(camera + kPreset), 10u) + zoom, 10u) * 4;
            const float target = Float(mem, at + kTargetHeight), eye = Float(mem, at + kEyeHeight), distance = Float(mem, at + kDistance);
            if (distance > 1) {
                float slope = Float(mem, camera + kRaise);
                if (slope == raised_) slope = slope_;  // placed twice in one step: ours is still there
                const CameraRaise r = RaiseFor(pitch_, distance, target, eye, slope);
                pitch_ = r.pitch;
                raised_ = r.height, slope_ = slope;
                Store(mem, camera + kRaise, r.height);
            }
        }
        if (turned_ != 0) {
            // carry the eased view round at once: the easing is for the walls and the player's steps, and would make
            // the stick feel late. The eye lies at -(sin yaw, cos yaw) from the player.
            const float cx = Float(mem, camera + kTarget), cz = Float(mem, camera + kTarget + 8);
            const float x = Float(mem, camera + kEye) - cx, z = Float(mem, camera + kEye + 8) - cz;
            const float s = std::sin(turned_ * kDegree), c = std::cos(turned_ * kDegree);
            Store(mem, camera + kEye, cx + x * c + z * s);
            Store(mem, camera + kEye + 8, cz + z * c - x * s);
        }
    }
    turned_ = 0;
}

} // namespace personarm::ctr
