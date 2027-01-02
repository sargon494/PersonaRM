// Gameplay options: manifest parsing (gameplay.text_speed), mod folder priority/serial, and the
// per-disc patch list. The engine side (store-triggered patches, guards, recompiled equivalence) is
// in test_recomp_engine.cpp.
#undef NDEBUG
#include <cstdio>
#include <filesystem>
#include <fstream>

#include "engine/gameplay_patches.h"

using namespace personarm;
namespace fs = std::filesystem;

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++g_fail; } } while (0)

static void WriteManifest(const fs::path& dir, const std::string& name, const std::string& json) {
    fs::create_directories(dir / name);
    std::ofstream(dir / name / "manifest.json") << json;
}

int main() {
    TextSpeed s = TextSpeed::Normal;
    CHECK(ParseTextSpeed("Fast", s) && s == TextSpeed::Fast);
    CHECK(ParseTextSpeed("instant", s) && s == TextSpeed::Instant);
    CHECK(!ParseTextSpeed("1.5", s) && s == TextSpeed::Instant);

    GameplayOptions o;
    std::string err;
    CHECK(ParseGameplayManifest(R"({"format":1,"gameplay":{"text_speed":"fast"}})", o, &err) && o.text_speed == TextSpeed::Fast);
    o = GameplayOptions{};
    CHECK(ParseGameplayManifest(R"({"priority":3})", o) && o.text_speed == TextSpeed::Normal);   // absent: untouched
    CHECK(!ParseGameplayManifest(R"({"gameplay":{"text_speed":"warp"}})", o, &err) && !err.empty());
    CHECK(!ParseGameplayManifest(R"({"gameplay":{"text_speed":1.5}})", o));
    CHECK(!ParseGameplayManifest(R"({"gameplay":7})", o));
    CHECK(!ParseGameplayManifest("{not json", o));

    // Mod folders: serial filter (any punctuation), highest priority wins, ties by folder name, bad ones skipped.
    const fs::path dir = fs::temp_directory_path() / "prm-gameplay-test";
    fs::remove_all(dir);
    WriteManifest(dir, "a_low", R"({"priority":1,"gameplay":{"text_speed":"fast"}})");
    WriteManifest(dir, "b_high", R"({"priority":5,"serial":["SLPS_027.85"],"gameplay":{"text_speed":"instant"}})");
    WriteManifest(dir, "c_other_disc", R"({"priority":9,"serial":["SLPS_027.86"],"gameplay":{"text_speed":"normal"}})");
    WriteManifest(dir, "d_bad", R"({"priority":99,"gameplay":{"text_speed":"warp"}})");
    WriteManifest(dir, "e_none", R"({"priority":99})");
    CHECK(LoadGameplayMods(dir.string(), "SLPS-02785").text_speed == TextSpeed::Instant);
    CHECK(LoadGameplayMods(dir.string(), "SLPS-02786").text_speed == TextSpeed::Normal);   // disc 2's mod wins there
    CHECK(LoadGameplayMods((dir / "missing").string(), "SLPS-02785").text_speed == TextSpeed::Normal);
    fs::remove_all(dir);
    WriteManifest(dir, "x", R"({"priority":2,"gameplay":{"text_speed":"fast"}})");
    WriteManifest(dir, "y", R"({"priority":2,"gameplay":{"text_speed":"instant"}})");
    CHECK(LoadGameplayMods(dir.string(), "").text_speed == TextSpeed::Fast);   // tie: first folder name
    fs::remove_all(dir);

    // Patch list: nothing by default or for other discs; disc 1 writes the global after text_init's store.
    GameplayOptions fast, instant;
    fast.text_speed = TextSpeed::Fast;
    instant.text_speed = TextSpeed::Instant;
    CHECK(BuildGamePatches("SLPS-02785", GameplayOptions{}).empty());
    CHECK(BuildGamePatches("SLPS-02786", fast).empty());
    CHECK(BuildGamePatches("", fast).empty());
    const auto pf = BuildGamePatches("SLPS_027.85", fast), pi = BuildGamePatches("SLPS-02785", instant);
    CHECK(pf.size() == 1 && pi.size() == 1);
    CHECK(pf[0].trigger == 0x8007CF14u && pf[0].write.address == 0x8007CF14u && pf[0].only_if_nonzero);
    // never 0, instant too: the game divides by it while a button is held (EP's speed comes from the window flags)
    CHECK((pf[0].write.bytes == std::vector<uint8_t>{1, 0, 0, 0}) && (pi[0].write.bytes == std::vector<uint8_t>{1, 0, 0, 0}));
    CHECK(pf[0].expect.size() == 1 && pf[0].expect[0].address == 0x8001C6A0u);
    const auto pu = BuildGamePatches("SLUS_011.58", fast);   // US disc 1: same code, shifted
    CHECK(pu.size() == 1 && pu[0].trigger == 0x8007E634u && pu[0].expect[0].address == 0x8001C734u);
    CHECK(BuildGamePatches("SLUS-01339", fast).empty());

    // Encounter rate: parse, and the field overlay code patch (trigger = last guarded word).
    EncounterRate r = EncounterRate::Normal;
    CHECK(ParseEncounterRate("Reduced", r) && r == EncounterRate::Reduced);
    CHECK(ParseEncounterRate("none", r) && r == EncounterRate::None);
    CHECK(!ParseEncounterRate("half", r) && r == EncounterRate::None);
    CHECK(std::string(EncounterRateName(EncounterRate::Reduced)) == "reduced");
    GameplayOptions none, reduced;
    none.encounter_rate = EncounterRate::None;
    reduced.encounter_rate = EncounterRate::Reduced;
    CHECK(BuildGamePatches("SLPS-02786", none).empty());
    CHECK(BuildGamePatches("", reduced).empty());
    const auto en = BuildGamePatches("SLPS-02785", none), er = BuildGamePatches("SLPS-02785", reduced);
    CHECK(en.size() == 1 && er.size() == 1);
    CHECK(en[0].trigger == 0x800ABA94u && en[0].expect.size() == 1 && en[0].expect[0].address == 0x800ABA5Cu &&
          en[0].expect[0].bytes.size() == 60);
    CHECK(en[0].write.address == 0x800ABA5Cu && (en[0].write.bytes == std::vector<uint8_t>{0x21, 0x80, 0, 0}));  // addu s0,zero,zero
    // reduced: words +0x20..+0x38, three of them changed (sra 18, bne, sra 1), the rest as guarded
    CHECK(er[0].write.address == 0x800ABA7Cu && er[0].write.bytes.size() == 28);
    const auto& eb = er[0].write.bytes;
    const auto& orig = er[0].expect[0].bytes;
    auto word = [](const std::vector<uint8_t>& b, size_t at) { return uint32_t(b[at] | b[at + 1] << 8 | b[at + 2] << 16 | uint32_t(b[at + 3]) << 24); };
    CHECK(word(eb, 0) == 0x00028483u && word(eb, 12) == 0x1440000Au && word(eb, 24) == 0x00108043u);
    for (size_t i : {4u, 8u, 16u, 20u}) CHECK(word(eb, i) == word(orig, 0x20 + i));
    CHECK(word(orig, 0) == 0x9470A7C8u && word(orig, 0x38) == 0x00108040u);
    const auto eu = BuildGamePatches("SLUS-01158", reduced);   // US: overlay linked at 0x800AF000
    CHECK(eu.size() == 1 && eu[0].trigger == 0x800AFA94u && eu[0].write.address == 0x800AFA7Cu);
    GameplayOptions both = fast;
    both.encounter_rate = EncounterRate::None;
    CHECK(BuildGamePatches("SLPS-02785", both).size() == 2);

    // Skip FMV: F0000's mode dispatch becomes "not stopped yet (s6): take the skip exit".
    GameplayOptions skip;
    skip.skip_fmv = true;
    CHECK(BuildGamePatches("SLPS-02786", skip).empty());
    const auto sj = BuildGamePatches("SLPS-02785", skip), su = BuildGamePatches("SLUS-01158", skip);
    CHECK(sj.size() == 1 && su.size() == 1 && sj[0].name == "skip_fmv");
    CHECK(sj[0].trigger == 0x80093BA4u && sj[0].expect[0].address == 0x80093B48u && sj[0].expect[0].bytes.size() == 96);
    CHECK(sj[0].write.address == 0x80093B48u && sj[0].write.bytes.size() == 16);
    CHECK(word(sj[0].write.bytes, 0) == 0x16C00039u && word(sj[0].write.bytes, 8) == 0x08024F0Au);  // bnez s6,+0xE8; j 0x80093C28
    CHECK(word(sj[0].write.bytes, 4) == 0 && word(sj[0].write.bytes, 12) == 0);                     // delay slots
    CHECK(word(sj[0].expect[0].bytes, 22 * 4) == 0x08024F0Au);   // the game's own Start skip jumps to the same exit
    CHECK(su[0].write.address == 0x80097B48u && word(su[0].write.bytes, 8) == 0x08025F0Au);   // US: slot 0x80097000
    CHECK(word(su[0].expect[0].bytes, 22 * 4) == 0x08025F0Au);

    // Battle flag: scene mode word per disc; mode 2 (field encounters store 0x1002) = battle overlay.
    CHECK(SceneModeAddress("SLPS_027.85") == 0x8007E298u && SceneModeAddress("SLUS-01158") == 0x8007F9B8u);
    CHECK(SceneModeAddress("SLPS-02786") == 0 && SceneModeAddress("") == 0);
    CHECK(IsBattleScene(0x1002) && IsBattleScene(2) && !IsBattleScene(0) && !IsBattleScene(4) && !IsBattleScene(0xA));

    // Live toggles: a revert puts the guarded original words back and guards on the patched ones; text speed has none.
    const auto rv = BuildRevertPatches(er), rn = BuildRevertPatches(sj);
    CHECK(rv.size() == 1 && rv[0].trigger == er[0].trigger && rv[0].write.address == er[0].write.address);
    CHECK(rv[0].write.bytes == std::vector<uint8_t>(orig.begin() + 0x20, orig.begin() + 0x3C) && rv[0].expect[0].bytes == eb);
    CHECK(rn.size() == 1 && word(rn[0].write.bytes, 0) == 0x24020002u && word(rn[0].expect[0].bytes, 0) == 0x16C00039u);
    CHECK(BuildRevertPatches(pf).empty() && BuildRevertPatches({}).empty());
    CHECK(TextSpeedGlobal("SLPS-02785") == 0x8007CF14u && TextSpeedGlobal("SLUS_011.58") == 0x8007E634u && TextSpeedGlobal("") == 0);

    // Image ids (Engine::StateDiscId): EP sites match any boot EXE hash of their serial.
    CHECK(BuildGamePatches("SLPS-02785#0123456789abcdef", fast).size() == 1 && SceneModeAddress("SLUS-01158#00") == 0x8007F9B8u);
    // Innocent Sin: per image only, never by serial alone (Rev 1 and the translated image differ in layout).
    const std::string r1 = "SLPS-02100#a031cd51abc89649", tr = "SLPS-02100#345e424d62828ac2";
    GameplayOptions all = fast;
    all.encounter_rate = EncounterRate::None;
    all.skip_fmv = true;
    CHECK(BuildGamePatches("SLPS-02100", all).empty() && BuildGamePatches("SLPS-02100#0000000000000000", all).empty());
    CHECK(SceneModeAddress("SLPS-02100") == 0 && TextSpeedGlobal("SLPS-02100") == 0);
    CHECK(SceneModeAddress(r1) == 0x80079A18u && SceneModeAddress(tr) == 0x8007CAE8u);
    CHECK(TextSpeedGlobal(r1) == 0x80078184u && TextSpeedGlobal(tr) == 0x8007B254u);
    const auto ir = BuildGamePatches(r1, all), it = BuildGamePatches(tr, all);
    CHECK(ir.size() == 3 && it.size() == 3);
    // text speed: text_init's `sw a2,0xc4(gp)`, the global gp+0xC4
    CHECK(ir[0].trigger == 0x80078184u && ir[0].only_if_nonzero && ir[0].expect[0].address == 0x8001B358u);
    CHECK((ir[0].expect[0].bytes == std::vector<uint8_t>{0xC4, 0x00, 0x86, 0xAF}) && (ir[0].write.bytes == std::vector<uint8_t>{1, 0, 0, 0}));
    CHECK(it[0].trigger == 0x8007B254u && it[0].expect[0].address == 0x8001B658u);
    // text instant writes 1 on IS, never 0: the game divides by the delay while a button is held (a freeze)
    GameplayOptions inst;
    inst.text_speed = TextSpeed::Instant;
    for (const std::string& id : {r1, tr})
        CHECK((BuildGamePatches(id, inst)[0].write.bytes == std::vector<uint8_t>{1, 0, 0, 0}));
    // encounters: F92 step at 0x800AB930 (25 words), none zeroes the distance load at +4
    CHECK(ir[1].trigger == 0x800AB990u && ir[1].expect[0].address == 0x800AB930u && ir[1].expect[0].bytes.size() == 100);
    CHECK(ir[1].write.address == 0x800AB934u && word(ir[1].write.bytes, 0) == 0x00001821u);
    CHECK(word(ir[1].expect[0].bytes, 4) == 0x94638C48u && word(it[1].expect[0].bytes, 4) == 0x94638C38u);   // lhu v1,<distance>
    GameplayOptions ired;
    ired.encounter_rate = EncounterRate::Reduced;
    const auto irr = BuildGamePatches(r1, ired);
    CHECK(irr.size() == 1 && irr[0].write.address == 0x800AB960u && irr[0].write.bytes.size() == 20);
    CHECK(word(irr[0].write.bytes, 0) == 0x00021C83u && word(irr[0].write.bytes, 4) == 0x04800008u &&
          word(irr[0].write.bytes, 16) == 0x00031842u);
    CHECK(word(irr[0].write.bytes, 8) == 0 && word(irr[0].write.bytes, 12) == 0x0802AE62u);   // as guarded
    const auto irv = BuildRevertPatches(irr);
    CHECK(irv.size() == 1 && word(irv[0].write.bytes, 0) == 0x00021C43u && word(irv[0].write.bytes, 16) == 0x00031840u);
    // skip movies: F137's dispatch (0x80093AF4) becomes "not stopped yet (s4): take the skip exit 0x80093B64"
    CHECK(ir[2].trigger == 0x80093B50u && ir[2].write.address == 0x80093AF4u && word(ir[2].write.bytes, 0) == 0x1680001Du &&
          word(ir[2].write.bytes, 8) == 0x08024ED9u);
    CHECK(word(ir[2].expect[0].bytes, 7 * 4) == 0x08024EDBu && word(ir[2].expect[0].bytes, 14 * 4) == 0x2508DC48u);
    CHECK(word(it[2].expect[0].bytes, 14 * 4) == 0x25080D18u && it[2].write.address == 0x80093AF4u);

    // Text speed: the open message windows get the game's own fast-reveal flag each frame (messages set their delay).
    CHECK(TextWindowFlags("SLUS-01158", TextSpeed::Normal).bits == 0 && TextWindowFlags(r1, TextSpeed::Normal).bits == 0);
    const TextWindowForce tr1 = TextWindowFlags(r1, TextSpeed::Instant), ttr = TextWindowFlags("SLPS-02100#345e424d62828ac2", TextSpeed::Fast);
    CHECK(tr1.table == 0x80078610u && tr1.bits == 0x40u && ttr.table == 0x8007B6E0u && ttr.bits == 0x20u);
    CHECK(TextWindowFlags("SLPS-02100", TextSpeed::Instant).bits == 0);   // unknown image: untouched
    CHECK(TextWindowFlags("SLPS-02786", TextSpeed::Fast).bits == 0);
    const TextWindowForce tu = TextWindowFlags("SLUS-01158#a3e55705eec9f1e5", TextSpeed::Fast);
    const TextWindowForce tj = TextWindowFlags("SLPS-02785", TextSpeed::Instant);
    CHECK(tu.table == 0x8007E5C0u && tu.bits == 0x20u && tj.table == 0x8007CEA0u && tj.bits == 0x40u);
    {
        std::vector<uint8_t> ram(0x200000, 0);
        auto rd = [&](uint32_t a, int n) { uint32_t v = 0; for (int i = 0; i < n; ++i) v |= uint32_t(ram[(a & 0x1FFFFF) + i]) << (8 * i); return v; };
        int writes = 0;
        auto wr = [&](uint32_t a, uint32_t v, int n) { ++writes; for (int i = 0; i < n; ++i) ram[(a & 0x1FFFFF) + i] = uint8_t(v >> (8 * i)); };
        const uint32_t t = 0x7E5C0;
        auto put = [&](uint32_t a, uint32_t v) { for (int i = 0; i < 4; ++i) ram[a + i] = uint8_t(v >> (8 * i)); };
        put(t + 0, 0x801B49B8u); ram[t + 0x28] = 1;               // window 0 open
        put(0x1B49B8 + 0x18, 0x1u);
        put(t + 4, 0x801B5000u);                                  // window 1 closed: untouched
        put(t + 8, 0x00FFFFFFu); ram[t + 0x2A] = 1;               // open byte but no pointer: untouched
        ForceTextWindows(tu, rd, wr);
        CHECK(rd(0x801B49D0u, 4) == 0x21u && rd(0x801B5018u, 4) == 0 && writes == 1);
        ForceTextWindows(tu, rd, wr);   // already set: no write
        CHECK(writes == 1);
        ForceTextWindows(TextWindowForce{}, rd, wr);
        CHECK(writes == 1);
    }

    std::printf("test_gameplay_patches: %d failures\n", g_fail);
    return g_fail == 0 ? 0 : 1;
}
