// personarm_ctr: reads a decrypted 3DS cartridge image (.3ds/.cci). Step 0 of docs/CTR_ROADMAP.md.
//   personarm_ctr info <image> [--json]
//   personarm_ctr extract <image> <outdir> [--code] [--romfs]
//   personarm_ctr ls <image> [path]
//   personarm_ctr prepare <image> --out <dir> [--low-priority] [--keep-c]   (the game's code as a library, src/ctr/prepare.h)
//   personarm_ctr run <image> --native <library> [--frames N] [--trace <file>] [--input-script <file>]
//                     [--save-dir <dir> | --data <dir>] [--window] [--dump-frame N <png>]... [--press <button> <frame>]... [--dump-textures <dir>]
//                     [--textures <dir>] [--mute] [--dump-audio <wav>] [--fixed-clock] [--renderer gpu|software] [--resolution N]
//                     (src/ctr/runtime; the window, sound and GPU renderer need PRM_WITH_SDL3)
//   --renderer: draw on the host GPU (default, settings.toml's native_renderer; software when no GPU device can be
//   made) or in software; --resolution: the GPU's internal resolution, 1-8 times the console's (settings.toml's
//   resolution, else 3). Frame dumps are at the console's resolution either way.
//   --movie-filter off|smooth|sharp: how the GPU renderer enlarges movie pictures (settings.toml's movie_filter, else sharp).
//   --textures: HD texture packs, <dir>/<TITLEID>/ (default the folder Classic reads, <data>/mods/<TITLEID>/textures,
//   else <data>/load/textures; none when settings.toml says texture_packs = false); --dump-textures writes each texture
//   the game draws there in the same form (settings.toml's dump_textures: <data>/dump/textures; docs/CTR_GPU.md,
//   "Texture packs").
//   --fixed-clock: the console's clock starts at 2026-01-01 instead of now, so two runs draw the same frames.
//   --console: waits before the first frame and reads commands from stdin (tools/smt4_tour/console.py): "input <script
//   line>", "run N" (frames; only the last 12 are drawn, "runall N" draws all), "shot <png>", "state <file>",
//   "load <file>", "mem <hex address> <bytes>",
//   "poke <hex address> <1|2|4> <hex value>", "quit". Each answers one line starting with "@".
//   --skip-pictures: every other picture is skipped, as a window behind time does (testing frame skipping headless).
//   --save-state N <file>: the whole machine at the end of frame N (src/ctr/state.h); --load-state <file>: the run starts
//   from one, at its frame. The window's F5 / F8 and pause menu keep them in <save dir>/states/slotN.state.
//   The summary's "time:" line gives frames per second and the host time in the game's code and in the GPU, and
//   "frame time:" the run's median, 99th percentile and slowest frame (stutter).
// Exit 0 = ok, 1 = read/check error, 2 = usage.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

#ifdef PRM_CTR_WINDOW
#include <SDL3/SDL.h>

#include "pause_menu.h"
#include "achievements/achievements.h"
#include "ctr/gpu/pica_gpu.h"
#include "ui/ingame_menu_sdl.h"
#endif

#include "ctr/cartridge.h"
#include "ctr/prepare.h"
#include "ui/ingame_menu.h"  // kExitQuitAll
#include "autosaver.h"
#include "ctr/settings.h"
#include "ctr/state.h"
#include "ctr/gpu/texture_pack.h"
#include "ctr/runtime/runtime.h"
#include "audio_out.h"
#include "loader/png_codec.h"

#ifdef PRM_HAVE_SDL3
#include <SDL3/SDL.h>
#endif
#ifdef __linux__
#include <sys/resource.h>
#endif
#if defined(_MSC_VER) && defined(_DEBUG)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <crtdbg.h>
#include <windows.h>
#endif

#if defined(_WIN32) && defined(PRM_CTR_WINDOW)
// Hybrid-graphics laptops: ask the NVIDIA / AMD drivers for the discrete GPU.
extern "C" __declspec(dllexport) unsigned long NvOptimusEnablement = 1;
extern "C" __declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;
#endif

using namespace personarm::ctr;
namespace fs = std::filesystem;

static std::string Hex(uint64_t v, int digits) {
    char b[24];
    std::snprintf(b, sizeof b, "%0*llX", digits, static_cast<unsigned long long>(v));
    return b;
}

static std::string Json(const std::string& s) {
    std::string o = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\') o += '\\';
        if (uint8_t(c) < 0x20) { o += "\\u00" + Hex(uint8_t(c), 2); continue; }
        o += c;
    }
    return o + "\"";
}

static bool WriteFile(const fs::path& p, const void* data, size_t size) {
    std::ofstream o(p, std::ios::binary);
    o.write(static_cast<const char*>(data), std::streamsize(size));
    return bool(o);
}

static int Info(Cartridge& c, bool json) {
    const ExHeader& x = c.exheader;
    std::vector<std::string> hash_ok;
    for (const ExeFsFile& e : c.exefs) {
        std::vector<uint8_t> d;
        std::string err;
        hash_ok.push_back(c.ReadExeFsFile(e.name, &d, &err) ? "ok" : "BAD");
    }
    std::vector<uint8_t> code;
    std::string code_err;
    const bool code_ok = c.ReadCode(&code, &code_err);
    uint64_t romfs_bytes = 0;
    for (const RomFsFile& r : c.romfs) romfs_bytes += r.size;
    auto seg = [](const CodeSegment& s) { return "0x" + Hex(s.address, 8) + " pages " + std::to_string(s.pages) + " size 0x" + Hex(s.size, 0); };

    if (json) {
        auto jseg = [](const CodeSegment& s) {
            return "{\"address\":" + std::to_string(s.address) + ",\"pages\":" + std::to_string(s.pages) + ",\"size\":" + std::to_string(s.size) + "}";
        };
        std::cout << "{\"file_size\":" << c.file_size << ",\"media_id\":\"" << Hex(c.media_id, 16) << "\",\"program_id\":\""
                  << Hex(c.program_id, 16) << "\",\"product_code\":" << Json(c.product_code)
                  << ",\"name\":" << Json(x.name) << ",\"exheader_hash_ok\":" << (c.exheader_hash_ok ? "true" : "false")
                  << ",\"code_compressed\":" << (x.CodeCompressed() ? "true" : "false")
                  << ",\"text\":" << jseg(x.text) << ",\"ro\":" << jseg(x.ro) << ",\"data\":" << jseg(x.data)
                  << ",\"stack_size\":" << x.stack_size << ",\"bss_size\":" << x.bss_size
                  << ",\"code_size\":" << (code_ok ? std::to_string(code.size()) : "null") << ",\"code_error\":" << Json(code_err)
                  << ",\"dependencies\":[";
        for (size_t i = 0; i < x.dependencies.size(); ++i) std::cout << (i ? "," : "") << "\"" << Hex(x.dependencies[i], 16) << "\"";
        std::cout << "],\"services\":[";
        for (size_t i = 0; i < x.services.size(); ++i) std::cout << (i ? "," : "") << Json(x.services[i]);
        std::cout << "],\"svcs\":[";
        for (size_t i = 0; i < x.svcs.size(); ++i) std::cout << (i ? "," : "") << x.svcs[i];
        std::cout << "],\"kernel_version\":\"" << (x.kernel_version >> 8) << "." << (x.kernel_version & 0xFF)
                  << "\",\"handle_table_size\":" << x.handle_table_size << ",\"kernel_flags\":" << x.kernel_flags << ",\"mappings\":[";
        for (size_t i = 0; i < x.mappings.size(); ++i) std::cout << (i ? "," : "") << Json(x.mappings[i]);
        std::cout << "],\"exefs\":[";
        for (size_t i = 0; i < c.exefs.size(); ++i)
            std::cout << (i ? "," : "") << "{\"name\":" << Json(c.exefs[i].name) << ",\"size\":" << c.exefs[i].size
                      << ",\"hash_ok\":" << (hash_ok[i] == "ok" ? "true" : "false") << "}";
        std::cout << "],\"romfs_files\":" << c.romfs.size() << ",\"romfs_bytes\":" << romfs_bytes << "}\n";
    } else {
        std::cout << "image       " << c.file_size << " bytes, media id " << Hex(c.media_id, 16) << "\n";
        for (int i = 0; i < 8; ++i)
            if (c.part_size[i]) std::cout << "partition " << i << " offset 0x" << Hex(c.part_offset[i], 0) << " size 0x" << Hex(c.part_size[i], 0) << "\n";
        std::cout << "title id    " << Hex(c.program_id, 16) << "  product " << c.product_code << "  name " << x.name << "\n"
                  << "exheader    hash " << (c.exheader_hash_ok ? "ok" : "BAD") << ", code " << (x.CodeCompressed() ? "compressed" : "plain") << "\n"
                  << "text        " << seg(x.text) << "\nrodata      " << seg(x.ro) << "\ndata        " << seg(x.data) << "\n"
                  << "stack 0x" << Hex(x.stack_size, 0) << "  bss 0x" << Hex(x.bss_size, 0) << "\n"
                  << ".code       " << (code_ok ? std::to_string(code.size()) + " bytes, matches the code set" : code_err) << "\n"
                  << "kernel      version " << (x.kernel_version >> 8) << "." << (x.kernel_version & 0xFF) << ", handles "
                  << x.handle_table_size << ", flags 0x" << Hex(x.kernel_flags, 0) << ", " << x.svcs.size() << " svcs:";
        for (int s : x.svcs) std::cout << " " << Hex(s, 2);
        std::cout << "\n";
        for (const std::string& m : x.mappings) std::cout << "  map " << m << "\n";
        std::cout << "depends     " << x.dependencies.size() << ":";
        for (uint64_t d : x.dependencies) std::cout << " " << Hex(d, 16);
        std::cout << "\nservices    " << x.services.size() << ":";
        for (const std::string& s : x.services) std::cout << " " << s;
        std::cout << "\nexefs\n";
        for (size_t i = 0; i < c.exefs.size(); ++i)
            std::cout << "  " << c.exefs[i].name << "  " << c.exefs[i].size << " bytes  sha256 " << hash_ok[i] << "\n";
        std::cout << "romfs       " << c.romfs.size() << " files, " << romfs_bytes << " bytes\n";
    }
    for (const std::string& h : hash_ok) if (h != "ok") return 1;
    return c.exheader_hash_ok && code_ok ? 0 : 1;
}

static int Extract(Cartridge& c, const fs::path& out, bool code, bool romfs) {
    std::error_code ec;
    fs::create_directories(out, ec);
    std::string err;
    if (!WriteFile(out / "exheader.bin", c.exheader_raw.data(), c.exheader_raw.size())) { std::cerr << "cannot write exheader.bin\n"; return 1; }
    if (code) {
        std::vector<uint8_t> d;
        if (!c.ReadCode(&d, &err)) { std::cerr << err << "\n"; return 1; }
        if (!WriteFile(out / "code.bin", d.data(), d.size())) { std::cerr << "cannot write code.bin\n"; return 1; }
        std::cout << "code.bin " << d.size() << " bytes\n";
    }
    if (romfs) {
        std::vector<char> buf(1 << 20);
        for (const RomFsFile& r : c.romfs) {
            fs::path p = out / "romfs" / fs::u8path(r.path.substr(1));
            fs::create_directories(p.parent_path(), ec);
            std::ofstream o(p, std::ios::binary);
            for (uint64_t done = 0; done < r.size;) {
                uint64_t n = std::min<uint64_t>(buf.size(), r.size - done);
                if (!c.Read(r.offset + done, buf.data(), n) || !o.write(buf.data(), std::streamsize(n))) {
                    std::cerr << "cannot extract " << r.path << "\n";
                    return 1;
                }
                done += n;
            }
        }
        std::cout << "romfs " << c.romfs.size() << " files\n";
    }
    return 0;
}

#ifdef PRM_CTR_SDL
namespace personarm::ctr {
bool SdlInputOpen(const CtrSettings& s);  // sdl_input.cpp
HidInput SdlInputRead();
SdlHostInput SdlHostRead();
int SdlInputEvent(const SDL_Event& e);
}
#endif

// Frame skipping's question, asked once a frame and the answer kept for every picture of that frame (both screens',
// bloom's copies): asked at each transfer, the one drawn after a skipped run would always be a frame's first, so the
// same screen would always miss out (the top one, in SMT IV's battles).
static std::function<bool()> PerFrame(const Runtime& rt, std::function<bool()> ask) {
    return [&rt, ask = std::move(ask), at = ~uint64_t(0), last = false]() mutable {
        if (rt.frames != at) at = rt.frames, last = ask();
        return last;
    };
}

static std::string ReadText(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// Runs the game for some frames and says where it stopped. Exit 0 when every frame ran.
// Saves go to --save-dir, else <--data>/user (the launcher's per-title data folder, where Zakuro keeps them too),
// else ./user. With --data, the screens, volume and window scale come from <data>/../zakuro/settings.toml and the
// cheats (the enhancements among them) from <data>/cheats/<TITLEID>.txt, the files the launcher writes for Classic
// too (src/ctr/settings.h). Frame dumps are the window's picture at the console's resolution.
static int Run(int argc, char** argv) {
    std::string native, trace, script_path, save_dir, data, wav, texture_dir, pack_dir, renderer, movie_filter;
    int resolution = 0;  // the GPU's internal resolution, 0: settings.toml's
    long frames = -1;  // headless 600, a window until it is closed
    int scale = 0;     // window size, times the screens' layout (settings.toml's, else 2)
    long fast_until = 0;  // draws skipped before this frame
    bool window = false, hidden = false, mute = false, fixed_clock = false, skip_pictures = false, console = false;
    std::vector<std::pair<long, std::string>> dumps, state_saves;  // (frame, png), (frame, state file)
    std::string load_state;
    std::vector<std::pair<long, uint32_t>> presses;   // (frame, button bit): held for 8 frames
    static const char* const kButtons[12] = {"A", "B", "SELECT", "START", "RIGHT", "LEFT", "UP", "DOWN", "R", "L", "X", "Y"};
    for (int i = 3; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--native") && i + 1 < argc) native = argv[++i];
        else if (!std::strcmp(argv[i], "--trace") && i + 1 < argc) trace = argv[++i];
        else if (!std::strcmp(argv[i], "--frames") && i + 1 < argc) frames = std::atol(argv[++i]);
        else if (!std::strcmp(argv[i], "--input-script") && i + 1 < argc) script_path = argv[++i];
        else if (!std::strcmp(argv[i], "--save-dir") && i + 1 < argc) save_dir = argv[++i];
        else if (!std::strcmp(argv[i], "--data") && i + 1 < argc) data = argv[++i];
        else if (!std::strcmp(argv[i], "--mute")) mute = true;
        else if (!std::strcmp(argv[i], "--fixed-clock")) fixed_clock = true;
        else if (!std::strcmp(argv[i], "--skip-pictures")) skip_pictures = true;
        else if (!std::strcmp(argv[i], "--console")) console = true;
        else if (!std::strcmp(argv[i], "--dump-audio") && i + 1 < argc) wav = argv[++i];
        else if (!std::strcmp(argv[i], "--dump-frame") && i + 2 < argc) { dumps.emplace_back(std::atol(argv[i + 1]), argv[i + 2]); i += 2; }
        else if (!std::strcmp(argv[i], "--save-state") && i + 2 < argc) { state_saves.emplace_back(std::atol(argv[i + 1]), argv[i + 2]); i += 2; }
        else if (!std::strcmp(argv[i], "--load-state") && i + 1 < argc) load_state = argv[++i];
        else if (!std::strcmp(argv[i], "--press") && i + 2 < argc) {
            const auto b = std::find_if(std::begin(kButtons), std::end(kButtons), [&](const char* k) { return !std::strcmp(k, argv[i + 1]); });
            if (b == std::end(kButtons)) { std::cerr << "unknown button " << argv[i + 1] << " (A B X Y L R START SELECT UP DOWN LEFT RIGHT)\n"; return 2; }
            presses.emplace_back(std::atol(argv[i + 2]), 1u << (b - std::begin(kButtons)));
            i += 2;
        }
        else if (!std::strcmp(argv[i], "--window")) window = true;
        else if (!std::strcmp(argv[i], "--hidden")) window = hidden = true;  // a window never shown: tests and measurements
        else if (!std::strcmp(argv[i], "--scale") && i + 1 < argc) scale = std::clamp(std::atoi(argv[++i]), 1, 8);
        else if (!std::strcmp(argv[i], "--fast-until") && i + 1 < argc) fast_until = std::atol(argv[++i]);
        else if (!std::strcmp(argv[i], "--dump-textures") && i + 1 < argc) texture_dir = argv[++i];
        else if (!std::strcmp(argv[i], "--textures") && i + 1 < argc) pack_dir = argv[++i];
        else if (!std::strcmp(argv[i], "--renderer") && i + 1 < argc && (!std::strcmp(argv[i + 1], "gpu") || !std::strcmp(argv[i + 1], "software"))) renderer = argv[++i];
        else if (!std::strcmp(argv[i], "--movie-filter") && i + 1 < argc) movie_filter = argv[++i];
        else if (!std::strcmp(argv[i], "--resolution") && i + 1 < argc) resolution = std::clamp(std::atoi(argv[++i]), 1, 8);
        else { std::cerr << "unknown argument " << argv[i] << "\n"; return 2; }
    }
    if (native.empty()) { std::cerr << "run needs --native <library>, which prepare makes\n"; return 2; }
    std::vector<ScriptedInput> script;
    if (!script_path.empty()) {
        std::ifstream in(fs::u8path(script_path), std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        size_t bad = 0;
        if (!in.is_open() || !ParseInputScript(text, &script, &bad)) {
            std::cerr << script_path << (in.is_open() ? ": bad line " + std::to_string(bad) : ": cannot read") << "\n";
            return 2;
        }
    }
    if (frames < 0 && !window && !console) frames = 600;
    for (auto& d : dumps) if (frames >= 0) frames = std::max(frames, d.first);
    for (auto& d : state_saves) if (frames >= 0) frames = std::max(frames, d.first);
    // the player's settings, from the file the launcher writes for both engines
    const CtrSettings settings = data.empty() ? CtrSettings() : ParseSettings(ReadText(fs::u8path(data) / ".." / "zakuro" / "settings.toml"));
    if (!scale) scale = settings.scale ? settings.scale : 2;
    if (renderer.empty()) renderer = settings.renderer;
    if (!resolution) resolution = settings.resolution;
    if (movie_filter.empty()) movie_filter = settings.movie_filter;
    mute = mute || settings.mute;
    std::string layout = settings.layout;
    ScreenLayout screens = LayoutScreens(layout, settings.top_shape);
    std::printf("screens: %s, top %s (%.0fx%.0f)\n", layout.c_str(), settings.top_shape.c_str(), std::ceil(screens.width), screens.height);
#ifndef PRM_CTR_WINDOW
    (void)scale;
    (void)hidden;
    if (window) { std::cerr << "--window needs a build with PRM_WITH_SDL3=ON\n"; return 2; }
#else
    SDL_Window* win = nullptr;
    SDL_Renderer* ren = nullptr;
    SDL_Texture* tex[2] = {};  // the top screen, the bottom one, each drawn into its place of the layout
    int canvas_w = 0, canvas_h = 0;  // the renderer's logical size, the layout's
    Uint64 due_ns = 0;  // when the next frame is shown
    if (window) {
        const int ww = int(std::ceil(screens.width)) * scale, wh = int(screens.height) * scale;
        // the GPU renderer draws on the window renderer's device, so its pictures are shown without a copy back
        const SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE | (hidden ? SDL_WINDOW_HIDDEN : 0);
        if (SDL_Init(SDL_INIT_VIDEO) && renderer == "gpu" && (win = SDL_CreateWindow("PersonaRM", ww, wh, flags)) &&
            !(ren = SDL_CreateGPURenderer(nullptr, win)))
            ren = SDL_CreateRenderer(win, nullptr);
        if (win && !ren) SDL_DestroyWindow(win), win = nullptr;
        if (ren) SDL_SetRenderVSync(ren, 0);  // the GPU renderer's swapchain waits for vsync by default; the loop paces itself
        if (!win && !SDL_CreateWindowAndRenderer("PersonaRM", ww, wh, flags, &win, &ren)) {
            std::cerr << "cannot open a window: " << SDL_GetError() << "\n";
            return 1;
        }
        SDL_SetRenderVSync(ren, 0);  // paced below to the console's 59.83 Hz, which a display's (60, 144) is not
        for (int i = 0; i < 2; ++i) {
            tex[i] = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, i ? 320 : 400, 240);
            // a wider top screen is the game's 400 columns stretched: smooth them rather than repeat every 15th
            SDL_SetTextureScaleMode(tex[i], !i && settings.top_shape != "console" ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST);
        }
    }
#endif
    Cartridge c;
    std::string err;
    if (!c.Open(argv[2], &err)) { std::cerr << argv[2] << ": " << err << "\n"; return 1; }
    auto rt = std::make_unique<Runtime>();
    if (fixed_clock) rt->clock_ms = 3976214400000ull;  // 2026-01-01 00:00, so two runs see the same clock
    rt->save_dir = !save_dir.empty() ? save_dir : !data.empty() ? (fs::u8path(data) / "user").u8string() : "user";
    if (!OpenLibrary(native, &rt->library, &err) || !rt->Load(&c, &err)) { std::cerr << err << "\n"; return 1; }
    FILE* t = nullptr;
    if (!trace.empty() && !(t = std::fopen(trace.c_str(), "w"))) { std::cerr << "cannot write " << trace << "\n"; return 1; }
    rt->SetTrace(t);
    personarm::ctr::gpu::TexturePack pack;
    {
        const fs::path base = fs::u8path(data.empty() ? "." : data);
        char id[24];
        std::snprintf(id, sizeof id, "%016llX", static_cast<unsigned long long>(c.exheader.program_id));
        if (pack_dir.empty() && settings.texture_packs) {  // the folder both engines read, else the one Native read before
            const fs::path mods = base / "mods" / id / "textures";
            std::error_code ec;
            pack_dir = (fs::is_directory(mods, ec) ? mods : base / "load" / "textures").u8string();
        }
        if (texture_dir.empty() && settings.dump_textures) texture_dir = (base / "dump" / "textures").u8string();
        std::string log;
        const size_t found = pack_dir.empty() ? 0 : pack.Open(pack_dir, c.exheader.program_id, &log);
        std::cerr << log;
        if (found) std::fprintf(stderr, "texture pack: %zu textures in %s (%s hash)\n", found, pack_dir.c_str(), pack.new_hash ? "new" : "legacy");
        if (!texture_dir.empty()) {
            if (!found) pack.new_hash = true;  // a new pack
            pack.DumpTo(texture_dir, c.exheader.program_id);
        }
        rt->Gpu().replace_texture = [&pack](uint32_t format, int w, int h, const uint8_t* bytes, const uint32_t* texels) {
            return pack.Find(format, w, h, bytes, texels);
        };
    }
    // the cheats, the launcher's enhancements among them: the overrides prepare compiled in read the bytes they write
    std::vector<Cheat> cheats;
    if (!data.empty()) {
        char name[24];
        std::snprintf(name, sizeof name, "%016llX.txt", static_cast<unsigned long long>(c.exheader.program_id));
        cheats = ParseCheats(ReadText(fs::u8path(data) / "cheats" / name));
        int on = 0;
        for (const Cheat& ch : cheats) {
            if (!ch.enabled) continue;
            ++on;
            if (!ch.supported) std::cerr << "cheat [" << ch.name << "] is not run: only plain writes are supported\n";
        }
        if (!cheats.empty()) std::printf("cheats: %zu, %d of them on\n", cheats.size(), on);
    }
#ifdef PRM_CTR_WINDOW
    personarm::ctr::gpu::PicaGpu gpu;  // --renderer gpu
    bool use_gpu = renderer == "gpu";
    gpu.movie_filter = movie_filter == "off" ? 0 : movie_filter == "smooth" ? 1 : 2;
    if (use_gpu) {
        std::string why;
        if (!window && !SDL_InitSubSystem(SDL_INIT_VIDEO)) why = SDL_GetError();
        else if (gpu.Init(uint32_t(resolution), &why, ren ? SDL_GetGPURendererDevice(ren) : nullptr)) gpu.Attach(&rt->Gpu());
        else use_gpu = false;
        if (use_gpu) std::printf("renderer: gpu (%s), %ux\n", gpu.Driver(), gpu.Scale());
        else std::fprintf(stderr, "renderer: software (no GPU renderer: %s)\n", why.c_str());
    }
#else
    if (renderer == "gpu") std::fprintf(stderr, "renderer: software (a build without SDL3)\n");
    (void)resolution;
    (void)movie_filter;
#endif
    // Autosave: not headless or --hidden runs (tests, tools) unless PRM_AUTOSAVE is set
    Autosaver autosave;
    autosave.path = (fs::u8path(rt->save_dir) / "states" / "autosave.state").u8string();
    if ((window && !hidden) || std::getenv("PRM_AUTOSAVE")) autosave.trigger.sign = GameSignOf(c.exheader.program_id);
    if (autosave.trigger.sign.field) autosave.Reserve();
    AudioOut sound;
    if (!sound.Open(wav, mute, settings.volume)) { std::cerr << "cannot write " << wav << "\n"; return 1; }
#ifdef PRM_CTR_SDL
    // a run that plays a script or a console's commands is a test: the pad someone else is playing with stays out of it
    const bool pads = !console && !hidden && (window || script_path.empty()) && SdlInputOpen(settings);
#endif
#ifdef PRM_CTR_WINDOW
    // the in-game menu, saving to the files the settings and cheats came from
    char title_id[24];
    std::snprintf(title_id, sizeof title_id, "%016llX.txt", static_cast<unsigned long long>(c.exheader.program_id));
    PauseMenu menu(ren, settings, data.empty() ? "" : (fs::u8path(data) / ".." / "zakuro" / "settings.toml").u8string(),
                   data.empty() ? "" : (fs::u8path(data) / "cheats" / title_id).u8string(), c.exheader.program_id, &cheats, rt.get(), &autosave);
#endif
    bool quit = false, paused = false, quit_all = false, ff = false;  // ff: fast-forward held (the window's)
#ifdef PRM_CTR_WINDOW
    // Achievements (docs/ACHIEVEMENTS.md): <save dir>/achievements-<game>.json. Only a player's run unlocks them: a
    // shown window; headless and --hidden runs (tests, tools) do not, unless PRM_ACHIEVEMENTS is set.
    namespace ach = personarm::ach;
    const uint64_t tid = c.exheader.program_id;
    const std::string ach_game = tid == kSmt4TitleId ? "smt4" : tid == 0x000400000019A200ull || tid == 0x00040000001A6B00ull ? "smt4a" : "";
    ach::Mode ach_mode = ach::ParseMode(settings.achievements);  // the pause menu may change it
    ach::Tracker achievements;
    ach::Toaster toaster;
    ach::Smt4Detector ach_detector;
    ach::Smt4aDetector ach_detector_a;
    auto open_achievements = [&] {
        if (achievements.Active() || ach_game.empty() || ach_mode == ach::Mode::kOff || !((window && !hidden) || std::getenv("PRM_ACHIEVEMENTS"))) return;
        std::vector<ach::Def> defs;
        std::error_code ec;
        if (ach::LoadDefs(ach_game, {fs::u8path(argv[0]).parent_path(), fs::current_path(ec)}, &defs, &err))
            achievements.Open(ach_game, std::move(defs), fs::u8path(rt->save_dir) / ("achievements-" + ach_game + ".json"));
        else std::fprintf(stderr, "[achievements] off: %s\n", err.c_str());
    };
    open_achievements();
    // the software renderer's window, behind time for 3 frames in a row, skips every other picture so the game and
    // its sound keep their speed. Never two in a row: the screen would swap to a buffer holding an older picture.
    // The GPU renderer draws fast enough not to need it: a late frame there only runs late.
    int late = 0;
    if (window && !use_gpu) rt->Gpu().skip_picture = PerFrame(*rt, [&, skipped = false]() mutable {
        return skipped = !skipped && late >= 3;
    });
    // PRM_CTR_PACING=1: once a second on stderr, where a window's time went
    const bool pacing = std::getenv("PRM_CTR_PACING");
    Uint64 t_run = 0, t_draw = 0, t_present = 0, t_delay = 0, t_from = SDL_GetTicksNS(), frames_from = 0, lates = 0;
    personarm::ctr::gpu::Stats was = rt->Gpu().stats;
    TouchCursor cursor;     // the controller's touch: right stick and settings' touch_pad
    bool overlay = true, overlay_held = false, overlay_auto = false;  // layout single's bottom screen: there until toggled off, its input down, shown for the cursor
    ScreenPress left, right;  // the mouse's buttons
    bool look = false;      // the free camera's mouse: the right button held in the field, the pointer hidden meanwhile
    float look_x = 0, look_y = 0;  // its motion since the last frame
    float look_from_x = 0, look_from_y = 0;  // where the pointer was, and goes back to
    bool pad_lost = false;  // a controller in use was unplugged: paused until one comes back or a key or button is pressed
#endif
    if (skip_pictures) rt->Gpu().skip_picture = PerFrame(*rt, [n = 0]() mutable { return ++n % 2 == 0; });
    const std::vector<uint8_t> boot = SaveState(*rt);  // the machine before its first frame, for a jump to itself
    if (!load_state.empty() && !LoadStateFile(*rt, load_state, &err)) { std::cerr << load_state << ": " << err << "\n"; return 1; }
    const auto started = std::chrono::steady_clock::now();
    auto drawn_from = started;  // --fast-until: when drawing started, for the drawn stretch's time per frame
    std::vector<float> frame_ms;  // each frame's run time, for the summary's frame time line
    uint64_t console_until = rt->frames;
    bool console_draws = false;
    // --console: commands until one runs frames; false: stdin ended or "quit"
    auto read_console = [&] {
        for (std::string line; std::getline(std::cin, line);) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            const size_t space = line.find(' ');
            const std::string cmd = line.substr(0, space), arg = space == std::string::npos ? "" : line.substr(space + 1);
            std::string answer = "ok";
            size_t bad = 0;
            unsigned address = 0, size = 0, value = 0;
            if (cmd == "quit") return false;
            if (cmd == "run" || cmd == "runall") {
                console_until = rt->frames + std::strtoull(arg.c_str(), nullptr, 10);
                console_draws = cmd == "runall";
                if (console_until > rt->frames) return true;
            } else if (cmd == "input") {
                if (!ParseInputScript(arg, &script, &bad)) answer = "bad input";
            } else if (cmd == "state") {
                if (!SaveStateFile(*rt, arg, &err)) answer = err;
            } else if (cmd == "load") {
                autosave.trigger.Forget();
                if (LoadStateFile(*rt, arg, &err)) answer = "frame " + std::to_string(console_until = rt->frames);
                else answer = err;
            } else if (cmd == "shot") {
                int w = 0, h = 0;
                const std::vector<uint32_t> px = ComposeScreens(screens, rt->Screen(0), rt->Screen(1), &w, &h);
                if (!personarm::PngCodec::EncodeToFile(arg, w, h, reinterpret_cast<const uint8_t*>(px.data()))) answer = "cannot write " + arg;
            } else if (cmd == "mem" && std::sscanf(arg.c_str(), "%x %u", &address, &size) == 2 && size <= 1u << 20) {
                std::vector<uint8_t> bytes(size);
                answer = rt->mem.Read(address, bytes.data(), size) ? "" : "unmapped";
                char hex[3];
                if (answer.empty()) for (uint8_t b : bytes) std::snprintf(hex, sizeof hex, "%02x", b), answer += hex;
            } else if (cmd == "poke" && std::sscanf(arg.c_str(), "%x %u %x", &address, &size, &value) == 3 && (size == 1 || size == 2 || size == 4)) {
                if (!rt->mem.Write(address, &value, size)) answer = "unmapped";
            } else {
                answer = "unknown command";
            }
            std::cout << "@" << answer << std::endl;
        }
        return false;
    };
    for (;;) {
        if (console) {
            if (rt->frames >= console_until) {
                std::cout << "@frame " << rt->frames << " interpreted " << rt->interpreted << std::endl;
                if (!read_console()) break;
            }
            rt->Gpu().skip_draws = !console_draws && rt->frames + 12 < console_until;
        }
        rt->hid_input = ScriptedAt(script, rt->frames);
        for (auto& p : presses)
            if (long(rt->frames) >= p.first && long(rt->frames) < p.first + 8) rt->hid_input.buttons |= p.second;
#ifdef PRM_CTR_SDL
#ifdef PRM_CTR_WINDOW
        paused = menu.IsOpen() || pad_lost;
        sound.Gain(paused ? 0.0f : menu.Gain());
        if (pads && !menu.Blocking()) {  // the player's input on top of the script's
#else
        if (pads) {
#endif
            const HidInput live = SdlInputRead();
            rt->hid_input.buttons |= live.buttons;
            if (live.circle_x || live.circle_y) { rt->hid_input.circle_x = live.circle_x; rt->hid_input.circle_y = live.circle_y; }
        }
#endif
        ApplyCheats(cheats, rt->mem);  // once a frame, as Classic does
#ifdef PRM_CTR_WINDOW
        const CameraSettings camera = menu.Camera();
        float mx = 0, my = 0, px = 0, py = 0;  // the pointer, in the window and in the picture
        uint16_t tx = 0, ty = 0;               // the bottom screen's pixel under it
        const SDL_MouseButtonFlags mouse = window ? SDL_GetMouseState(&mx, &my) : 0;
        const bool on_bottom = window && SDL_RenderCoordinatesFromWindow(ren, mx, my, &px, &py) && BottomPixel(screens, px, py, &tx, &ty);
        // over the top screen (single) a press belongs to the screen it began on: dragged in it does not touch, and
        // one on the bottom screen does not turn the camera
        const bool single = layout == "single", over = on_bottom && !menu.Blocking();
        const bool left_bottom = left.Step(mouse & SDL_BUTTON_LMASK, over), right_bottom = right.Step(mouse & SDL_BUTTON_RMASK, over);
        {   // the free camera's mouse: the pointer is back as soon as the button is let go, a menu opens, the window
            // loses focus or the field's controls stop
            const bool want = window && camera.on && rt->camera.Field() && !paused && !menu.Blocking() &&
                              (mouse & SDL_BUTTON_RMASK) && !(single && right_bottom) && (SDL_GetWindowFlags(win) & SDL_WINDOW_INPUT_FOCUS);
            if (want != look) {
                if (want) SDL_GetMouseState(&look_from_x, &look_from_y);
                SDL_SetWindowRelativeMouseMode(win, look = want);
                if (!want && (SDL_GetWindowFlags(win) & SDL_WINDOW_INPUT_FOCUS)) SDL_WarpMouseInWindow(win, look_from_x, look_from_y);
                look_x = look_y = 0;
            }
            if (look) rt->hid_input.looking = true, rt->hid_input.mouse_x = look_x, rt->hid_input.mouse_y = look_y;
            look_x = look_y = 0;
        }
        if (window && !menu.Blocking()) {  // the left mouse button on the bottom screen, wherever the layout puts it, touches it
            if (!look && on_bottom && (mouse & SDL_BUTTON_LMASK) && (left_bottom || !single)) {
                rt->hid_input.touch = true;
                rt->hid_input.touch_x = tx;
                rt->hid_input.touch_y = ty;
            }
            // else the controller's: a finger on its touchpad, or the touch button at the right stick's cursor
            const SdlHostInput host = pads && !paused ? SdlHostRead() : SdlHostInput();
            // in the field the right stick is the camera's, unless the cursor's button is held
            const bool turns = camera.on && rt->camera.Field() && !host.cursor;
            if (turns && (host.stick_x || host.stick_y)) rt->hid_input.stick_x = host.stick_x, rt->hid_input.stick_y = -host.stick_y;
            const bool tap = cursor.Step(turns ? 0 : host.stick_x, turns ? 0 : host.stick_y, host.tap);
            if (!rt->hid_input.touch && (host.finger || tap)) {
                rt->hid_input.touch = true;
                rt->hid_input.touch_x = uint16_t(host.finger ? std::min(host.finger_x * 320, 319.0f) : cursor.x);
                rt->hid_input.touch_y = uint16_t(host.finger ? std::min(host.finger_y * 240, 239.0f) : cursor.y);
            }
            if (single && host.overlay && !overlay_held) overlay = !overlay;
            overlay_held = host.overlay;
            overlay_auto = host.cursor || host.finger || cursor.Shown();  // what is touched is seen
            ff = host.fast_forward;
        } else {
            ff = false;
        }
#else
        const CameraSettings camera = settings.camera;
#endif
        if (!paused) {
            const HidInput& in = rt->hid_input;
            rt->camera.Frame(camera, {in.stick_x, in.stick_y, in.looking, in.mouse_x, in.mouse_y, (in.buttons & kHidB) != 0});
        }
        if (fast_until) rt->Gpu().skip_draws = long(rt->frames) < fast_until;
        if (fast_until && long(rt->frames) == fast_until) drawn_from = std::chrono::steady_clock::now();
        const auto ran_from = std::chrono::steady_clock::now();
        if ((frames >= 0 && long(rt->frames) >= frames) || quit) break;
        if (!paused && !rt->RunFrame()) {
            if (!rt->jump_to_self) break;
            rt->jump_to_self = false;  // the game jumped to itself and exited: it starts again from its boot
            rt->stop.clear();
            const uint64_t ran = rt->frames;  // the count goes on, for scripts, dumps and the summary
            if (!LoadState(*rt, boot, &err)) { std::cerr << "restart: " << err << "\n"; return 1; }
            rt->frames = ran;
            autosave.trigger.Forget();
            continue;
        }
#ifdef PRM_CTR_WINDOW
        const bool autosaves = menu.Settings().autosave, menu_open = menu.IsOpen();
#else
        const bool autosaves = settings.autosave, menu_open = false;
#endif
        if (autosaves && !paused &&
            autosave.trigger.Due([&](uint32_t a) { uint32_t v = 0; rt->mem.Read(a, &v, 4); return v; },
                                 std::chrono::duration_cast<std::chrono::seconds>(ran_from.time_since_epoch()).count()))
            autosave.Write(*rt);
        if (autosaves && paused && menu_open && autosave.trigger.Take()) autosave.Write(*rt);  // unseen under the menu
        if (ff) rt->audio_out.clear();  // fast-forward drops the sound rather than play it pitched up
        else sound.Put(rt->audio_out);
#ifdef PRM_CTR_WINDOW
        if (ach::ParseMode(menu.Achievements()) != ach_mode) ach_mode = ach::ParseMode(menu.Achievements()), open_achievements();
        if (achievements.Active() && ach_mode != ach::Mode::kOff && !paused) {
            const int64_t now_s = int64_t(std::time(nullptr));
            const ach::ReadMem read = [&](uint32_t a, int n) { uint32_t v = 0; rt->mem.Read(a, &v, uint32_t(n)); return v; };
            if (ach_game == "smt4") {
                const uint32_t exp = read(ach::Smt4Detector::kHeroExp, 4), macca = read(ach::Smt4Detector::kMacca, 4);
                static uint64_t seen = ~0ull;  // PRM_ACHIEVEMENTS=trace: what the detectors read, when it changes
                if (!std::strcmp(std::getenv("PRM_ACHIEVEMENTS") ? std::getenv("PRM_ACHIEVEMENTS") : "", "trace") && (uint64_t(exp) << 32 | macca) != seen)
                    seen = uint64_t(exp) << 32 | macca, std::printf("[achievements] frame %llu: exp %u macca %u level %u\n", static_cast<unsigned long long>(rt->frames), exp, macca, read(ach::Smt4Detector::kHeroLevel, 2));
                ach_detector.Step(achievements, read, now_s);
            } else if (rt->frames % 60 == 0) {  // the IV save bonus: a file of the game's own save data, looked at once a second
                char name[24];
                std::snprintf(name, sizeof name, "%016llX", static_cast<unsigned long long>(tid));
                std::ifstream f(fs::u8path(rt->save_dir) / "savedata" / name / "sdds4game0.sav", std::ios::binary);
                ach_detector_a.Step(achievements, ach::Smt4aDetector::HasIvBonus(std::string(std::istreambuf_iterator<char>(f), {})), now_s);
            }
            achievements.Play(double(kCyclesPerFrame) / double(kCpuHz), now_s);
            if (!achievements.toasts.empty()) std::printf("[achievements] at frame %llu\n", static_cast<unsigned long long>(rt->frames));
            for (; !achievements.toasts.empty(); achievements.toasts.pop_front())
                if (ach_mode == ach::Mode::kOn) toaster.Push(achievements.toasts.front());
        }
#endif
        const auto ran_ns = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - ran_from).count());
        frame_ms.push_back(float(double(ran_ns) / 1e6));
        for (auto& d : dumps) {
            if (long(rt->frames) != d.first || window) continue;  // a window's are what it shows, taken below
            int w = 0, h = 0;
            const std::vector<uint32_t> px = ComposeScreens(screens, rt->Screen(0), rt->Screen(1), &w, &h);
            if (!personarm::PngCodec::EncodeToFile(d.second, w, h, reinterpret_cast<const uint8_t*>(px.data()))) {
                std::cerr << "cannot write " << d.second << "\n";
                return 1;
            }
        }
        for (auto& d : state_saves)
            if (long(rt->frames) == d.first && !SaveStateFile(*rt, d.second, &err)) { std::cerr << err << "\n"; return 1; }
#ifdef PRM_CTR_WINDOW
        if (window) {
            const Uint64 win_from = SDL_GetTicksNS();
            auto relayout = [&] {  // the window sized for `layout`
                screens = LayoutScreens(layout, settings.top_shape);
                if (!(SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN)) SDL_SetWindowSize(win, int(std::ceil(screens.width)) * scale, int(screens.height) * scale);
            };
            for (SDL_Event e; SDL_PollEvent(&e);) {
                if (e.type == SDL_EVENT_QUIT) quit = true;
                if (e.type == SDL_EVENT_MOUSE_MOTION && look) look_x += e.motion.xrel, look_y += e.motion.yrel;
                if (const int plugged = SdlInputEvent(e)) pad_lost = plugged < 0;
                else if (pad_lost && (e.type == SDL_EVENT_KEY_DOWN || e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN || e.type == SDL_EVENT_MOUSE_BUTTON_DOWN)) {
                    pad_lost = false;  // played on without it
                    continue;
                }
                if (menu.Event(e) || e.type != SDL_EVENT_KEY_DOWN || e.key.repeat) continue;  // Esc, Guide or Start+Select open the menu
                const bool full = SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN;
                if (e.key.key == SDLK_F11 || (e.key.key == SDLK_RETURN && (e.key.mod & SDL_KMOD_ALT))) SDL_SetWindowFullscreen(win, !full);
                if (e.key.key == SDLK_F9 || e.key.key == SDLK_F10) {  // the next layout, or the other screen alone, until the run ends
                    layout = e.key.key == SDLK_F9 ? NextLayout(layout) : OtherScreen(layout);
                    relayout();
                }
            }
            Overlay o{0, 0, overlay || overlay_auto, menu.Settings().overlay_size, menu.Settings().overlay_corner};
            personarm::ui::OutputSize(ren, &o.window_w, &o.window_h);
            screens = LayoutScreens(layout, settings.top_shape, o);
            if (const int w = int(std::ceil(screens.width)), h = int(screens.height); w != canvas_w || h != canvas_h)
                SDL_SetRenderLogicalPresentation(ren, canvas_w = w, canvas_h = h, SDL_LOGICAL_PRESENTATION_LETTERBOX);
            // fast-forward shows one picture in fast_forward_max
            const int speed = ff ? settings.fast_forward_max : 1;
            const bool show = speed == 1 || rt->frames % uint64_t(speed) == 0;
            SDL_RenderClear(ren);
            const Rect* place[2] = {&screens.top, &screens.bottom};
            for (int i = 0; i < 2 && show; ++i) {
                if (place[i]->w <= 0) continue;
                SDL_Texture* shown = nullptr;
                uint32_t address = 0, stride = 0;
                personarm::ctr::gpu::Color format{};
                if (use_gpu && rt->ScreenBuffer(i, &address, &format, &stride) &&
                    (shown = gpu.ScreenTexture(i, address, format, stride, i ? 320 : 400, ren)))
                    SDL_SetTextureScaleMode(shown, SDL_SCALEMODE_LINEAR);  // at the internal resolution, smoothed to the window
                if (!shown) {  // in memory: the software renderer's, or a picture the CPU made
                    const std::vector<uint32_t> px = rt->Screen(i);
                    SDL_UpdateTexture(tex[i], nullptr, px.data(), (i ? 320 : 400) * 4);
                    shown = tex[i];
                }
                const SDL_FRect r{place[i]->x, place[i]->y, place[i]->w, place[i]->h};
                SDL_RenderTexture(ren, shown, nullptr, &r);
            }
            switch (menu.Draw(layout, scale)) {
                case PauseMenu::kLayout: relayout(); break;
                case PauseMenu::kOverlay: overlay_auto = true; break;  // seen in its new place until the menu closes
                case PauseMenu::kLauncher: quit = true; break;
                case PauseMenu::kQuit: quit = quit_all = true; break;
                default: break;
            }
            for (auto& d : dumps) {
                if (long(rt->frames) != d.first) continue;
                SDL_Surface* got = SDL_RenderReadPixels(ren, nullptr);
                SDL_Surface* px = got ? SDL_ConvertSurface(got, SDL_PIXELFORMAT_ABGR8888) : nullptr;
                if (!px || !personarm::PngCodec::EncodeToFile(d.second, px->w, px->h, static_cast<const uint8_t*>(px->pixels))) {
                    std::cerr << "cannot write " << d.second << ": " << SDL_GetError() << "\n";
                    return 1;
                }
                SDL_DestroySurface(px);
                SDL_DestroySurface(got);
            }
            if (toaster.Busy()) {  // the achievement pop-up, after the frame dumps: never in one
                float ow = 0, oh = 0;
                personarm::ui::OutputSize(ren, &ow, &oh);
                personarm::ui::Render(ren, toaster.Frame(SDL_GetTicks(), ow, oh));
            }
            if (show) {  // the window's own notes, over everything and never in a dump
                SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
                const Rect& b = screens.bottom;
                if (cursor.Shown() && b.w > 0) {  // a white cross outlined in black, visible on any picture
                    const float cx = b.x + cursor.x * b.w / 320, cy = b.y + cursor.y * b.h / 240;
                    const SDL_FRect outline[2] = {{cx - 5, cy - 1, 11, 3}, {cx - 1, cy - 5, 3, 11}}, cross[2] = {{cx - 4, cy, 9, 1}, {cx, cy - 4, 1, 9}};
                    SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
                    SDL_RenderFillRects(ren, outline, 2);
                    SDL_SetRenderDrawColor(ren, 255, 255, 255, 255);
                    SDL_RenderFillRects(ren, cross, 2);
                }
                if (pad_lost) {
                    float ww = 0, wh = 0;
                    personarm::ui::OutputSize(ren, &ww, &wh);
                    personarm::ui::Render(ren, personarm::ui::ControllerLost(ww, wh));
                }
                if (ff) {
                    SDL_SetRenderDrawColor(ren, 255, 255, 255, 200);
                    SDL_RenderDebugText(ren, std::ceil(screens.width) - 44, 4, "FF >>");
                }
                SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);  // SDL_RenderClear's colour
            }
            const Uint64 drawn_at = SDL_GetTicksNS();
            if (show) SDL_RenderPresent(ren);
            // a frame each 1/59.83 s; behind time, the frames run back to back to catch up (the software renderer's
            // skip pictures too), and only after a stall of a quarter second do they go on from now instead
            const Uint64 frame_ns = kCyclesPerFrame * 1000000000ull / kCpuHz / Uint64(speed), now = SDL_GetTicksNS();
            // due_ns: when this frame began; late once the next is due
            late = due_ns && now > due_ns + frame_ns ? late + 1 : 0;
            due_ns += frame_ns;
            if (due_ns == frame_ns || now > due_ns + 15 * frame_ns) due_ns = now;  // the next frame starts now, without a wait
            // the sound about to run dry after late frames: no wait until it is three frames ahead again. Paced by the clock
            // alone it stayed under a frame ahead, and each late frame (the opening movie's decoder takes most of one)
            // played a gap, heard as distorted sound; --dump-audio has none
            if (!paused && !ff && sound.Short(0.05)) due_ns = now;
            if (due_ns > now) SDL_DelayPrecise(due_ns - now);
            if (pacing) {
                const Uint64 end = SDL_GetTicksNS();
                t_run += ran_ns, t_draw += drawn_at - win_from, t_present += now - drawn_at, t_delay += end - now;
                lates += late > 0;
                if (end - t_from >= 1000000000ull) {
                    const auto& s = rt->Gpu().stats;
                    const double n = std::max(1.0, double(rt->frames - frames_from));  // 0 while paused
                    std::fprintf(stderr, "pacing: %.0f frames, %llu late, %llu pictures skipped, %llu swaps refused, %llu stale; ms/frame run %.2f draw %.2f present %.2f delay %.2f\n",
                                 n, static_cast<unsigned long long>(lates), static_cast<unsigned long long>(s.skipped - was.skipped),
                                 static_cast<unsigned long long>(s.refused - was.refused), static_cast<unsigned long long>(s.stale - was.stale),
                                 t_run / n / 1e6, t_draw / n / 1e6, t_present / n / 1e6, t_delay / n / 1e6);
                    t_run = t_draw = t_present = t_delay = lates = 0, t_from = end, frames_from = rt->frames, was = s;
                }
            }
        }
#endif
    }
#ifdef PRM_CTR_WINDOW
    const bool autosave_on_quit = menu.Settings().autosave;
#else
    const bool autosave_on_quit = settings.autosave;
#endif
    // quitting from a running game (not the title menu, not a game that stopped by itself)
    if (autosave_on_quit && rt->stop.empty() && autosave.trigger.InGame()) autosave.Write(*rt), autosave.Wait();
#ifdef PRM_CTR_WINDOW
    achievements.Save();  // the play time since the last minute
    if (use_gpu)
        std::printf("gpu renderer: %llu submissions, %llu readbacks, %llu uploads, %llu textures, %llu pipelines, %llu draw calls\n",
                    static_cast<unsigned long long>(gpu.counters.flushes), static_cast<unsigned long long>(gpu.counters.readbacks),
                    static_cast<unsigned long long>(gpu.counters.uploads), static_cast<unsigned long long>(gpu.counters.textures),
                    static_cast<unsigned long long>(gpu.counters.pipelines), static_cast<unsigned long long>(gpu.counters.draws));
    gpu.Attach(nullptr);
    gpu.Shutdown();  // before the window's renderer, whose device it may use
    // video only: SDL_Quit here would free the sound's stream, which ~AudioOut then frees again (heap corruption)
    if (window) { SDL_DestroyTexture(tex[0]); SDL_DestroyTexture(tex[1]); SDL_DestroyRenderer(ren); SDL_DestroyWindow(win); SDL_QuitSubSystem(SDL_INIT_VIDEO); }
#endif
    if (t) std::fclose(t);
    std::cout << rt->frames << " frames, " << rt->svcs << " svcs, " << rt->requests << " requests, " << rt->swaps << " pictures, "
              << rt->interpreted << " instructions interpreted\n";
    // the entry points the library lacked go next to it, for the next preparation to recompile (prepare.h)
    if (AddHints(fs::u8path(native).parent_path() / kHintsFile, {rt->missed.begin(), rt->missed.end()}))
        std::cout << rt->missed.size() << " entry points the library lacks, noted in " << kHintsFile << " for the next prepare\n";
    {  // host time: frames per second and where it went
        const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
        const double cpu = double(rt->cpu_ns) / 1e9, gpu = double(rt->gpu_ns) / 1e9;
        std::printf("time: %.1f s, %.1f frames per second; game code %.1f s, gpu %.1f s, other %.1f s\n", s, double(rt->frames) / s, cpu, gpu,
                    s - cpu - gpu);
        if (frame_ms.size() > 1) {
            const size_t worst = size_t(std::max_element(frame_ms.begin() + 1, frame_ms.end()) - frame_ms.begin());  // the first frame boots
            const float slowest = frame_ms[worst];
            std::vector<float> sorted(frame_ms.begin() + 1, frame_ms.end());
            std::sort(sorted.begin(), sorted.end());
            std::printf("frame time: median %.2f ms, 99th percentile %.2f ms, slowest %.2f ms (frame %zu)\n", sorted[sorted.size() / 2],
                        sorted[sorted.size() * 99 / 100], slowest, worst + 1);
        }
        if (fast_until && long(rt->frames) > fast_until)
            std::printf("drawn: frames %ld-%llu, %.2f ms per frame\n", fast_until, static_cast<unsigned long long>(rt->frames),
                        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - drawn_from).count() / double(long(rt->frames) - fast_until));
    }
    if (rt->pica) {
        const personarm::ctr::gpu::Stats& g = rt->pica->stats;
        std::cout << "gpu: " << g.lists << " lists, " << g.draws << " array draws, " << g.triangles << " triangles, " << g.pixels << " pixels, "
                  << g.fills << " fills, " << g.transfers << " transfers, " << g.copies << " copies, texture formats 0x" << Hex(g.texture_formats, 0)
                  << ", " << g.unknown << " not implemented" << (g.mipmapped ? ", " + std::to_string(g.mipmapped) + " with mipmaps or a min filter" : std::string()) << (g.skipped ? ", " + std::to_string(g.skipped) + " pictures skipped" : std::string()) << (g.missing ? ", not drawn yet: " + personarm::ctr::gpu::MissingNames(g.missing) : std::string())
                  << "\n";
    }
    if (pack.loaded || pack.dumped) std::cout << "textures: " << pack.loaded.load() << " replaced, " << pack.dumped << " dumped\n";
    if (!rt->stop.empty()) {
        const Thread* th = rt->Current();
        std::cout << "stopped" << (th ? " in " + th->name : std::string()) << ": " << rt->stop << "\n";
        return 1;
    }
    return quit_all && std::getenv("PRM_LAUNCHER") ? personarm::ui::kExitQuitAll : 0;  // Quit: the launcher stays closed
}

// The game's calls nest on the main thread's stack, up to RECOMP_DEPTH_LIMIT (src/ctr/recomp.h) frames of up to 4 KiB:
// 8 MiB at worst, past Linux's usual 8 MiB limit (Windows and macOS link 64 MiB, tools/CMakeLists.txt). Linux grows
// the main thread's stack up to the soft limit as it stands when it grows, so raising it here is enough.
static void GrowStack() {
#ifdef __linux__
    constexpr rlim_t kStack = 64ull << 20;
    rlimit r{};
    if (getrlimit(RLIMIT_STACK, &r) || r.rlim_cur == RLIM_INFINITY || r.rlim_cur >= kStack) return;
    r.rlim_cur = r.rlim_max == RLIM_INFINITY ? kStack : std::min(kStack, r.rlim_max);
    if (setrlimit(RLIMIT_STACK, &r) || r.rlim_cur < kStack)
        std::fprintf(stderr, "the stack limit stays under 64 MiB (ulimit -Hs): a deep call chain may crash\n");
#endif
}

int main(int argc, char** argv) {
#if defined(_MSC_VER) && defined(_DEBUG)
    // a debug build (tools/ctr_exit_test.sh): the CRT's heap checks and a crash report on stderr, never in a dialog
    for (int type : {_CRT_WARN, _CRT_ERROR, _CRT_ASSERT}) _CrtSetReportMode(type, _CRTDBG_MODE_FILE), _CrtSetReportFile(type, _CRTDBG_FILE_STDERR);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
#endif
    if (std::getenv("PRM_CTR_NO_CC")) return NoCompiler(argc, argv);  // run by the recompiler as its C compiler (prepare.h)
    if (argc < 3) {
        std::cerr << "usage: personarm_ctr info <image> [--json]\n"
                     "       personarm_ctr extract <image> <outdir> [--code] [--romfs]\n"
                     "       personarm_ctr ls <image> [path]\n"
                     "       personarm_ctr prepare <image> --out <dir> [--low-priority] [--keep-c]\n"
                     "       personarm_ctr run <image> --native <library> [--frames N] [--trace <file>] [--input-script <file>]\n"
                     "                         [--save-dir <dir> | --data <dir>] [--window] [--dump-frame N <png>]... [--press <button> <frame>]... [--dump-textures <dir>]\n"
                     "                         [--textures <dir>] [--fast-until N] [--mute] [--dump-audio <wav>] [--fixed-clock] [--skip-pictures]\n"
                     "                         [--renderer gpu|software] [--resolution N] [--save-state N <file>]... [--load-state <file>]\n";
        return 2;
    }
    const std::string cmd = argv[1];
    if (cmd == "prepare") {
        PrepareOptions o;
        o.image = argv[2];
        o.self = argv[0];
        for (int i = 3; i < argc; ++i) {
            if (!std::strcmp(argv[i], "--out") && i + 1 < argc) o.out = argv[++i];
            else if (!std::strcmp(argv[i], "--low-priority")) o.low_priority = true;
            else if (!std::strcmp(argv[i], "--keep-c")) o.keep_c = true;
            else { std::cerr << "unknown argument " << argv[i] << "\n"; return 2; }
        }
        if (o.out.empty()) { std::cerr << "prepare needs --out <dir>\n"; return 2; }
        return Prepare(o);
    }
    if (cmd == "run") { GrowStack(); return Run(argc, argv); }
    bool json = false, code = false, romfs = false;
    std::vector<std::string> args;
    for (int i = 3; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--json")) json = true;
        else if (!std::strcmp(argv[i], "--code")) code = true;
        else if (!std::strcmp(argv[i], "--romfs")) romfs = true;
        else args.push_back(argv[i]);
    }
    Cartridge c;
    std::string err;
    if (!c.Open(argv[2], &err)) { std::cerr << argv[2] << ": " << err << "\n"; return 1; }
    if (cmd == "info") return Info(c, json);
    if (cmd == "extract" && args.size() == 1) return Extract(c, fs::u8path(args[0]), code, romfs);
    if (cmd == "ls") {
        const std::string prefix = args.empty() ? "/" : args[0];
        for (const RomFsFile& r : c.romfs)
            if (r.path.compare(0, prefix.size(), prefix) == 0) std::cout << Hex(r.offset, 10) << " " << r.size << " " << r.path << "\n";
        return 0;
    }
    std::cerr << "unknown command or arguments\n";
    return 2;
}
