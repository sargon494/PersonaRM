#include "ctr/settings.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <sstream>

#include "ctr/runtime/memory.h"

namespace personarm::ctr {

static std::string Trim(const std::string& s) {
    const size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}

const CtrInput kCtrInputs[16] = {
    {"a", "A", "KeyL", "South"}, {"b", "B", "KeyK", "East"}, {"x", "X", "KeyI", "West"}, {"y", "Y", "KeyJ", "North"},
    {"l", "L", "KeyQ", "LeftTrigger"}, {"r", "R", "KeyE", "RightTrigger"},
    {"start", "Start", "Enter", "Start"}, {"select", "Select", "Backspace", "Select"},
    {"up", "D-pad up", "ArrowUp", "DPadUp"}, {"down", "D-pad down", "ArrowDown", "DPadDown"},
    {"left", "D-pad left", "ArrowLeft", "DPadLeft"}, {"right", "D-pad right", "ArrowRight", "DPadRight"},
    {"circle_up", "Circle pad up", "KeyW", ""}, {"circle_down", "Circle pad down", "KeyS", ""},
    {"circle_left", "Circle pad left", "KeyA", ""}, {"circle_right", "Circle pad right", "KeyD", ""},
};

CtrSettings::CtrSettings() {
    for (const CtrInput& i : kCtrInputs) {
        keys[i.name] = i.key;
        if (*i.pad) pad[i.name] = i.pad;
    }
}

int KeyScancode(const std::string& code) {
    auto starts = [&](const char* prefix) { return code.size() > std::strlen(prefix) && !code.compare(0, std::strlen(prefix), prefix); };
    if (code.size() == 4 && starts("Key") && code[3] >= 'A' && code[3] <= 'Z') return 4 + (code[3] - 'A');
    if (code.size() == 6 && starts("Digit") && code[5] >= '0' && code[5] <= '9') return code[5] == '0' ? 39 : 30 + (code[5] - '1');
    if (code.size() == 7 && starts("Numpad") && code[6] >= '0' && code[6] <= '9') return code[6] == '0' ? 98 : 89 + (code[6] - '1');
    if (starts("F") && code.find_first_not_of("0123456789", 1) == std::string::npos) {
        const int n = std::atoi(code.c_str() + 1);
        if (n >= 1 && n <= 12) return 57 + n;
        if (n >= 13 && n <= 24) return 91 + n;
        return 0;
    }
    static const std::pair<const char*, int> kNamed[] = {
        {"Enter", 40}, {"Escape", 41}, {"Backspace", 42}, {"Tab", 43}, {"Space", 44}, {"Minus", 45}, {"Equal", 46},
        {"BracketLeft", 47}, {"BracketRight", 48}, {"Backslash", 49}, {"Semicolon", 51}, {"Quote", 52}, {"Backquote", 53},
        {"Comma", 54}, {"Period", 55}, {"Slash", 56}, {"CapsLock", 57}, {"Insert", 73}, {"Home", 74}, {"PageUp", 75},
        {"Delete", 76}, {"End", 77}, {"PageDown", 78}, {"ArrowRight", 79}, {"ArrowLeft", 80}, {"ArrowDown", 81}, {"ArrowUp", 82},
        {"NumpadDivide", 84}, {"NumpadMultiply", 85}, {"NumpadSubtract", 86}, {"NumpadAdd", 87}, {"NumpadEnter", 88},
        {"NumpadDecimal", 99}, {"ControlLeft", 224}, {"ShiftLeft", 225}, {"AltLeft", 226}, {"SuperLeft", 227},
        {"ControlRight", 228}, {"ShiftRight", 229}, {"AltRight", 230}, {"SuperRight", 231},
    };
    for (const auto& [name, usage] : kNamed)
        if (code == name) return usage;
    return 0;
}

CtrSettings ParseSettings(const std::string& toml) {
    CtrSettings s;
    std::istringstream in(toml.compare(0, 3, "\xEF\xBB\xBF") ? toml : toml.substr(3));
    std::string table;  // "" at the top level
    for (std::string line; std::getline(in, line);) {
        line = Trim(line);
        if (!line.empty() && line[0] == '[') {
            const size_t end = line.find(']');
            table = end == std::string::npos ? "?" : Trim(line.substr(1, end - 1));
            continue;
        }
        const size_t eq = line.find('=');
        if (line.empty() || line[0] == '#' || eq == std::string::npos) continue;
        const std::string key = Trim(line.substr(0, eq));
        std::string v = Trim(line.substr(eq + 1));
        if (!v.empty() && v[0] == '"') {
            const size_t end = v.find('"', 1);
            if (end == std::string::npos) continue;
            v = v.substr(1, end - 1);
        } else {
            v = Trim(v.substr(0, v.find('#')));
        }
        char* end = nullptr;
        const double n = std::strtod(v.c_str(), &end);
        const bool number = !v.empty() && end && !*end && std::isfinite(n);
        if (table == "keys" || table == "pad") {  // only the inputs the player binds, and only to something
            std::map<std::string, std::string>& to = table == "keys" ? s.keys : s.pad;
            if (to.count(key) && !v.empty()) to[key] = v;
            continue;
        }
        if (!table.empty()) continue;
        if (key == "layout") s.layout = v;
        else if (key == "top_shape") s.top_shape = v;
        else if (key == "scale" && number) s.scale = std::clamp(int(n), 1, 8);
        else if (key == "resolution" && number) s.resolution = std::clamp(int(n), 1, 8);
        else if (key == "native_renderer" && (v == "gpu" || v == "software")) s.renderer = v;  // not "renderer": Classic's own
        else if (key == "volume" && number) s.volume = std::clamp(float(n), 0.0f, 1.0f);
        else if (key == "mute") s.mute = v == "true";
    }
    return s;
}

std::vector<Cheat> ParseCheats(const std::string& text) {
    std::vector<Cheat> out;
    Cheat cur;
    bool named = false;
    auto finish = [&] {
        if (named && !cur.code.empty()) out.push_back(cur);
        cur = Cheat();
    };
    std::istringstream in(text);
    for (std::string line; std::getline(in, line);) {
        line.erase(std::remove(line.begin(), line.end(), '\0'), line.end());
        line = Trim(line);
        if (line.size() >= 2 && line[0] == '[') {
            finish();
            cur.name = line.substr(1, line.size() - 2);
            named = true;
        } else if (!line.empty() && line[0] == '*') {
            if (line == "*citra_enabled") cur.enabled = true;
        } else if (line.size() == 17 && line[8] == ' ' && line.find_first_not_of("0123456789abcdefABCDEF ") == std::string::npos) {
            const uint32_t first = uint32_t(std::strtoul(line.substr(0, 8).c_str(), nullptr, 16));
            cur.code.emplace_back(first, uint32_t(std::strtoul(line.substr(9).c_str(), nullptr, 16)));
            if ((first >> 28) > 2) cur.supported = false;
        } else if (!line.empty()) {
            cur.supported = false;  // not a code line
        }
    }
    finish();
    return out;
}

int ApplyCheats(const std::vector<Cheat>& cheats, Memory& mem) {
    // shortcut: plain 32/16/8-bit writes only (all the launcher's enhancements use), no conditions, loops or offset
    // register; a cheat with other lines is not run. Add the rest of the Gateway set when a player's cheat needs it.
    int ran = 0;
    for (const Cheat& c : cheats) {
        if (!c.enabled || !c.supported) continue;
        for (const auto& [first, value] : c.code) {
            const uint32_t address = first & 0x0FFFFFFF, size = 4u >> (first >> 28);  // type 0: 4 bytes, 1: 2, 2: 1
            mem.Write(address, &value, size);  // little-endian host: the low bytes, as the console stores them
        }
        ++ran;
    }
    return ran;
}

float TopWidth(const std::string& top_shape) {
    if (top_shape == "wide16x9") return 240.0f * 16.0f / 9.0f;
    if (top_shape == "wide21x9") return 560.0f;
    return 400.0f;
}

ScreenLayout LayoutScreens(const std::string& layout, const std::string& top_shape) {
    const float tw = TopWidth(top_shape);
    ScreenLayout l;
    if (layout == "side_by_side") l = {tw + 320, 240, {0, 0, tw, 240}, {tw, 0, 320, 240}};
    else if (layout == "top_only") l = {tw, 240, {0, 0, tw, 240}, {}};
    else if (layout == "bottom_only") l = {320, 240, {}, {0, 0, 320, 240}};
    else if (layout == "large_top") l = {tw + 160, 240, {0, 0, tw, 240}, {tw, 120, 160, 120}};
    else {  // stacked, and anything unknown
        const float w = std::max(tw, 320.0f);
        l = {w, 480, {(w - tw) / 2, 0, tw, 240}, {(w - 320) / 2, 240, 320, 240}};
    }
    return l;
}

static const char* const kLayouts[] = {"stacked", "side_by_side", "large_top", "top_only", "bottom_only"};

std::string NextLayout(const std::string& layout) {
    const auto at = std::find(std::begin(kLayouts), std::end(kLayouts), layout);
    return at == std::end(kLayouts) || at + 1 == std::end(kLayouts) ? kLayouts[0] : *(at + 1);
}

std::string OtherScreen(const std::string& layout) {
    return layout == "top_only" ? "bottom_only" : layout == "bottom_only" ? "top_only" : layout;
}

std::vector<uint32_t> ComposeScreens(const ScreenLayout& l, const std::vector<uint32_t>& top, const std::vector<uint32_t>& bottom, int* w, int* h) {
    *w = int(std::ceil(l.width));
    *h = int(l.height);
    std::vector<uint32_t> out(size_t(*w) * size_t(*h), 0xFF000000);
    auto draw = [&](const Rect& r, const std::vector<uint32_t>& src, int sw) {
        if (r.w <= 0 || src.size() < size_t(sw) * 240) return;
        const int x0 = int(std::lround(r.x)), y0 = int(std::lround(r.y));
        const int x1 = std::min(*w, int(std::lround(r.x + r.w))), y1 = std::min(*h, int(std::lround(r.y + r.h)));
        for (int y = y0; y < y1; ++y) {
            const int sy = std::min(239, int((y - y0 + 0.5f) * 240 / r.h));
            for (int x = x0; x < x1; ++x)
                out[size_t(y) * *w + x] = src[size_t(sy) * sw + std::min(sw - 1, int((x - x0 + 0.5f) * sw / r.w))];
        }
    };
    draw(l.top, top, 400);
    draw(l.bottom, bottom, 320);
    return out;
}

} // namespace personarm::ctr
