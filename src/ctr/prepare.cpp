// Milestone 0 of docs/CTR_RUNTIME.md: see prepare.h. The code patches are adapted from smt4-recomp (MIT, see
// THIRD_PARTY_NOTICES.md).
#include "ctr/prepare.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>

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

#ifdef PRM_HAVE_TCC
#include "libtcc.h"
#include "native_prep.h"  // AddGnuStackHeader
#else
#define PRM_TCC_COMMIT "none"
#endif

namespace fs = std::filesystem;

namespace personarm::ctr {

namespace {

#ifdef _WIN32
constexpr const char* kExe = ".exe";
constexpr const char* kLibrary = "smt4.dll";
#else
constexpr const char* kExe = "";
constexpr const char* kLibrary = "smt4.so";
#endif

// Step weights in the total percent: writing the C and compiling it are nearly all of it.
constexpr int kWeights[kPrepareSteps] = {2, 55, 43};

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

bool WriteText(const fs::path& p, const std::string& text) {
    std::ofstream f(p, std::ios::binary);
    f << text;
    return bool(f);
}

void SetEnv(const std::string& key, const std::string& value) {
#ifdef _WIN32
    _putenv_s(key.c_str(), value.c_str());
#else
    setenv(key.c_str(), value.c_str(), 1);
#endif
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

void Line(const std::string& s) { std::cout << s << std::endl; }

int Fail(const std::string& message) {
    std::cout.flush();
    std::cerr << "error: " << message << std::endl;
    return 1;
}

/// This program's own path (the recompiler runs it as its C compiler, so it must be whole).
fs::path SelfPath(const std::string& argv0) {
#ifdef _WIN32
    wchar_t buf[32768];
    const DWORD n = GetModuleFileNameW(nullptr, buf, 32768);
    if (n > 0 && n < 32768) return fs::path(std::wstring(buf, n));
#else
    std::error_code ec;
    const fs::path p = fs::read_symlink("/proc/self/exe", ec);
    if (!ec) return p;
#endif
    return fs::absolute(fs::u8path(argv0));
}

/// The .c files of games/smt4/overrides, in a fixed order.
std::vector<fs::path> OverrideFiles(const fs::path& overrides) {
    std::vector<fs::path> files;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(overrides, ec))
        if (e.is_regular_file() && e.path().extension() == ".c") files.push_back(e.path());
    std::sort(files.begin(), files.end());
    return files;
}

void LowerPriority() {
#ifdef _WIN32
    SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);  // the recompiler started from here inherits it
#else
    if (nice(10) == -1) {}
#endif
}

#ifdef PRM_HAVE_TCC
struct TccErrors { std::string text; int count = 0; };
void OnTccError(void* opaque, const char* msg) {
    auto* e = static_cast<TccErrors*>(opaque);
    if (e->count++ < 5) e->text += std::string(msg) + "\n";
}

// What -nostdlib leaves out and the code needs: sqrtss / sqrtsd (the generated code's sqrtf and sqrt, exact as
// the C library's), the memcpy / memset / memmove TinyCC calls for struct copies, and on Win64 __chkstk for
// frames of 4 KB or more (TinyCC's own win32/lib/chkstk.S, x86_64 part, as tools/personarm_native) and the
// DLL's entry point, which does nothing.
const char* const kSupport =
    "typedef unsigned long long size_t;\n"
    "__asm__(\".globl prm_sqrtf\\nprm_sqrtf:\\n .byte 0xf3,0x0f,0x51,0xc0\\n ret\\n"
    ".globl prm_sqrt\\nprm_sqrt:\\n .byte 0xf2,0x0f,0x51,0xc0\\n ret\\n\");\n"
    "void *memcpy(void *d, const void *s, size_t n) { unsigned char *a = d; const unsigned char *b = s; while (n--) *a++ = *b++; return d; }\n"
    "void *memset(void *d, int c, size_t n) { unsigned char *a = d; while (n--) *a++ = (unsigned char)c; return d; }\n"
    "void *memmove(void *d, const void *s, size_t n) { unsigned char *a = d; const unsigned char *b = s;\n"
    "  if (a < b) while (n--) *a++ = *b++; else { a += n; b += n; while (n--) *--a = *--b; } return d; }\n"
    // the free camera's hook, which the runtime sets where it has one (src/ctr/runtime/loader.cpp)
#ifdef _WIN32
    "__declspec(dllexport)\n"
#endif
    "void (*smt4_camera_hook)(void *, unsigned) = 0;\n"
    "void smt4_camera(void *ctx, unsigned address) { if (smt4_camera_hook) smt4_camera_hook(ctx, address); }\n"
#ifdef _WIN32
    "int _dllstart(void *dll, unsigned long reason, void *reserved) { (void)dll; (void)reason; (void)reserved; return 1; }\n"
    "__asm__(\".globl __chkstk\\n__chkstk:\\n xchg (%rsp),%rbp\\n push %rbp\\n lea 8(%rsp),%rbp\\n"
    " push %rcx\\n mov %rbp,%rcx\\n movslq %eax,%rax\\nprm_chkstk_loop:\\n sub $4096,%rcx\\n"
    " test %rax,(%rcx)\\n sub $4096,%rax\\n cmp $4096,%rax\\n jge prm_chkstk_loop\\n sub %rax,%rcx\\n"
    " test %rax,(%rcx)\\n mov %rsp,%rax\\n mov %rcx,%rsp\\n mov (%rax),%rcx\\n jmp *8(%rax)\\n\");\n"
#endif
    ;

/// Changes the current folder for its lifetime: TinyCC opens files with the C library's narrow functions, so
/// it is given names relative to the generated folder, never a whole path that may not be ASCII.
struct InFolder {
    fs::path old;
    explicit InFolder(const fs::path& dir, std::error_code& ec) : old(fs::current_path(ec)) { if (!ec) fs::current_path(dir, ec); }
    ~InFolder() { std::error_code e; fs::current_path(old, e); }
};
#endif

} // namespace

// Adapted from smt4-recomp's tools/build/src/patch.rs (MIT). The hooks are in games/smt4/overrides, the camera's in kSupport.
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
    // the free camera (camera.h): at instructions rather than around the functions, which a budget stop may leave midway
    {"free camera: the field's controls (0x002D1DA0)", "/* 002D1DA0 E92D4FF0 */",
     "    { uint32_t base = reg13_, p = base - 36, fin = base - 36;",
     "    smt4_camera(ctx, 0x002D1DA0u);\n    { uint32_t base = reg13_, p = base - 36, fin = base - 36;"},
    {"free camera: their end (0x002D27EC)", "/* 002D27EC E28DD01C */",
     "    uint32_t b = 0x0000001Cu;",
     "    uint32_t b = 0x0000001Cu;\n    smt4_camera(ctx, 0x002D27ECu);"},
    {"free camera: the walk controls' end (0x00264638)", "/* 00264638 ECBD8B04 */",
     "    { uint32_t base = reg13_, p = base;",
     "    smt4_camera(ctx, 0x00264638u);\n    { uint32_t base = reg13_, p = base;"},
    {"free camera: the camera's placing (0x00276CAC)", "/* 00276CAC E92D43F0 */",
     "    { uint32_t base = reg13_, p = base - 28, fin = base - 28;",
     "    smt4_camera(ctx, 0x00276CACu);\n    { uint32_t base = reg13_, p = base - 28, fin = base - 28;"},
};

bool ApplyCodePatch(std::string* text, const CodePatch& p, std::string* err) {
    static const char* const kDecls =
        "extern uint32_t smt4_boost_exp(Context *ctx, uint32_t gain);\n"
        "extern uint32_t smt4_boost_demon_exp(Context *ctx, uint32_t address);\n"
        "extern uint32_t smt4_widen_aspect(Context *ctx, uint32_t bits);\n"
        "extern uint32_t smt4_talk_debug(Context *ctx, uint32_t index, uint32_t value);\n"
        "extern void smt4_camera(Context *ctx, uint32_t address);\n";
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

// -- the generated C made easier on TinyCC ------------------------------------------------------------------------

namespace {
// TinyCC keeps every named variable in memory and inlines nothing, so the recompiler's one-instruction blocks,
// "{ uint32_t b = 0x10u; uint32_t a = reg0_; uint32_t r = a + b; reg0_ = r; }", are a chain of stores and loads
// each waiting on the one before. Folding the temporaries into the statements that use them leaves one load and
// one store ("reg0_ = (reg0_ + 0x10u);"): the same C, the same evaluation order of anything with side effects.
struct Stmt {
    enum Kind { kDecl, kAssign, kCall } kind;
    std::string name, expr;  // kDecl: the temporary; kAssign: the variable assigned
};

bool IsIdentStart(char c) { return std::isalpha(static_cast<unsigned char>(c)) || c == '_'; }
bool IsIdentChar(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; }
bool IsIdent(const std::string& s) {
    if (s.empty() || !IsIdentStart(s[0])) return false;
    for (char c : s) if (!IsIdentChar(c)) return false;
    return true;
}
std::string Trim(const std::string& s) {
    const size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}
// Splits at `sep` outside parentheses and brackets.
std::vector<std::string> SplitTop(const std::string& s, char sep) {
    std::vector<std::string> out;
    int depth = 0;
    size_t from = 0;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '(' || s[i] == '[') ++depth;
        else if (s[i] == ')' || s[i] == ']') --depth;
        else if (s[i] == sep && depth == 0) { out.push_back(s.substr(from, i - from)); from = i + 1; }
    }
    out.push_back(s.substr(from));
    return out;
}
// What must keep its place among calls and be read once: calls (but ror32, which is pure), the context's fields,
// arrays and pointers. A '*' after an operand and before another is a multiplication.
bool Impure(const std::string& e) {
    if (e.find("->") != std::string::npos || e.find('[') != std::string::npos) return true;
    for (size_t i = 0; i < e.size(); ++i) {
        if (e[i] == '*') {
            const size_t before = e.find_last_not_of(' ', i - (i > 0)), after = e.find_first_not_of(' ', i + 1);
            if (i == 0 || before == std::string::npos || !(IsIdentChar(e[before]) || e[before] == ')') || after == std::string::npos ||
                e[after] == ')' || e[after] == '*')
                return true;
        }
        if (!IsIdentStart(e[i]) || (i > 0 && IsIdentChar(e[i - 1]))) continue;
        size_t j = i;
        while (j < e.size() && IsIdentChar(e[j])) ++j;
        const size_t next = e.find_first_not_of(' ', j);
        if (next != std::string::npos && e[next] == '(' && e.compare(i, j - i, "ror32") != 0) return true;
        i = j - 1;
    }
    return false;
}
// The identifiers an expression reads, field names after -> or . left out.
std::vector<std::string> Idents(const std::string& e) {
    std::vector<std::string> out;
    for (size_t i = 0; i < e.size(); ++i) {
        if (std::isdigit(static_cast<unsigned char>(e[i]))) { while (i < e.size() && IsIdentChar(e[i])) ++i; continue; }
        if (!IsIdentStart(e[i])) continue;
        size_t j = i;
        while (j < e.size() && IsIdentChar(e[j])) ++j;
        const bool field = (i >= 1 && e[i - 1] == '.') || (i >= 2 && e[i - 2] == '-' && e[i - 1] == '>');
        if (!field) out.push_back(e.substr(i, j - i));
        i = j - 1;
    }
    return out;
}
int Uses(const std::string& e, const std::string& name) {
    int n = 0;
    for (const std::string& id : Idents(e)) n += id == name;
    return n;
}
// `e` with each identifier in `with` replaced by its text.
std::string Substitute(const std::string& e, const std::vector<std::pair<std::string, std::string>>& with) {
    if (with.empty()) return e;
    std::string out;
    for (size_t i = 0; i < e.size();) {
        if (std::isdigit(static_cast<unsigned char>(e[i]))) {
            const size_t j = i;
            while (i < e.size() && IsIdentChar(e[i])) ++i;
            out.append(e, j, i - j);
            continue;
        }
        if (!IsIdentStart(e[i])) { out += e[i++]; continue; }
        size_t j = i;
        while (j < e.size() && IsIdentChar(e[j])) ++j;
        const bool field = (i >= 1 && e[i - 1] == '.') || (i >= 2 && e[i - 2] == '-' && e[i - 1] == '>');
        const std::string id = e.substr(i, j - i);
        const std::string* to = nullptr;
        if (!field)
            for (const auto& w : with) if (w.first == id) to = &w.second;
        out += to ? *to : id;
        i = j;
    }
    return out;
}
bool IsAtom(const std::string& e) {
    if (IsIdent(e)) return true;
    if (e.empty() || !std::isdigit(static_cast<unsigned char>(e[0]))) return false;
    for (char c : e) if (!IsIdentChar(c)) return false;
    return true;
}

// One innermost block's body, rewritten; false when it is not made only of declarations of uint32_t temporaries,
// assignments to plain variables and guest stores.
bool SimplifyBlock(const std::string& body, std::string* out) {
    if (body.find("uint32_t ") == std::string::npos) return false;
    for (const char* bad : {"/*", "//", "\"", "'", "#", "{", "++", "--", "+=", "-=", "|=", "&=", "^=", "<<=", ">>=", "(&", ", &", "= &"})
        if (body.find(bad) != std::string::npos) return false;
    std::vector<Stmt> stmts;
    std::vector<std::string> parts = SplitTop(body, ';');
    if (!Trim(parts.back()).empty()) return false;  // text after the last statement
    parts.pop_back();
    for (const std::string& raw : parts) {
        const std::string s = Trim(raw);
        if (s.empty()) continue;
        if (s.rfind("(void)", 0) == 0) {
            if (!IsIdent(Trim(s.substr(6)))) return false;
            continue;  // marks a temporary used; nothing to run
        }
        if (s.rfind("uint32_t ", 0) == 0) {
            for (const std::string& d : SplitTop(s.substr(9), ',')) {
                const size_t eq = d.find('=');
                if (eq == std::string::npos || d.compare(eq, 2, "==") == 0) return false;
                const std::string name = Trim(d.substr(0, eq)), expr = Trim(d.substr(eq + 1));
                if (!IsIdent(name) || expr.empty()) return false;
                stmts.push_back({Stmt::kDecl, name, expr});
            }
            continue;
        }
        if (s.rfind("mem_write", 0) == 0) { stmts.push_back({Stmt::kCall, "", s}); continue; }
        const size_t eq = s.find('=');
        if (eq == std::string::npos || eq + 1 >= s.size() || s[eq + 1] == '=') return false;
        const std::string lhs = Trim(s.substr(0, eq)), rhs = Trim(s.substr(eq + 1));
        if (!IsIdent(lhs) || rhs.empty()) return false;
        stmts.push_back({Stmt::kAssign, lhs, rhs});
    }
    // an assignment inside an expression would make the analysis below wrong
    for (const Stmt& s : stmts) {
        for (size_t i = 0; i < s.expr.size(); ++i)
            if (s.expr[i] == '=' && !(i > 0 && std::strchr("=!<>", s.expr[i - 1])) && !(i + 1 < s.expr.size() && s.expr[i + 1] == '='))
                return false;
    }
    // temporaries: declared once, never assigned after
    for (size_t i = 0; i < stmts.size(); ++i) {
        if (stmts[i].kind != Stmt::kDecl) continue;
        for (size_t j = 0; j < stmts.size(); ++j) {
            if (j == i) continue;
            if (stmts[j].name == stmts[i].name && (stmts[j].kind != Stmt::kCall)) return false;
            if (j < i && Uses(stmts[j].expr, stmts[i].name)) return false;
        }
    }
    std::vector<std::pair<std::string, std::string>> inlined;
    std::vector<bool> drop(stmts.size(), false);
    for (size_t i = 0; i < stmts.size(); ++i) {
        stmts[i].expr = Substitute(stmts[i].expr, inlined);
        if (stmts[i].kind != Stmt::kDecl) continue;
        const std::string& e = stmts[i].expr;
        const bool impure = Impure(e);
        const std::vector<std::string> reads = Idents(e);
        int uses = 0;
        bool ok = true;
        for (size_t j = i + 1; j < stmts.size() && ok; ++j) {
            const int n = Uses(stmts[j].expr, stmts[i].name);
            if (!n) continue;
            uses += n;
            for (size_t k = i + 1; k < j && ok; ++k) {
                if (stmts[k].kind != Stmt::kCall && std::find(reads.begin(), reads.end(), stmts[k].name) != reads.end()) ok = false;
                if (impure && (stmts[k].kind == Stmt::kCall || Impure(stmts[k].expr))) ok = false;
            }
        }
        if (!ok || (impure && uses != 1) || (uses > 1 && !IsAtom(e))) continue;
        if (impure && uses == 0) continue;
        drop[i] = true;
        const bool plain = IsAtom(e) && (e.rfind("reg", 0) == 0 || std::isdigit(static_cast<unsigned char>(e[0])));
        inlined.push_back({stmts[i].name, plain ? e : "((uint32_t)(" + e + "))"});
    }
    std::string text = "\n";
    for (size_t i = 0; i < stmts.size(); ++i) {
        if (drop[i]) continue;
        const Stmt& s = stmts[i];
        text += "    ";
        text += s.kind == Stmt::kDecl ? "uint32_t " + s.name + " = " + s.expr : s.kind == Stmt::kAssign ? s.name + " = " + s.expr : s.expr;
        text += ";\n";
    }
    *out = text + "    ";
    return true;
}
} // namespace

// A guest load or store whose address has no side effects reads it again instead of keeping it in a variable
// (recomp.h's mem_read32_p and the rest): TinyCC would store it and load it back three times.
std::string PureAddresses(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    size_t copied = 0;
    for (size_t at = text.find("mem_"); at != std::string::npos; at = text.find("mem_", at + 4)) {
        if (at > 0 && IsIdentChar(text[at - 1])) continue;
        size_t name_end = at;
        while (name_end < text.size() && IsIdentChar(text[name_end])) ++name_end;
        const std::string name = text.substr(at, name_end - at);
        const bool write = name == "mem_write8" || name == "mem_write16" || name == "mem_write32";
        if (!write && name != "mem_read8" && name != "mem_read16" && name != "mem_read32") continue;
        if (text.compare(name_end, 6, "(ctx, ") != 0) continue;
        // the address: up to the ',' (a store) or ')' (a load) that closes it
        const size_t from = name_end + 6;
        int depth = 0;
        size_t end = from;
        for (; end < text.size(); ++end) {
            const char c = text[end];
            if (c == '(' || c == '[') ++depth;
            else if ((c == ')' || c == ']') && depth > 0) --depth;
            else if (depth == 0 && (c == ')' || c == ',' || c == ';' || c == '\n')) break;
        }
        if (end >= text.size() || text[end] != (write ? ',' : ')') || Impure(text.substr(from, end - from))) continue;
        out.append(text, copied, name_end - copied);
        out += "_p";
        copied = name_end;
    }
    out.append(text, copied, std::string::npos);
    return out;
}

std::string SimplifyGeneratedC(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    size_t copied = 0, line = 0;
    std::vector<std::pair<size_t, bool>> open;  // '{' positions, and whether a block opened inside
    bool directive = false;  // a #define line: its braces are macro text
    for (size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '\n') { directive = false; line = i + 1; continue; }
        if (c == '#' && text.find_first_not_of(" \t", line) == i) directive = true;
        if (directive) continue;
        if (c == '/' && i + 1 < text.size() && text[i + 1] == '*') {  // comments hold no code
            const size_t end = text.find("*/", i + 2);
            if (end == std::string::npos) break;
            i = end + 1;
            continue;
        }
        if (c == '{') {
            if (!open.empty()) open.back().second = true;
            open.push_back({i, false});
        } else if (c == '}' && !open.empty()) {
            const auto [at, nested] = open.back();
            open.pop_back();
            std::string body;
            if (!nested && SimplifyBlock(text.substr(at + 1, i - at - 1), &body)) {
                out.append(text, copied, at + 1 - copied);
                out += body;
                copied = i;
            }
        }
    }
    out.append(text, copied, std::string::npos);
    return PureAddresses(out);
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

std::string CacheKey(uint64_t title_id, const std::string& code_hash, const std::vector<std::pair<std::string, std::string>>& overrides,
                     const std::vector<uint32_t>& hints) {
    std::string k = "smt4 library 1\n" + Hex16(title_id) + " " + code_hash + "\nrecompiler " + kRecompilerCommit +
                    "\ncompiler " + PRM_TCC_COMMIT + "\n" + reinterpret_cast<const char*>(kRecompHeader);
    for (const CodePatch& p : kCodePatches) k += std::string("\n") + p.anchor + p.new_text;
    k += "\nsimplified 2";
    for (const auto& [name, text] : overrides) k += "\n" + name + "\n" + text;
    if (!hints.empty()) k += "\nhints";
    for (uint32_t a : hints) k += " " + std::to_string(a);
    return HexHash(Sha256(reinterpret_cast<const uint8_t*>(k.data()), k.size()));
}

std::vector<uint32_t> ReadHints(const fs::path& file) {
    std::vector<uint32_t> out;
    std::istringstream in(ReadText(file));
    for (std::string line; std::getline(in, line);) {
        const size_t at = line.find_first_not_of(" \t");
        if (at == std::string::npos || line[at] == '#') continue;
        char* end = nullptr;
        const unsigned long v = std::strtoul(line.c_str() + at, &end, 16);
        if (end != line.c_str() + at) out.push_back(uint32_t(v));
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

bool AddHints(const fs::path& file, const std::vector<uint32_t>& found) {
    std::vector<uint32_t> all = ReadHints(file);
    const size_t had = all.size();
    all.insert(all.end(), found.begin(), found.end());
    std::sort(all.begin(), all.end());
    all.erase(std::unique(all.begin(), all.end()), all.end());
    if (all.size() == had) return false;
    std::string text = "# entry points the recompiled code lacked, met at run time; odd for Thumb. The next preparation recompiles them.\n";
    char b[16];
    for (uint32_t a : all) { std::snprintf(b, sizeof b, "%08X\n", a); text += b; }
    return WriteText(file, text);
}

bool CompileGameCode(const fs::path& dir, const fs::path& library, int* patched, const std::function<void(int)>& progress, std::string* err,
                     bool code_patches) {
    *patched = 0;
#ifndef PRM_HAVE_TCC
    (void)dir; (void)library; (void)progress; (void)code_patches;
    *err = "this build of personarm_ctr has no compiler";
    return false;
#else
    // the generated files, the overrides after them, as paths relative to dir
    std::vector<fs::path> sources;
    std::uintmax_t total = 0, done = 0;
    std::error_code ec;
    for (const fs::path& sub : {fs::path(), fs::path("hand")}) {
        std::vector<fs::path> found;
        for (const auto& e : fs::directory_iterator(dir / sub, ec))
            if (e.is_regular_file() && e.path().extension() == ".c") found.push_back(sub / e.path().filename());
        std::sort(found.begin(), found.end());
        sources.insert(sources.end(), found.begin(), found.end());
    }
    if (sources.empty()) { *err = "no generated C in " + dir.u8string(); return false; }
    for (const fs::path& f : sources) total += fs::file_size(dir / f, ec);
    // our recomp.h over the generated one; the C library headers the code and the overrides include are it too
    if (!WriteText(dir / "recomp.h", reinterpret_cast<const char*>(kRecompHeader))) { *err = "cannot write " + (dir / "recomp.h").u8string(); return false; }
    for (const char* h : {"stdint.h", "stddef.h", "string.h", "math.h", "time.h"})
        if (!WriteText(dir / h, "#include \"recomp.h\"\n")) { *err = "cannot write " + (dir / h).u8string(); return false; }

    InFolder in(dir, ec);
    if (ec) { *err = "cannot enter " + dir.u8string() + ": " + ec.message(); return false; }
    TccErrors errors;
    TCCState* tcc = tcc_new();
    if (!tcc) { *err = "cannot start the compiler"; return false; }
    struct Free { TCCState* s; ~Free() { tcc_delete(s); } } free_tcc{tcc};
    tcc_set_error_func(tcc, &errors, OnTccError);
    tcc_set_options(tcc, "-nostdlib -w");
    tcc_set_output_type(tcc, TCC_OUTPUT_DLL);
    tcc_add_include_path(tcc, ".");
    tcc_add_sysinclude_path(tcc, ".");
#ifdef _WIN32
    {   // the overrides' GetTickCount64: TinyCC reads the import from kernel32.dll itself
        wchar_t sys[MAX_PATH];
        const UINT n = GetSystemDirectoryW(sys, MAX_PATH);
        if (n == 0 || n >= MAX_PATH || tcc_add_library_path(tcc, fs::path(std::wstring(sys, n)).string().c_str()) != 0 ||
            tcc_add_library(tcc, "kernel32") != 0) {
            *err = "cannot link with kernel32: " + errors.text;
            return false;
        }
    }
#endif
    for (const fs::path& f : sources) {
        std::string text = ReadText(f);
        for (const CodePatch& p : kCodePatches) {
            if (!code_patches || text.find(p.anchor) == std::string::npos) continue;
            if (!ApplyCodePatch(&text, p, err)) { *err = f.generic_u8string() + ": " + *err; return false; }
            ++*patched;
        }
        text = SimplifyGeneratedC(text);
        text = "#line 1 \"" + f.generic_u8string() + "\"\n" + text;
        if (tcc_compile_string(tcc, text.c_str()) != 0) { *err = "compiler error in " + f.generic_u8string() + ": " + errors.text; return false; }
        done += text.size();
        progress(int(std::min<std::uintmax_t>(99, done * 100 / std::max<std::uintmax_t>(total, 1))));
    }
    const std::string tmp = std::string(kLibrary) + ".new";
    if (tcc_compile_string(tcc, kSupport) != 0 || tcc_output_file(tcc, tmp.c_str()) != 0) {
        *err = "cannot link " + library.u8string() + ": " + errors.text;
        return false;
    }
#ifndef _WIN32
    {   // glibc 2.41+ refuses a library without PT_GNU_STACK (tools/personarm_native/native_prep.h)
        std::ifstream f(tmp, std::ios::binary);
        std::vector<uint8_t> image((std::istreambuf_iterator<char>(f)), {});
        f.close();
        std::ofstream o;
        if (native::AddGnuStackHeader(image)) o.open(tmp, std::ios::binary | std::ios::trunc);
        if (!o || !o.write(reinterpret_cast<const char*>(image.data()), std::streamsize(image.size()))) {
            *err = "cannot mark " + library.u8string() + " as needing no executable stack";
            return false;
        }
    }
#endif
    fs::remove(library, ec);
    fs::rename(fs::absolute(tmp), library, ec);
    if (ec) { *err = "cannot write " + library.u8string() + ": " + ec.message(); return false; }
    progress(100);
    return true;
#endif
}

int NoCompiler(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) std::cout << "personarm_ctr: the C is compiled by personarm_ctr prepare itself\n";
    return 0;
}

int Prepare(const PrepareOptions& o) {
    const auto t0 = std::chrono::steady_clock::now();
    if (o.low_priority) LowerPriority();
    const fs::path image = fs::absolute(fs::u8path(o.image)).lexically_normal();
    const fs::path out = fs::absolute(fs::u8path(o.out)).lexically_normal();
    const fs::path self = SelfPath(o.self);
    std::error_code ec;

    // games/smt4/overrides sits in the PersonaRM folder, above where the tool is built (or the current folder)
    fs::path game;
    for (fs::path start : {self.parent_path(), fs::current_path(ec)})
        for (fs::path d = start; game.empty() && !d.empty(); d = d.parent_path()) {
            if (fs::is_directory(d / "games" / "smt4" / "overrides", ec)) game = d / "games" / "smt4";
            if (d == d.parent_path()) break;
        }
    if (game.empty()) return Fail("games/smt4/overrides was not found above personarm_ctr or the current folder");
    if (IsInside(out, image.parent_path())) return Fail("the output folder must not be in the image's folder; pick another one");
    if (IsInside(out, game.parent_path().parent_path())) return Fail("the output folder must be outside the PersonaRM folder");
    const fs::path recompiler = self.parent_path() / (std::string("3dsrecomp") + kExe);

    auto step = [](int n, const std::string& what) { Line("step " + std::to_string(n) + "/" + std::to_string(kPrepareSteps) + " " + what); };
    auto skip = [](int n, const std::string& what) { Line("skip " + std::to_string(n) + "/" + std::to_string(kPrepareSteps) + " " + what); };
    int shown = -1;
    auto progress = [&](int n, int pct) {
        if (pct == shown) return;
        shown = pct;
        Line("progress " + std::to_string(n) + "/" + std::to_string(kPrepareSteps) + " " + std::to_string(pct) + "% total " +
             std::to_string(TotalPercent(n, pct)) + "%");
    };
    auto seconds = [&] {
        char b[32];
        std::snprintf(b, sizeof b, "%.1f s", std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
        return std::string(b);
    };

    // 1. the image
    step(1, "checking the image");
    Cartridge c;
    std::string err;
    if (!c.Open(image.u8string(), &err)) return Fail(err.rfind(image.u8string(), 0) == 0 ? err : image.u8string() + ": " + err);
    const CtrTitle* title = FindCtrTitle(c.program_id);
    if (!CheckImage(c, title ? title->id : kSmt4TitleId, &err))
        return Fail(image.u8string() + ": " + err + " (Shin Megami Tensei IV or IV: Apocalypse)");
    std::string code_hash;
    for (const ExeFsFile& e : c.exefs)
        if (e.name == ".code") code_hash = HexHash(e.hash);
    Line("  " + std::string(title->name) + ", " + c.product_code + ", every hash ok");
    progress(1, 100);

    const fs::path library = out / kLibrary, stamp = out / "smt4.key", gen = out / "c";
    std::vector<std::pair<std::string, std::string>> overrides;
    if (title->enhancements)
        for (const fs::path& f : OverrideFiles(game / "overrides")) overrides.emplace_back(f.filename().u8string(), ReadText(f));
    const std::vector<uint32_t> hints = ReadHints(out / kHintsFile);
    const std::string key = CacheKey(c.program_id, code_hash, overrides, hints);
    if (ReadText(stamp) == key && fs::is_regular_file(library, ec)) {
        skip(2, "writing the game's code: already done");
        skip(3, "compiling the game's code: already done");
        shown = -1;
        progress(3, 100);
        Line("done " + library.u8string());
        return 0;
    }

    // 2. the C, from the recompiler shipped next to this tool, with this tool as its (no-op) compiler
    step(2, "writing the game's code");
    if (!fs::is_regular_file(recompiler, ec)) return Fail("the recompiler is missing: " + recompiler.u8string() + " (reinstall PersonaRM)");
    fs::create_directories(out, ec);
    if (ec) return Fail("cannot create " + out.u8string() + ": " + ec.message());
    const fs::space_info s = fs::space(out, ec);
    if (!ec && s.available < kPrepareFreeBytes)
        return Fail("not enough free space for " + out.u8string() + ": " + std::to_string(s.available >> 20) + " MB free, " +
                    std::to_string(kPrepareFreeBytes >> 20) + " MB needed");
    fs::remove(stamp, ec);
    fs::remove_all(gen, ec);
    Line("  3dsrecomp " + std::string(kRecompilerCommit).substr(0, 7));
    SetEnv("CC", self.u8string());
    SetEnv("PRM_CTR_NO_CC", "1");
    // the recompiler reads hints from <its data folder>/3dsrecomp/<title id>.hints: ours, never the player's own
    const fs::path hint_home = out / "recompiler";
    fs::remove_all(hint_home, ec);
    fs::create_directories(hint_home / "3dsrecomp", ec);
    if (!hints.empty()) {
        std::string text;
        for (uint32_t a : hints) text += Hex16(a).substr(8) + "\n";
        if (!WriteText(hint_home / "3dsrecomp" / (Hex16(c.program_id) + ".hints"), text)) return Fail("cannot write " + hint_home.u8string());
        Line("  " + std::to_string(hints.size()) + " entry points found at run time");
    }
#ifdef _WIN32
    SetEnv("APPDATA", hint_home.u8string());
#else
    SetEnv("XDG_DATA_HOME", hint_home.u8string());
#endif
    shown = -1;
    std::vector<std::string> args = {recompiler.u8string(), "build", image.u8string(), gen.u8string()};
    if (title->enhancements) args.insert(args.end(), {"--overrides", (game / "overrides").u8string()});
    const int rc = Run(args,
                       [&](const std::string& l) {
                           // what it says about compiling is about the no-op compiler: the real one is step 3; its
                           // note on the hints names another program, and our own line above says it
                           if (l.rfind("compiled ", 0) != 0 && l.rfind("built ", 0) != 0 && l.find("Zakuro") == std::string::npos) Line("  " + l);
                       });
    fs::remove_all(hint_home, ec);
    if (rc != 0) {
        const fs::space_info left = fs::space(out, ec);
        return Fail(!ec && left.available < (64ull << 20) ? "the disk of " + out.u8string() + " is full"
                                                          : "the recompiler failed (exit code " + std::to_string(rc) + "), see the lines above");
    }
    progress(2, 100);
    Line("  " + seconds());

    // 3. the library
    step(3, "compiling the game's code");
    shown = -1;
    int patched = 0;
    if (!CompileGameCode(gen, library, &patched, [&](int pct) { progress(3, pct); }, &err, title->enhancements)) return Fail(err);
    if (patched != (title->enhancements ? kCodePatchCount : 0)) {
        fs::remove(library, ec);
        return Fail("the recompiled code does not have every place the enhancements hook into");
    }
    if (!WriteText(stamp, key)) return Fail("cannot write " + stamp.u8string());
    if (!o.keep_c) fs::remove_all(gen, ec);
    Line("  " + seconds());
    Line("done " + library.u8string());
    return 0;
}

} // namespace personarm::ctr
