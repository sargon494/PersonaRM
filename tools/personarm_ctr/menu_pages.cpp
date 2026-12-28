#include "menu_pages.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

#include "host/host_logic.h"  // AgoText

namespace personarm::ctr {

namespace {

const char* const kLayouts[] = {"stacked", "side_by_side", "large_top", "single", "top_only", "bottom_only"};
const char* const kLayoutLabels[] = {"STACKED", "SIDE BY SIDE", "LARGE TOP", "SINGLE", "TOP ONLY", "BOTTOM ONLY"};
const char* const kSizes[] = {"small", "medium", "large"};
const char* const kCorners[] = {"bottom_right", "bottom_left", "top_right", "top_left"};
const char* const kShapes[] = {"console", "wide16x9", "wide21x9"};
// settings.toml's controller buttons by place (the launcher's CTR_PAD_BUTTONS) and the menu's button codes
const std::pair<const char*, int> kPadCodes[] = {
    {"South", 0}, {"East", 1}, {"West", 2}, {"North", 3}, {"Select", 4}, {"Start", 6}, {"LeftThumb", 7}, {"RightThumb", 8},
    {"LeftTrigger", 9}, {"RightTrigger", 10}, {"DPadUp", 11}, {"DPadDown", 12}, {"DPadLeft", 13}, {"DPadRight", 14},
    {"LeftTrigger2", ui::Input::kTriggerBase + 4}, {"RightTrigger2", ui::Input::kTriggerBase + 5},
};

std::string Get(const std::map<std::string, std::string>& m, const std::string& k) {
    const auto it = m.find(k);
    return it == m.end() ? std::string() : it->second;
}

std::string PadLabel(const std::string& name) {
    for (const auto& [n, code] : kPadCodes)
        if (name == n) return ui::ButtonLabel(code);
    return name.empty() ? "LEFT STICK" : ui::Upper(name);
}

std::string KeyLabel(const std::string& code) {  // "KeyW" -> "W", "ArrowUp" -> "ARROWUP", "Digit1" -> "1"
    for (const char* prefix : {"Key", "Digit"})
        if (code.rfind(prefix, 0) == 0 && code.size() > std::string(prefix).size()) return code.substr(std::string(prefix).size());
    return ui::Upper(code);
}

void Paused(ui::Menu& m, CtrMenu& p) {
    m.Header("Paused", p.title, p.how);
    if (m.Button("Resume")) p.action = "resume";
    if (p.states && m.Button("Reset")) p.action = "reset";
    if (m.Button("Fullscreen", p.fullscreen ? "ON" : "OFF")) p.action = "fullscreen";
    if (p.states) {
        m.Section("Save states");
        const int64_t age = p.slot_age ? p.slot_age(p.slot) : -1;
        m.Choice("Slot", &p.slot, {"SLOT 1", "SLOT 2", "SLOT 3", "SLOT 4"}, age < 0 ? "Empty" : "Saved " + host::AgoText(age));
        if (m.Button("Save state")) p.action = "save_state";
        if (m.Button("Load state")) p.action = "load_state";
        if (const int64_t a = p.autosave_age ? p.autosave_age() : -1; a >= 0 && m.Button("Load autosave", host::AgoText(a))) p.action = "load_autosave";
        m.Section("Game");
    }
    if (m.Button("Settings")) m.Push("settings");
    if (p.from_launcher && m.Button("Back to the launcher")) p.action = "launcher";
    if (m.Button("Quit")) p.action = "quit";
}

void SettingsPage(ui::Menu& m, CtrMenu& p) {
    m.Header("Settings", p.title);
    if (m.Button("Screens")) m.Push("screens");
    if (m.Button("Sound")) m.Push("sound");
    if (p.enhancements && m.Button("Enhancements")) m.Push("enhancements");
    if (m.Button("Controls")) m.Push("controls");
    if (m.Button("Controller")) m.Push("controller");
    if (p.camera && m.Button("Camera")) m.Push("camera");
    m.Section("");
    static const char* const kModes[] = {"on", "quiet", "off"};
    int a = 0;
    for (int i = 0; i < 3; ++i) if (p.edit.achievements == kModes[i]) a = i;
    if (m.Choice("Achievements", &a, {"ON", "NO POP-UP", "OFF"}, a == 2 ? "Nothing is tracked" : a == 1 ? "Tracked without the pop-up" : ""))
        p.edit.achievements = kModes[a], p.changed.push_back("achievements");
    if (p.autosave && m.Toggle("Autosave", &p.edit.autosave, "On a new map, every 5 minutes and on quit")) p.changed.push_back("autosave");
}

void Screens(ui::Menu& m, CtrMenu& p) {
    m.Header("Screens", "Settings", "F9 changes the layout, F10 the screen alone");
    int l = 0;
    for (int i = 0; i < 6; ++i) if (p.edit.layout == kLayouts[i]) l = i;
    if (m.Choice("Layout", &l, {std::begin(kLayoutLabels), std::end(kLayoutLabels)})) p.edit.layout = kLayouts[l], p.changed.push_back("layout");
    if (p.edit.layout == "single") {  // its bottom screen, over a corner of the top one
        int s = 0, c = 0;
        for (int i = 0; i < 3; ++i) if (p.edit.overlay_size == kSizes[i]) s = i;
        for (int i = 0; i < 4; ++i) if (p.edit.overlay_corner == kCorners[i]) c = i;
        if (m.Choice("Bottom screen size", &s, {"SMALL", "MEDIUM", "LARGE"})) p.edit.overlay_size = kSizes[s], p.changed.push_back("overlay");
        if (m.Choice("Bottom screen corner", &c, {"BOTTOM RIGHT", "BOTTOM LEFT", "TOP RIGHT", "TOP LEFT"})) p.edit.overlay_corner = kCorners[c], p.changed.push_back("overlay");
        m.Note(KeyLabel(p.edit.overlay_key) + " or " + PadLabel(p.edit.overlay_pad) + " shows and hides the bottom screen");
    }
    int scale = std::max(1, p.edit.scale);
    if (m.Slider("Window size", &scale, 1, 8, 1, "X")) p.edit.scale = scale, p.changed.push_back("scale");
    if (!p.enhancements) return;
    int w = 0;
    for (int i = 0; i < 3; ++i) if (p.edit.top_shape == kShapes[i]) w = i;
    if (m.Choice("Widescreen", &w, {"OFF", "16:9", "21:9"}, p.edit.top_shape != p.started_shape ? "Applies after restart" : "")) {
        p.edit.top_shape = kShapes[w], p.changed.push_back("top_shape");
        Enhancements e = ReadEnhancements(p.cheats);
        e.widescreen = w == 1 ? "16:9" : w == 2 ? "21:9" : "off";
        p.cheats = WriteEnhancements(p.cheats, e);
    }
}

void Sound(ui::Menu& m, CtrMenu& p) {
    m.Header("Sound", "Settings");
    int v = int(std::lround(p.edit.volume * 100));
    if (m.Slider("Volume", &v, 0, 100, 5, "%")) p.edit.volume = float(v) / 100, p.changed.push_back("volume");
    if (m.Toggle("Mute", &p.edit.mute)) p.changed.push_back("volume");
}

void CameraPage(ui::Menu& m, CtrMenu& p) {
    m.Header("Camera", "Settings", "Right stick, or hold the right mouse button");
    CameraSettings& c = p.edit.camera;
    bool changed = m.Toggle("Free camera", &c.on);
    changed |= m.Slider("Stick sensitivity", &c.stick, 25, 300, 25, "%");
    changed |= m.Slider("Mouse sensitivity", &c.mouse, 25, 300, 25, "%");
    changed |= m.Toggle("Invert up and down", &c.invert_y);
    if (changed) p.changed.push_back("camera");
    m.Note("Hold " + PadLabel(p.edit.cursor_pad) + ": right stick moves the cursor");
}

void EnhancementsPage(ui::Menu& m, CtrMenu& p) {
    m.Header("Enhancements", "Settings", "Changes apply now");
    Enhancements e = ReadEnhancements(p.cheats);
    static const int kTimes[] = {1, 2, 3, 5};
    auto times = [&](const std::string& label, int* v) {
        int i = 0;
        for (int k = 0; k < 4; ++k) if (kTimes[k] == *v) i = k;
        if (!m.Choice(label, &i, {"X1", "X2", "X3", "X5"})) return false;
        *v = kTimes[i];
        return true;
    };
    bool changed = times("EXP", &e.exp);
    changed |= times("Macca", &e.macca);
    changed |= m.Toggle("Easy recruit", &e.easy_recruit);
    if (changed) p.cheats = WriteEnhancements(p.cheats, e), p.changed.push_back("enhancements");
}

void Bindings(ui::Menu& m, CtrMenu& p, bool pad) {
    m.Header(pad ? "Controller" : "Controls", "Settings", pad ? "Choose an input, then press a button" : "Choose an input, then press a key");
    for (const CtrInput& i : kCtrInputs) {
        if (pad && !*i.pad) continue;  // the circle pad is the left stick on a controller
        int code = 0;
        if (!m.Bind(i.label, pad ? PadLabel(Get(p.edit.pad, i.name)) : KeyLabel(Get(p.edit.keys, i.name)), pad, &code)) continue;
        std::string name;
        if (pad) {
            for (const auto& [n, c] : kPadCodes) if (c == code) name = n;
        } else {
            name = KeyCode(code);
        }
        if (!name.empty()) (pad ? p.edit.pad : p.edit.keys)[i.name] = name, p.changed.push_back(pad ? "pad" : "keys");
    }
    if (!pad) m.Note("Touch: the left mouse button on the bottom screen");
    m.Section("");
    if (m.Button(pad ? "Default controller" : "Default controls")) {
        const CtrSettings d;
        (pad ? p.edit.pad : p.edit.keys) = pad ? d.pad : d.keys;
        p.changed.push_back(pad ? "pad" : "keys");
    }
}

// the launcher's smt4_cheats: name and code of each enhancement
std::vector<std::pair<std::string, std::string>> AllCheats() {
    std::vector<std::pair<std::string, std::string>> v = {{"Widescreen 16:9", "204EFF04 00000001"}, {"Widescreen 21:9", "204EFF04 00000002"}};
    for (int n : {2, 3, 5}) {
        char c[3][24];
        std::snprintf(c[0], sizeof c[0], "204EFF00 %08X", n);
        std::snprintf(c[1], sizeof c[1], "204EFF01 %08X", n);
        std::snprintf(c[2], sizeof c[2], "204EFF03 %08X", n);
        v.push_back({"Macca x" + std::to_string(n), c[0]});
        v.push_back({"Hero EXP x" + std::to_string(n), c[1]});
        v.push_back({"Demon EXP x" + std::to_string(n), c[2]});
    }
    v.push_back({"Easy Recruit", "204EFF05 00000001"});
    return v;
}

} // namespace

Enhancements ReadEnhancements(const std::string& cheats) {
    Enhancements e;
    for (const Cheat& c : ParseCheats(cheats)) {
        if (!c.enabled) continue;
        const std::string& n = c.name;
        if (n == "Widescreen 16:9") e.widescreen = "16:9";
        else if (n == "Widescreen 21:9") e.widescreen = "21:9";
        else if (n == "Easy Recruit") e.easy_recruit = true;
        else if (n.rfind("Macca x", 0) == 0) e.macca = std::atoi(n.c_str() + 7);
        else if (n.rfind("Hero EXP x", 0) == 0) e.exp = std::atoi(n.c_str() + 10);
    }
    return e;
}

std::string WriteEnhancements(const std::string& cheats, const Enhancements& e) {
    std::vector<std::string> all;
    std::vector<std::pair<std::string, std::string>> on;
    for (const auto& [name, code] : AllCheats()) {
        all.push_back(name);
        const bool is_on = name == "Widescreen " + e.widescreen || (name == "Easy Recruit" && e.easy_recruit) ||
                           name == "Macca x" + std::to_string(e.macca) || name == "Hero EXP x" + std::to_string(e.exp) ||
                           name == "Demon EXP x" + std::to_string(e.exp);
        if (is_on) on.emplace_back(name, code);
    }
    return MergeCheats(cheats, all, on);
}

void BuildCtrMenu(ui::Menu& m, CtrMenu& p) {
    p.action.clear(), p.changed.clear();
    const std::string page = m.Page();
    if (page == "settings") SettingsPage(m, p);
    else if (page == "screens") Screens(m, p);
    else if (page == "sound") Sound(m, p);
    else if (page == "enhancements") EnhancementsPage(m, p);
    else if (page == "camera") CameraPage(m, p);
    else if (page == "controls") Bindings(m, p, false);
    else if (page == "controller") Bindings(m, p, true);
    else Paused(m, p);
}

} // namespace personarm::ctr
