#include "achievements/achievements.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>

#include "core/json_lite.h"

namespace personarm::ach {
namespace fs = std::filesystem;

static std::string ReadText(const fs::path& p, bool* exists = nullptr) {
    std::ifstream in(p, std::ios::binary);
    if (exists) *exists = bool(in);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

bool ParseDefs(const std::string& json, std::string* game, std::vector<Def>* defs, std::string* err) {
    std::string why;
    const auto doc = JsonValue::Parse(json, &why);
    if (!doc || !doc->IsObject()) { if (err) *err = "not a JSON object: " + why; return false; }
    *game = doc->StringOr("game", "");
    if (game->empty()) { if (err) *err = "no \"game\""; return false; }
    defs->clear();
    if (const JsonValue* list = doc->Find("achievements"); list && list->IsArray())
        for (const JsonValue& a : list->Items()) {
            Def d{a.StringOr("id", ""), a.StringOr("title", ""), a.StringOr("description", ""), a.StringOr("icon", ""),
                  a.BoolOr("hidden", false)};
            if (d.id.empty() || d.title.empty()) { if (err) *err = "an achievement without an id or a title"; return false; }
            defs->push_back(std::move(d));
        }
    return true;
}

fs::path FindDefs(const std::string& game, const std::vector<fs::path>& starts) {
    std::error_code ec;
    for (const fs::path& start : starts)
        for (fs::path d = start; !d.empty(); d = d.parent_path()) {
            const fs::path f = d / "data" / "achievements" / (game + ".json");
            if (fs::is_regular_file(f, ec)) return f;
            if (d == d.parent_path()) break;
        }
    return {};
}

bool LoadDefs(const std::string& game, const std::vector<fs::path>& starts, std::vector<Def>* defs, std::string* err) {
    const fs::path f = FindDefs(game, starts);
    if (f.empty()) { *err = "data/achievements/" + game + ".json not found"; return false; }
    std::string got;
    if (!ParseDefs(ReadText(f), &got, defs, err)) { *err = f.u8string() + ": " + *err; return false; }
    if (got != game) { *err = f.u8string() + " is for \"" + got + "\""; return false; }
    return true;
}

Mode ParseMode(const std::string& s) { return s == "off" ? Mode::kOff : s == "quiet" ? Mode::kQuiet : Mode::kOn; }

void Tracker::Open(const std::string& game, std::vector<Def> defs, const fs::path& store) {
    game_ = game, defs_ = std::move(defs), store_ = store;
    unlocked_.clear(), play_ = unsaved_play_ = 0, toasts.clear();
    const auto doc = JsonValue::Parse(ReadText(store_));
    if (!doc) return;
    if (const JsonValue* u = doc->Find("unlocked"); u && u->IsObject())
        for (const auto& [id, at] : u->Members()) unlocked_[id] = int64_t(at.AsNumber());
    if (const JsonValue* p = doc->Find("progress")) play_ = p->NumberOr("play_seconds", 0);
}

bool Tracker::Unlock(const std::string& id, int64_t now_s) {
    if (Unlocked(id)) return false;
    const auto d = std::find_if(defs_.begin(), defs_.end(), [&](const Def& x) { return x.id == id; });
    if (d == defs_.end()) return false;
    unlocked_[id] = now_s;
    toasts.push_back(d->title);
    std::printf("[achievements] unlocked %s: %s\n", id.c_str(), d->title.c_str());
    std::string err;
    if (!Save(&err)) std::fprintf(stderr, "[achievements] %s\n", err.c_str());
    return true;
}

double Tracker::Play(double seconds, int64_t now_s) {
    if (!Active()) return play_;
    play_ += seconds, unsaved_play_ += seconds;
    if (play_ >= 3600) Unlock("play_1h", now_s);
    if (play_ >= 36000) Unlock("play_10h", now_s);
    if (unsaved_play_ >= 60) Save();
    return play_;
}

bool Tracker::Save(std::string* err) {
    if (!Active() || store_.empty()) return true;
    std::error_code ec;
    fs::create_directories(store_.parent_path(), ec);
    bool exists = false;
    const std::string text = ReadText(store_, &exists);
    double disk_play = 0;
    if (exists && !text.empty()) {
        const auto doc = JsonValue::Parse(text);
        if (!doc || !doc->IsObject()) {  // kept for the player: whatever it held is not thrown away
            fs::rename(store_, fs::path(store_).concat(".bad"), ec);
        } else {
            if (const JsonValue* u = doc->Find("unlocked"); u && u->IsObject())
                for (const auto& [id, at] : u->Members()) {
                    const int64_t t = int64_t(at.AsNumber());
                    auto it = unlocked_.find(id);
                    if (it == unlocked_.end()) unlocked_[id] = t;  // another session's (or a store edited by hand)
                    else it->second = std::min(it->second, t);
                }
            if (const JsonValue* p = doc->Find("progress")) disk_play = p->NumberOr("play_seconds", 0);
        }
    }
    play_ = disk_play + unsaved_play_;
    JsonValue doc = JsonValue::MakeObject(), u = JsonValue::MakeObject(), p = JsonValue::MakeObject();
    doc.Set("game", game_);
    for (const auto& [id, at] : unlocked_) u.Set(id, double(at));
    doc.Set("unlocked", u);
    p.Set("play_seconds", std::floor(play_));
    doc.Set("progress", p);
    const fs::path tmp = fs::path(store_).concat(".tmp");
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out << doc.Dump() << "\n";
        if (!out) { if (err) *err = "cannot write " + tmp.u8string(); return false; }
    }
    fs::rename(tmp, store_, ec);  // replaces the old file in one step
    if (ec) { fs::remove(tmp, ec); if (err) *err = "cannot replace " + store_.u8string(); return false; }
    unsaved_play_ = 0;
    return true;
}

std::vector<ui::DrawCmd> Toaster::Frame(uint64_t now_ms, float w, float h) {
    std::vector<ui::DrawCmd> out;
    if (queue_.empty()) return out;
    if (!started_) start_ = now_ms, started_ = true;
    uint64_t age = now_ms - start_;
    if (age >= kShowMs) {  // the next one starts now
        queue_.pop_front();
        started_ = false;
        if (queue_.empty()) return out;
        start_ = now_ms, started_ = true, age = 0;
    }
    // Sizes in units of 1/540 of the output height (2 px at 1080p), as the host overlay scales its 8 px font.
    const float u = std::max(1.0f, std::floor(h / 540.0f)), cw = 240 * u, ch = 40 * u, margin = 8 * u;
    const float in = std::min(1.0f, float(age) / kSlideMs), outp = std::min(1.0f, float(kShowMs - age) / kSlideMs);
    const float t = std::min(in, outp), ease = 1 - (1 - t) * (1 - t);
    const float x = w - margin - cw + (1 - ease) * (cw + margin), y = h - margin - ch;
    using ui::DrawCmd;
    const ui::Color gold{0xe8, 0xb8, 0x4a, 255};
    auto fill = [&](float fx, float fy, float fw, float fh, ui::Color c) {
        out.push_back(DrawCmd{DrawCmd::kFill, x + fx * u, y + fy * u, fw * u, fh * u, c, {}});
    };
    auto text = [&](float tx, float ty, float cell, ui::Color c, std::string s) {
        out.push_back(DrawCmd{DrawCmd::kText, x + tx * u, y + ty * u, cell * u, cell * u, c, std::move(s)});
    };
    fill(0, 0, 240, 40, ui::Color{0x0e, 0x0e, 0x15, 235});  // the house's ink, the in-game menu's red as the accent
    fill(0, 0, 2, 40, ui::kRed);
    fill(6, 4, 32, 32, ui::kRedDeep);
    // a trophy: cup, handles, stem, base
    fill(14, 10, 16, 10, gold), fill(11, 11, 3, 6, gold), fill(30, 11, 3, 6, gold);
    fill(20, 20, 4, 6, gold), fill(16, 26, 12, 3, gold);
    text(46, 7, 8, ui::kMuted, "ACHIEVEMENT UNLOCKED");
    std::string title = queue_.front();
    const size_t room = 23;  // characters of 8 units between the icon and the right edge
    if (title.size() > room) title = title.substr(0, room - 3) + "...";
    text(46, 22, 8, ui::kPaper, title);
    return out;
}

void Thresholds(Tracker& t, uint64_t value, std::initializer_list<std::pair<uint64_t, const char*>> steps, int64_t now_s) {
    for (const auto& [at, id] : steps)
        if (value >= at) t.Unlock(id, now_s);
}

void P2Detector::Step(Tracker& t, const P2State& s, int64_t now_s) {
    // 1 = the town field (F0042 / F0161), 0x1002 = battle (gameplay_patches.h IsBattleScene). 0 is also the dungeon
    // field, but memory holds it before the game starts, so it never counts.
    if (s.scene_mode == 1) t.Unlock("journey_begins", now_s);
    const bool battle = (s.scene_mode & 0xFFu) == 2u;
    if (battle) t.Unlock("first_battle", now_s), fought = true;
    if (s.card_written) t.Unlock("first_save", now_s);
    if (s.exp != exp) {  // the result screen adds it after the battle; a loaded save changes it with no battle before
        if (fought && s.exp > exp) t.Unlock("first_victory", now_s);
        exp = s.exp, fought = battle;
    }
    if (s.level <= 99) Thresholds(t, s.level, {{10, "level_10"}, {25, "level_25"}, {50, "level_50"}, {75, "level_75"}, {99, "level_99"}}, now_s);
    if (s.money <= 99999999u) Thresholds(t, s.money, {{50000, "yen_50k"}, {1000000, "yen_1m"}, {10000000, "yen_10m"}}, now_s);
    // Innocent Sin's Velvet Room: one area per door: 379 (the first visit, from the Hirasaka shops), 296 (the later one in docs/INNOCENT_SIN.md)
    if (s.area == 379 || s.area == 296) t.Unlock("velvet_room", now_s);
}

void Smt4Detector::Step(Tracker& t, const ReadMem& read, int64_t now_s) {
    // EXP only grows by winning a battle; Macca drops when the hero pays (a shop, a demon's demand). A new game's first
    // battle (from 0 EXP) is not seen, the next one is.
    const uint32_t hero_exp = read(kHeroExp, 4), now_macca = read(kMacca, 4), level = read(kHeroLevel, 2);
    if (exp && hero_exp > exp && hero_exp - exp < 1000000u) t.Unlock("first_victory", now_s);
    if (macca && now_macca && now_macca < macca) t.Unlock("first_spend", now_s);
    exp = hero_exp, macca = now_macca;
    if (level <= 99) Thresholds(t, level, {{5, "level_5"}, {10, "level_10"}, {25, "level_25"}, {50, "level_50"}, {75, "level_75"}, {99, "level_99"}}, now_s);
    if (now_macca <= 999999999u) Thresholds(t, now_macca, {{10000, "macca_10k"}, {100000, "macca_100k"}, {1000000, "macca_1m"}}, now_s);
    uint32_t stock = 0, met = 0;
    for (uint32_t k = 0; k < kStockSlots; ++k) stock += read(kStock + k * kStockStride + kDemonId, 2) != 0;
    for (uint32_t i = 0; i < kAnalyzedBytes; i += 4) {
        uint32_t w = read(kAnalyzed + i, 1) | read(kAnalyzed + i + 1, 1) << 8 | read(kAnalyzed + i + 2, 1) << 16 | read(kAnalyzed + i + 3, 1) << 24;
        for (; w; w &= w - 1) ++met;
    }
    Thresholds(t, stock, {{1, "first_ally"}, {6, "stock_6"}, {12, "stock_12"}, {24, "stock_24"}}, now_s);
    Thresholds(t, met, {{10, "met_10"}, {50, "met_50"}, {100, "met_100"}}, now_s);
    if (const uint32_t field = read(kFieldObject, 4); field && read(field + kFieldMap, 4) == 41) t.Unlock("tokyo", now_s);
}

bool Smt4aDetector::HasIvBonus(const std::string& file) {
    return file.size() >= 0x90 && !file.compare(0, 8, "DDS4GAME") && file[0x80] != 0;
}

void Smt4aDetector::Step(Tracker& t, bool iv_bonus, int64_t now_s) {
    if (iv_bonus) t.Unlock("iv_legacy", now_s);
}

}  // namespace personarm::ach
