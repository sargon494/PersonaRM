// Tests for src/achievements: the shipped definition files, the unlock store (merge, atomic replace, a damaged file
// kept), play time, the detectors and the toast's commands. Synthetic values only, no game data.
#undef NDEBUG
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>

#include "achievements/achievements.h"
#include "core/json_lite.h"

using namespace personarm;
namespace fs = std::filesystem;

static int g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); std::abort(); } } while (0)

static std::string Read(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}
static void Write(const fs::path& p, const std::string& s) { std::ofstream(p, std::ios::binary) << s; }

static std::vector<ach::Def> Defs() {
    return {{"journey_begins", "A", "", "", false}, {"first_battle", "B", "", "", false}, {"first_save", "C", "", "", false},
            {"play_1h", "D", "", "", false}, {"play_10h", "E", "", "", false}, {"first_victory", "F", "", "", false},
            {"first_spend", "G", "", "", false}};
}

static void TestShippedDefs() {
    // every game the contract names has its file, each id once, ASCII text (the toast's font)
    for (const char* game : {"p2ep", "p2is", "smt4", "smt4a"}) {
        std::vector<ach::Def> defs;
        std::string err;
        CHECK(ach::LoadDefs(game, {fs::path(PRM_SOURCE_DIR)}, &defs, &err));
        for (size_t i = 0; i < defs.size(); ++i) {
            for (size_t j = i + 1; j < defs.size(); ++j) CHECK(defs[i].id != defs[j].id);
            for (char c : defs[i].title + defs[i].description) CHECK(c >= 0x20 && c < 0x7F);
        }
    }
    std::vector<ach::Def> defs;
    std::string game, err;
    CHECK(!ach::ParseDefs("{\"achievements\":[]}", &game, &defs, &err));  // no game
    CHECK(!ach::ParseDefs("{\"game\":\"x\",\"achievements\":[{\"id\":\"a\"}]}", &game, &defs, &err));  // no title
    CHECK(ach::ParseDefs("{\"game\":\"x\",\"achievements\":[{\"id\":\"a\",\"title\":\"T\",\"hidden\":true}]}", &game, &defs, &err));
    CHECK(game == "x" && defs.size() == 1 && defs[0].hidden && defs[0].icon.empty());
    CHECK(ach::ParseMode("off") == ach::Mode::kOff && ach::ParseMode("quiet") == ach::Mode::kQuiet && ach::ParseMode("") == ach::Mode::kOn);
}

static void TestStore(const fs::path& dir) {
    const fs::path store = dir / "user" / "achievements-p2ep.json";
    ach::Tracker t;
    t.Open("p2ep", Defs(), store);
    CHECK(t.Active() && !t.Unlocked("first_battle"));
    CHECK(t.Unlock("first_battle", 1000) && !t.Unlock("first_battle", 2000) && !t.Unlock("nope", 1000));
    CHECK(t.toasts.size() == 1 && t.toasts.front() == "B");
    auto doc = JsonValue::Parse(Read(store));
    CHECK(doc && doc->StringOr("game", "") == "p2ep" && doc->Find("unlocked")->NumberOr("first_battle", 0) == 1000);
    CHECK(!fs::exists(fs::path(store).concat(".tmp")));

    // another session unlocked something meanwhile, and saw first_battle earlier: both kept, the earliest time wins
    Write(store, "{\"game\":\"p2ep\",\"unlocked\":{\"first_battle\":500,\"first_save\":700},\"progress\":{\"play_seconds\":100}}");
    CHECK(t.Unlock("journey_begins", 3000));
    doc = JsonValue::Parse(Read(store));
    const JsonValue* u = doc->Find("unlocked");
    CHECK(u->NumberOr("first_battle", 0) == 500 && u->NumberOr("first_save", 0) == 700 && u->NumberOr("journey_begins", 0) == 3000);
    CHECK(t.Unlocked("first_save"));

    // play time: added to what the file holds, written once a minute, thresholds unlock
    ach::Tracker p;
    p.Open("p2ep", Defs(), store);
    CHECK(p.Play(30, 1) == 130 && JsonValue::Parse(Read(store))->Find("progress")->NumberOr("play_seconds", 0) == 100);
    p.Play(30, 1);
    CHECK(JsonValue::Parse(Read(store))->Find("progress")->NumberOr("play_seconds", 0) == 160);
    p.Play(3600 - 160, 1);
    CHECK(p.Unlocked("play_1h") && !p.Unlocked("play_10h"));
    p.Play(36000, 2);
    CHECK(p.Unlocked("play_10h"));

    // a damaged file is kept aside, never silently replaced
    Write(store, "{not json");
    ach::Tracker d;
    d.Open("p2ep", Defs(), store);
    CHECK(d.Unlock("first_save", 9));
    CHECK(Read(fs::path(store).concat(".bad")) == "{not json" && JsonValue::Parse(Read(store)));

    // no definitions (a game without any): nothing unlocks, nothing is written
    const fs::path none = dir / "none" / "achievements-smt4a.json";
    ach::Tracker n;
    n.Open("smt4a", {}, none);
    CHECK(!n.Active() && !n.Unlock("play_1h", 1));
    n.Play(99999, 1);
    CHECK(n.Save() && !fs::exists(none));
}

static void TestDetectors(const fs::path& dir) {
    ach::Tracker t;
    t.Open("p2ep", Defs(), dir / "det" / "achievements-p2ep.json");
    ach::P2Detector p2;
    p2.Step(t, 0, false, 1);  // memory before the game starts (also the dungeon field's mode)
    CHECK(!t.Unlocked("journey_begins") && !t.Unlocked("first_battle"));
    p2.Step(t, 1, false, 1);
    CHECK(t.Unlocked("journey_begins") && !t.Unlocked("first_battle"));
    p2.Step(t, 0x1002, true, 1);
    CHECK(t.Unlocked("first_battle") && t.Unlocked("first_save"));
    ach::Smt4Detector s4;
    s4.Step(t, 0, 0, 1);
    s4.Step(t, 31, 450, 1);  // a save loaded
    s4.Step(t, 0, 0, 1), s4.Step(t, 31, 450, 1);  // the title reloads it
    CHECK(!t.Unlocked("first_victory") && !t.Unlocked("first_spend"));
    s4.Step(t, 31, 442, 1);  // paid a demon
    CHECK(t.Unlocked("first_spend") && !t.Unlocked("first_victory"));
    s4.Step(t, 38, 442, 1);  // a battle won
    CHECK(t.Unlocked("first_victory"));
}

static void TestToast() {
    ach::Toaster q;
    CHECK(q.Frame(0, 1920, 1080).empty());
    q.Push("First");
    q.Push("A title far too long to fit on the card");
    const auto start = q.Frame(1000, 1920, 1080);  // slides in from the right edge
    const auto shown = q.Frame(1000 + 1000, 1920, 1080);
    CHECK(!shown.empty() && shown[0].kind == ui::DrawCmd::kFill);
    CHECK(start[0].x >= 1920 - 1 && shown[0].x + shown[0].w <= 1920 - 15 && shown[0].y + shown[0].h <= 1080 - 15);
    CHECK(shown[0].y > 1080 / 2 && shown[0].x > 1920 / 2);  // bottom-right
    CHECK(shown.back().kind == ui::DrawCmd::kText && shown.back().text == "First");
    const auto next = q.Frame(1000 + ach::Toaster::kShowMs, 1920, 1080);  // the queued one follows
    CHECK(next.back().text.size() == 23 && next.back().text.substr(20) == "...");
    q.Frame(1000 + 2 * ach::Toaster::kShowMs, 1920, 1080);
    CHECK(!q.Busy());
}

int main() {
    const fs::path dir = fs::temp_directory_path() / ("prm_ach_test_" + std::to_string(std::rand()));
    fs::remove_all(dir);
    TestShippedDefs();
    TestStore(dir);
    TestDetectors(dir);
    TestToast();
    fs::remove_all(dir);
    std::printf("test_achievements: %d checks passed\n", g_checks);
    return 0;
}
