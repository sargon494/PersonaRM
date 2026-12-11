// Step 1 of docs/CTR_ROADMAP.md: see prepare.h. The order of the steps and the tool detection follow
// smt4-recomp's tools/build (MIT, see THIRD_PARTY_NOTICES.md).
#include "ctr/prepare.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <iostream>
#include <sstream>
#include <vector>

#include "ctr/cartridge.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace personarm::ctr {

namespace {

#ifdef _WIN32
constexpr const char* kExe = ".exe";
#else
constexpr const char* kExe = "";
#endif

// Step weights in the total percent: the recompilation is most of the time.
constexpr int kWeights[kPrepareSteps] = {2, 1, 7, 70, 20};

std::string Hex16(uint64_t v) {
    char b[24];
    std::snprintf(b, sizeof b, "%016llX", static_cast<unsigned long long>(v));
    return b;
}

std::string HexHash(const Sha256Hash& h) {
    std::string s;
    char b[3];
    for (uint8_t x : h) { std::snprintf(b, sizeof b, "%02x", x); s += b; }
    return s;
}

std::string ReadText(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::ostringstream s;
    s << f.rdbuf();
    return s.str();
}

void SetEnv(const std::string& key, const std::string& value) {
#ifdef _WIN32
    _putenv_s(key.c_str(), value.c_str());
#else
    setenv(key.c_str(), value.c_str(), 1);
#endif
}

std::string GetEnv(const char* key) {
    const char* v = std::getenv(key);
    return v ? v : "";
}

/// Runs a program, passing each line of its output (stdout and stderr) to on_line. The exit code, or -1.
// shortcut: arguments are quoted as they are, so none may hold a '"' (ours are paths and fixed words).
int Run(const std::vector<std::string>& args, const std::function<void(const std::string&)>& on_line) {
    std::string cmd;
    for (const std::string& a : args) cmd += (cmd.empty() ? "\"" : " \"") + a + "\"";
    cmd += " 2>&1";
#ifdef _WIN32
    cmd = "\"" + cmd + "\"";  // cmd.exe /c takes off the outer pair and keeps the rest as it is
    FILE* p = _wpopen(fs::u8path(cmd).wstring().c_str(), L"r");
#else
    FILE* p = popen(cmd.c_str(), "r");
#endif
    if (!p) return -1;
    std::string line;
    char buf[4096];
    while (std::fgets(buf, sizeof buf, p)) {
        line += buf;
        if (line.back() != '\n') continue;
        while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
        on_line(line);
        line.clear();
    }
    if (!line.empty()) on_line(line);
#ifdef _WIN32
    return _pclose(p);
#else
    const int st = pclose(p);
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
#endif
}

/// A program's whole output, "" when it does not run or fails.
std::string Output(const std::vector<std::string>& args) {
    std::string out;
    const int rc = Run(args, [&](const std::string& l) { out += l + "\n"; });
    return rc == 0 ? out : "";
}

void Line(const std::string& s) { std::cout << s << std::endl; }

int Fail(const std::string& message) {
    std::cout.flush();
    std::cerr << "error: " << message << std::endl;
    return 1;
}

/// The first 64-bit gcc: on PATH, then where winget's WinLibs and MSYS2 put theirs. "" if none.
std::string FindGcc() {
#ifdef _WIN32
    const char sep = ';';
    const std::string name = "gcc.exe";
#else
    const char sep = ':';
    const std::string name = "gcc";
#endif
    std::vector<fs::path> dirs;
    std::stringstream path(GetEnv("PATH"));
    for (std::string d; std::getline(path, d, sep);) {
        d.erase(std::remove(d.begin(), d.end(), '"'), d.end());
        if (!d.empty()) dirs.push_back(fs::u8path(d));
    }
#ifdef _WIN32
    std::error_code ec;
    std::vector<fs::path> winlibs;
    const fs::path packages = fs::u8path(GetEnv("LOCALAPPDATA")) / "Microsoft" / "WinGet" / "Packages";
    if (!GetEnv("LOCALAPPDATA").empty())
        for (const auto& e : fs::directory_iterator(packages, ec))
            if (e.path().filename().u8string().find("WinLibs") != std::string::npos) winlibs.push_back(e.path() / "mingw64" / "bin");
    std::sort(winlibs.begin(), winlibs.end());
    dirs.insert(dirs.end(), winlibs.begin(), winlibs.end());
    for (const char* d : {"C:/msys64/ucrt64/bin", "C:/msys64/mingw64/bin"}) dirs.push_back(d);
#endif
    for (const fs::path& d : dirs) {
        const fs::path gcc = d / name;
        std::error_code e;
        if (!fs::is_regular_file(gcc, e)) continue;
        std::string lower = gcc.u8string();
        std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char ch) { return char(std::tolower(ch)); });
        if (lower.find("strawberry") != std::string::npos) continue;  // its linker is too old for current Rust
        const std::string machine = Output({gcc.u8string(), "-dumpmachine"});
#if defined(__x86_64__) || defined(_M_X64)
        if (machine.rfind("x86_64", 0) != 0) continue;
#else
        if (machine.empty()) continue;
#endif
        return gcc.u8string();
    }
    return "";
}

/// Checks git, Rust and gcc and hands them to every program run later. False with a message naming every
/// missing tool; each is also printed as "missing <git|rust|rust-gnu|gcc>" for a UI.
bool CheckTools(std::string* err) {
    std::vector<std::string> missing;
    auto miss = [&](const char* key, const std::string& why) {
        missing.push_back(key);
        *err += (err->empty() ? "" : "; ") + why;
    };
    err->clear();
    if (Output({"git", "--version"}).empty()) miss("git", "git was not found: install it from https://git-scm.com");
#ifdef _WIN32
    const bool rustup = !Output({"rustup", "--version"}).empty();  // before RUSTUP_TOOLCHAIN names a toolchain
    // The C side is built with MinGW-w64, so Rust must be its GNU toolchain; the user's default stays as it is.
    SetEnv("RUSTUP_TOOLCHAIN", "stable-x86_64-pc-windows-gnu");
    if (Output({"rustc", "-vV"}).find("host: x86_64-pc-windows-gnu") == std::string::npos || Output({"cargo", "--version"}).empty()) {
        if (rustup) miss("rust-gnu", "Rust's GNU toolchain was not found: run \"rustup toolchain install stable-x86_64-pc-windows-gnu\"");
        else miss("rust", "Rust was not found: install it from https://rustup.rs, then run \"rustup toolchain install stable-x86_64-pc-windows-gnu\"");
    }
#else
    if (Output({"rustc", "-vV"}).empty() || Output({"cargo", "--version"}).empty()) miss("rust", "Rust was not found: install it from https://rustup.rs");
#endif
    const std::string gcc = FindGcc();
#ifdef _WIN32
    if (gcc.empty()) miss("gcc", "no 64-bit gcc was found: install MinGW-w64 GCC, for example with \"winget install BrechtSanders.WinLibs.POSIX.UCRT\"");
#else
    if (gcc.empty()) miss("gcc", "gcc was not found: install it with your system's package manager");
#endif
    if (!missing.empty()) {
        for (const std::string& m : missing) Line("missing " + m);
        return false;
    }
    const fs::path dir = fs::u8path(gcc).parent_path();
    const fs::path ar = dir / (std::string("ar") + kExe);
    std::error_code ec;
    SetEnv("CC", gcc);
    SetEnv("AR", fs::is_regular_file(ar, ec) ? ar.u8string() : "ar");
#ifdef _WIN32
    SetEnv("PATH", dir.u8string() + ";" + GetEnv("PATH"));
    SetEnv("CARGO_TARGET_X86_64_PC_WINDOWS_GNU_LINKER", gcc);  // not a gcc that comes first on PATH
#else
    SetEnv("PATH", dir.u8string() + ":" + GetEnv("PATH"));
#endif
    Line("  C compiler: " + gcc);
    return true;
}

bool Done(const fs::path& stamp, const std::string& key) { return ReadText(stamp) == key; }

bool MarkDone(const fs::path& stamp, const std::string& key) {
    std::ofstream f(stamp, std::ios::binary);
    f << key;
    return bool(f);
}

int CountPackages(const fs::path& lock) {
    const std::string text = ReadText(lock);
    int n = 0;
    for (size_t at = 0; (at = text.find("[[package]]", at)) != std::string::npos; at += 11) ++n;
    return std::max(n, 1);
}

/// The files of the game crate, in a fixed order.
std::vector<fs::path> CrateFiles(const fs::path& game) {
    std::vector<fs::path> files = {"Cargo.toml", "Cargo.lock", "build.rs"};
    std::vector<fs::path> src;
    std::error_code ec;
    for (const auto& e : fs::recursive_directory_iterator(game / "src", ec))
        if (e.is_regular_file()) src.push_back(fs::relative(e.path(), game));
    std::sort(src.begin(), src.end());
    files.insert(files.end(), src.begin(), src.end());
    return files;
}

/// The .c files of games/smt4/overrides, in a fixed order.
std::vector<fs::path> OverrideFiles(const fs::path& game) {
    std::vector<fs::path> files;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(game / "overrides", ec))
        if (e.is_regular_file() && e.path().extension() == ".c") files.push_back(e.path());
    std::sort(files.begin(), files.end());
    return files;
}

/// Applies kCodePatches to the generated code*.c in `code`; the files it changed in `changed`.
bool PatchCode(const fs::path& code, std::vector<fs::path>* changed, std::string* err) {
    std::vector<fs::path> sources;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(code, ec)) {
        const std::string name = e.path().filename().u8string();
        if (name.rfind("code", 0) == 0 && e.path().extension() == ".c") sources.push_back(e.path());
    }
    std::sort(sources.begin(), sources.end());
    int applied = 0;
    for (const fs::path& f : sources) {
        std::string text = ReadText(f);
        bool touched = false;
        for (const CodePatch& p : kCodePatches) {
            if (text.find(p.anchor) == std::string::npos) continue;
            if (!ApplyCodePatch(&text, p, err)) { *err = f.filename().u8string() + ": " + *err; return false; }
            touched = true;
            ++applied;
        }
        if (!touched) continue;
        std::ofstream o(f, std::ios::binary);
        o << text;
        if (!o) { *err = "cannot write " + f.u8string(); return false; }
        changed->push_back(f);
    }
    if (applied != kCodePatchCount) { *err = "the recompiled code does not have every place the enhancements hook into"; return false; }
    return true;
}

void LowerPriority() {
#ifdef _WIN32
    SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);  // the tools started from here inherit it
#else
    if (nice(10) == -1) {}
#endif
}

} // namespace

// Adapted from smt4-recomp's tools/build/src/patch.rs (MIT). The hooks are in games/smt4/overrides.
const CodePatch kCodePatches[kCodePatchCount] = {
    {"hero EXP from a battle (0x0018CF84)", "/* 0018CF84 E0817000 */", "    uint32_t m = reg0_;",
     "    uint32_t m = smt4_boost_exp(ctx, reg0_);"},
    // boosted where it is loaded and written back: 0x0018D230 re-reads it through a pointer to undo the add
    {"demon EXP from a battle (0x0018D190)", "/* 0018D190 E5900000 */", "    uint32_t v = mem_read32(ctx, oa);",
     "    uint32_t v = smt4_boost_demon_exp(ctx, oa);"},
    {"widescreen: the perspective's aspect (0x002B761C)", "/* 002B761C E92D4010 */",
     "    { uint32_t base = reg13_, p = base - 8, fin = base - 8;",
     "    vfp1_ = smt4_widen_aspect(ctx, vfp1_);\n    { uint32_t base = reg13_, p = base - 8, fin = base - 8;"},
    {"widescreen: the camera's aspect (0x002C1FFC)", "/* 002C1FFC E92D4070 */",
     "    { uint32_t base = reg13_, p = base - 16, fin = base - 16;",
     "    vfp3_ = smt4_widen_aspect(ctx, vfp3_);\n    { uint32_t base = reg13_, p = base - 16, fin = base - 16;"},
    // r4 is the talk context, oa = r4 + 0x22A8 + index * 4
    {"easy recruit: a negotiation check (0x002F1298)", "/* 002F1298 E59002A8 */", "    uint32_t v = mem_read32(ctx, oa);",
     "    uint32_t v = smt4_talk_debug(ctx, (oa - reg4_ - 0x22A8u) >> 2, mem_read32(ctx, oa));"},
};

bool ApplyCodePatch(std::string* text, const CodePatch& p, std::string* err) {
    static const char* const kDecls =
        "extern uint32_t smt4_boost_exp(Context *ctx, uint32_t gain);\n"
        "extern uint32_t smt4_boost_demon_exp(Context *ctx, uint32_t address);\n"
        "extern uint32_t smt4_widen_aspect(Context *ctx, uint32_t bits);\n"
        "extern uint32_t smt4_talk_debug(Context *ctx, uint32_t index, uint32_t value);\n";
    const size_t at = text->find(p.anchor);
    if (at == std::string::npos) { *err = std::string(p.what) + ": " + p.anchor + " is not in the code"; return false; }
    const size_t body = at + std::strlen(p.anchor);
    const size_t end = std::min(text->find("/*", body), text->size());  // up to the next instruction
    const std::string window = text->substr(body, end - body);
    const size_t old_at = window.find(p.old_text);
    if (old_at == std::string::npos || window.find(p.old_text, old_at + 1) != std::string::npos) {
        *err = std::string(p.what) + ": the code after " + p.anchor + " is not the expected one";
        return false;
    }
    text->replace(body + old_at, std::strlen(p.old_text), p.new_text);
    if (text->find(kDecls) == std::string::npos) {
        const size_t first = text->find("\nvoid f_");
        if (first == std::string::npos) { *err = std::string(p.what) + ": no generated function in the file"; return false; }
        text->insert(first + 1, kDecls);
    }
    return true;
}

bool CheckImage(Cartridge& c, uint64_t title_id, std::string* err) {
    if (c.program_id != title_id) {
        *err = "this image is title " + Hex16(c.program_id) + " (" + c.exheader.name + "), not " + Hex16(title_id);
        return false;
    }
    if (!c.exheader_hash_ok) { *err = "the exheader's SHA-256 does not match: the image is damaged"; return false; }
    std::vector<uint8_t> d;
    for (const ExeFsFile& e : c.exefs)
        if (!c.ReadExeFsFile(e.name, &d, err)) return false;
    return c.ReadCode(&d, err);
}

std::string TomlString(const std::string& text, const std::string& key) {
    std::istringstream in(text);
    for (std::string line; std::getline(in, line);) {
        size_t at = line.find_first_not_of(" \t");
        if (at == std::string::npos || line.compare(at, key.size(), key) != 0) continue;
        at = line.find_first_not_of(" \t", at + key.size());
        if (at == std::string::npos || line[at] != '=') continue;
        at = line.find_first_not_of(" \t", at + 1);
        if (at == std::string::npos || line[at] != '"') continue;
        const size_t end = line.find('"', at + 1);
        if (end != std::string::npos) return line.substr(at + 1, end - at - 1);
    }
    return "";
}

int TotalPercent(int step, int step_percent) {
    step = std::clamp(step, 1, kPrepareSteps);
    step_percent = std::clamp(step_percent, 0, 100);
    int before = 0, all = 0;
    for (int i = 0; i < kPrepareSteps; ++i) {
        if (i < step - 1) before += kWeights[i];
        all += kWeights[i];
    }
    return (before * 100 + kWeights[step - 1] * step_percent) / all;
}

bool ParseCompiled(const std::string& line, int* done, int* total) {
    char extra = 0;
    return std::sscanf(line.c_str(), "compiled %d of %d %c", done, total, &extra) == 2 && *total > 0 && *done >= 0;
}

bool IsInside(const fs::path& path, const fs::path& dir) {
    auto norm = [](const fs::path& p) {
        std::string s = fs::absolute(p).lexically_normal().generic_u8string();
#ifdef _WIN32
        std::transform(s.begin(), s.end(), s.begin(), [](unsigned char ch) { return char(std::tolower(ch)); });
#endif
        if (s.size() > 1 && s.back() == '/') s.pop_back();
        return s;
    };
    const std::string p = norm(path), d = norm(dir);
    if (p == d) return true;
    const std::string prefix = d.back() == '/' ? d : d + "/";
    return p.compare(0, prefix.size(), prefix) == 0;
}

int Prepare(const PrepareOptions& o) {
    if (o.low_priority) LowerPriority();
    const fs::path image = fs::absolute(fs::u8path(o.image)).lexically_normal();
    const fs::path out = fs::absolute(fs::u8path(o.out)).lexically_normal();
    std::error_code ec;

    // games/smt4 sits in the PersonaRM folder, above where the tool is built (or the current folder).
    fs::path game;
    for (fs::path start : {fs::absolute(fs::u8path(o.self)).parent_path(), fs::current_path(ec)})
        for (fs::path d = start; game.empty() && !d.empty(); d = d.parent_path()) {
            if (fs::is_regular_file(d / "games" / "smt4" / "Cargo.toml", ec)) game = d / "games" / "smt4";
            if (d == d.parent_path()) break;
        }
    if (game.empty()) return Fail("games/smt4 was not found above personarm_ctr or the current folder");
    if (IsInside(out, image.parent_path())) return Fail("the output folder must not be in the image's folder; pick another one");
    if (IsInside(out, game.parent_path().parent_path())) return Fail("the output folder must be outside the PersonaRM folder");
    const std::string toml = ReadText(game / "Cargo.toml");
    const std::string url = TomlString(toml, "recompiler"), pin = TomlString(toml, "recompiler-commit");
    if (url.empty() || pin.empty()) return Fail((game / "Cargo.toml").u8string() + " does not name the recompiler and its commit");

    auto step = [](int n, const std::string& what) { Line("step " + std::to_string(n) + "/" + std::to_string(kPrepareSteps) + " " + what); };
    auto skip = [](int n, const std::string& what) { Line("skip " + std::to_string(n) + "/" + std::to_string(kPrepareSteps) + " " + what); };
    int shown = -1;
    auto progress = [&](int n, int pct) {
        if (pct == shown) return;
        shown = pct;
        Line("progress " + std::to_string(n) + "/" + std::to_string(kPrepareSteps) + " " + std::to_string(pct) + "% total " +
             std::to_string(TotalPercent(n, pct)) + "%");
    };
    // Runs a tool for step n, its lines indented, progress from what parse makes of each line.
    auto run = [&](int n, const std::vector<std::string>& args, const std::function<int(const std::string&)>& parse) {
        shown = -1;
        const int rc = Run(args, [&](const std::string& l) {
            Line("  " + l);
            const int pct = parse(l);
            if (pct >= 0) progress(n, pct);
        });
        if (rc == 0) return true;
        std::error_code e;
        const fs::space_info s = fs::space(out, e);
        if (!e && s.available < (1ull << 30)) Fail("the disk of " + out.u8string() + " is full");
        else Fail(fs::u8path(args[0]).filename().u8string() + " failed (exit code " + std::to_string(rc) + "), see the lines above");
        return false;
    };
    auto cargo_progress = [](const fs::path& lock) {
        const int total = CountPackages(lock);
        return [total, n = 0](const std::string& l) mutable {
            if (l.find_first_not_of(' ') == std::string::npos || l.compare(l.find_first_not_of(' '), 10, "Compiling ") != 0) return -1;
            return std::min(99, ++n * 100 / total);
        };
    };

    // 1. the image
    step(1, "checking the image");
    Cartridge c;
    std::string err;
    if (!c.Open(image.u8string(), &err)) return Fail(err.rfind(image.u8string(), 0) == 0 ? err : image.u8string() + ": " + err);
    if (!CheckImage(c, kSmt4TitleId, &err))
        return Fail(image.u8string() + ": " + err + " (Shin Megami Tensei IV, USA)");
    std::string code_hash;
    for (const ExeFsFile& e : c.exefs)
        if (e.name == ".code") code_hash = HexHash(e.hash);
    Line("  Shin Megami Tensei IV (USA), " + c.product_code + ", every hash ok");
    progress(1, 100);

    // What each step's result depends on: a step is redone when its key changes, and the keys chain.
    const fs::path recomp = out / "target" / "release" / (std::string("3dsrecomp") + kExe);
    const fs::path library = out / "port" / "code" / "librecomp.a";
    const fs::path exe = out / "target" / "release" / (std::string("smt4") + kExe);
    const std::string key3 = url + " " + pin;
    std::string key4 = key3 + "\n" + Hex16(c.program_id) + " " + code_hash;
    for (const fs::path& f : OverrideFiles(game)) key4 += "\n" + f.filename().u8string() + "\n" + ReadText(f);
    for (const CodePatch& p : kCodePatches) key4 += std::string("\n") + p.anchor + p.new_text;
    std::string crate = key4;
    for (const fs::path& f : CrateFiles(game)) crate += "\n" + f.generic_u8string() + "\n" + ReadText(game / f);
    const std::string key5 = HexHash(Sha256(reinterpret_cast<const uint8_t*>(crate.data()), crate.size()));
    const bool done3 = Done(out / "recompiler.done", key3) && fs::is_regular_file(recomp, ec);
    const bool done4 = Done(out / "recompile.done", key4) && fs::is_regular_file(library, ec);
    const bool done5 = Done(out / "program.done", key5) && fs::is_regular_file(exe, ec);

    // 2. tools and space
    if (done3 && done4 && done5) {
        skip(2, "checking the tools: nothing left to build");
    } else {
        step(2, "checking the tools and the free space");
        fs::create_directories(out, ec);
        if (ec) return Fail("cannot create " + out.u8string() + ": " + ec.message());
        const fs::space_info s = fs::space(out, ec);
        if (!ec && s.available < kPrepareFreeBytes)
            return Fail("not enough free space for " + out.u8string() + ": " + std::to_string(s.available >> 30) + " GB free, " +
                        std::to_string(kPrepareFreeBytes >> 30) + " GB needed");
        if (!CheckTools(&err)) return Fail(err);
        SetEnv("CARGO_TARGET_DIR", (out / "target").u8string());
        progress(2, 100);
    }

    // 3. the recompiler
    if (done3) {
        skip(3, "building the recompiler: already built");
    } else {
        step(3, "building the recompiler");  // no third-party name: the launcher shows this line to the player
        Line("  3dsrecomp " + pin);
        fs::remove(out / "recompiler.done", ec);
        const fs::path src = out / "3dsrecomp";
        auto none = [](const std::string&) { return -1; };
        if (!fs::is_directory(src / ".git", ec)) {
            fs::remove_all(src, ec);
            if (!run(3, {"git", "clone", "--quiet", url, src.u8string()}, none)) return 1;
        }
        if (Run({"git", "-C", src.u8string(), "checkout", "--quiet", pin}, [](const std::string&) {}) != 0 &&
            (!run(3, {"git", "-C", src.u8string(), "fetch", "--quiet", "origin"}, none) ||
             !run(3, {"git", "-C", src.u8string(), "checkout", "--quiet", pin}, none)))
            return 1;
        if (!run(3, {"cargo", "build", "--release", "--locked", "--manifest-path", (src / "Cargo.toml").u8string()}, cargo_progress(src / "Cargo.lock")))
            return 1;
        if (!fs::is_regular_file(recomp, ec)) return Fail("cargo did not build " + recomp.u8string());
        MarkDone(out / "recompiler.done", key3);
        progress(3, 100);
    }

    // 4. the game's code
    if (done4) {
        skip(4, "recompiling the game's code: already done");
    } else {
        step(4, "recompiling the game's code (20 to 30 minutes)");
        fs::remove(out / "recompile.done", ec);
        fs::remove_all(out / "port", ec);
        auto compiled = [](const std::string& l) {
            int d = 0, t = 0;
            return ParseCompiled(l, &d, &t) ? std::min(99, d * 100 / t) : -1;
        };
        if (!run(4, {recomp.u8string(), "port", image.u8string(), (out / "port").u8string(), "--name", "smt4", "--overrides",
                     (game / "overrides").u8string()}, compiled))
            return 1;
        if (!fs::is_regular_file(library, ec)) return Fail("3dsrecomp did not write " + library.u8string());
        // the enhancements' hooks at places that are not function entries: patch, recompile, replace in the archive
        std::vector<fs::path> patched;
        if (!PatchCode(library.parent_path(), &patched, &err)) return Fail(err);
        std::vector<std::string> archive = {GetEnv("AR"), "r", library.u8string()};
        auto none = [](const std::string&) { return -1; };
        for (const fs::path& f : patched) {
            const fs::path obj = fs::path(f).replace_extension(".o");
            Line("  patched " + f.filename().u8string());
            // the flags 3dsrecomp compiles its code with
            if (!run(4, {GetEnv("CC"), "-O2", "-ffp-contract=off", "-fno-math-errno", "-w", "-I", library.parent_path().u8string(), "-c",
                         f.u8string(), "-o", obj.u8string()}, none))
                return 1;
            archive.push_back(obj.u8string());
        }
        if (!run(4, archive, none)) return 1;
        MarkDone(out / "recompile.done", key4);
        progress(4, 100);
    }

    // 5. the program
    if (done5) {
        skip(5, "building the program: already built");
    } else {
        step(5, "building the program");
        fs::remove(out / "program.done", ec);
        const fs::path dst = out / "game";
        for (const fs::path& f : CrateFiles(game)) {
            fs::create_directories((dst / f).parent_path(), ec);
            fs::copy_file(game / f, dst / f, fs::copy_options::overwrite_existing, ec);
            if (ec) return Fail("cannot copy " + (game / f).u8string() + ": " + ec.message());
        }
        SetEnv("SMT4_CODE_DIR", library.parent_path().u8string());
        if (!run(5, {"cargo", "build", "--release", "--locked", "--manifest-path", (dst / "Cargo.toml").u8string()}, cargo_progress(dst / "Cargo.lock")))
            return 1;
        if (!fs::is_regular_file(exe, ec)) return Fail("cargo did not build " + exe.u8string());
        MarkDone(out / "program.done", key5);
        progress(5, 100);
    }
    Line("done " + exe.u8string());
    return 0;
}

} // namespace personarm::ctr
