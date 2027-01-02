#include "engine/gameplay_patches.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <functional>
#include <fstream>
#include <sstream>

#include "core/json_lite.h"
#include "core/logger.h"

namespace fs = std::filesystem;

namespace personarm {
namespace {

std::string Normalize(const std::string& s) {
    std::string out;
    for (char c : s)
        if (std::isalnum(static_cast<unsigned char>(c))) out += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return out;
}

std::vector<uint8_t> Le32(uint32_t v) {
    return {uint8_t(v), uint8_t(v >> 8), uint8_t(v >> 16), uint8_t(v >> 24)};
}

std::vector<uint8_t> Le32s(const uint32_t* w, size_t n) {
    std::vector<uint8_t> out;
    for (size_t i = 0; i < n; ++i) for (uint8_t b : Le32(w[i])) out.push_back(b);
    return out;
}

std::string Lower(const std::string& s) {
    std::string t;
    for (char c : s) t += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return t;
}

// Innocent Sin images (Engine::StateDiscId): same serial, different boot EXEs and code layouts (docs/INNOCENT_SIN.md).
constexpr const char* kIsRev1 = "SLPS02100#a031cd51abc89649";   // Redump (Japan) (Rev 1)
constexpr const char* kIsTr = "SLPS02100#345e424d62828ac2";     // fan-translated image

// `image` is a serial ("SLPS-02785", any punctuation) or Engine::StateDiscId ("<serial>#<boot EXE hash>").
// A site key without '#' matches every image of its serial; one with '#' only that boot EXE.
bool SiteMatches(const char* key, const std::string& image) {
    const std::string k = key;
    const size_t kh = k.find('#'), h = image.find('#');
    if (Normalize(image.substr(0, h)) != k.substr(0, kh)) return false;
    return kh == std::string::npos || (h != std::string::npos && Lower(image.substr(h + 1)) == k.substr(kh + 1));
}

} // namespace

bool ParseTextSpeed(const std::string& text, TextSpeed& out) {
    const std::string t = Lower(text);
    if (t == "normal") out = TextSpeed::Normal;
    else if (t == "fast") out = TextSpeed::Fast;
    else if (t == "instant") out = TextSpeed::Instant;
    else return false;
    return true;
}

const char* TextSpeedName(TextSpeed s) {
    return s == TextSpeed::Fast ? "fast" : s == TextSpeed::Instant ? "instant" : "normal";
}

bool ParseEncounterRate(const std::string& text, EncounterRate& out) {
    const std::string t = Lower(text);
    if (t == "normal") out = EncounterRate::Normal;
    else if (t == "reduced") out = EncounterRate::Reduced;
    else if (t == "none") out = EncounterRate::None;
    else return false;
    return true;
}

const char* EncounterRateName(EncounterRate r) {
    return r == EncounterRate::Reduced ? "reduced" : r == EncounterRate::None ? "none" : "normal";
}

bool ParseGameplayManifest(const std::string& manifest_json, GameplayOptions& out, std::string* err) {
    std::string e;
    auto json = JsonValue::Parse(manifest_json, &e);
    if (!json || !json->IsObject()) {
        if (err) *err = e.empty() ? "manifest is not a JSON object" : e;
        return false;
    }
    const JsonValue* gp = json->Find("gameplay");
    if (!gp) return true;
    if (!gp->IsObject()) { if (err) *err = "\"gameplay\" must be an object"; return false; }
    if (const JsonValue* ts = gp->Find("text_speed")) {
        if (!ts->IsString() || !ParseTextSpeed(ts->AsString(), out.text_speed)) {
            if (err) *err = "gameplay.text_speed must be \"normal\", \"fast\" or \"instant\"";
            return false;
        }
    }
    return true;
}

GameplayOptions LoadGameplayMods(const std::string& mods_dir, const std::string& serial) {
    struct Found { int priority; TextSpeed speed; };
    std::vector<Found> speeds;  // in folder-name order
    std::error_code ec;
    std::vector<fs::path> folders;
    for (fs::directory_iterator it(mods_dir, ec), end; !ec && it != end; it.increment(ec))
        if (it->is_directory(ec)) folders.push_back(it->path());
    std::sort(folders.begin(), folders.end());
    for (const fs::path& f : folders) {
        std::ifstream in(f / "manifest.json");
        if (!in) continue;
        std::stringstream ss;
        ss << in.rdbuf();
        std::string err;
        auto json = JsonValue::Parse(ss.str(), &err);
        if (!json || !json->IsObject()) continue;  // VramTextureHook::LoadMods already warns
        const JsonValue* list = json->Find("serial");
        if (list && list->IsArray() && !serial.empty()) {
            bool match = false;
            for (const auto& s : list->Items()) match = match || Normalize(s.AsString()) == Normalize(serial);
            if (!match) continue;
        }
        GameplayOptions o;
        if (!ParseGameplayManifest(ss.str(), o, &err)) {
            PRM_LOG_WARN("GAMEPLAY", "mod " + f.filename().string() + ": " + err);
            continue;
        }
        const JsonValue* gp = json->Find("gameplay");
        if (gp && gp->Find("text_speed")) speeds.push_back({int(json->NumberOr("priority", 0)), o.text_speed});
    }
    GameplayOptions result;
    // max_element keeps the first of equal priorities: the first folder name.
    if (!speeds.empty())
        result.text_speed = std::max_element(speeds.begin(), speeds.end(),
                                             [](const Found& a, const Found& b) { return a.priority < b.priority; })->speed;
    return result;
}

struct TextSpeedSite { const char* disc; uint32_t store_pc, store, global; };
static const TextSpeedSite kSites[] = {
    {"SLPS02785", 0x8001C6A0u, 0xACE60074u, 0x8007CF14u},   // JP Deluxe Pack, text_init 0x8001C678: sw a2,0x74(a3)
    {"SLUS01158", 0x8001C734u, 0xACE60074u, 0x8007E634u},   // US, text_init 0x8001C70C
    // Innocent Sin: text_init 0x8001B334 (translated 0x8001B634) keeps the delay at gp+0xC4: sw a2,0xc4(gp)
    {kIsRev1, 0x8001B358u, 0xAF8600C4u, 0x80078184u},       // gp 0x800780C0
    {kIsTr, 0x8001B658u, 0xAF8600C4u, 0x8007B254u},         // gp 0x8007B190
};

uint32_t TextSpeedGlobal(const std::string& image) {
    for (const auto& site : kSites) if (SiteMatches(site.disc, image)) return site.global;
    return 0;
}

TextWindowForce TextWindowFlags(const std::string& image, TextSpeed speed) {
    if (speed == TextSpeed::Normal) return {};
    // text_init's `sw a2,0x74(a3)`: a3 = the message state, whose first words are the window table.
    const bool ep = SiteMatches("SLPS02785", image) || SiteMatches("SLUS01158", image);
    const bool is = SiteMatches(kIsRev1, image) || SiteMatches(kIsTr, image);
    if (!ep && !is) return {};
    // IS: the same table and window flags (its print step tests them at 0x8001BC98), 0x48C past the delay
    // (0x80078610, translated 0x8007B6E0).
    return {ep ? TextSpeedGlobal(image) - 0x74 : TextSpeedGlobal(image) + 0x48C, speed == TextSpeed::Instant ? 0x40u : 0x20u};
}

void ForceTextWindows(const TextWindowForce& f, const std::function<uint32_t(uint32_t, int)>& read,
                      const std::function<void(uint32_t, uint32_t, int)>& write) {
    if (!f.bits) return;
    for (uint32_t i = 0; i < 10; ++i) {
        if (!read(f.table + 0x28 + i, 1)) continue;  // slot not open
        const uint32_t win = read(f.table + 4 * i, 4);
        if ((win & 0xFFE00003u) != 0x80000000u) continue;  // not a main-RAM pointer
        const uint32_t flags = read(win + 0x18, 4);
        if ((flags & f.bits) != f.bits) write(win + 0x18, flags | f.bits, 4);
    }
}

std::vector<GamePatch> BuildGamePatches(const std::string& image, const GameplayOptions& options) {
    std::vector<GamePatch> patches;
    // Disc 1: text_init stores the per-glyph delay with `sw a2,0x74(a3)` into a global, which
    // msg_win_create copies into each window (+54) and that into each text node
    // (docs/research/TEXT_SYSTEM.md TS-012). Overwrite it after every store. US addresses are the
    // same code shifted (docs/research/DISC_US_FORENSICS.md). Innocent Sin has the same text_init with the
    // global gp-relative; its window create copies it to +0x2A.
    auto unsupported = [&](const char* option, const char* value) {
        PRM_LOG_WARN("GAMEPLAY", std::string(option) + "=" + value + ": no patch for disc " +
                                     (image.empty() ? "(unrecognized)" : image) + ", ignored");
    };
    bool found = false;
    for (const auto& site : kSites) {
        if (!SiteMatches(site.disc, image) || options.text_speed == TextSpeed::Normal) continue;
        found = true;
        GamePatch g;
        g.name = std::string("text_speed=") + TextSpeedName(options.text_speed);
        g.trigger = site.global;
        g.only_if_nonzero = true;   // crt0 clears it to 0: leave that alone
        g.expect.push_back({site.store_pc, Le32(site.store)});  // text_init's store of this EXE
        // Never 0: with a button held both games divide by this delay to add letters (EP US 0x8001E290, IS 0x8001BB74,
        // translated 0x8001BE74), and by 0 that loops ~4 billion times (a freeze). Windows already open and EP's
        // messages (a control code writes window +0x36) keep their own delay: TextWindowFlags speeds those up.
        g.write = {site.global, Le32(1u)};
        patches.push_back(std::move(g));
    }
    if (options.text_speed != TextSpeed::Normal && !found) unsupported("text_speed", TextSpeedName(options.text_speed));

    // Disc 1 random encounters. The field overlay F0736 (slot 0x800AB000 JP, 0x800AF000 US) runs its encounter step once per
    // frame: s0 = distance walked this frame (word 0 below, lhu), halved when event flag 0xC12 is set
    // and doubled when 0xC13 is (words 3..14), then passed to the resident encounter roll (JP
    // 0x80017A04, US 0x800178BC). That adds it to the step accumulator (game state +0x10FC: JP
    // 0x8007E2E4, US 0x8007FA04) and rolls the zone's battle table each 512 units past 2048.
    // Scripted encounters take another path in the same function (s0 = 0x7FFF, untouched) and the
    // battle overlay F0789 calls the roll itself with constants, so both keep working. The patch
    // rewrites overlay code right after each load (trigger = its last word, so the whole range is in
    // RAM by then; other overlays loaded at that address fail the guard). With --recomp the patched
    // overlay fails its code hash and runs interpreted.
    // Innocent Sin: the dungeon field F92 (scene mode 0, also at 0x800AB000) has the same step at 0x800AB930, in
    // registers: v1 = distance (lhu at +4), halved when bit 30 of the flag word 0x8007C8EC (translated 0x8007F9BC)
    // is set and doubled when bit 31 is, then `jal` the roll (0x80016E48, translated 0x80017148; accumulator at
    // state +0x10E4, a roll each 512 units). Scripted encounters enter at +0x44 with v1 = 0x7FFF; the battle
    // overlay F1 calls the roll itself. Both untouched.
    struct Edit { uint32_t index, word; };
    struct EncounterSite { const char* disc; uint32_t base; std::vector<uint32_t> words; Edit none; std::vector<Edit> reduced; };
    static const Edit kEpNone = {0, 0x00008021u};  // addu s0,zero,zero: nothing walked, nothing rolled
    // Halve on every path: flag 0xC12 >>1 becomes >>2, flag 0xC13 <<1 becomes x1, else >>1.
    static const std::vector<Edit> kEpReduced = {
        {8, 0x00028483u},    // +0x20 sra s0,v0,18 (was 17)
        {11, 0x1440000Au},   // +0x2C bne v0,zero (was beq): flag 0xC13 skips the halving at +0x38
        {14, 0x00108043u}};  // +0x38 sra s0,s0,1 (was sll s0,s0,1)
    static const Edit kIsNone = {1, 0x00001821u};  // +0x04 addu v1,zero,zero (was lhu v1,<distance>)
    // Halve on every path: bit 30 >>1 becomes >>2, bit 31 <<1 becomes x1, else >>1.
    static const std::vector<Edit> kIsReduced = {
        {12, 0x00021C83u},   // +0x30 sra v1,v0,18 (was 17)
        {13, 0x04800008u},   // +0x34 bltz a0 (was bgez): bit 31 goes straight to the roll, the rest falls to +0x3C
        {16, 0x00031842u}};  // +0x40 srl v1,v1,1 (was sll v1,v1,1), in the delay slot of +0x3C's jump
    static const EncounterSite kEncounter[] = {
        {"SLPS02785", 0x800ABA5Cu, {0x9470A7C8, 0x00021182, 0x3042007F, 0x0C0091C4, 0xA4A21100, 0x10400003, 0x00101400,
                                    0x0802AEAC, 0x00028443, 0x0C0091C4, 0x24040C13, 0x1040000A, 0x3C02800D, 0x0802AEAD,
                                    0x00108040}, kEpNone, kEpReduced},
        {"SLUS01158", 0x800AFA5Cu, {0x9470E838, 0x00021182, 0x3042007F, 0x0C009271, 0xA4A21100, 0x10400003, 0x00101400,
                                    0x0802BEAC, 0x00028443, 0x0C009271, 0x24040C13, 0x1040000A, 0x3C02800D, 0x0802BEAD,
                                    0x00108040}, kEpNone, kEpReduced},
        {kIsRev1, 0x800AB930u, {0x94420000, 0x94638C48, 0x00021182, 0x3042007F, 0xA48210E8, 0x3C028008, 0x8C44C8EC,
                                0x3C024000, 0x00821024, 0x10400003, 0x00031400, 0x0802AE62, 0x00021C43, 0x04810008,
                                0x00000000, 0x0802AE62, 0x00031840, 0x3C028008, 0x24428980, 0x8C5010E4, 0x24037FFF,
                                0xAC4010E4, 0x00032400, 0x0C005B92, 0x00042403}, kIsNone, kIsReduced},
        {kIsTr, 0x800AB930u, {0x94420000, 0x94638C38, 0x00021182, 0x3042007F, 0xA48210E8, 0x3C028008, 0x8C44F9BC,
                              0x3C024000, 0x00821024, 0x10400003, 0x00031400, 0x0802AE62, 0x00021C43, 0x04810008,
                              0x00000000, 0x0802AE62, 0x00031840, 0x3C028008, 0x2442BA50, 0x8C5010E4, 0x24037FFF,
                              0xAC4010E4, 0x00032400, 0x0C005C52, 0x00042403}, kIsNone, kIsReduced},
    };
    found = false;
    for (const auto& site : kEncounter) {
        if (!SiteMatches(site.disc, image) || options.encounter_rate == EncounterRate::Normal) continue;
        found = true;
        GamePatch g;
        g.name = std::string("encounter_rate=") + EncounterRateName(options.encounter_rate);
        const uint32_t n = uint32_t(site.words.size());
        g.trigger = site.base + (n - 1) * 4;
        g.expect.push_back({site.base, Le32s(site.words.data(), n)});
        if (options.encounter_rate == EncounterRate::None) {
            g.write = {site.base + site.none.index * 4, Le32(site.none.word)};
        } else {
            // the guarded words from the first edit to the last, edited
            const uint32_t lo = site.reduced.front().index, hi = site.reduced.back().index;
            std::vector<uint32_t> w(site.words.begin() + lo, site.words.begin() + hi + 1);
            for (const Edit& e : site.reduced) w[e.index - lo] = e.word;
            g.write = {site.base + lo * 4, Le32s(w.data(), w.size())};
        }
        patches.push_back(std::move(g));
    }
    if (options.encounter_rate != EncounterRate::Normal && !found)
        unsupported("encounter_rate", EncounterRateName(options.encounter_rate));

    // Disc 1 movies: overlay F0000 (slot A: 0x80093000 JP, 0x80097000 US) plays STR movie a0 with skip
    // mode a1 (scene mode 10 passes game state +0x10CC/+0x10D0). Each frame of its loop dispatches on
    // the mode: 1 = Start, 2 = Cross, 3 = any button (pad edge bytes 0x80083860[] JP, 0x80084F80[]
    // US, bit 7 = pressed this frame; [14] = Start), 4 = countdown; 0 = no skip (the new game opening,
    // movie 1). A skip calls the stream stop (0x800935D0 JP) and takes the game's own "skipped" exit
    // (screen cleared, then back to the caller as at the end). Trigger = last guarded word.
    // Innocent Sin: the movie overlay is F137 (same slot); play_movie 0x800939FC dispatches on the mode in fp (1 Start,
    // 2 Cross, 3 any button; pad bytes 0x8007DC48[], translated 0x80080D18[]), the same layout.
    // Mode 0 is passed by the field event 0x800BCBD0 (game state +0x10B8; the event at 0x800BED84 plays movie 0x13 so).
    // The patch replaces the dispatch (words 0-3) with "not stopped yet: take the skip exit", so every movie ends on
    // its first frame whatever its mode. The stopped flag is the register the skip exit and the end both set to 1
    // (EP s6: `jal stop; addiu s6,zero,1`; IS s4).
    struct FmvSite { const char* disc; uint32_t base; uint32_t words[24]; uint32_t skip[4]; };
    static const FmvSite kFmv[] = {
        {"SLPS02785", 0x80093B48u, {0x24020002, 0x12A20016, 0x2AA20003, 0x10400005, 0x24020001, 0x12A2000A, 0x3C088008, 0x08024F0C,
                                    0x00000000, 0x24020003, 0x12A20016, 0x24020004, 0x12A20028, 0x00000000, 0x08024F0C, 0x00000000,
                                    0x25083860, 0x8102000E, 0x00000000, 0x30420080, 0x10400025, 0x00000000, 0x08024F0A, 0x00000000},
         {0x16C00039u, 0, 0x08024F0Au, 0}},  // bnez s6,0x80093C30; j 0x80093C28 (stop, s6 = 1)
        {"SLUS01158", 0x80097B48u, {0x24020002, 0x12A20016, 0x2AA20003, 0x10400005, 0x24020001, 0x12A2000A, 0x3C088008, 0x08025F0C,
                                    0x00000000, 0x24020003, 0x12A20016, 0x24020004, 0x12A20028, 0x00000000, 0x08025F0C, 0x00000000,
                                    0x25084F80, 0x8102000E, 0x00000000, 0x30420080, 0x10400025, 0x00000000, 0x08025F0A, 0x00000000},
         {0x16C00039u, 0, 0x08025F0Au, 0}},  // bnez s6,0x80097C30; j 0x80097C28
        {kIsRev1, 0x80093AF4u, {0x24020002, 0x13C20010, 0x2BC20003, 0x10400005, 0x24020001, 0x13C20008, 0x3C088008, 0x08024EDB,
                                0x00000000, 0x24020003, 0x13C2000C, 0x3C088008, 0x08024EDB, 0x00000000, 0x2508DC48, 0x8102000E,
                                0x08024ED7, 0x30420080, 0x3C088008, 0x2508DC48, 0x81020007, 0x08024ED7, 0x30420080, 0x8102DC48},
         {0x1680001Du, 0, 0x08024ED9u, 0}},  // bnez s4,0x80093B6C; j 0x80093B64 (stop, s4 = 1)
        {kIsTr, 0x80093AF4u, {0x24020002, 0x13C20010, 0x2BC20003, 0x10400005, 0x24020001, 0x13C20008, 0x3C088008, 0x08024EDB,
                              0x00000000, 0x24020003, 0x13C2000C, 0x3C088008, 0x08024EDB, 0x00000000, 0x25080D18, 0x8102000E,
                              0x08024ED7, 0x30420080, 0x3C088008, 0x25080D18, 0x81020007, 0x08024ED7, 0x30420080, 0x81020D18},
         {0x1680001Du, 0, 0x08024ED9u, 0}},
    };
    found = false;
    for (const auto& site : kFmv) {
        if (!SiteMatches(site.disc, image) || !options.skip_fmv) continue;
        found = true;
        GamePatch g;
        g.name = "skip_fmv";
        g.trigger = site.base + 23 * 4;
        g.expect.push_back({site.base, Le32s(site.words, 24)});
        g.write = {site.base, Le32s(site.skip, 4)};
        patches.push_back(std::move(g));
    }
    if (options.skip_fmv && !found) unsupported("skip_fmv", "true");
    return patches;
}

std::vector<GamePatch> BuildRevertPatches(const std::vector<GamePatch>& applied) {
    std::vector<GamePatch> out;
    for (const GamePatch& g : applied) {
        const uint32_t w0 = g.write.address, w1 = w0 + uint32_t(g.write.bytes.size());
        for (const GamePatch::Bytes& e : g.expect) {
            if (w0 < e.address || w1 > e.address + e.bytes.size()) continue;
            GamePatch r;
            r.name = "revert " + g.name;
            r.trigger = g.trigger;
            r.expect.push_back(g.write);
            r.write = {w0, std::vector<uint8_t>(e.bytes.begin() + (w0 - e.address), e.bytes.begin() + (w1 - e.address))};
            out.push_back(std::move(r));
            break;
        }
    }
    return out;
}

uint32_t SceneModeAddress(const std::string& image) {
    // Innocent Sin keeps it at state +0x1098; its scene table entry 2 is the battle overlay F1 (docs/INNOCENT_SIN.md).
    return SiteMatches("SLPS02785", image) ? 0x8007E298u : SiteMatches("SLUS01158", image) ? 0x8007F9B8u
         : SiteMatches(kIsRev1, image) ? 0x80079A18u : SiteMatches(kIsTr, image) ? 0x8007CAE8u : 0u;
}

P2StateAddrs P2StateAddresses(const std::string& image) {
    // money: the US disc's from published cheat codes, the others at the same distance from the game state; the party
    // records found in our own RAM dumps (HP / max HP, SP / max SP pairs every 0x54 bytes); the area word as --warp-map
    if (SiteMatches("SLPS02785", image)) return {0x80081C88u, 0x80082E74u, 0x8007E33Eu, 209};
    if (SiteMatches("SLUS01158", image)) return {0x800833A8u, 0x80084594u, 0x8007FA5Eu, 209};
    if (SiteMatches(kIsRev1, image)) return {0x8007C358u, 0x8007D460u, 0x80079A94u, 214};
    if (SiteMatches(kIsTr, image)) return {0x8007F428u, 0x80080530u, 0x8007CB64u, 214};
    return {};
}

} // namespace personarm
