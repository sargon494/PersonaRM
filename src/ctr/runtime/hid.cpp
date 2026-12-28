// hid:USER (docs/CTR_IO.md): the shared block the title reads its input from, written once a frame from
// Runtime::hid_input, and the commands that hand it out and switch the motion sensors. Layout and replies from
// 3dbrew.org ("HID Shared Memory", "HID Services"); what each answers follows Zakuro's services/hid.rs (Copyright (c)
// fearkov, MIT, see THIRD_PARTY_NOTICES.md). The --input-script parser is here too, so tests can reach it.

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <sstream>

#include "ctr/runtime/runtime.h"

namespace personarm::ctr {

namespace {
constexpr uint32_t kHidBlockSize = 0x2B0;
// the four sections of the block: a header (ticks of the ring's last two restarts, the index just written), then
// their rings of samples
constexpr uint32_t kPad = 0x00, kTouch = 0xA8, kAccelerometer = 0x108, kGyroscope = 0x158;
constexpr uint32_t kMotionSamples[2] = {8, 32};
constexpr float kOneG = 512.0f;  // what the accelerometer reads for one g

void Put16(uint8_t* p, uint16_t v) { std::memcpy(p, &v, 2); }
void Put32(uint8_t* p, uint32_t v) { std::memcpy(p, &v, 4); }
} // namespace

bool Runtime::HidRequest(uint32_t cmd) {
    const uint32_t buf = Current()->tls + kIpcOffset;
    auto set = [&](uint32_t i, uint32_t v) { mem.Write32(buf + i * 4, v); };
    auto reply = [&](std::initializer_list<uint32_t> values) {
        set(0, IpcHeader(cmd, uint32_t(values.size()) + 1, 0));
        set(1, 0);
        uint32_t i = 2;
        for (uint32_t v : values) set(i++, v);
    };
    switch (cmd) {
    case 0x000A: {  // GetIPCHandles -> shared memory and five events
        if (hid_block < 0) {
            uint32_t pa = 0;
            if (!mem.Allocate(Region::Base, kHidBlockSize, false, &pa)) { Stop("out of memory for a shared block"); return true; }
            std::memset(mem.HostOf(pa), 0, 0x1000);
            hid_block = int(NewObject(Kind::SharedMemory, "HID"));
            objects[hid_block].size = kHidBlockSize;
            objects[hid_block].paddr = hid_paddr = pa;
            hid_handle = NewHandle(uint32_t(hid_block));
            for (const char* n : {"HID:PadOrTouch1", "HID:PadOrTouch2", "HID:Accelerometer", "HID:Gyroscope", "HID:DebugPad"}) {
                const uint32_t o = NewObject(Kind::Event, n);
                objects[o].reset = Reset::OneShot;
                objects[o].refs++;  // signalled every frame, kept whatever the title does with its handle
                hid_event_handles.push_back(NewHandle(o));
                hid_events.push_back(o);
            }
        }
        set(0, IpcHeader(cmd, 1, 7)); set(1, 0); set(2, (6 - 1) << 26); set(3, hid_handle);
        for (uint32_t i = 0; i < 5; ++i) set(4 + i, hid_event_handles[i]);
        return true;
    }
    case 0x0011: ++hid_accelerometer; reply({}); return true;                          // EnableAccelerometer
    case 0x0012: hid_accelerometer -= hid_accelerometer > 0; reply({}); return true;   // DisableAccelerometer
    case 0x0013: ++hid_gyroscope; reply({}); return true;                              // EnableGyroscopeLow
    case 0x0014: hid_gyroscope -= hid_gyroscope > 0; reply({}); return true;           // DisableGyroscopeLow
    case 0x0015: { const float k = 14.375f; uint32_t b; std::memcpy(&b, &k, 4); reply({b}); return true; }  // raw per dps
    case 0x0016: reply({0, 0, 0, 0, 0}); return true;  // GetGyroscopeLowCalibrateParam
    case 0x0017: reply({0x3F}); return true;           // GetSoundVolume: the slider all the way up
    default: return false;
    }
}

void Runtime::HidUpdate() {
    if (!hid_paddr) return;
    uint8_t* base = mem.HostOf(hid_paddr);
    const uint64_t tick = cycles & 0x7FFFFFFFFFFFFFFFull;
    // a section's header: readers count new samples by the index and take a changed tick as the ring coming round
    auto header = [&](uint32_t section, int which, uint32_t index) {
        uint64_t* t = hid_ticks[which];
        if (index == 0) { t[1] = t[0]; t[0] = tick; }
        std::memcpy(base + section, t, 16);
        Put32(base + section + 0x10, index);
    };
    const HidInput& in = hid_input;
    const float cx = std::clamp(in.circle_x, -1.0f, 1.0f), cy = std::clamp(in.circle_y, -1.0f, 1.0f);
    // the driver sets the circle pad's direction bits from its axes, past half way
    uint32_t buttons = (in.buttons & 0x0FFF) | (cx > 0.5f ? kHidCircleRight : 0) | (cx < -0.5f ? kHidCircleLeft : 0) |
                       (cy > 0.5f ? kHidCircleUp : 0) | (cy < -0.5f ? kHidCircleDown : 0);
    hid_index = (hid_index + 1) % 8;
    header(kPad, 0, hid_index);
    Put32(base + kPad + 0x1C, buttons);  // held now
    uint8_t* e = base + kPad + 0x28 + hid_index * 0x10;
    Put32(e, buttons);
    Put32(e + 4, buttons & ~hid_previous);  // pressed this frame
    Put32(e + 8, ~buttons & hid_previous);  // released
    Put16(e + 12, uint16_t(int16_t(cx * 150)));  // the hardware's range is about +-150
    Put16(e + 14, uint16_t(int16_t(cy * 150)));
    hid_previous = buttons;
    header(kTouch, 1, hid_index);
    uint8_t* t = base + kTouch + 0x20 + hid_index * 8;
    Put16(t, in.touch ? in.touch_x : 0);
    Put16(t + 2, in.touch ? in.touch_y : 0);
    Put32(t + 4, in.touch);
    SignalEvent(hid_events[0]);
    SignalEvent(hid_events[1]);
    // the motion sensors report while on: a console held upright and still (one g down its y axis, no turning)
    for (int m = 0; m < 2; ++m) {
        if (!(m ? hid_gyroscope : hid_accelerometer)) continue;
        const uint32_t section = m ? kGyroscope : kAccelerometer, index = (hid_motion_index[m] + 1) % kMotionSamples[m];
        hid_motion_index[m] = index;
        header(section, 2 + m, index);
        const int16_t sample[3] = {0, int16_t(m ? 0 : -kOneG), 0};
        std::memcpy(base + section + 0x18, sample, 6);  // the raw sample
        std::memcpy(base + section + 0x20 + index * 6, sample, 6);
        SignalEvent(hid_events[2 + m]);
    }
}

bool ParseInputScript(const std::string& text, std::vector<ScriptedInput>* out, size_t* bad_line) {
    static const std::pair<const char*, uint32_t> kNames[] = {
        {"A", kHidA}, {"B", kHidB}, {"SELECT", kHidSelect}, {"START", kHidStart}, {"RIGHT", kHidRight},
        {"LEFT", kHidLeft}, {"UP", kHidUp}, {"DOWN", kHidDown}, {"R", kHidR}, {"L", kHidL}, {"X", kHidX}, {"Y", kHidY}};
    std::istringstream lines(text);
    std::string line;
    for (*bad_line = 1; std::getline(lines, line); ++*bad_line) {
        std::istringstream ls(line.substr(0, line.find('#')));
        std::string what;
        ScriptedInput s;
        if (!(ls >> s.frame)) {
            if (ls.clear(), ls >> what) return false;  // something that is not a frame number
            continue;                                   // blank or comment
        }
        if (!(ls >> what)) return false;
        for (char& c : what) c = char(std::toupper(uint8_t(c)));
        if (what == "TOUCH") {
            int x = -1, y = -1;
            if (!(ls >> x >> y) || x < 0 || x >= 320 || y < 0 || y >= 240) return false;
            s.input.touch = true;
            s.input.touch_x = uint16_t(x);
            s.input.touch_y = uint16_t(y);
        } else if (what == "CIRCLE") {
            if (!(ls >> s.input.circle_x >> s.input.circle_y) || std::fabs(s.input.circle_x) > 1 || std::fabs(s.input.circle_y) > 1)
                return false;
        } else if (what == "STICK") {
            if (!(ls >> s.input.stick_x >> s.input.stick_y) || std::fabs(s.input.stick_x) > 1 || std::fabs(s.input.stick_y) > 1) return false;
        } else if (what == "MOUSE") {
            if (!(ls >> s.input.mouse_x >> s.input.mouse_y)) return false;
            s.input.looking = true;
        } else {
            std::istringstream names(what);
            for (std::string name; std::getline(names, name, '+');) {
                auto it = std::find_if(std::begin(kNames), std::end(kNames), [&](const auto& n) { return name == n.first; });
                if (it == std::end(kNames)) return false;
                s.input.buttons |= it->second;
            }
        }
        std::string rest;
        if (ls >> rest) {
            char* end = nullptr;
            s.frames = std::strtoull(rest.c_str(), &end, 10);
            if (*end || !s.frames || ls >> rest) return false;
        }
        out->push_back(s);
    }
    return true;
}

HidInput ScriptedAt(const std::vector<ScriptedInput>& script, uint64_t frame) {
    HidInput in;
    for (const ScriptedInput& s : script) {
        if (frame < s.frame || frame >= s.frame + s.frames) continue;
        in.buttons |= s.input.buttons;
        if (s.input.touch) { in.touch = true; in.touch_x = s.input.touch_x; in.touch_y = s.input.touch_y; }
        if (s.input.circle_x || s.input.circle_y) { in.circle_x = s.input.circle_x; in.circle_y = s.input.circle_y; }
        if (s.input.stick_x || s.input.stick_y) { in.stick_x = s.input.stick_x; in.stick_y = s.input.stick_y; }
        if (s.input.looking) { in.looking = true; in.mouse_x = s.input.mouse_x; in.mouse_y = s.input.mouse_y; }
    }
    return in;
}

} // namespace personarm::ctr
