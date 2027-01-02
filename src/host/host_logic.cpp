#include "host/host_logic.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <utility>

namespace personarm::host {

namespace {
// psx-spx "Controllers" digital pad bits.
constexpr uint16_t kSelect = 1u << 0, kStart = 1u << 3, kUp = 1u << 4, kRight = 1u << 5, kDown = 1u << 6,
                   kLeft = 1u << 7, kL2 = 1u << 8, kR2 = 1u << 9, kL1 = 1u << 10, kR1 = 1u << 11,
                   kTriangle = 1u << 12, kCircle = 1u << 13, kCross = 1u << 14, kSquare = 1u << 15;
} // namespace

Rect LetterboxAspect(int win_w, int win_h, int aw, int ah) {
    if (win_w <= 0 || win_h <= 0 || aw <= 0 || ah <= 0) return {};
    Rect r;
    if (win_w * ah >= win_h * aw) { r.h = win_h; r.w = win_h * aw / ah; }  // wider than aw:ah: pillarbox
    else { r.w = win_w; r.h = win_w * ah / aw; }                          // taller: letterbox
    r.x = (win_w - r.w) / 2;
    r.y = (win_h - r.h) / 2;
    return r;
}

Rect Letterbox4x3(int win_w, int win_h) { return LetterboxAspect(win_w, win_h, 4, 3); }

Rect PresentRect(int win_w, int win_h, bool stretch, bool integer, int tex_h, int aw, int ah) {
    if (win_w <= 0 || win_h <= 0) return {};
    if (stretch) return {0, 0, win_w, win_h};
    if (integer && tex_h > 0) {
        const int bw = tex_h * aw / ah, k = std::min(win_w / bw, win_h / tex_h);
        if (k >= 1) return {(win_w - bw * k) / 2, (win_h - tex_h * k) / 2, bw * k, tex_h * k};
    }
    return LetterboxAspect(win_w, win_h, aw, ah);
}

Rect FmvSourceRect(const std::string& fill, int tex_w, int tex_h, int aw, int ah, int top, int bottom) {
    if (fill != "zoom" || aw <= 0 || ah <= 0) return {0, 0, tex_w, tex_h};
    const int h = std::min(tex_h, (tex_h * 4 * ah + 3 * aw / 2) / (3 * aw));  // 4:3 rows that fill aw:ah, rounded
    int y = (tex_h - h) / 2;
    if (bottom > top && bottom - top <= h) y = std::clamp(y, std::max(0, bottom - h), std::min(top, tex_h - h));
    return {0, y, tex_w, h};
}

void ContentRows(const std::vector<uint32_t>& rgba, int w, int h, int& top, int& bottom) {
    top = bottom = 0;
    if (w <= 0 || h <= 0 || rgba.size() < size_t(w) * h) return;
    auto lit = [&](int row) {
        for (int x = 0; x < w; ++x) {
            const uint32_t p = rgba[size_t(row) * w + x];
            if ((p & 0xFF) > 24 || (p >> 8 & 0xFF) > 24 || (p >> 16 & 0xFF) > 24) return true;
        }
        return false;
    };
    int t = 0, b = h;
    while (t < h && !lit(t)) ++t;
    if (t == h) return;
    while (!lit(b - 1)) --b;
    top = t, bottom = b;
}

std::string GlyphLayout(const std::string& setting, const std::string& pad_type) {
    if (setting == "playstation" || setting == "xbox" || setting == "nintendo") return setting;
    if (setting != "auto") return "";
    auto starts = [&](const char* p) { return pad_type.rfind(p, 0) == 0; };
    if (starts("xbox")) return "xbox";
    if (pad_type == "ps3" || pad_type == "ps4" || pad_type == "ps5") return "playstation";
    if (starts("switch") || starts("joycon")) return "nintendo";
    return "";
}

std::string GlyphFile(const std::string& layout, const std::string& button) {
    static const char* const kButtons[] = {"a", "b", "x", "y", "leftshoulder", "rightshoulder", "lefttrigger", "righttrigger", "start", "back"};
    static const char* const kPs[] = {"playstation_button_color_cross", "playstation_button_color_circle", "playstation_button_color_square",
                                      "playstation_button_color_triangle", "playstation_trigger_l1", "playstation_trigger_r1",
                                      "playstation_trigger_l2", "playstation_trigger_r2", "playstation5_button_options", "playstation5_button_create"};
    static const char* const kXbox[] = {"xbox_button_color_a", "xbox_button_color_b", "xbox_button_color_x", "xbox_button_color_y", "xbox_lb",
                                        "xbox_rb", "xbox_lt", "xbox_rt", "xbox_button_menu", "xbox_button_view"};
    static const char* const kSwitch[] = {"switch_button_b", "switch_button_a", "switch_button_y", "switch_button_x", "switch_button_l",
                                          "switch_button_r", "switch_button_zl", "switch_button_zr", "switch_button_plus", "switch_button_minus"};
    const char* const* t = layout == "playstation" ? kPs : layout == "xbox" ? kXbox : layout == "nintendo" ? kSwitch : nullptr;
    for (size_t i = 0; t && i < std::size(kButtons); ++i)
        if (button == kButtons[i]) return t[i];
    return "";
}

void GlyphCover(float x, float y, float w, float h, float bx0, float by0, float bx1, float by1, float out[4]) {
    const float s = std::max(w / std::max(bx1 - bx0, 0.01f), h / std::max(by1 - by0, 0.01f));
    out[0] = x + w / 2 - s * (bx0 + bx1) / 2, out[1] = y + h / 2 - s * (by0 + by1) / 2, out[2] = out[3] = s;
}

std::string PadButtonFor(const std::map<std::string, std::vector<std::string>>& gamepad, const std::string& action) {
    const auto it = gamepad.find(action);
    return it == gamepad.end() || it->second.empty() ? "" : it->second.front();
}

bool ParseWidescreen(const std::string& s, int& aw, int& ah) {
    if (s == "off") { aw = 4, ah = 3; return true; }
    int w = 0, h = 0;
    char tail = 0;
    if (std::sscanf(s.c_str(), "%d:%d%c", &w, &h, &tail) != 2 || w < 1 || h < 1 || w > 64 || h > 64 || w * 3 < h * 4)
        return false;
    aw = w, ah = h;
    return true;
}

int AutoScale(int h, int aw, int ah) {
    return std::clamp(std::max((h + 239) / 240, (h * aw / ah + 319) / 320), 1, 9);
}

void DisplayToRgba(const std::vector<uint16_t>& vram, uint32_t x, uint32_t y, uint32_t w, uint32_t h,
                   bool is_24bit, std::vector<uint32_t>& out, uint32_t scale) {
    const uint32_t s = is_24bit ? 1 : scale, W = 1024 * s, H = 512 * s;
    x *= s, y *= s, w *= s, h *= s;
    out.assign(size_t(w) * h, 0xFF000000u);
    if (vram.size() < size_t(W) * H) return;
    for (uint32_t row = 0; row < h; ++row) {
        const uint16_t* line = vram.data() + size_t((y + row) % H) * W;
        uint32_t* dst = out.data() + size_t(row) * w;
        if (!is_24bit) {
            for (uint32_t col = 0; col < w; ++col) {
                const uint16_t p = line[x + col < W ? x + col : (x + col) % W];
                const uint32_t r = (p & 0x1F) << 3, g = ((p >> 5) & 0x1F) << 3, b = ((p >> 10) & 0x1F) << 3;
                dst[col] = 0xFF000000u | b << 16 | g << 8 | r;
            }
        } else {
            auto byte_at = [&](uint32_t i) {
                const uint16_t p = line[(x + i / 2) & 1023];
                return uint32_t(i & 1 ? p >> 8 : p & 0xFF);
            };
            for (uint32_t col = 0; col < w; ++col)
                dst[col] = 0xFF000000u | byte_at(3 * col) | byte_at(3 * col + 1) << 8 | byte_at(3 * col + 2) << 16;
        }
    }
}

const std::vector<NamedBit>& KeyboardMap() {
    static const std::vector<NamedBit> map = {
        {"Up", kUp}, {"Down", kDown}, {"Left", kLeft}, {"Right", kRight},
        {"X", kCross}, {"Z", kCircle}, {"S", kSquare}, {"A", kTriangle},
        {"Return", kStart}, {"Backspace", kSelect}, {"Right Shift", kSelect},
        {"Q", kL1}, {"W", kR1}, {"1", kL2}, {"2", kR2},
    };
    return map;
}

uint16_t StickToDpad(int x, int y) {
    constexpr int kDead = 16384;
    return uint16_t((x < -kDead ? kLeft : 0) | (x > kDead ? kRight : 0) | (y < -kDead ? kUp : 0) | (y > kDead ? kDown : 0));
}

const std::vector<NamedBit>& GamepadMap() {
    // SDL3 names face buttons by position: a/b/x/y = south/east/west/north = Cross/Circle/Square/Triangle.
    static const std::vector<NamedBit> map = {
        {"dpup", kUp}, {"dpdown", kDown}, {"dpleft", kLeft}, {"dpright", kRight},
        {"a", kCross}, {"b", kCircle}, {"x", kSquare}, {"y", kTriangle},
        {"start", kStart}, {"back", kSelect},
        {"leftshoulder", kL1}, {"rightshoulder", kR1}, {"lefttrigger", kL2}, {"righttrigger", kR2},
    };
    return map;
}

const std::vector<NamedBit>& ActionNames() {
    static const std::vector<NamedBit> map = {
        {"up", kUp}, {"down", kDown}, {"left", kLeft}, {"right", kRight},
        {"cross", kCross}, {"circle", kCircle}, {"square", kSquare}, {"triangle", kTriangle},
        {"start", kStart}, {"select", kSelect},
        {"l1", kL1}, {"r1", kR1}, {"l2", kL2}, {"r2", kR2},
    };
    return map;
}

uint16_t PadBitForName(const std::vector<NamedBit>& map, const std::string& name) {
    for (const NamedBit& m : map)
        if (name == m.name) return m.bit;
    return 0;
}

bool ParseHostArgs(int argc, const char* const* argv, HostOptions& o) {
    o = HostOptions{};
    for (int i = 1; i < argc; ++i) {
        const char* a = argv[i];
        const char* v = i + 1 < argc ? argv[i + 1] : nullptr;
        auto is = [&](const char* name) { return !std::strcmp(a, name); };
        if (is("--stats")) o.stats = true;
        else if (is("--unthrottled")) o.unthrottled = true;
        else if (is("--hidden")) o.hidden = true;
        else if (is("--recomp")) o.recomp = true;
        else if (is("--no-recomp")) o.no_recomp = true;
        else if (is("--mute")) o.mute = true;
        else if (is("--skip-fmv")) o.skip_fmv = true;
        else if (is("--fast-loading")) o.fast_loading = true;
        else if (is("--pgxp")) o.pgxp = true;
        else if (is("--true-color")) o.true_color = true;
        else if (is("--save-settings")) o.save_settings = true;
        else if (a[0] != '-') {
            if (!o.disc.empty()) return false;
            o.disc = a;
        } else {
            if (!v) return false;  // every other option takes a value
            ++i;
            if (is("--frames")) o.max_frames = std::strtoull(v, nullptr, 10);
            else if (is("--screenshot")) o.screenshot = v;
            else if (is("--input-script")) o.input_script = v;
            else if (is("--record-input")) o.record_input = v;
            else if (is("--load-state")) { o.load_slot = std::atoi(v); if (o.load_slot < 0 || o.load_slot > 9) return false; }
            else if (is("--interp")) o.interp_hz = std::strcmp(v, "display") ? std::atoi(v) : kFpsDisplay, o.interp_given = true;
            else if (is("--settings")) o.settings_path = v;
            else if (is("--window-mode")) {
                if (std::strcmp(v, "windowed") && std::strcmp(v, "fullscreen") && std::strcmp(v, "borderless")) return false;
                o.window_mode = v;
            }
            else if (is("--window-scale")) { o.window_scale = std::atoi(v); if (o.window_scale < 1 || o.window_scale > 8) return false; }
            else if (is("--volume")) { o.volume = std::atoi(v); if (o.volume < 0 || o.volume > 100) return false; }
            else if (is("--resolution-scale"))  // "auto" = 0: from the display height (gpu renderer)
                o.resolution_scale = std::strcmp(v, "auto") ? uint32_t(std::strtoul(v, nullptr, 10)) : 0, o.resolution_scale_given = true;
            else if (is("--renderer")) {
                if (std::strcmp(v, "software") && std::strcmp(v, "gpu")) return false;
                o.renderer = v;
            }
            else if (is("--widescreen")) {
                int aw = 0, ah = 0;
                if (!ParseWidescreen(v, aw, ah)) return false;
                o.widescreen = v;
            }
            else if (is("--widescreen-edges")) {
                if (std::strcmp(v, "off") && std::strcmp(v, "glow")) return false;
                o.widescreen_edges = v;
            }
            else if (is("--fmv-fill")) {
                if (std::strcmp(v, "off") && std::strcmp(v, "zoom") && std::strcmp(v, "stretch")) return false;
                o.fmv_fill = v;
            }
            else if (is("--fmv-quality")) {
                if (std::strcmp(v, "original") && std::strcmp(v, "enhanced")) return false;
                o.fmv_quality = v;
            }
            else if (is("--texture-filter")) {
                if (std::strcmp(v, "off") && std::strcmp(v, "smooth") && std::strcmp(v, "smooth_mip")) return false;
                o.texture_filter = v;
            }
            else if (is("--glyphs")) {
                if (GlyphLayout(v, "ps4").empty() && std::strcmp(v, "off")) return false;
                o.glyphs = v;
            }
            else if (is("--dump-dir")) o.dump_dir = v;
            else if (is("--texture-dump")) o.texture_dump = v;
            else if (is("--mods")) o.mods = v;
            else if (is("--text-speed")) {
                if (std::strcmp(v, "normal") && std::strcmp(v, "fast") && std::strcmp(v, "instant")) return false;
                o.text_speed = v;
            }
            else if (is("--battle-speed")) { o.battle_speed = std::atoi(v); if (o.battle_speed < 1 || o.battle_speed > 3) return false; }
            else if (is("--encounters")) {
                if (std::strcmp(v, "normal") && std::strcmp(v, "reduced") && std::strcmp(v, "none")) return false;
                o.encounters = v;
            }
            else if (is("--dump-from")) o.dump_from = std::strtoull(v, nullptr, 10);
            else if (is("--dump-to")) o.dump_to = std::strtoull(v, nullptr, 10);
            else if (is("--memcard1")) o.memcard[0] = v;
            else if (is("--memcard2")) o.memcard[1] = v;
            else if (is("--recomp-quantum")) o.recomp_quantum = uint32_t(std::strtoul(v, nullptr, 10));
            else return false;
        }
    }
    return !o.disc.empty() && (o.interp_hz == 0 || o.interp_hz == kFpsDisplay || o.interp_hz == 30 || (o.interp_hz > 0 && o.interp_hz % 60 == 0) || o.interp_hz == 90) && o.recomp_quantum > 0 &&
           o.resolution_scale >= (o.renderer == "software" ? 1u : 0u) && o.resolution_scale <= (o.renderer == "software" ? 4u : 9u) &&
           !(o.renderer == "software" && o.interp_hz > 60 && o.resolution_scale != 1);
}

int FrameSpeed(bool fast_forward, int ff_max, bool in_battle, int battle_speed) {
    if (fast_forward) return ff_max;
    return in_battle ? std::clamp(battle_speed, 1, 3) : 1;
}

void SpeedUpAudio::Process(std::vector<int16_t>& pcm, double speed) {
    constexpr size_t kFade = 441, kPiece = 1764, kSeek = 661;  // stereo samples
    if (speed <= 1 && m_in.empty()) return;
    m_in.insert(m_in.end(), pcm.begin(), pcm.end());
    pcm.clear();
    if (m_tail.empty()) {  // the first piece starts right where normal speed ended
        if (m_in.size() < 2 * kFade) return;
        m_tail.assign(m_in.begin(), m_in.begin() + 2 * kFade);
    }
    const auto fade_to = [&](size_t at) {
        for (size_t i = 0; i < 2 * kFade; ++i) {
            const int k = int(i / 2);
            pcm.push_back(int16_t((m_tail[i] * (int(kFade) - k) + m_in[2 * at + i] * k) / int(kFade)));
        }
    };
    const auto best = [&] {  // the offset whose wave is the most like the tail's (normalized correlation, every 4th sample)
        size_t at = 0;
        double top = -1e30;
        for (size_t o = 0; o < kSeek; ++o) {
            double dot = 0, energy = 1;
            for (size_t i = 0; i < 2 * kFade; i += 8) {
                const double a = m_tail[i] + m_tail[i + 1], b = m_in[2 * (o + i / 2)] + m_in[2 * (o + i / 2) + 1];
                dot += a * b, energy += b * b;
            }
            if (const double c = dot / std::sqrt(energy); c > top) top = c, at = o;
        }
        return at;
    };
    if (speed <= 1) {
        if (m_in.size() < 2 * (kSeek + kFade)) { pcm.swap(m_in), Reset(); return; }
        const size_t at = best();
        fade_to(at);
        pcm.insert(pcm.end(), m_in.begin() + ptrdiff_t(2 * (at + kFade)), m_in.end());
        return Reset();
    }
    const size_t step = size_t(speed * double(kPiece)), need = std::max(step, kSeek + kPiece + kFade);
    while (m_in.size() >= 2 * need) {
        const size_t at = std::equal(m_tail.begin(), m_tail.end(), m_in.begin()) ? 0 : best();
        fade_to(at);
        const auto p = m_in.begin() + ptrdiff_t(2 * at);
        pcm.insert(pcm.end(), p + 2 * kFade, p + 2 * kPiece);
        m_tail.assign(p + 2 * kPiece, p + 2 * (kPiece + kFade));
        m_in.erase(m_in.begin(), m_in.begin() + ptrdiff_t(2 * step));
    }
}

std::vector<double> PresentPhases(double hz, uint64_t frame) {
    std::vector<double> out;
    const double h = hz > 0 ? hz : 60;
    // Present i is due at frame i*60/h; frame f+1's first present uses the same expression as frame f's end, so
    // none is lost or repeated. Whole rates give the exact values of the integer schedule.
    const auto first = [h](uint64_t f) { return uint64_t(std::ceil(double(f) * h / 60)); };
    for (uint64_t i = first(frame); i < first(frame + 1); ++i)
        out.push_back(std::clamp((double(i * 60) - double(frame) * h) / h, 0.0, std::nextafter(1.0, 0.0)));
    return out;
}

double VsyncPacer::Phase(uint64_t now, uint64_t& frame_start, uint64_t slot_ns) {
    // One vblank after the last picture, but not before now (the queue ran dry) nor more than kLead + 1 periods
    // ahead (presents blocked longer than the timer: the display runs slower than its reported rate).
    next_ = std::clamp(shown_ + period_, double(now), double(now) + (kLead + 1) * period_);
    const double ph = (next_ - double(frame_start)) / double(slot_ns);
    if (ph > 7) { frame_start = uint64_t(next_); return 0; }
    if (ph >= 1) { frame_start += slot_ns; return -1; }
    return std::max(ph, 0.0);  // ahead of the clock (fast-forward's skipped frames): this frame's start
}

uint64_t VsyncPacer::Wait(uint64_t now) const {
    const double w = next_ - kLead * period_ - double(now);
    return w > 0 ? uint64_t(w) : 0;
}

namespace {
const char* const kButtonNames[16] = {"select", "l3", "r3", "start", "up", "right", "down", "left",
                                      "l2", "r2", "l1", "r1", "triangle", "circle", "cross", "square"};  // = Engine::ParsePadPress
}

void InputRecorder::Frame(uint64_t frame, uint16_t mask) {
    for (int b = 0; b < 16; ++b) {
        const uint16_t bit = uint16_t(1u << b);
        if ((mask & bit) && !(held_ & bit)) start_[b] = frame;
        else if (!(mask & bit) && (held_ & bit)) done_.push_back({start_[b], frame - start_[b], b});
    }
    held_ = mask;
}

std::string InputRecorder::Script(uint64_t end_frame) const {
    std::vector<Press> all = done_;
    for (int b = 0; b < 16; ++b)
        if ((held_ >> b) & 1u) all.push_back({start_[b], end_frame - start_[b], b});
    std::stable_sort(all.begin(), all.end(), [](const Press& a, const Press& c) {
        return a.frame != c.frame ? a.frame < c.frame : a.bit < c.bit;
    });
    std::string out;
    for (const Press& p : all)
        out += std::to_string(p.frame) + " " + kButtonNames[p.bit] + " " + std::to_string(std::max<uint64_t>(p.hold, 1)) + "\n";
    return out;
}

std::vector<std::string> StatusBadges(const std::string& encounter_rate, int battle_speed, bool skip_fmv,
                                      const std::string& text_speed, bool fast_forward) {
    std::vector<std::string> b;
    if (encounter_rate == "none") b.push_back("ENC OFF");
    else if (encounter_rate == "reduced") b.push_back("ENC 1/2");
    if (battle_speed > 1) b.push_back("BTL x" + std::to_string(battle_speed));
    if (skip_fmv) b.push_back("FMV >>");
    if (text_speed == "fast") b.push_back("TXT >>");
    else if (text_speed == "instant") b.push_back("TXT >>>");
    if (fast_forward) b.push_back("FF >>");
    return b;
}

float ToastAlpha(int64_t remaining_ms) {
    if (remaining_ms <= 0) return 0.f;
    return remaining_ms >= 500 ? 1.f : float(remaining_ms) / 500.f;
}

namespace {
bool IsMod(const std::string& t, unsigned& bit) {
    std::string l;
    for (char c : t) l += char(std::tolower((unsigned char)c));
    if (l == "ctrl" || l == "control") bit = kModCtrl;
    else if (l == "shift") bit = kModShift;
    else if (l == "alt") bit = kModAlt;
    else if (l == "gui" || l == "win" || l == "cmd" || l == "meta" || l == "super") bit = kModGui;
    else return false;
    return true;
}
struct PadName { const char* name; int id; };
const PadName kPadNames[] = {
    {"a", 0}, {"b", 1}, {"x", 2}, {"y", 3}, {"back", 4}, {"guide", 5}, {"start", 6}, {"leftstick", 7}, {"rightstick", 8},
    {"leftshoulder", 9}, {"rightshoulder", 10}, {"dpup", 11}, {"dpdown", 12}, {"dpleft", 13}, {"dpright", 14}, {"misc1", 15},
    {"paddle1", 16}, {"paddle2", 17}, {"paddle3", 18}, {"paddle4", 19}, {"touchpad", 20}, {"lefttrigger", 30}, {"righttrigger", 31}};
} // namespace

bool ParseKeyChord(const std::string& text, std::string& key, unsigned& mods) {
    std::string rest = text;
    mods = 0;
    for (size_t plus; (plus = rest.find('+')) != std::string::npos && plus > 0;) {
        unsigned bit;
        if (!IsMod(rest.substr(0, plus), bit)) break;
        mods |= bit;
        rest.erase(0, plus + 1);
    }
    key = rest;
    return !key.empty();
}
std::string FormatKeyChord(const std::string& key, unsigned mods) {
    return std::string(mods & kModCtrl ? "Ctrl+" : "") + (mods & kModShift ? "Shift+" : "") + (mods & kModAlt ? "Alt+" : "") +
           (mods & kModGui ? "Gui+" : "") + key;
}

int PadButtonId(const std::string& name) {
    for (const PadName& p : kPadNames) if (name == p.name) return p.id;
    return -1;
}
const char* PadButtonName(int id) {
    for (const PadName& p : kPadNames) if (p.id == id) return p.name;
    return "";
}

void PadHotkeys::Configure(int modifier, std::vector<std::pair<std::string, int>> binds) {
    modifier_ = modifier, binds_ = std::move(binds), prev_ = latched_ = 0;
}
PadHotkeys::Result PadHotkeys::Step(uint32_t down) {
    Result r;
    const bool mod = modifier_ >= 0 && (down >> modifier_ & 1);
    uint32_t combo = 0;
    for (const auto& [action, id] : binds_) {
        if (id < 0 || id == modifier_) continue;
        const uint32_t bit = 1u << id;
        combo |= bit;
        if (mod && (down & bit) && !(prev_ & bit)) r.pressed.push_back(action), latched_ |= bit;  // only a fresh press
        if (action == "fast_forward" && (latched_ & down & bit)) r.fast_forward = true;
    }
    latched_ &= down;
    r.swallow = latched_ & combo;
    prev_ = down;
    return r;
}

std::string AgoText(int64_t s) {
    if (s < 5) return "just now";
    if (s < 60) return std::to_string(s) + " s ago";
    if (s < 3600) return std::to_string(s / 60) + " min ago";
    if (s < 86400) return std::to_string(s / 3600) + " h ago";
    return std::to_string(s / 86400) + " d ago";
}

bool AutosaveClock::Due(uint32_t mode, uint32_t area, uint32_t level, int64_t now_s) {
    if (!InGame(mode, area, level)) return false;
    const bool changed = last_area >= 0 && area != last_area;
    last_area = area;
    ++played;
    if (!(changed && now_s - saved_at >= kEvery) && played < kTimed) return false;
    saved_at = now_s, played = 0;
    return true;
}

bool WriteFileAtomic(const std::string& path, const std::vector<uint8_t>& data) {
    namespace fs = std::filesystem;
    const std::string tmp = path + ".tmp";
    std::error_code ec;
    fs::create_directories(fs::path(path).parent_path(), ec);
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    f.write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
    f.close();  // a full disk may only show here
    const bool ok = !f.fail();
    if (ok) fs::rename(tmp, path, ec);
    if (ok && !ec) return true;
    fs::remove(tmp, ec);
    return false;
}

std::pair<uint16_t, uint16_t> RumbleStrength(uint8_t small_motor, uint8_t large_motor, int percent) {
    const uint32_t p = uint32_t(std::clamp(percent, 0, 100));
    return {uint16_t(large_motor * 257u * p / 100), uint16_t((small_motor ? 0xFFFFu : 0u) * p / 100)};
}

} // namespace personarm::host
