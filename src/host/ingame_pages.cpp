#include "host/ingame_pages.h"

#include <algorithm>

#include "host/host_logic.h"

namespace personarm::host {

namespace {

// The pad inputs in the order the controls pages list them (settings.json's input.keyboard / input.gamepad actions).
const std::pair<const char*, const char*> kActions[] = {
    {"up", "Up"}, {"down", "Down"}, {"left", "Left"}, {"right", "Right"}, {"cross", "Cross"}, {"circle", "Circle"},
    {"square", "Square"}, {"triangle", "Triangle"}, {"start", "Start"}, {"select", "Select"}, {"l1", "L1"},
    {"r1", "R1"}, {"l2", "L2"}, {"r2", "R2"},
};

int IndexOf(const std::vector<std::string>& v, const std::string& x) {
    const auto it = std::find(v.begin(), v.end(), x);
    return it == v.end() ? 0 : int(it - v.begin());
}

/// A choice over string values shown as their labels; true (and *value set) when the player changed it.
bool Pick(ui::Menu& m, const std::string& label, std::string* value, std::vector<std::string> values,
          std::vector<std::string> labels, const std::string& note = "") {
    if (std::find(values.begin(), values.end(), *value) == values.end()) values.push_back(*value), labels.push_back(ui::Upper(*value));
    int i = IndexOf(values, *value);
    if (!m.Choice(label, &i, labels, note)) return false;
    *value = values[size_t(i)];
    return true;
}

std::string Joined(const std::vector<std::string>& names, bool pad) {
    std::string out;
    for (const std::string& n : names) {
        std::string shown = ui::Upper(n);
        if (pad) {  // settings.json's SDL names ("dpup", "lefttrigger") as the menu shows buttons
            const int id = PadButtonId(n);
            const std::string l = ui::ButtonLabel(id == 30 ? ui::Input::kTriggerBase + 4 : id == 31 ? ui::Input::kTriggerBase + 5 : id);
            if (!l.empty()) shown = l;
        }
        out += (out.empty() ? "" : " / ") + shown;
    }
    return out;
}

void Paused(ui::Menu& m, P2Menu& p) {
    m.Header("Paused", p.title, p.how);
    if (m.Button("Resume")) p.action = "resume";
    if (m.Button("Reset")) p.action = "reset";
    if (m.Button("Fullscreen", p.fullscreen ? "ON" : "OFF")) p.action = "fullscreen";
    m.Section("Save states");
    std::vector<std::string> slots;
    for (int i = 0; i < 10; ++i) slots.push_back("SLOT " + std::to_string(i));
    const int64_t age = p.slot_age ? p.slot_age(p.slot) : -1;
    m.Choice("Slot", &p.slot, slots, age < 0 ? "Empty" : "Saved " + AgoText(age));
    if (m.Button("Save state")) p.action = "save_state";
    if (m.Button("Load state")) p.action = "load_state";
    if (const int64_t a = p.autosave_age ? p.autosave_age() : -1; a >= 0 && m.Button("Load autosave", AgoText(a))) p.action = "load_autosave";
    m.Section("Game");
    if (m.Button("Settings")) m.Push("settings");
    if (p.from_launcher && m.Button("Back to the launcher")) p.action = "launcher";
    if (m.Button("Quit")) p.action = "quit";
}

void SettingsPage(ui::Menu& m, P2Menu& p) {
    m.Header("Settings", p.title);
    static const std::pair<const char*, const char*> kPages[] = {
        {"video", "Video"}, {"gameplay", "Gameplay"}, {"sound", "Sound"}, {"controls", "Controls"},
        {"controller", "Controller"}, {"interface", "Interface"}};
    for (const auto& [id, label] : kPages) {
        if (!std::string(id).compare("gameplay") && p.serial.empty()) continue;  // a disc the options do not know
        if (m.Button(label)) m.Push(id);
    }
}

void Video(ui::Menu& m, P2Menu& p) {
    VideoSettings& v = p.edit.video;
    const VideoSettings& was = p.started.video;
    m.Header("Video", "Settings");
    auto later = [](bool differs) { return differs ? std::string("Applies after restart") : std::string(); };
    m.Section("Picture");
    if (Pick(m, "Renderer", &v.renderer, {"software", "gpu"}, {"SOFTWARE", "GPU"}, later(v.renderer != was.renderer))) {
        p.changed.push_back("video.renderer");
        if (v.renderer == "software") v.resolution_scale = std::clamp(v.resolution_scale, 1, 4);
    }
    {
        std::vector<std::string> labels;
        const int lo = v.renderer == "gpu" ? 0 : 1, hi = v.renderer == "gpu" ? 9 : 4;
        for (int i = lo; i <= hi; ++i) labels.push_back(i ? std::to_string(i) + "X" : "AUTO");
        int i = std::clamp(v.resolution_scale, lo, hi) - lo;
        if (m.Choice("Internal resolution", &i, labels, later(v.resolution_scale != was.resolution_scale)))
            v.resolution_scale = i + lo, p.changed.push_back("video.resolution_scale");
    }
    {
        static const int kRates[] = {30, 60, 90, 120, kFpsDisplay};
        std::vector<std::string> labels = {"30", "60", "90", "120", "DISPLAY"};
        int i = 1;
        for (int k = 0; k < 5; ++k) if (kRates[k] == v.fps_target) i = k;
        if (m.Choice("Frame rate", &i, labels, later(v.fps_target != was.fps_target)))
            v.fps_target = kRates[i], p.changed.push_back("video.fps_target");
    }
    if (m.Toggle("VSync", &v.vsync, later(v.vsync != was.vsync))) p.changed.push_back("video.vsync");
    if (Pick(m, "Widescreen", &v.widescreen, {"off", "16:9", "21:9"}, {"OFF", "16:9", "21:9"}, later(v.widescreen != was.widescreen)))
        p.changed.push_back("video.widescreen");
    if (Pick(m, "Room edges", &v.widescreen_edges, {"off", "glow"}, {"OFF", "GLOW"}, later(v.widescreen_edges != was.widescreen_edges)))
        p.changed.push_back("video.widescreen_edges");
    m.Section("Movies");
    if (Pick(m, "Movies fill", &v.fmv_fill, {"off", "zoom", "stretch"}, {"OFF", "ZOOM", "STRETCH"}, later(v.fmv_fill != was.fmv_fill)))
        p.changed.push_back("video.fmv_fill");
    if (Pick(m, "Movie quality", &v.fmv_quality, {"original", "enhanced"}, {"ORIGINAL", "ENHANCED"}, later(v.fmv_quality != was.fmv_quality)))
        p.changed.push_back("video.fmv_quality");
    m.Section("Window");
    if (Pick(m, "Window mode", &v.window_mode, {"windowed", "fullscreen", "borderless"}, {"WINDOWED", "FULLSCREEN", "BORDERLESS"}))
        p.changed.push_back("video.window_mode");  // live
}

void Gameplay(ui::Menu& m, P2Menu& p) {
    GameSettings& g = p.edit.games[p.serial];
    m.Header("Gameplay", "Settings", "Changes apply now, saved for this disc");
    std::string text = g.text_speed.empty() ? "normal" : g.text_speed, enc = g.encounter_rate.empty() ? "normal" : g.encounter_rate;
    if (Pick(m, "Text speed", &text, {"normal", "fast", "instant"}, {"NORMAL", "FAST", "INSTANT"}))
        g.text_speed = text, p.changed.push_back("game.text_speed");
    if (Pick(m, "Encounters", &enc, {"normal", "reduced", "none"}, {"NORMAL", "REDUCED", "NONE"}))
        g.encounter_rate = enc, p.changed.push_back("game.encounter_rate");
    int speed = std::clamp(g.battle_speed, 1, 3) - 1;
    if (m.Choice("Battle speed", &speed, {"X1", "X2", "X3"})) g.battle_speed = speed + 1, p.changed.push_back("game.battle_speed");
    bool skip = g.skip_fmv.value_or(false), fast = g.fast_loading.value_or(false);
    if (m.Toggle("Skip movies", &skip)) g.skip_fmv = skip, p.changed.push_back("game.skip_fmv");
    if (m.Toggle("Fast loading", &fast)) g.fast_loading = fast, p.changed.push_back("game.fast_loading");
}

void Sound(ui::Menu& m, P2Menu& p) {
    m.Header("Sound", "Settings");
    if (m.Slider("Volume", &p.edit.audio.master_volume, 0, 100, 5, "%")) p.changed.push_back("audio.master_volume");
    if (m.Toggle("Mute", &p.edit.audio.mute)) p.changed.push_back("audio.mute");
}

void Bindings(ui::Menu& m, P2Menu& p, bool pad) {
    auto& map = pad ? p.edit.gamepad : p.edit.keyboard;
    m.Header(pad ? "Controller" : "Controls", "Settings", pad ? "Choose an input, then press a button" : "Choose an input, then press a key");
    if (pad && m.Slider("Vibration", &p.edit.vibration, 0, 100, 25, "%")) p.changed.push_back("input.vibration");
    for (const auto& [action, label] : kActions) {
        int code = 0;
        if (m.Bind(label, Joined(map[action], pad), pad, &code)) {
            const std::string name = pad ? (p.pad_name ? p.pad_name(code) : "") : (p.key_name ? p.key_name(code) : "");
            if (!name.empty()) map[action] = {name}, p.changed.push_back(pad ? "input.gamepad" : "input.keyboard");
        }
    }
    m.Section("");
    if (m.Button(pad ? "Default controller" : "Default controls")) {
        map = pad ? DefaultSettings().gamepad : DefaultSettings().keyboard;
        p.changed.push_back(pad ? "input.gamepad" : "input.keyboard");
    }
}

void Interface(ui::Menu& m, P2Menu& p) {
    m.Header("Interface", "Settings");
    if (m.Toggle("Status icons", &p.edit.video.show_status_icons)) p.changed.push_back("video.show_status_icons");
    if (m.Toggle("Pause when in the background", &p.edit.pause_on_focus_loss)) p.changed.push_back("pause_on_focus_loss");
    if (Pick(m, "Achievements", &p.edit.achievements, {"on", "quiet", "off"}, {"ON", "NO POP-UP", "OFF"},
             p.edit.achievements == "off" ? "Nothing is tracked" : p.edit.achievements == "quiet" ? "Tracked without the pop-up" : ""))
        p.changed.push_back("general.achievements");
    if (m.Toggle("Autosave", &p.edit.autosave, "On a new map, every 5 minutes and on quit")) p.changed.push_back("general.autosave");
}

} // namespace

void BuildP2Menu(ui::Menu& m, P2Menu& p) {
    p.action.clear(), p.changed.clear();
    const std::string page = m.Page();
    if (page == "settings") SettingsPage(m, p);
    else if (page == "video") Video(m, p);
    else if (page == "gameplay") Gameplay(m, p);
    else if (page == "sound") Sound(m, p);
    else if (page == "controls") Bindings(m, p, false);
    else if (page == "controller") Bindings(m, p, true);
    else if (page == "interface") Interface(m, p);
    else Paused(m, p);
}

void CopySetting(const Settings& from, Settings& to, const std::string& serial, const std::string& key) {
    const VideoSettings& v = from.video;
    VideoSettings& t = to.video;
    if (key == "video.renderer") t.renderer = v.renderer, t.resolution_scale = v.resolution_scale;
    else if (key == "video.resolution_scale") t.resolution_scale = v.resolution_scale;
    else if (key == "video.fps_target") t.fps_target = v.fps_target;
    else if (key == "video.vsync") t.vsync = v.vsync;
    else if (key == "video.widescreen") t.widescreen = v.widescreen;
    else if (key == "video.widescreen_edges") t.widescreen_edges = v.widescreen_edges;
    else if (key == "video.fmv_fill") t.fmv_fill = v.fmv_fill;
    else if (key == "video.fmv_quality") t.fmv_quality = v.fmv_quality;
    else if (key == "video.window_mode") t.window_mode = v.window_mode;
    else if (key == "video.show_status_icons") t.show_status_icons = v.show_status_icons;
    else if (key == "audio.master_volume") to.audio.master_volume = from.audio.master_volume;
    else if (key == "input.vibration") to.vibration = from.vibration;
    else if (key == "audio.mute") to.audio.mute = from.audio.mute;
    else if (key == "pause_on_focus_loss") to.pause_on_focus_loss = from.pause_on_focus_loss;
    else if (key == "general.achievements") to.achievements = from.achievements;
    else if (key == "general.autosave") to.autosave = from.autosave;
    else if (key == "input.keyboard") to.keyboard = from.keyboard;
    else if (key == "input.gamepad") to.gamepad = from.gamepad;
    else if (key.rfind("game.", 0) == 0 && !serial.empty()) {
        const auto it = from.games.find(serial);
        if (it == from.games.end()) return;
        const GameSettings& g = it->second;
        GameSettings& d = to.games[serial];
        if (key == "game.text_speed") d.text_speed = g.text_speed;
        else if (key == "game.encounter_rate") d.encounter_rate = g.encounter_rate;
        else if (key == "game.battle_speed") d.battle_speed = g.battle_speed;
        else if (key == "game.skip_fmv") d.skip_fmv = g.skip_fmv;
        else if (key == "game.fast_loading") d.fast_loading = g.fast_loading;
    }
}

} // namespace personarm::host
