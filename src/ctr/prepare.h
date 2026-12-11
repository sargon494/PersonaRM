#pragma once

// Step 1 of docs/CTR_ROADMAP.md: turns the player's own decrypted Shin Megami Tensei IV (USA) image into a
// native program on their PC. `personarm_ctr prepare <image> --out <dir>` checks the image (cartridge.h),
// checks the tools (git, Rust's GNU toolchain on Windows, a 64-bit gcc) and the free space, builds 3dsrecomp
// at the commit pinned in games/smt4/Cargo.toml, recompiles the game's code with it and builds the game
// crate (games/smt4) against Zakuro. Everything goes under <dir>; finished steps are skipped on a re-run.
// The enhancements (games/smt4/overrides, kCodePatches) are compiled in always and stay off until the
// launcher turns them on with a cheat (docs/CTR_ROADMAP.md, step 3).
//
// Output lines a UI can parse, one per line on stdout:
//   step <n>/<m> <what>              a step starts
//   skip <n>/<m> <what>              a step was already done
//   progress <n>/<m> <pct>% total <pct>%
//   done <path of the program>
//   missing <git|rust|rust-gnu|gcc>  a tool step 2 needs is not installed (one line each, before the error)
// Errors: "error: <message>" on stderr, exit code 1. The tools' own output is passed on indented by two spaces.

#include <cstdint>
#include <filesystem>
#include <string>

namespace personarm::ctr {

class Cartridge;

constexpr uint64_t kSmt4TitleId = 0x00040000000E5C00ull;
constexpr int kPrepareSteps = 5;
constexpr uint64_t kPrepareFreeBytes = 8ull << 30;  // refused below this

/// Checks the opened image is the given title with every hash ok (exheader, ExeFS files, .code).
bool CheckImage(Cartridge& c, uint64_t title_id, std::string* err);

/// The value of `key = "value"` in a TOML file's text (the first such line), or "".
std::string TomlString(const std::string& text, const std::string& key);

/// Overall percent of the preparation, from the step (1-based) and that step's own percent.
int TotalPercent(int step, int step_percent);

/// Reads "compiled <n> of <m>" (3dsrecomp's progress line). False for any other line.
bool ParseCompiled(const std::string& line, int* done, int* total);

/// Whether `path` is `dir` or inside it (lexically, after making both absolute and normal).
bool IsInside(const std::filesystem::path& path, const std::filesystem::path& dir);

/// A change to the recompiled C at an instruction that is not a function entry, which an override cannot
/// reach: it routes a value through a hook of games/smt4/overrides. Anchored on the "/* ADDRESS OPCODE */"
/// comment 3dsrecomp writes before each instruction; `old_text` must be there exactly once before the next one.
struct CodePatch {
    const char* what;
    const char* anchor;
    const char* old_text;
    const char* new_text;
};
constexpr int kCodePatchCount = 5;
extern const CodePatch kCodePatches[kCodePatchCount];

/// Applies one patch to a generated file's text and declares the hooks before its first function. False with
/// a message when the anchor or the code after it is not as expected (another recompiler version).
bool ApplyCodePatch(std::string* text, const CodePatch& p, std::string* err);

struct PrepareOptions {
    std::string image;
    std::string out;
    bool low_priority = false;
    std::string self;  // argv[0], to find games/smt4 from where the tool is
};

/// Runs the whole preparation. 0 when the program is ready, 1 on error.
int Prepare(const PrepareOptions& options);

} // namespace personarm::ctr
