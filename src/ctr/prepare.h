#pragma once

// Milestone 0 of docs/CTR_RUNTIME.md: turns the player's own decrypted Shin Megami Tensei IV or IV: Apocalypse image (kCtrTitles) into
// a library of native code on their PC, in seconds and with nothing to install. `personarm_ctr prepare <image>
// --out <dir>` checks the image (cartridge.h), has the recompiler shipped next to personarm_ctr write the game's
// code as C, and compiles that C in-process with libtcc (the TinyCC Persona 2 uses) into <dir>/smt4.dll (.so),
// with our own recomp.h (src/ctr/recomp.h). The game program shipped next to it runs that library with
// `--recompiled <library>`. The enhancements (games/smt4/overrides, kCodePatches) are compiled in always and
// stay off until the launcher turns them on with a cheat (docs/CTR_ROADMAP.md, step 3). A second run with the
// same image, recompiler, header, compiler and enhancements skips everything (CacheKey).
//
// Output lines a UI can parse, one per line on stdout:
//   step <n>/<m> <what>              a step starts
//   skip <n>/<m> <what>              a step was already done
//   progress <n>/<m> <pct>% total <pct>%
//   done <path of the library>
// Errors: "error: <message>" on stderr, exit code 1. The recompiler's own output is passed on indented by two spaces.

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace personarm::ctr {

class Cartridge;

constexpr uint64_t kSmt4TitleId = 0x00040000000E5C00ull;

/// The images prepare takes. Only the USA release gets the enhancements: games/smt4/overrides and kCodePatches
/// are at its addresses, so the others are prepared without them (docs/CTR_ROADMAP.md, step 5).
struct CtrTitle {
    uint64_t id;
    const char* name;
    bool enhancements;
};
constexpr CtrTitle kCtrTitles[] = {
    {kSmt4TitleId, "Shin Megami Tensei IV (USA)", true},
    {0x0004000000088A00ull, "Shin Megami Tensei IV (Japan)", false},
    {0x000400000019A200ull, "Shin Megami Tensei IV: Apocalypse (USA)", false},
    {0x00040000001A6B00ull, "Shin Megami Tensei IV: Apocalypse (Europe)", false},
};
/// The entry of kCtrTitles with that id, or nullptr.
inline const CtrTitle* FindCtrTitle(uint64_t id) {
    for (const CtrTitle& t : kCtrTitles)
        if (t.id == id) return &t;
    return nullptr;
}
constexpr int kPrepareSteps = 3;
constexpr uint64_t kPrepareFreeBytes = 1ull << 30;  // the C (194 MiB) and the library (150 MB), with room

/// src/ctr/recomp.h (NUL-terminated) and the recompiler's commit from games/smt4/Cargo.toml, both built in.
extern const unsigned char kRecompHeader[];
extern const char kRecompilerCommit[];

/// Checks the opened image is the given title with every hash ok (exheader, ExeFS files, .code).
bool CheckImage(Cartridge& c, uint64_t title_id, std::string* err);

/// Overall percent of the preparation, from the step (1-based) and that step's own percent.
int TotalPercent(int step, int step_percent);

/// Whether `path` is `dir` or inside it (lexically, after making both absolute and normal).
bool IsInside(const std::filesystem::path& path, const std::filesystem::path& dir);

/// What the library depends on, as a hex SHA-256: the title and its .code hash, the recompiler's commit, our
/// recomp.h, the compiler, the code patches, the overrides (file name, text) and the hints.
std::string CacheKey(uint64_t title_id, const std::string& code_hash, const std::vector<std::pair<std::string, std::string>>& overrides,
                     const std::vector<uint32_t>& hints = {});

/// Hints: entry points the recompiler's analysis did not find (code reached only through a function pointer, a
/// jump table or a return), which the runtime met at run time. One hex address a line, odd for Thumb, '#'
/// comments: the recompiler's format. The runtime adds them to `smt4.hints` next to the library (where Zakuro
/// writes its own); the next preparation hands them to the recompiler, so they become recompiled functions.
constexpr const char* kHintsFile = "smt4.hints";
/// The addresses in a hints file, sorted and unique; none when there is no file.
std::vector<uint32_t> ReadHints(const std::filesystem::path& file);
/// Adds `found` to the file, keeping what it has; writes only when one is new. True when it wrote.
bool AddHints(const std::filesystem::path& file, const std::vector<uint32_t>& found);

/// A change to the recompiled C at an instruction that is not a function entry, which an override cannot
/// reach: it routes a value through a hook of games/smt4/overrides. Anchored on the "/* ADDRESS OPCODE */"
/// comment 3dsrecomp writes before each instruction; `old_text` must be there exactly once before the next one.
struct CodePatch {
    const char* what;
    const char* anchor;
    const char* old_text;
    const char* new_text;
};
constexpr int kCodePatchCount = 9;
extern const CodePatch kCodePatches[kCodePatchCount];

/// Applies one patch to a generated file's text and declares the hooks before its first function. False with
/// a message when the anchor or the code after it is not as expected (another recompiler version).
bool ApplyCodePatch(std::string* text, const CodePatch& p, std::string* err);

/// The recompiler's C with each instruction's temporaries folded into the statements that use them, which TinyCC
/// (every variable in memory) runs faster: the same operations in the same order. Blocks it does not understand
/// stay as they are.
std::string SimplifyGeneratedC(const std::string& text);

/// Compiles the generated C in `dir` (*.c, then hand/*.c) with libtcc into `library`, a DLL / .so: writes
/// our recomp.h (and the C library headers it stands for) into `dir` first, applies kCodePatches in memory
/// (how many it applied in `patched`; none when `code_patches` is false), reports percent done. False with a
/// message on any error, or when this build has no libtcc.
bool CompileGameCode(const std::filesystem::path& dir, const std::filesystem::path& library, int* patched,
                     const std::function<void(int)>& progress, std::string* err, bool code_patches = true);

struct PrepareOptions {
    std::string image;
    std::string out;
    bool low_priority = false;
    bool keep_c = false;  // keep <out>/c, the generated C (194 MiB), after a successful compile
    std::string self;     // argv[0]: the recompiler and games/smt4/overrides are found from where the tool is
};

/// Runs the whole preparation. 0 when the library is ready, 1 on error.
int Prepare(const PrepareOptions& options);

/// personarm_ctr as the recompiler's C compiler (PRM_CTR_NO_CC set): answers --version and compiles nothing,
/// so the recompiler only writes the C; CompileGameCode compiles it. Exit code.
int NoCompiler(int argc, char** argv);

} // namespace personarm::ctr
