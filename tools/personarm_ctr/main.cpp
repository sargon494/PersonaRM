// personarm_ctr: reads a decrypted 3DS cartridge image (.3ds/.cci). Step 0 of docs/CTR_ROADMAP.md.
//   personarm_ctr info <image> [--json]
//   personarm_ctr extract <image> <outdir> [--code] [--romfs]
//   personarm_ctr ls <image> [path]
//   personarm_ctr prepare <image> --out <dir> [--low-priority] [--keep-c]   (the game's code as a library, src/ctr/prepare.h)
//   personarm_ctr run <image> --native <library> [--frames N] [--trace <file>] [--input-script <file>]
//                     [--save-dir <dir> | --data <dir>] [--mute] [--dump-audio <wav>]   (headless, src/ctr/runtime)
// Exit 0 = ok, 1 = read/check error, 2 = usage.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

#include "ctr/cartridge.h"
#include "ctr/prepare.h"
#include "ctr/runtime/runtime.h"

#ifdef PRM_HAVE_SDL3
#include <SDL3/SDL.h>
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
bool SdlInputOpen();  // sdl_input.cpp
HidInput SdlInputRead();
}
#endif

// Where the game's sound goes: a WAV file (--dump-audio) and the speakers (SDL, which resamples to the device's
// rate). Without --mute and with a device, the run is paced by the sound, a tenth of a second ahead at most.
class AudioOut {
public:
    bool Open(const std::string& wav, bool mute) {
        if (!wav.empty()) {
            wav_ = std::fopen(wav.c_str(), "wb");
            if (!wav_) return false;
            Header(0);
        }
#ifdef PRM_HAVE_SDL3
        if (!mute && SDL_Init(SDL_INIT_AUDIO)) {
            const SDL_AudioSpec spec{SDL_AUDIO_S16, 2, int(audio::kSampleRate)};
            stream_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
            if (stream_) SDL_ResumeAudioStreamDevice(stream_);
            else std::cerr << "no sound: " << SDL_GetError() << "\n";
        }
#else
        (void)mute;
#endif
        return true;
    }
    void Put(std::vector<int16_t>& pcm) {
        if (wav_ && !pcm.empty()) { std::fwrite(pcm.data(), 2, pcm.size(), wav_); bytes_ += uint32_t(pcm.size() * 2); }
#ifdef PRM_HAVE_SDL3
        if (stream_ && !pcm.empty()) {
            SDL_PutAudioStreamData(stream_, pcm.data(), int(pcm.size() * 2));
            for (int i = 0; i < 1000 && SDL_GetAudioStreamQueued(stream_) > int(audio::kSampleRate) * 4 / 10; ++i) SDL_Delay(1);
        }
#endif
        pcm.clear();
    }
    ~AudioOut() {
        if (wav_) { std::fseek(wav_, 0, SEEK_SET); Header(bytes_); std::fclose(wav_); }
#ifdef PRM_HAVE_SDL3
        if (stream_) { SDL_DestroyAudioStream(stream_); SDL_Quit(); }
#endif
    }

private:
    void Header(uint32_t data) {  // RIFF WAVE, PCM 16-bit stereo at the DSP's rate
        auto u32 = [&](uint32_t v) { std::fwrite(&v, 4, 1, wav_); };
        auto u16 = [&](uint16_t v) { std::fwrite(&v, 2, 1, wav_); };
        std::fwrite("RIFF", 1, 4, wav_); u32(36 + data); std::fwrite("WAVEfmt ", 1, 8, wav_);
        u32(16); u16(1); u16(2); u32(audio::kSampleRate); u32(audio::kSampleRate * 4); u16(4); u16(16);
        std::fwrite("data", 1, 4, wav_); u32(data);
    }
    FILE* wav_ = nullptr;
    uint32_t bytes_ = 0;
#ifdef PRM_HAVE_SDL3
    SDL_AudioStream* stream_ = nullptr;
#endif
};

// Runs the game headless for some frames and says where it stopped. Exit 0 when every frame ran.
// Saves go to --save-dir, else <--data>/user (the launcher's per-title data folder, where Zakuro keeps them too),
// else ./user.
static int Run(int argc, char** argv) {
    std::string native, trace, script_path, save_dir, data, wav;
    long frames = 600;
    bool mute = false;
    for (int i = 3; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--native") && i + 1 < argc) native = argv[++i];
        else if (!std::strcmp(argv[i], "--trace") && i + 1 < argc) trace = argv[++i];
        else if (!std::strcmp(argv[i], "--frames") && i + 1 < argc) frames = std::atol(argv[++i]);
        else if (!std::strcmp(argv[i], "--input-script") && i + 1 < argc) script_path = argv[++i];
        else if (!std::strcmp(argv[i], "--save-dir") && i + 1 < argc) save_dir = argv[++i];
        else if (!std::strcmp(argv[i], "--data") && i + 1 < argc) data = argv[++i];
        else if (!std::strcmp(argv[i], "--mute")) mute = true;
        else if (!std::strcmp(argv[i], "--dump-audio") && i + 1 < argc) wav = argv[++i];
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
    Cartridge c;
    std::string err;
    if (!c.Open(argv[2], &err)) { std::cerr << argv[2] << ": " << err << "\n"; return 1; }
    auto rt = std::make_unique<Runtime>();
    rt->save_dir = !save_dir.empty() ? save_dir : !data.empty() ? (fs::u8path(data) / "user").u8string() : "user";
    if (!OpenLibrary(native, &rt->library, &err) || !rt->Load(&c, &err)) { std::cerr << err << "\n"; return 1; }
    FILE* t = nullptr;
    if (!trace.empty() && !(t = std::fopen(trace.c_str(), "w"))) { std::cerr << "cannot write " << trace << "\n"; return 1; }
    rt->SetTrace(t);
    AudioOut sound;
    if (!sound.Open(wav, mute)) { std::cerr << "cannot write " << wav << "\n"; return 1; }
#ifdef PRM_CTR_SDL
    const bool pads = SdlInputOpen();
#endif
    while (long(rt->frames) < frames) {
        rt->hid_input = ScriptedAt(script, rt->frames);
#ifdef PRM_CTR_SDL
        if (pads) {  // the player's input on top of the script's
            const HidInput live = SdlInputRead();
            rt->hid_input.buttons |= live.buttons;
            if (live.circle_x || live.circle_y) { rt->hid_input.circle_x = live.circle_x; rt->hid_input.circle_y = live.circle_y; }
        }
#endif
        if (!rt->RunFrame()) break;
        sound.Put(rt->audio_out);
    }
    if (t) std::fclose(t);
    std::cout << rt->frames << " frames, " << rt->svcs << " svcs, " << rt->requests << " requests, " << rt->swaps << " pictures, "
              << rt->interpreted << " instructions interpreted\n";
    if (!rt->stop.empty()) {
        const Thread* th = rt->Current();
        std::cout << "stopped" << (th ? " in " + th->name : std::string()) << ": " << rt->stop << "\n";
        return 1;
    }
    return 0;
}

int main(int argc, char** argv) {
    if (std::getenv("PRM_CTR_NO_CC")) return NoCompiler(argc, argv);  // run by the recompiler as its C compiler (prepare.h)
    if (argc < 3) {
        std::cerr << "usage: personarm_ctr info <image> [--json]\n"
                     "       personarm_ctr extract <image> <outdir> [--code] [--romfs]\n"
                     "       personarm_ctr ls <image> [path]\n"
                     "       personarm_ctr prepare <image> --out <dir> [--low-priority] [--keep-c]\n"
                     "       personarm_ctr run <image> --native <library> [--frames N] [--trace <file>] [--input-script <file>]\n"
                     "                         [--save-dir <dir> | --data <dir>] [--mute] [--dump-audio <wav>]\n";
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
    if (cmd == "run") return Run(argc, argv);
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
