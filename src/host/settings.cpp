#include "host/settings.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace personarm::host {

namespace {
using Warnings = std::vector<std::string>*;
void Warn(Warnings w, const std::string& m) { if (w) w->push_back(m); }

const JsonValue* Section(const JsonValue* j, const char* k) {
    const JsonValue* v = j ? j->Find(k) : nullptr;
    return v && v->IsObject() ? v : nullptr;
}
bool Missing(const JsonValue* o, const char* k) { return !o || !o->Has(k); }

void GetEnum(const JsonValue* o, const std::string& sect, const char* k, std::initializer_list<const char*> ok,
             std::string& out, Warnings w) {
    if (Missing(o, k)) return;
    const JsonValue& v = *o->Find(k);
    if (v.IsString())
        for (const char* c : ok) if (v.AsString() == c) { out = c; return; }
    Warn(w, sect + "." + k + ": not one of the documented values, using \"" + out + "\"");
}
void GetInt(const JsonValue* o, const char* sect, const char* k, int lo, int hi, int& out, Warnings w) {
    if (Missing(o, k)) return;
    const JsonValue& v = *o->Find(k);
    const double d = v.AsNumber(-1e9);
    if (v.IsNumber() && d >= lo && d <= hi && d == double(int(d))) { out = int(d); return; }
    Warn(w, std::string(sect) + "." + k + ": expected an integer " + std::to_string(lo) + ".." + std::to_string(hi) +
                ", using " + std::to_string(out));
}
void GetBool(const JsonValue* o, const char* sect, const char* k, bool& out, Warnings w) {
    if (Missing(o, k)) return;
    if (o->Find(k)->IsBool()) out = o->Find(k)->AsBool();
    else Warn(w, std::string(sect) + "." + k + ": expected true/false, using " + (out ? "true" : "false"));
}
void GetString(const JsonValue* o, const std::string& sect, const char* k, std::string& out, Warnings w) {
    if (Missing(o, k)) return;
    if (o->Find(k)->IsString()) out = o->Find(k)->AsString();
    else Warn(w, sect + "." + k + ": expected a string, ignored");
}

const char* ActionOfBit(uint16_t bit) {
    for (const NamedBit& a : ActionNames()) if (a.bit == bit) return a.name;
    return "";
}
using BindMap = std::map<std::string, std::vector<std::string>>;
void DefaultBindings(const std::vector<NamedBit>& table, BindMap& dst) {
    for (const NamedBit& m : table) dst[ActionOfBit(m.bit)].push_back(m.name);
}
void ParseBindings(const JsonValue* sect, const char* name, BindMap& dst, Warnings w) {
    if (!sect) return;
    for (const auto& [action, list] : sect->Members()) {
        const std::string where = std::string("input.") + name + "." + action;
        if (!PadBitForName(ActionNames(), action)) { Warn(w, where + ": unknown action, kept untouched"); continue; }
        if (!list.IsArray()) { Warn(w, where + ": expected a list of names, using the default"); continue; }
        std::vector<std::string> names;
        for (const JsonValue& n : list.Items()) {
            if (n.IsString() && !n.AsString().empty()) names.push_back(n.AsString());
            else Warn(w, where + ": entry is not a non-empty string, skipped");
        }
        dst[action] = names;
    }
}

JsonValue Sub(const JsonValue& doc, const std::string& k) {
    const JsonValue* v = doc.Find(k);
    return v && v->IsObject() ? *v : JsonValue::MakeObject();
}
JsonValue StringList(const std::vector<std::string>& l) {
    JsonValue a = JsonValue::MakeArray();
    for (const std::string& s : l) a.Push(s);
    return a;
}
} // namespace

const std::vector<HostAction>& HostActions() {
    static const std::vector<HostAction> v = {
        {"save_state", "F5", "rightshoulder"},  {"load_state", "F8", "leftshoulder"}, {"prev_slot", "F6", "dpleft"},
        {"next_slot", "F7", "dpright"},         {"fast_forward", "Tab", "righttrigger"},
        {"encounter_rate", "F1", "y"},          {"battle_speed", "F2", "x"},         {"skip_fmv", "F3", "b"},
        {"text_speed", "F4", "a"},              {"toggle_fullscreen", "Alt+Return", ""}, {"quit", "Escape", ""}};
    return v;
}

const char* HotkeyAction(Hotkey h) {
    switch (h) {
        case Hotkey::EncounterRate: return "encounter_rate";
        case Hotkey::BattleSpeed: return "battle_speed";
        case Hotkey::SkipFmv: return "skip_fmv";
        default: return "text_speed";
    }
}
const char* HotkeyDefaultKey(Hotkey h) {
    switch (h) {
        case Hotkey::EncounterRate: return "F1";
        case Hotkey::BattleSpeed: return "F2";
        case Hotkey::SkipFmv: return "F3";
        default: return "F4";
    }
}

std::string CycleGameOption(GameSettings& g, Hotkey h) {
    auto next = [](const std::string& cur, std::initializer_list<const char*> order) {  // unset = first = the default
        std::vector<const char*> v(order);
        size_t i = 0;
        for (size_t k = 0; k < v.size(); ++k) if (cur == v[k]) i = k;
        return std::string(v[(i + 1) % v.size()]);
    };
    switch (h) {
        case Hotkey::EncounterRate: return g.encounter_rate = next(g.encounter_rate, {"normal", "reduced", "none"});
        case Hotkey::TextSpeed: return g.text_speed = next(g.text_speed, {"normal", "fast", "instant"});
        case Hotkey::BattleSpeed: g.battle_speed = g.battle_speed >= 3 ? 1 : std::max(g.battle_speed, 1) + 1; return std::to_string(g.battle_speed);
        default: g.skip_fmv = !g.skip_fmv.value_or(false); return *g.skip_fmv ? "on" : "off";
    }
}

Settings DefaultSettings() {
    Settings s;
    for (const HostAction& a : HostActions()) s.hotkeys[a.name] = a.key, s.pad_hotkeys[a.name] = a.pad;
    s.pad_hotkeys["fast_forward_alone"] = "rightstick";
    DefaultBindings(KeyboardMap(), s.keyboard);
    DefaultBindings(GamepadMap(), s.gamepad);
    return s;
}

Settings ParseSettings(const std::string& text, std::vector<std::string>* w) {
    Settings s = DefaultSettings();
    std::string err;
    std::optional<JsonValue> doc = JsonValue::Parse(text, &err);
    if (!doc || !doc->IsObject()) {
        Warn(w, doc ? "settings: top level is not an object, using defaults" : "settings: " + err + ", using defaults");
        return s;
    }
    s.raw = *doc;
    if (const JsonValue* v = doc->Find("version")) {
        if (v->IsNumber() && v->AsNumber() >= 1) s.version = int(v->AsNumber());
        else Warn(w, "version: expected a positive integer, assuming 1");
        if (s.version > kSettingsVersion)
            Warn(w, "version " + std::to_string(s.version) + " is newer than this host (" +
                        std::to_string(kSettingsVersion) + "): unknown keys are kept, known ones read as-is");
    }
    const JsonValue* video = Section(&*doc, "video");
    GetEnum(video, "video", "window_mode", {"windowed", "fullscreen", "borderless"}, s.video.window_mode, w);
    GetInt(video, "video", "window_scale", 1, 8, s.video.window_scale, w);
    GetBool(video, "video", "integer_scaling", s.video.integer_scaling, w);
    GetBool(video, "video", "show_status_icons", s.video.show_status_icons, w);
    GetEnum(video, "video", "aspect", {"4:3", "stretch"}, s.video.aspect, w);
    GetBool(video, "video", "vsync", s.video.vsync, w);
    GetEnum(video, "video", "renderer", {"software", "gpu"}, s.video.renderer, w);
    if (const JsonValue* rs = video ? video->Find("resolution_scale") : nullptr; rs && rs->IsString() && rs->AsString() == "auto")
        s.video.resolution_scale = 0;
    else GetInt(video, "video", "resolution_scale", 1, 9, s.video.resolution_scale, w);
    if (const JsonValue* ft = video ? video->Find("fps_target") : nullptr; ft && ft->IsString() && ft->AsString() == "display")
        s.video.fps_target = kFpsDisplay;
    else GetInt(video, "video", "fps_target", 30, 120, s.video.fps_target, w);
    GetInt(video, "video", "fast_forward_max", 2, 16, s.video.fast_forward_max, w);
    GetString(video, "video", "widescreen", s.video.widescreen, w);
    GetEnum(video, "video", "widescreen_edges", {"off", "glow"}, s.video.widescreen_edges, w);
    GetEnum(video, "video", "fmv_fill", {"off", "zoom", "stretch"}, s.video.fmv_fill, w);
    GetEnum(video, "video", "fmv_quality", {"original", "enhanced"}, s.video.fmv_quality, w);
    GetBool(video, "video", "pgxp", s.video.pgxp, w);
    GetBool(video, "video", "true_color", s.video.true_color, w);
    GetEnum(video, "video", "texture_filter", {"off", "smooth", "smooth_mip"}, s.video.texture_filter, w);
    if (int aw, ah; !ParseWidescreen(s.video.widescreen, aw, ah)) {
        Warn(w, "video.widescreen: expected off or W:H at least 4:3 (16:9, 21:9), using off");
        s.video.widescreen = "off";
    }
    if (s.video.fps_target != 30 && s.video.fps_target != 60 && s.video.fps_target != 90 && s.video.fps_target != 120 &&
        s.video.fps_target != kFpsDisplay) {
        Warn(w, "video.fps_target: expected 30, 60, 90, 120 or \"display\", using 60");
        s.video.fps_target = 60;
    }
    const JsonValue* audio = Section(&*doc, "audio");
    GetInt(audio, "audio", "master_volume", 0, 100, s.audio.master_volume, w);
    GetBool(audio, "audio", "mute", s.audio.mute, w);
    const JsonValue* general = Section(&*doc, "general");
    GetBool(general, "general", "pause_on_focus_loss", s.pause_on_focus_loss, w);
    GetString(general, "general", "language", s.language, w);
    GetString(general, "general", "save_dir", s.save_dir, w);
    GetBool(general, "general", "autosave", s.autosave, w);
    GetEnum(general, "general", "achievements", {"on", "quiet", "off"}, s.achievements, w);
    if (s.language.empty()) s.language = "ja";
    const JsonValue* input = Section(&*doc, "input");
    ParseBindings(Section(input, "keyboard"), "keyboard", s.keyboard, w);
    ParseBindings(Section(input, "gamepad"), "gamepad", s.gamepad, w);
    GetEnum(input, "input", "glyphs", {"auto", "playstation", "xbox", "nintendo", "off"}, s.glyphs, w);
    GetInt(input, "input", "vibration", 0, 100, s.vibration, w);
    if (const JsonValue* hk = Section(input, "hotkeys")) {
        for (const auto& [action, key] : hk->Members()) {
            std::string k; unsigned m;
            if (!s.hotkeys.count(action)) Warn(w, "input.hotkeys." + action + ": unknown action, kept untouched");
            else if (key.IsString() && ParseKeyChord(key.AsString(), k, m)) s.hotkeys[action] = key.AsString();
            else Warn(w, "input.hotkeys." + action + ": expected a key name, using " + s.hotkeys[action]);
        }
    }
    if (const JsonValue* padsec = Section(input, "gamepad_hotkeys")) {
        for (const auto& [action, v] : padsec->Members()) {
            const std::string where = "input.gamepad_hotkeys." + action;
            const bool known = action == "modifier" || s.pad_hotkeys.count(action);
            if (!known) Warn(w, where + ": unknown action, kept untouched");
            else if (v.IsString() && (PadButtonId(v.AsString()) >= 0 || (v.AsString().empty() && action != "modifier"))) {
                (action == "modifier" ? s.pad_modifier : s.pad_hotkeys[action]) = v.AsString();
            } else Warn(w, where + ": expected a gamepad button name (a, b, x, y, back, guide, touchpad, leftshoulder...), using the default");
        }
    }
    if (const JsonValue* game = Section(&*doc, "game")) {
        for (const auto& [serial, g] : game->Members()) {
            const std::string where = "game." + serial;
            if (!g.IsObject()) { Warn(w, where + ": expected an object, ignored"); continue; }
            GameSettings& gs = s.games[serial];
            GetString(&g, where, "memcard1", gs.memcard[0], w);
            GetString(&g, where, "memcard2", gs.memcard[1], w);
            GetString(&g, where, "mods", gs.mods, w);
            GetEnum(&g, where, "text_speed", {"normal", "fast", "instant"}, gs.text_speed, w);
            GetEnum(&g, where, "encounter_rate", {"normal", "reduced", "none"}, gs.encounter_rate, w);
            GetInt(&g, where.c_str(), "battle_speed", 1, 3, gs.battle_speed, w);
            for (auto [key, out] : {std::pair<const char*, std::optional<bool>*>{"recomp", &gs.recomp}, {"skip_fmv", &gs.skip_fmv},
                                    {"fast_loading", &gs.fast_loading}}) {
                if (Missing(&g, key)) continue;
                if (g.Find(key)->IsBool()) *out = g.Find(key)->AsBool();
                else Warn(w, where + "." + key + ": expected true/false, ignored");
            }
        }
    }
    return s;
}

Settings LoadSettings(const std::string& path, std::vector<std::string>* w) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return DefaultSettings();
    std::ostringstream ss;
    ss << in.rdbuf();
    return ParseSettings(ss.str(), w);
}

std::string DumpSettings(const Settings& s) {
    JsonValue doc = s.raw.IsObject() ? s.raw : JsonValue::MakeObject();
    doc.Set("version", s.version);
    JsonValue v = Sub(doc, "video");
    v.Set("window_mode", s.video.window_mode);
    v.Set("window_scale", s.video.window_scale);
    v.Set("integer_scaling", s.video.integer_scaling);
    v.Set("show_status_icons", s.video.show_status_icons);
    v.Set("aspect", s.video.aspect);
    v.Set("vsync", s.video.vsync);
    if (s.video.fps_target == kFpsDisplay) v.Set("fps_target", "display");
    else v.Set("fps_target", s.video.fps_target);
    v.Set("renderer", s.video.renderer);
    if (s.video.resolution_scale) v.Set("resolution_scale", s.video.resolution_scale);
    else v.Set("resolution_scale", "auto");
    v.Set("fast_forward_max", s.video.fast_forward_max);
    v.Set("widescreen", s.video.widescreen);
    v.Set("widescreen_edges", s.video.widescreen_edges);
    v.Set("fmv_fill", s.video.fmv_fill);
    v.Set("fmv_quality", s.video.fmv_quality);
    v.Set("pgxp", s.video.pgxp);
    v.Set("texture_filter", s.video.texture_filter);
    v.Set("true_color", s.video.true_color);
    doc.Set("video", v);
    JsonValue a = Sub(doc, "audio");
    a.Set("master_volume", s.audio.master_volume);
    a.Set("mute", s.audio.mute);
    doc.Set("audio", a);
    JsonValue g = Sub(doc, "general");
    g.Set("pause_on_focus_loss", s.pause_on_focus_loss);
    g.Set("language", s.language);
    g.Set("save_dir", s.save_dir);
    g.Set("achievements", s.achievements);
    g.Set("autosave", s.autosave);
    doc.Set("general", g);
    JsonValue in = Sub(doc, "input");
    JsonValue kb = Sub(in, "keyboard"), gp = Sub(in, "gamepad");
    for (const auto& [act, l] : s.keyboard) kb.Set(act, StringList(l));
    for (const auto& [act, l] : s.gamepad) gp.Set(act, StringList(l));
    in.Set("keyboard", kb);
    in.Set("gamepad", gp);
    JsonValue hk = Sub(in, "hotkeys");
    for (const auto& [act, key] : s.hotkeys) hk.Set(act, key);
    in.Set("hotkeys", hk);
    JsonValue padsec = Sub(in, "gamepad_hotkeys");
    padsec.Set("modifier", s.pad_modifier);
    for (const auto& [act, b] : s.pad_hotkeys) padsec.Set(act, b);
    in.Set("gamepad_hotkeys", padsec);
    in.Set("glyphs", s.glyphs);
    in.Set("vibration", s.vibration);
    doc.Set("input", in);
    JsonValue games = Sub(doc, "game");
    for (const auto& [serial, gs] : s.games) {
        if (serial.empty() || (gs.Empty() && !games.Has(serial))) continue;
        JsonValue o = Sub(games, serial);
        if (!gs.memcard[0].empty()) o.Set("memcard1", gs.memcard[0]);
        if (!gs.memcard[1].empty()) o.Set("memcard2", gs.memcard[1]);
        if (!gs.mods.empty()) o.Set("mods", gs.mods);
        if (!gs.text_speed.empty()) o.Set("text_speed", gs.text_speed);
        if (!gs.encounter_rate.empty()) o.Set("encounter_rate", gs.encounter_rate);
        if (gs.recomp) o.Set("recomp", *gs.recomp);
        if (gs.skip_fmv) o.Set("skip_fmv", *gs.skip_fmv);
        if (gs.fast_loading) o.Set("fast_loading", *gs.fast_loading);
        if (gs.battle_speed) o.Set("battle_speed", gs.battle_speed);
        games.Set(serial, o);
    }
    doc.Set("game", games);
    return doc.Dump(2) + "\n";
}

bool SaveSettings(const std::string& path, const Settings& s, std::string* err) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path p(path), tmp(path + ".tmp");
    if (p.has_parent_path()) fs::create_directories(p.parent_path(), ec);
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out << DumpSettings(s);
        out.flush();
        if (!out) { if (err) *err = "cannot write " + tmp.string(); out.close(); fs::remove(tmp, ec); return false; }
    }
    fs::rename(tmp, p, ec);  // replaces an existing file (MoveFileEx / rename(2))
    if (ec) { if (err) *err = "cannot replace " + path + ": " + ec.message(); fs::remove(tmp, ec); return false; }
    return true;
}

Settings ApplyCli(Settings s, const HostOptions& o, const std::string& serial) {
    if (!o.window_mode.empty()) s.video.window_mode = o.window_mode;
    if (o.window_scale > 0) s.video.window_scale = o.window_scale;
    if (o.interp_given) s.video.fps_target = o.interp_hz ? o.interp_hz : 60;
    if (o.resolution_scale_given) s.video.resolution_scale = int(o.resolution_scale);
    if (!o.renderer.empty()) s.video.renderer = o.renderer;
    if (!o.widescreen.empty()) s.video.widescreen = o.widescreen;
    if (!o.widescreen_edges.empty()) s.video.widescreen_edges = o.widescreen_edges;
    if (!o.fmv_fill.empty()) s.video.fmv_fill = o.fmv_fill;
    if (!o.fmv_quality.empty()) s.video.fmv_quality = o.fmv_quality;
    if (!o.glyphs.empty()) s.glyphs = o.glyphs;
    if (o.pgxp) s.video.pgxp = true;
    if (o.true_color) s.video.true_color = true;
    if (!o.texture_filter.empty()) s.video.texture_filter = o.texture_filter;
    if (o.volume >= 0) s.audio.master_volume = o.volume;
    if (o.mute) s.audio.mute = true;
    GameSettings g = GameFor(s, serial);
    for (int i = 0; i < 2; ++i) if (!o.memcard[i].empty()) g.memcard[i] = o.memcard[i];
    if (!o.text_speed.empty()) g.text_speed = o.text_speed;
    if (!o.encounters.empty()) g.encounter_rate = o.encounters;
    if (!o.mods.empty()) g.mods = o.mods;
    if (o.recomp) g.recomp = true;
    if (o.no_recomp) g.recomp = false;
    if (o.skip_fmv) g.skip_fmv = true;
    if (o.fast_loading) g.fast_loading = true;
    if (o.battle_speed) g.battle_speed = o.battle_speed;
    if (!g.Empty()) s.games[serial] = g;
    return s;
}

GameSettings GameFor(const Settings& s, const std::string& serial) {
    auto it = s.games.find(serial);
    return it == s.games.end() ? GameSettings{} : it->second;
}

std::string MemcardFor(const Settings& s, const GameSettings& g, const std::string& image, int slot) {
    if (!g.memcard[slot].empty()) return g.memcard[slot];
    if (slot != 0 || image.empty() || s.save_dir.empty()) return "";
    std::string name = image;
    std::replace(name.begin(), name.end(), '#', '-');
    return (std::filesystem::path(s.save_dir) / (name + "-" + std::to_string(slot + 1) + ".mcd")).string();
}

std::string AdoptLegacyMemcard(const Settings& s, const GameSettings& g, const std::string& image, int slot) {
    namespace fs = std::filesystem;
    const std::string card = g.memcard[slot].empty() ? MemcardFor(s, g, image, slot) : "";
    const size_t hash = image.find('#');
    if (card.empty() || hash == std::string::npos) return "";
    const fs::path legacy = fs::path(s.save_dir) / (image.substr(0, hash) + "-" + std::to_string(slot + 1) + ".mcd");
    std::error_code ec;
    if (fs::exists(card, ec) || !fs::is_regular_file(legacy, ec)) return "";
    // Copy to a temporary name, then rename: a copy cut short never looks like the image's card.
    const fs::path tmp = card + ".tmp";
    fs::copy_file(legacy, tmp, fs::copy_options::overwrite_existing, ec);
    if (!ec) fs::rename(tmp, card, ec);
    if (ec) { fs::remove(tmp, ec); return ""; }
    return legacy.string();
}

std::vector<Binding> FlattenBindings(const BindMap& m) {
    std::vector<Binding> out;
    for (const auto& [action, names] : m)
        if (uint16_t bit = PadBitForName(ActionNames(), action))
            for (const std::string& n : names) out.push_back({n, bit});
    return out;
}

} // namespace personarm::host
