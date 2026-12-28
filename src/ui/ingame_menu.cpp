#include "ui/ingame_menu.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <iterator>

namespace personarm::ui {

namespace {
Color Alpha(Color c, uint8_t a) { return {c.r, c.g, c.b, a}; }
int ScaleFor(float w, float h) { return std::max(1, int(std::min(h / 360, w / 392))); }
} // namespace

std::string Upper(std::string s) {
    for (char& c : s) c = char(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

std::string ButtonLabel(int code) {
    // SDL_GamepadButton order (by place: south, east, west, north...), then the triggers (Input::kTriggerBase + axis)
    static const char* const kNames[] = {"A/CROSS", "B/CIRCLE", "X/SQUARE", "Y/TRIANGLE", "BACK", "GUIDE", "START", "L3", "R3",
                                         "LB/L1", "RB/R1", "D-PAD UP", "D-PAD DOWN", "D-PAD LEFT", "D-PAD RIGHT"};
    if (code >= 0 && code < int(std::size(kNames))) return kNames[code];
    if (code == Input::kTriggerBase + 4) return "LT/L2";
    if (code == Input::kTriggerBase + 5) return "RT/R2";
    return "";
}

void Menu::Open(const std::string& root) {
    stack_.assign(1, PageState{root});
    pending_.clear(), pop_ = false, capture_ = -1, release_ = 0, count_ = 0;
}

void Menu::Close() { stack_.clear(), pending_.clear(), pop_ = false, capture_ = -1; }

void Menu::Push(const std::string& page) { pending_ = page; }
void Menu::Pop() { pop_ = true; }

const std::string& Menu::Page() const {
    static const std::string kNone;
    return stack_.empty() ? kNone : stack_.back().id;
}

void Menu::Feed(const Input& in) {
    for (int r : in.released)
        if (r == release_) release_ = 0;
}

void Menu::Begin(const Input& in, float w, float h) {
    in_ = in, w_ = w, h_ = h, cmds_.clear(), rows_.clear();
    Feed(in);
    // one text size for the whole menu: 8 px glyphs times s, from the window (x2 at 720p, x3 at 1080p, x6 at 4K);
    // the paused page fits in 360 units of height, the panel in 392 of width
    s_ = ScaleFor(w, h);
    const float pw = std::min(w, float(392 * s_));
    x0_ = w > pw ? std::min((w - pw) / 2, float(32 * s_)) : 0, x1_ = x0_ + pw;
    top_ = float(12 * s_), bottom_ = h - float(24 * s_), cursor_ = 0, index_ = 0, ok_ = 0, side_ = 0, clicked_ = false;
    if (capture_ >= 0) {  // a binding waits: the keys are its, not the menu's
        capture_armed_ = true;
    } else if (!stack_.empty()) {
        int& focus = stack_.back().focus;
        for (Nav n : in.nav) {
            if (n == Nav::kUp && count_) focus = (focus + count_ - 1) % count_;
            else if (n == Nav::kDown && count_) focus = (focus + 1) % count_;
            else if (n == Nav::kLeft) --side_;
            else if (n == Nav::kRight) ++side_;
            else if (n == Nav::kOk) ++ok_;
            else if (n == Nav::kBack) pop_ = true;
        }
        follow_ = !in.nav.empty();  // End brings the focused row into view
        if (in.wheel != 0) stack_.back().scroll = std::max(0.0f, stack_.back().scroll - in.wheel * float(40 * s_));
    }
    Fill(0, 0, w, h, Alpha(kInk, 200));          // the game, dimmed
    Fill(x0_, 0, pw, h, Alpha(kInk2, 244));     // the panel, full height
    Fill(x0_, 0, float(s_), h, kLine);
    Fill(x1_ - float(s_), 0, float(s_), h, kLine);
}

void Menu::Header(const std::string& title, const std::string& line1, const std::string& line2) {
    const float pad = float(12 * s_), y = float(12 * s_), th = float(28 * s_);
    const std::string t = Fit(Upper(title), x1_ - x0_ - 2 * pad - th, 2);
    // the title on a red slanted block, its letters condensed (glyphs 2 wide, 3 tall)
    Fill(x0_, y, pad + float(t.size() * 16 * s_) + pad + th / 2, th, kRed, true);
    Text(x0_ + pad, y + float(2 * s_), t, kPaper, 2, 3);
    float ly = y + th + float(8 * s_);
    for (const std::string* l : {&line1, &line2}) {
        if (l->empty()) continue;
        Text(x0_ + pad, ly, Fit(*l, x1_ - x0_ - 2 * pad), kMuted);
        ly += float(11 * s_);
    }
    top_ = ly + float(8 * s_);
}

void Menu::Section(const std::string& label) {
    const float pad = float(12 * s_);
    cursor_ += float(6 * s_);
    const float y = top_ + cursor_ - Scroll();
    if (y >= top_ && y + float(17 * s_) <= bottom_) {
        Text(x0_ + pad, y, Fit(Upper(label), x1_ - x0_ - 2 * pad), kRedHi, 1, 2);
        Fill(x0_ + pad, y + float(17 * s_), x1_ - x0_ - 2 * pad, float(std::max(1, s_ / 2)), kRedDeep);
    }
    cursor_ += float(20 * s_);
}

bool Menu::Item(float height, float* y) {
    rows_.push_back({cursor_, cursor_ + height});
    *y = top_ + cursor_ - Scroll();
    cursor_ += height + float(2 * s_);
    const int me = index_++;
    if (stack_.empty()) return false;
    const bool visible = *y >= top_ && *y + height <= bottom_;
    if (visible && capture_ < 0 && in_.mouse_moved && Hit(*y, height)) stack_.back().focus = me;
    clicked_ = visible && capture_ < 0 && in_.click && Hit(*y, height);
    if (clicked_) stack_.back().focus = me;
    return stack_.back().focus == me;
}

bool Menu::Hit(float y, float h) const {
    return in_.mouse_x >= x0_ && in_.mouse_x < x1_ && in_.mouse_y >= y && in_.mouse_y < y + h;
}

void Menu::RowFrame(float y, float h, bool focused) {
    const float pad = float(12 * s_);
    if (focused) Fill(x0_ + pad / 2, y, x1_ - x0_ - pad / 2 - float(s_), h, kRed, true);
    else Fill(x0_ + pad, y + h, x1_ - x0_ - 2 * pad, 1, kLine);
}

bool Menu::Button(const std::string& label, const std::string& value) {
    float y;
    const float h = float(16 * s_);
    const bool f = Item(h, &y);
    const bool chosen = f && (ok_ > 0 || clicked_);
    if (chosen) ok_ = 0;
    if (y >= top_ && y + h <= bottom_) {
        const float pad = float(12 * s_), vx = x1_ - pad - float(value.size() * 8 * s_);
        RowFrame(y, h, f);
        Text(x0_ + pad, y + float(4 * s_), Fit(label, vx - x0_ - 2 * pad), kPaper);
        if (!value.empty()) Text(vx, y + float(4 * s_), value, f ? kPaper : kMuted);
    }
    return chosen;
}

bool Menu::Toggle(const std::string& label, bool* on, const std::string& note) {
    float y;
    const float h = float(16 * s_);
    const bool f = Item(h, &y);
    bool changed = false;
    if (f && (ok_ > 0 || clicked_)) *on = !*on, changed = true, ok_ = 0;
    else if (f && side_) changed = *on != (side_ > 0), *on = side_ > 0;
    if (y >= top_ && y + h <= bottom_) {
        const float pad = float(12 * s_);
        RowFrame(y, h, f);
        Text(x0_ + pad, y + float(4 * s_), Fit(label, x1_ - x0_ - 2 * pad - float(6 * 8 * s_)), kPaper);
        // a square box, filled when on
        const float b = float(10 * s_), bx = x1_ - pad - b, by = y + float(3 * s_);
        Fill(bx, by, b, b, f ? kPaper : kMuted);
        Fill(bx + float(s_), by + float(s_), b - float(2 * s_), b - float(2 * s_), f ? kRed : kInk2);
        if (*on) Fill(bx + float(3 * s_), by + float(3 * s_), b - float(6 * s_), b - float(6 * s_), f ? kPaper : kRedHi);
        Text(bx - float(4 * 8 * s_), y + float(4 * s_), *on ? " ON" : "OFF", f ? kPaper : kMuted);
    }
    if (!note.empty()) Note(note);
    return changed;
}

bool Menu::Choice(const std::string& label, int* index, const std::vector<std::string>& options, const std::string& note) {
    float y;
    const float h = float(16 * s_);
    const bool f = Item(h, &y);
    const int n = int(options.size()), old = *index;
    if (n && f && (ok_ > 0 || clicked_)) *index = (std::clamp(*index, 0, n - 1) + 1) % n, ok_ = 0;
    else if (n && f && side_) *index = std::clamp(*index + side_, 0, n - 1);
    if (y >= top_ && y + h <= bottom_) {
        const float pad = float(12 * s_);
        const std::string v = n ? options[size_t(std::clamp(*index, 0, n - 1))] : "";
        const std::string shown = f ? "< " + v + " >" : v;
        const float vx = x1_ - pad - float(shown.size() * 8 * s_);
        RowFrame(y, h, f);
        Text(x0_ + pad, y + float(4 * s_), Fit(label, vx - x0_ - 2 * pad), kPaper);
        Text(vx, y + float(4 * s_), shown, f ? kPaper : kMuted);
    }
    if (!note.empty()) Note(note);
    return *index != old;
}

bool Menu::Slider(const std::string& label, int* value, int lo, int hi, int step, const std::string& suffix) {
    float y;
    const float h = float(16 * s_);
    const bool f = Item(h, &y);
    const int old = *value;
    const float pad = float(12 * s_), tw = float(80 * s_), tx = x1_ - pad - tw;
    if (f && side_) *value = std::clamp(*value + side_ * step, lo, hi);
    if (clicked_ && in_.mouse_x >= tx - float(4 * s_) && hi > lo) {  // on the track: the value under the pointer
        const float t = std::clamp((in_.mouse_x - tx) / tw, 0.0f, 1.0f);
        *value = std::clamp(lo + int(std::lround(t * float(hi - lo) / float(step))) * step, lo, hi);
    }
    if (f && ok_ > 0) ok_ = 0;
    if (y >= top_ && y + h <= bottom_) {
        const std::string v = std::to_string(*value) + suffix;
        const float vx = tx - float(s_ * 8) - float(v.size() * 8 * s_);
        RowFrame(y, h, f);
        Text(x0_ + pad, y + float(4 * s_), Fit(label, vx - x0_ - 2 * pad), kPaper);
        Text(vx, y + float(4 * s_), v, f ? kPaper : kMuted);
        const float ty = y + float(7 * s_), th = float(2 * s_);
        const float t = hi > lo ? float(*value - lo) / float(hi - lo) : 0;
        Fill(tx, ty, tw, th, f ? kRedDeep : kLine);
        Fill(tx, ty, tw * t, th, f ? kPaper : kRedHi);
        Fill(tx + tw * t - float(2 * s_), y + float(4 * s_), float(4 * s_), float(8 * s_), f ? kPaper : kMuted);
    }
    return *value != old;
}

bool Menu::Bind(const std::string& label, const std::string& shown, bool pad, int* code) {
    float y;
    const float h = float(16 * s_);
    const int me = index_;
    const bool f = Item(h, &y);
    bool got = false;
    if (capture_ == me && capture_armed_) {
        if (in_.key == Input::kEscape || (!pad && in_.button == 1)) capture_ = -1;  // Esc, or B on a key: cancelled
        else if (!pad && in_.key > 0) *code = in_.key, got = true, capture_ = -1;
        else if (pad && in_.button >= 0) *code = in_.button, got = true, capture_ = -1;
    } else if (capture_ < 0 && f && (ok_ > 0 || clicked_)) {
        capture_ = me, capture_armed_ = false, ok_ = 0;
    }
    if (y >= top_ && y + h <= bottom_) {
        const float p = float(12 * s_);
        const bool waiting = capture_ == me;
        const std::string v = waiting ? (pad ? "PRESS A BUTTON" : "PRESS A KEY") : shown.empty() ? "-" : shown;
        const float vx = x1_ - p - float(v.size() * 8 * s_);
        RowFrame(y, h, f);
        if (waiting) Fill(vx - float(4 * s_), y + float(2 * s_), x1_ - p - vx + float(8 * s_), h - float(4 * s_), kInk);
        Text(x0_ + p, y + float(4 * s_), Fit(label, vx - x0_ - 2 * p), kPaper);
        Text(vx, y + float(4 * s_), v, waiting ? kRedHi : f ? kPaper : kMuted);
    }
    return got;
}

void Menu::Note(const std::string& text) {
    const float pad = float(12 * s_);
    const float y = top_ + cursor_ - Scroll();
    if (y >= top_ && y + float(9 * s_) <= bottom_) Text(x0_ + pad + float(8 * s_), y, Fit(text, x1_ - x0_ - 2 * pad - float(8 * s_)), kMuted);
    cursor_ += float(11 * s_);
}

void Menu::End() {
    if (stack_.size() > 1) {  // a way back for the mouse too
        cursor_ += float(6 * s_);
        if (Button("< Back")) pop_ = true;
    }
    count_ = index_;
    bool more = false;
    if (!stack_.empty()) {
        PageState& p = stack_.back();
        p.focus = count_ ? std::clamp(p.focus, 0, count_ - 1) : 0;
        const float view = bottom_ - top_, most = std::max(0.0f, cursor_ - view);
        if (follow_ && size_t(p.focus) < rows_.size()) {  // keyboard or pad moved: the focused row in view
            const Row& r = rows_[size_t(p.focus)];
            if (r.y0 - float(26 * s_) < p.scroll) p.scroll = std::max(0.0f, r.y0 - float(26 * s_));  // with the section heading above it
            if (r.y1 + float(4 * s_) > p.scroll + view) p.scroll = r.y1 + float(4 * s_) - view;
        }
        p.scroll = std::clamp(p.scroll, 0.0f, most);
        follow_ = false;
        more = !rows_.empty() && rows_.back().y1 - p.scroll > view + 0.5f;  // rows below the panel's end
    }
    // the footer: what the keys do here, and MORE at its right end while rows are below
    const float pad = float(12 * s_), fy = bottom_ + float(9 * s_);
    Fill(x0_ + pad, bottom_ + float(2 * s_), x1_ - x0_ - 2 * pad, 1, kLine);
    if (capture_ >= 0) Text(x0_ + pad, fy, Fit("WAITING - ESC CANCELS", x1_ - x0_ - 2 * pad), kRedHi);
    else Text(x0_ + pad, fy, Fit("ENTER/A CHOOSE  ESC/B BACK  ARROWS CHANGE", x1_ - x0_ - 2 * pad - float((more ? 5 : 0) * 8 * s_)), kMuted);
    if (more) Text(x1_ - pad - float(4 * 8 * s_), fy, "MORE", kRedHi);
    if (pop_ && capture_ < 0) {
        pop_ = false;
        if (stack_.size() > 1) stack_.pop_back(), count_ = 0;  // its rows are counted again in its next frame
        else release_ = in_.last_down, Close();
    }
    pop_ = false;
    if (!pending_.empty() && !stack_.empty()) stack_.push_back(PageState{pending_}), count_ = 0;
    pending_.clear();
}

void Menu::Text(float x, float y, const std::string& t, Color c, int sx, int sy) {
    cmds_.push_back({DrawCmd::kText, x, y, float(8 * s_ * sx), float(8 * s_ * sy), c, t});
}

void Menu::Fill(float x, float y, float w, float h, Color c, bool slant) {
    cmds_.push_back({slant ? DrawCmd::kSlant : DrawCmd::kFill, x, y, w, h, c, {}});
}

std::string Menu::Fit(const std::string& t, float width, int sx) const {
    const size_t most = size_t(std::max(0.0f, width) / float(8 * s_ * sx));
    if (t.size() <= most) return t;
    return most ? t.substr(0, most - 1) + "." : std::string();
}

std::vector<DrawCmd> ControllerLost(float w, float h) {
    // the menu's own parts: its scale, its title on the red slanted block, its panel and text sizes
    static const char* const kPad[] = {"..###.....###..", ".#############.", ".##.#######.##.", "##...#####.#.##", "###.#######.###",
                                       "###############", "#####.....#####", "####.......####", ".##.........##."};
    const float s = float(ScaleFor(w, h)), cw = 272 * s, ch = 98 * s, x = std::floor((w - cw) / 2), y = std::floor((h - ch) / 2), pad = 12 * s;
    std::vector<DrawCmd> out;
    auto fill = [&](float fx, float fy, float fw, float fh, Color c, DrawCmd::Kind kind = DrawCmd::kFill) { out.push_back({kind, fx, fy, fw, fh, c, {}}); };
    auto text = [&](float ty, const char* t, Color c, float sx, float sy) { out.push_back({DrawCmd::kText, x + pad, ty, 8 * s * sx, 8 * s * sy, c, t}); };
    fill(0, 0, w, h, Alpha(kInk, 160));
    fill(x, y, cw, ch, kLine);
    fill(x + s, y + s, cw - 2 * s, ch - 2 * s, kInk2);
    fill(x, y + pad, 2 * pad + 6 * 16 * s + 14 * s, 28 * s, kRed, DrawCmd::kSlant);
    text(y + pad + 2 * s, "PAUSED", kPaper, 2, 3);
    const float dot = 2 * s, px = x + cw - pad - 15 * dot, py = y + pad + 5 * s;
    for (int row = 0; row < 9; ++row)
        for (int a = 0, b; a < 15; a = b + 1) {  // each run of the controller's dots is one bar
            for (b = a; b < 15 && kPad[row][b] == '#';) ++b;
            if (b > a) fill(px + float(a) * dot, py + float(row) * dot, float(b - a) * dot, dot, kMuted);
        }
    text(y + 52 * s, "Controller disconnected", kPaper, 1, 2);
    text(y + 76 * s, "Reconnect it, or press any key", kMuted, 1, 1);
    return out;
}

} // namespace personarm::ui
