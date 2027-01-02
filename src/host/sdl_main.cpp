// personarm_sdl: SDL3 window/input/audio host around the headless PS1 core (Engine public API only).
// Video goes through SDL's own 2D renderer: one streaming texture blitted to a 4:3 rect is all a first
// version needs, and it avoids a GL loader dependency (glad2) until shaders/upscaling arrive.

#include <cmath>
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <future>
#include <iterator>
#include <string>
#include <vector>

#include "achievements/achievements.h"
#include "core/save_manager.h"
#include "engine/engine.h"
#include "engine/file_mods.h"
#include "engine/gameplay_patches.h"
#include "host/host_logic.h"
#include "host/ingame_pages.h"
#include "host/settings.h"
#include "loader/png_codec.h"
#include "recomp/runtime/generated_modules.h"
#include "recomp/runtime/native_cache.h"
#include "rendering/edge_fill.h"
#include "rendering/controller_glyphs.h"
#include "rendering/frame_interp.h"
#include "rendering/gpu_renderer.h"
#include "rendering/movie_enhancer.h"
#include "rendering/vram_texture_hook.h"
#include "ui/ingame_menu_sdl.h"
#include "glyph_data.h"  // generated: the Kenney glyph PNGs (cmake/embed_glyphs.cmake)

using namespace personarm;

#ifdef _WIN32
// Hybrid-graphics laptops: ask the NVIDIA / AMD drivers for the discrete GPU (else the exe may render on the iGPU).
extern "C" __declspec(dllexport) unsigned long NvOptimusEnablement = 1;
extern "C" __declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;
#endif

static void Usage() {
    std::fprintf(stderr, "Usage: personarm_sdl <disc.cue or .chd> [options]\n"
                         "  --frames N           quit after N emulated frames\n"
                         "  --screenshot file    save the last presented frame as BMP on quit\n"
                         "  --input-script file  scripted pad presses (<frame> <button> [<hold>] per line)\n"
                         "  --load-state N       load save-state slot N (0-9) right after boot, like pressing F8\n"
                         "  --record-input file  write the pad presses you play as an --input-script (flushed every 600\n"
                         "                       frames and on quit; also records the scripted presses of --input-script)\n"
                         "  --interp HZ          present HZ pictures/s (= video.fps_target): 90 or a multiple of 60\n"
                         "                       (120) synthesize the pictures between the game's frames (display only,\n"
                         "                       one game frame late; 90 = 3 presents per 2 game frames); 30 presents\n"
                         "                       every other frame (game and audio stay at 60 Hz); 0 = 60; display =\n"
                         "                       the monitor's refresh rate (144, 59.94...), with video.vsync on vblanks\n"
                         "  --resolution-scale N internal resolution N x 320x240 (1-4, default 1 = native; gpu 1-9\n"
                         "                       or auto); display only, the game still sees the native VRAM\n"
                         "  --renderer R         software (default) or gpu (video.renderer): draw the scaled picture on the host GPU\n"
                         "                       (SDL_gpu: D3D12, Vulkan; docs/GPU_RENDERER.md); then --resolution-scale 1-9 or auto\n"
                         "  --widescreen A       off (default), 16:9, 21:9 or W:H: wider 3D view, shown at that aspect\n"
                         "                       (2D-only and FMV frames stay 4:3; docs/WIDESCREEN.md)\n"
                         "  --widescreen-edges E the black void beside a room with --widescreen (video.widescreen_edges):\n"
                         "                       off (default) or glow (a dim blur of the room fades into it; display only)\n"
                         "  --fmv-fill F         movies with --widescreen (video.fmv_fill): off (default, 4:3 with side\n"
                         "                       bars), zoom (fill the width, crop top and bottom) or stretch\n"
                         "  --fmv-quality Q      movies (video.fmv_quality): enhanced (default: smoother decode, deblocked,\n"
                         "                       upscaled; display only, docs/MOVIES.md) or original (the PS1 picture)\n"
                         "  --glyphs G           the games' button icons as controller buttons (input.glyphs): auto (default,\n"
                         "                       from the connected gamepad), playstation, xbox, nintendo or off (original)\n"
                         "  --pgxp               PGXP-style vertex precision (video.pgxp): sub-pixel 3D vertices and\n"
                         "                       perspective-correct textures (gpu); at 2x or more only (docs/PGXP.md)\n"
                         "  --true-color         24-bit colour without dithering (video.true_color): gpu renderer at 2x or\n"
                         "                       more; display only\n"
                         "  --texture-filter M   3D textures at 2x or more (video.texture_filter): off (default, original),\n"
                         "                       smooth, or smooth_mip (also averaged in the distance); display only\n"
                         "  --dump-dir D --dump-from F --dump-to G   every presented picture of frames F..G as PNG\n"
                         "  --texture-dump D     write every VRAM texture the game samples as <HASH>_<bits>bit_<WxH>.png into D\n"
                         "  --mods D             mods: D/<mod>/textures/<HASH>.png, D/<mod>/files/Fnnnn.BIN (+ manifest.json priority/serial)\n"
                         "  --text-speed S       dialogue speed: normal (game default), fast or instant; also set by a mod\n"
                         "                       manifest \"gameplay\": {\"text_speed\": ...} (this flag wins). EP disc 1 and IS\n"
                         "  --encounters E       random encounters: normal (default), reduced (about half) or none\n"
                         "                       (scripted and boss battles stay). EP disc 1 and IS\n"
                         "  --skip-fmv           every movie ends on its first frame (the game's own skip exit).\n"
                         "                       EP disc 1 and IS\n"
                         "  --fast-loading       faster CD data reads: shorter loading (game.fast_loading; movies, XA\n"
                         "                       audio and music stay at the real speed)\n"
                         "  --battle-speed N     1 (default), 2 or 3 emulated frames per 1/60 s while in battle (like\n"
                         "                       fast-forward: one picture in N, battle sound dropped). EP disc 1 and IS\n"
                         "  --stats             per second: game flips, distinct pictures, interpolable pairs\n"
                         "  --memcard1 F, --memcard2 F   memory card in slot 1/2: raw 128 KB .mcd, created and\n"
                         "                       formatted if missing, rewritten atomically when the game saves\n"
                         "  --recomp, --no-recomp  native (recompiled) code prepared for this disc by personarm_native\n"
                         "                       (game.recomp, default on; interpreter until it exists)   --recomp-quantum N\n"
                         "  --unthrottled        no 60 Hz pacing    --hidden  no visible window\n"
                         "  --settings F         settings file (default: per-user config dir; docs/SETTINGS.md);\n"
                         "                       command line options override it\n"
                         "  --save-settings      write the effective settings (file + command line) back to the file\n"
                         "  --window-mode M      windowed, fullscreen or borderless (Alt+Enter toggles)\n"
                         "  --window-scale N     windowed size = 320x240 * N (1..8)\n"
                         "  --volume N, --mute   master volume 0..100 / silence\n"
                         "Keys (all rebindable: input.hotkeys, \"Ctrl+S\" style; gamepad = hold the hotkey button + another,\n"
                         "  input.gamepad_hotkeys): F1 encounters, F2 battle speed, F3 skip movies, F4 text speed (cycle, saved to the\n"
                         "  settings file), F5 save state, F8 load state, F6/F7 previous/next slot (0-9; files\n"
                         "  <save_dir>/<serial>.state<N>), Tab or gamepad right-stick click held = fast-forward\n"
                         "  (up to video.fast_forward_max x, audio muted), Alt+Enter fullscreen, Esc the in-game menu (Quit is there).\n"
                         "  Gamepad: Guide + R1 save, + L1 load, + D-pad left/right slot, + R2 fast-forward, + Triangle/Square/\n"
                         "  Circle/Cross the four tricks\n");
}

int main(int argc, char** argv) {
    host::HostOptions opt;
    if (!host::ParseHostArgs(argc, argv, opt)) { Usage(); return EXIT_FAILURE; }
    const std::string &disc = opt.disc, &screenshot = opt.screenshot, &input_script = opt.input_script,
                      &dump_dir = opt.dump_dir;
    const uint64_t max_frames = opt.max_frames, dump_from = opt.dump_from, dump_to = opt.dump_to;
    const bool stats = opt.stats, unthrottled = opt.unthrottled, hidden = opt.hidden;
    std::string settings_path = opt.settings_path;
    if (settings_path.empty()) {
        if (const char* pref = SDL_GetPrefPath("PersonaRM", "PersonaRM")) settings_path = std::string(pref) + "settings.json";
    }
    std::vector<std::string> warnings;
    const host::Settings file = settings_path.empty() ? host::DefaultSettings() : host::LoadSettings(settings_path, &warnings);
    for (const std::string& w : warnings) std::fprintf(stderr, "[settings] %s\n", w.c_str());
    const host::Settings cfg = host::ApplyCli(file, opt, "");  // everything but the per-game part
    host::P2Menu pm;  // the in-game menu's view of the settings: what it changes live is read from pm.edit
    pm.edit = pm.started = cfg;
    const int interp_hz = host::InterpHz(cfg.video);
    int scale = cfg.video.resolution_scale;
    bool use_gpu = cfg.video.renderer == "gpu";
    if (interp_hz && scale > 1 && !use_gpu) {  // shortcut: the software interpolator replays at 1x only (the gpu one at s x)
        std::fprintf(stderr, "[settings] video.resolution_scale %d is ignored while fps_target > 60 (software renderer)\n", scale);
        scale = 1;
    }
    if (!use_gpu && (scale < 1 || scale > 4)) {
        std::fprintf(stderr, "[settings] video.resolution_scale %d needs the gpu renderer (software: 1-4)\n", scale);
        scale = std::clamp(scale, 1, 4);
    }
    const bool display_rate = cfg.video.fps_target == host::kFpsDisplay;  // present at the window's display rate
    double present_hz = host::PresentHz(cfg.video);  // 30, 60, 90, 120... (display_rate: set below)
    std::array<MemoryCard, 2> cards;
    std::vector<Engine::PadPress> presses;
    if (!input_script.empty()) {
        std::ifstream in(input_script);
        size_t bad = 0;
        if (!in || !Engine::ParsePadScript(in, presses, bad)) {
            std::fprintf(stderr, "cannot read %s (line %zu)\n", input_script.c_str(), bad);
            return EXIT_FAILURE;
        }
    }

    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMEPAD)) {
        std::fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return EXIT_FAILURE;
    }
    SDL_Window* window = nullptr;
    SDL_Renderer* renderer = nullptr;
    int win_aw = 4, win_ah = 3;  // the window opens at the widescreen aspect when one is set
    host::ParseWidescreen(cfg.video.widescreen, win_aw, win_ah);
    if (use_gpu && scale == 0) {  // auto: enough lines and columns for the display (240 x 9 = 2160, 4K)
        const SDL_DisplayMode* dm = SDL_GetDesktopDisplayMode(SDL_GetPrimaryDisplay());
        scale = dm ? host::AutoScale(dm->h, win_aw, win_ah) : 4;
    }
    const int win_scale = std::max(cfg.video.window_scale, std::min(scale, 4));
    const int win_h0 = 240 * win_scale;
    const SDL_WindowFlags win_flags = SDL_WINDOW_RESIZABLE | (hidden ? SDL_WINDOW_HIDDEN : 0);
    if (use_gpu && (window = SDL_CreateWindow("PersonaRM", win_h0 * win_aw / win_ah, win_h0, win_flags))) {
        // The SDL GPU renderer: GpuRenderer draws on its device and the picture is presented without readback.
        renderer = SDL_CreateGPURenderer(nullptr, window);
        if (!renderer) renderer = SDL_CreateRenderer(window, nullptr);
    }
    if (!window || !renderer) {
        if (renderer) SDL_DestroyRenderer(renderer), renderer = nullptr;
        if (window) SDL_DestroyWindow(window), window = nullptr;
    }
    if (!window && !SDL_CreateWindowAndRenderer("PersonaRM", win_h0 * win_aw / win_ah, win_h0, win_flags, &window, &renderer)) {
        std::fprintf(stderr, "SDL_CreateWindowAndRenderer: %s\n", SDL_GetError());
        SDL_Quit();
        return EXIT_FAILURE;
    }
    // Vsync with interpolation paces to the display (vsync_paced: one picture per vblank, the game clock stays the
    // wall clock, host::VsyncPaced); a 120 Hz --interp on a 60 Hz display stays timer-paced (vsync would halve the
    // game). It defeats --unthrottled.
    bool vsync = false, vsync_paced = false;
    double refresh = 60;  // the window's display, Hz
    host::VsyncPacer pacer;
    auto update_display = [&] {  // at start and when the window moves to another display or its mode changes
        const SDL_DisplayMode* dm = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(window));
        const double r = !dm ? 0 : dm->refresh_rate_numerator > 0 && dm->refresh_rate_denominator > 0
                                       ? double(dm->refresh_rate_numerator) / dm->refresh_rate_denominator : dm->refresh_rate;
        refresh = r > 0 ? r : 60;  // unknown: assume 60
        present_hz = display_rate ? refresh : host::PresentHz(cfg.video);
        pacer.SetRefresh(refresh);
        vsync_paced = host::VsyncPaced(cfg.video.vsync, interp_hz, unthrottled, present_hz, refresh);
        if (vsync_paced) present_hz = refresh;
        vsync = vsync_paced || host::VsyncOn(cfg.video.vsync, unthrottled, present_hz, refresh);
        if (!SDL_SetRenderVSync(renderer, vsync ? 1 : 0)) std::fprintf(stderr, "vsync: %s\n", SDL_GetError());
        if (interp_hz)
            std::printf("[video] display %.3f Hz, presenting %.3f/s, vsync %s\n", refresh, present_hz,
                        vsync_paced ? "on (paced to vblanks)" : vsync ? "on (timer-paced)"
                        : cfg.video.vsync && !unthrottled ? "off (fps_target above this display's rate)" : "off");
    };
    update_display();
    std::string window_mode = hidden ? "windowed" : cfg.video.window_mode;
    auto apply_mode = [&](const std::string& m) {
        if (m == "fullscreen") {  // exclusive at the desktop resolution
            SDL_SetWindowFullscreenMode(window, SDL_GetDesktopDisplayMode(SDL_GetDisplayForWindow(window)));
            SDL_SetWindowFullscreen(window, true);
        } else if (m == "borderless") {  // desktop-sized, no mode change
            SDL_SetWindowFullscreenMode(window, nullptr);
            SDL_SetWindowFullscreen(window, true);
        } else SDL_SetWindowFullscreen(window, false);
    };
    apply_mode(window_mode);
    // QA hook: PRM_WINDOW_SIZE=WxH sets the client size (screenshots at sizes the desktop lacks, e.g. 3840x2160 --hidden).
    if (int qw = 0, qh = 0; std::getenv("PRM_WINDOW_SIZE") && std::sscanf(std::getenv("PRM_WINDOW_SIZE"), "%dx%d", &qw, &qh) == 2)
        SDL_SetWindowSize(window, qw, qh);
    std::printf("[settings] file=%s window=%s x%d integer=%d aspect=%s vsync=%d interp=%d renderer=%s scale=%d volume=%d mute=%d pause_on_focus_loss=%d\n",
                settings_path.c_str(), window_mode.c_str(), cfg.video.window_scale, cfg.video.integer_scaling,
                cfg.video.aspect.c_str(), vsync, interp_hz, use_gpu ? "gpu" : "software", scale, cfg.audio.master_volume, cfg.audio.mute, cfg.pause_on_focus_loss);
    // SPU output: 44.1 kHz stereo s16. No stream = run silent.
    const SDL_AudioSpec spec{SDL_AUDIO_S16, 2, 44100};
    SDL_AudioStream* audio = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
    auto set_gain = [&](bool silent) {
        if (audio) SDL_SetAudioStreamGain(audio, silent || pm.edit.audio.mute ? 0.0f : pm.edit.audio.master_volume / 100.0f);
    };
    set_gain(false);
    if (audio) SDL_ResumeAudioStreamDevice(audio);
    else std::fprintf(stderr, "no audio: %s\n", SDL_GetError());

    Engine& engine = Engine::Instance();
    EngineBootConfig config;
    config.enable_bios_hle = true;
    engine.Initialize(config);
    if (!engine.BootFromDisc(disc)) {
        std::fprintf(stderr, "cannot boot %s\n", disc.c_str());
        SDL_Quit();
        return EXIT_FAILURE;
    }
    // Per-game options (file section "game"/<serial>, then the command line), known once the disc is.
    const host::Settings eff = host::ApplyCli(file, opt, engine.DiscSerial());
    host::GameSettings game = host::GameFor(eff, engine.DiscSerial());
    pm.edit = pm.started = eff;
    pm.serial = engine.DiscSerial();
    if (!pm.serial.empty()) pm.edit.games[pm.serial] = pm.started.games[pm.serial] = game;
    if (opt.save_settings && !settings_path.empty()) {
        std::string err;
        if (host::SaveSettings(settings_path, eff, &err)) std::printf("[settings] saved %s\n", settings_path.c_str());
        else std::fprintf(stderr, "[settings] %s\n", err.c_str());
    }
    engine.SetFastLoading(game.fast_loading.value_or(false));
    if (game.fast_loading.value_or(false)) std::printf("[settings] fast loading on\n");
    // Native code (on by default): the modules prepared for this disc by personarm_native (or linked
    // into a developer build). Missing or stale: the interpreter runs everything, never an error.
    bool native_on = false;  // shown in the in-game menu
    if (game.recomp.value_or(true)) {
        std::string note;
        const auto mods = recomp::NativeModulesFor(disc, recomp::GeneratedModules(), note);
        if (mods.empty()) {
            std::printf("[native] off, running interpreted: %s\n", note.c_str());
        } else {
            std::printf("[native] %zu recompiled modules (%s)\n", mods.size(), note.c_str());
            engine.SetRecompModules(mods, opt.recomp_quantum);
            native_on = true;
        }
    } else {
        std::printf("[native] off (setting), running interpreted\n");
    }
    std::string card_path[2];
    for (int slot = 0; slot < 2; ++slot) {
        std::string err;
        // Default cards are per image (serial + boot EXE hash); a card from before that is copied over once.
        card_path[slot] = host::MemcardFor(eff, game, engine.StateDiscId(), slot);
        if (!card_path[slot].empty()) {
            std::error_code ec;
            std::filesystem::create_directories(std::filesystem::path(card_path[slot]).parent_path(), ec);
            const std::string from = host::AdoptLegacyMemcard(eff, game, engine.StateDiscId(), slot);
            if (!from.empty()) std::printf("memcard%d: copied %s to %s (the old card is kept)\n", slot + 1, from.c_str(), card_path[slot].c_str());
        }
        if (!card_path[slot].empty() && !cards[slot].Open(card_path[slot], &err)) {
            std::fprintf(stderr, "memcard%d: %s\n", slot + 1, err.c_str());
            SDL_Quit();
            return EXIT_FAILURE;
        }
    }
    // Texture dump / HD replacement: off unless asked; the GPU then runs its untouched path.
    VramTextureHook texture_hook;
    if (!opt.texture_dump.empty() || !game.mods.empty()) {
        if (!opt.texture_dump.empty()) texture_hook.SetDumpDir(opt.texture_dump);
        if (!game.mods.empty())
            std::printf("[textures] %zu replacement textures indexed from %s\n", texture_hook.LoadMods(game.mods),
                        game.mods.c_str());
        engine.GetGpu().SetTextureHook(&texture_hook);
    }
    // Gameplay options (mod manifests, then the command line) and file mods: none = no patch = untouched engine.
    FileRedirect file_redirect;
    GameplayOptions gameplay;
    std::vector<GamePatch> option_patches, file_patches;  // the options' patches (live toggles rebuild them), file mods
    TextWindowForce text_force;  // EP text speed: window flags kept set each frame
    {
        if (!game.mods.empty()) gameplay = LoadGameplayMods(game.mods, engine.DiscSerial());
        if (!game.text_speed.empty()) ParseTextSpeed(game.text_speed, gameplay.text_speed);
        if (!game.encounter_rate.empty()) ParseEncounterRate(game.encounter_rate, gameplay.encounter_rate);
        gameplay.skip_fmv = game.skip_fmv.value_or(false);
        option_patches = BuildGamePatches(engine.StateDiscId(), gameplay);  // per image; logs what the disc lacks
        text_force = TextWindowFlags(engine.StateDiscId(), gameplay.text_speed);
        std::vector<GamePatch> patches = option_patches;
        for (const GamePatch& g : patches) std::printf("[gameplay] %s\n", g.name.c_str());
        if (!game.mods.empty()) {
            std::vector<GamePatch> files = InstallFileMods(engine, file_redirect, game.mods);
            if (!files.empty()) std::printf("[files] %zu replacement files from %s\n", files.size(), game.mods.c_str());
            file_patches = files;
            patches.insert(patches.end(), files.begin(), files.end());
        }
        engine.SetGamePatches(std::move(patches));
    }
    GpuRenderer gpu_renderer;  // --renderer gpu: the CPU keeps rasterizing at 1x only
    bool gpu_direct = true;    // its pictures are drawn by the window renderer (no readback)
    if (use_gpu) {
        std::string err;
        if (!gpu_renderer.Init(engine.GetGpu(), uint32_t(scale), &err, SDL_GetGPURendererDevice(renderer)) ||
            (interp_hz && !gpu_renderer.EnableInterp(&err))) {
            std::fprintf(stderr, "[gpu] renderer unavailable (%s): software renderer\n", err.c_str());
            gpu_renderer.Shutdown();
            use_gpu = false;
            scale = interp_hz ? 1 : std::clamp(scale, 1, 4);
        }
        if (use_gpu && !game.mods.empty()) gpu_renderer.SetTextureHook(&texture_hook);  // HD textures at s x
    }
    engine.GetGpu().SetResolutionScale(uint32_t(use_gpu ? 1 : scale));
    const bool pgxp = cfg.video.pgxp && scale > 1;  // scale 0 (auto) was resolved above; 1x: no sub-pixels to show
    if (pgxp) {
        engine.SetPrecision(true);
        std::printf("[video] pgxp on\n");
    } else if (cfg.video.pgxp) {
        std::printf("[video] pgxp ignored: it needs --resolution-scale 2 or more\n");
    }
    // video.texture_filter: display only, the high-resolution picture's 3D textures (1x: the original pixels).
    const std::string& tf = cfg.video.texture_filter;
    const int tex_filter = scale < 2 ? 0 : tf == "smooth_mip" ? Ps1Gpu::kFilterMip : tf == "smooth" ? Ps1Gpu::kFilterSmooth : 0;
    if (tex_filter) engine.SetTextureFilter(tex_filter), std::printf("[video] texture filter %s\n", tf.c_str());
    else if (tf != "off") std::printf("[video] texture filter ignored: it needs --resolution-scale 2 or more\n");
    if (cfg.video.true_color && use_gpu && scale > 1) gpu_renderer.SetTrueColor(true), std::printf("[video] true colour\n");
    else if (cfg.video.true_color) std::printf("[video] true colour ignored: it needs --renderer gpu at 2x or more\n");
    const bool widescreen = win_aw * 3 != win_ah * 4;
    if (widescreen) {
        engine.SetWidescreen(4 * win_ah, 3 * win_aw);
        std::printf("[video] widescreen %d:%d\n", win_aw, win_ah);
    }
    engine.SetPadScript(presses);
    for (int slot = 0; slot < 2; ++slot)
        if (!card_path[slot].empty()) engine.SetMemoryCard(slot, &cards[slot]);

    // Resolve the name tables to SDL codes: at start, and again when the in-game menu changes them.
    struct KeyBit { SDL_Scancode code; uint16_t bit; };
    std::vector<KeyBit> keys;
    struct PadBit { SDL_GamepadButton button; SDL_GamepadAxis axis; uint16_t bit; };
    std::vector<PadBit> pad_bits;
    auto bind_inputs = [&](const host::Settings& s) {
        keys.clear(), pad_bits.clear();
        for (const auto& m : host::FlattenBindings(s.keyboard)) {
            if (SDL_Scancode sc = SDL_GetScancodeFromName(m.name.c_str()); sc != SDL_SCANCODE_UNKNOWN) keys.push_back({sc, m.bit});
            else std::fprintf(stderr, "[settings] input.keyboard: unknown key \"%s\"\n", m.name.c_str());
        }
        for (const auto& m : host::FlattenBindings(s.gamepad)) {
            const PadBit p{SDL_GetGamepadButtonFromString(m.name.c_str()), SDL_GetGamepadAxisFromString(m.name.c_str()), m.bit};
            if (p.button == SDL_GAMEPAD_BUTTON_INVALID && p.axis == SDL_GAMEPAD_AXIS_INVALID)
                std::fprintf(stderr, "[settings] input.gamepad: unknown button \"%s\"\n", m.name.c_str());
            else pad_bits.push_back(p);
        }
    };
    bind_inputs(cfg);
    std::vector<SDL_Gamepad*> gamepads;

    // --record-input: the effective pad mask of every emulated frame (paused frames never get here).
    host::InputRecorder recorder;
    auto write_recording = [&](uint64_t end_frame) {
        if (opt.record_input.empty()) return;
        std::time_t now = std::time(nullptr);
        char date[32] = "";
        std::strftime(date, sizeof date, "%Y-%m-%d %H:%M:%S", std::localtime(&now));
        std::ofstream out(opt.record_input, std::ios::trunc);
        out << "# personarm_sdl --record-input: disc " << (engine.DiscSerial().empty() ? "(unrecognized)" : engine.DiscSerial())
            << ", " << date << ", memcard1 " << (card_path[0].empty() ? "none" : card_path[0]) << ", memcard2 "
            << (card_path[1].empty() ? "none" : card_path[1]) << "\n# replay: personarm --boot <cue> --input-script <this file> --max-frames "
            << end_frame << "\n" << recorder.Script(end_frame);
        if (!out) std::fprintf(stderr, "cannot write %s\n", opt.record_input.c_str());
    };
    // input.glyphs (docs/CONTROLLER_GLYPHS.md): the games' PS1 button icons drawn as the player's controller buttons.
    // PRM_GLYPH_DUMP=dir: research aid, every small sprite once as PNG plus a log of each draw.
    GlyphSpotter glyph_spotter;
    if (const char* gd = std::getenv("PRM_GLYPH_DUMP")) glyph_spotter.SetDumpDir(gd);
    if (cfg.glyphs != "off" || std::getenv("PRM_GLYPH_DUMP")) engine.GetGpu().SetGlyphSpotter(&glyph_spotter);
    struct GlyphImage { SDL_Texture* tex = nullptr; float box[4] = {0, 0, 1, 1}; };  // box: the opaque part, 0..1 of the image
    std::map<std::string, GlyphImage> glyph_tex;  // Kenney image name -> texture (null: not embedded / not decodable)
    auto glyph_texture = [&](const std::string& name) -> const GlyphImage& {
        if (auto it = glyph_tex.find(name); it != glyph_tex.end()) return it->second;
        GlyphImage g;
        for (const EmbeddedGlyph& e : kEmbeddedGlyphs) {
            std::optional<PngImage> png;
            if (name != e.name || !(png = PngCodec::Decode(e.data, e.size))) continue;
            const int w = int(png->width), h = int(png->height);
            int x0 = w, y0 = h, x1 = 0, y1 = 0;
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x)
                    if (png->rgba[(size_t(y) * w + x) * 4 + 3]) x0 = std::min(x0, x), y0 = std::min(y0, y), x1 = std::max(x1, x + 1), y1 = std::max(y1, y + 1);
            if (x1 > x0) g.box[0] = float(x0) / w, g.box[1] = float(y0) / h, g.box[2] = float(x1) / w, g.box[3] = float(y1) / h;
            g.tex = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, w, h);
            if (g.tex) SDL_UpdateTexture(g.tex, nullptr, png->rgba.data(), w * 4), SDL_SetTextureBlendMode(g.tex, SDL_BLENDMODE_BLEND),
                       SDL_SetTextureScaleMode(g.tex, SDL_SCALEMODE_LINEAR);
        }
        return glyph_tex[name] = g;
    };
    SDL_Texture* texture = nullptr;
    int tex_w = 0, tex_h = 0;
    std::vector<uint32_t> rgba;
    std::vector<int16_t> pcm;
    uint64_t audio_samples = 0, lit_frames = 0;
    const uint64_t frame_ns = SDL_NS_PER_SECOND / 60;  // engine frame = 564480 cycles = 1/60 s
    uint64_t next = SDL_GetTicksNS();
    bool quit = false, paused = false;
    bool pad_lost = false;  // a controller in use was unplugged: paused until one comes back or a key or button is pressed
    bool pad_lost_shot = false;  // the picture to pause over is taken
    // --interp: the GPU logs its packets (display-only capture, emulation unchanged) for the interpolator.
    interp::FrameInterpolator interp;
    std::vector<uint32_t> cmd_log;
    if (interp_hz) engine.GetGpu().SetCommandLog(&cmd_log), engine.TrackProjections(true);
    interp.Scratch().SetPrecisionReplay(pgxp);  // the replays draw the logged precise vertices
    interp.Scratch().SetTextureFilter(tex_filter, nullptr);  // by the logged 3D tags
    uint64_t run_ns = 0, interp_ns = 0, interp_frames = 0, last_hash = 0, gpu_ns = 0, wall_t0 = SDL_GetTicksNS();
    uint32_t gpu_draws = 0;  // most draw calls in one picture this second
    uint64_t last_present_ns = 0;
    uint32_t presents = 0, missed = 0;  // missed: display-rate modes, gaps over 1.5 refresh periods
    double gap_min = 1e9, gap_max = 0, gap_sum = 0, gap_sq = 0;  // --stats: wall time between presents (ms)
    uint32_t flips = 0, changes = 0, pairs = 0, pairs_ok = 0, last_start = ~0u;

    // Save states: F5 save, F8 load, F6/F7 slot. <save_dir>/<serial>.state<N>, else the settings directory.
    namespace fs = std::filesystem;
    std::string state_dir = eff.save_dir;
    if (state_dir.empty()) {
        if (const char* pref = SDL_GetPrefPath("PersonaRM", "PersonaRM")) state_dir = pref;
    }
    int state_slot = 0;
    uint64_t title_until = 0, slot_badge_until = 0;
    // QA hook: PRM_WINDOW_SHOT=file.bmp saves the window (overlay included) once at frame PRM_WINDOW_SHOT_FRAME (0 = while a toast shows).
    const char* window_shot = std::getenv("PRM_WINDOW_SHOT");
    const uint64_t window_shot_frame = std::getenv("PRM_WINDOW_SHOT_FRAME") ? std::strtoull(std::getenv("PRM_WINDOW_SHOT_FRAME"), nullptr, 10) : 0;
    bool window_shot_done = false;
    // video.widescreen_edges glow (rendering/edge_fill.h): a layer over the picture, the same for both renderers.
    const bool edge_glow = widescreen && cfg.video.widescreen_edges == "glow";
    if (edge_glow) engine.GetGpu().TrackDrawn();
    std::vector<uint32_t> edge_rgba;
    SDL_Texture* edge_tex = nullptr;
    int edge_w = 0, edge_h = 0;
    uint64_t edge_ns = 0, edge_pictures = 0;  // cost, reported at exit
    int fmv_top = 0, fmv_bottom = 0;  // video.fmv_fill zoom: non-black rows of the movie since its last black picture
    // video.fmv_quality enhanced (docs/MOVIES.md): a display-only second decode of the MDEC's macroblocks.
    MovieEnhancer movie;
    const bool fmv_enhanced = cfg.video.fmv_quality == "enhanced";
    if (fmv_enhanced) engine.SetMdecTap(&movie);
    std::vector<uint32_t> movie_src, movie_rgba, movie_big;  // exact picture it was made from, enhanced 1x, upscaled
    bool movie_ok = false;
    int movie_f = 0, movie_tw = 0, movie_th = 0;
    SDL_Texture* movie_tex = nullptr;
    uint64_t movie_ns = 0, movie_up_ns = 0, movie_pictures = 0, movie_hits = 0, movie_tiles = 0;  // cost, reported at exit
    std::string toast_text;  // host overlay (drawn after the picture is presented to the window target)
    uint64_t toast_until = 0;
    auto save_file = [&](const std::string& ext) {
        return (fs::path(state_dir) / ((engine.DiscSerial().empty() ? std::string("unknown") : engine.DiscSerial()) + ext)).string();
    };
    auto state_path = [&] { return save_file(".state" + std::to_string(state_slot)); };
    auto notify = [&](const std::string& m) {  // stderr + window title for a few seconds + the on-screen toast
        std::fprintf(stderr, "[state] %s\n", m.c_str());
        SDL_SetWindowTitle(window, ("PersonaRM - " + m).c_str());
        title_until = SDL_GetTicksNS() + 3 * SDL_NS_PER_SECOND;
        toast_text = m, toast_until = SDL_GetTicksNS() + 2 * SDL_NS_PER_SECOND;
        if (!toast_text.empty()) toast_text[0] = char(std::toupper((unsigned char)toast_text[0]));
    };
    auto slot_name = [&] { return "slot " + std::to_string(state_slot); };
    auto show_slot = [&] { slot_badge_until = SDL_GetTicksNS() + 2 * SDL_NS_PER_SECOND; };
    auto save_state = [&] {
        std::vector<uint8_t> buf;
        engine.SaveState(buf);
        const std::string path = state_path();
        if (!host::WriteFileAtomic(path, buf)) { notify("could not save " + slot_name() + ": cannot write " + path); return; }
        std::fprintf(stderr, "[state] %s\n", path.c_str());
        show_slot();
        notify("saved to " + slot_name());
    };
    // The autosave: its own file, never a slot or a memory card. Serialised between two frames (a few ms), written on
    // a thread. Scripted --hidden runs do not (as with achievements) unless PRM_AUTOSAVE is set.
    const bool autosave_run = !hidden || std::getenv("PRM_AUTOSAVE");
    host::AutosaveClock autosave_clock;
    std::future<void> autosave_write;  // its destructor waits for the write
    auto autosave = [&] {
        const uint64_t t0 = SDL_GetTicksNS();
        std::vector<uint8_t> buf;
        buf.reserve(8u << 20);
        engine.SaveState(buf);
        if (autosave_write.valid()) autosave_write.wait();
        std::fprintf(stderr, "[autosave] frame %llu, %zu bytes, %.2f ms on the frame\n", (unsigned long long)engine.GetFrameCount(),
                     buf.size(), double(SDL_GetTicksNS() - t0) / 1e6);
        autosave_write = std::async(std::launch::async, [path = save_file(".autosave"), buf = std::move(buf)] {
            if (!host::WriteFileAtomic(path, buf)) std::fprintf(stderr, "[autosave] cannot write %s\n", path.c_str());
        });
    };
    auto load_file = [&](const std::string& path, const std::string& what) {
        std::ifstream f(path, std::ios::binary);
        if (!f) { notify("could not load: " + what + " is empty"); return; }
        const std::vector<uint8_t> buf((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        std::string err;
        if (!engine.LoadState(buf, &err)) { notify("could not load " + what + ": " + err); return; }
        autosave_clock.Forget();
        if (audio) SDL_ClearAudioStream(audio);
        cmd_log.clear();
        interp = interp::FrameInterpolator();
        interp.Scratch().SetPrecisionReplay(pgxp);
        interp.Scratch().SetTextureFilter(tex_filter, nullptr);
        next = SDL_GetTicksNS();
        std::fprintf(stderr, "[state] frame %llu\n", (unsigned long long)engine.GetFrameCount());
        notify("loaded " + what);
    };
    auto load_state = [&] { show_slot(); load_file(state_path(), slot_name()); };
    auto load_autosave = [&] {
        if (autosave_write.valid()) autosave_write.wait();
        load_file(save_file(".autosave"), "the autosave");
    };
    auto change_slot = [&](int delta) {
        state_slot = (state_slot + delta + 10) % 10;
        std::error_code ec;
        const auto t = fs::last_write_time(state_path(), ec);
        const std::string n = "slot " + std::to_string(state_slot);
        show_slot();
        if (ec) { notify(n + " (empty)"); return; }
        const auto age = std::chrono::duration_cast<std::chrono::seconds>(fs::file_time_type::clock::now() - t).count();
        notify(n + " - saved " + host::AgoText(age));
    };
    // Fast-forward (held): up to fast_forward_max emulated frames per 1/60 s, one picture each, audio dropped.
    const int ff_max = std::clamp(cfg.video.fast_forward_max, 2, 16);
    uint64_t ff_frames = 0;
    host::SpeedUpAudio speed_up;  // battle_speed
    // battle_speed: the same, automatically, while the scene mode says battle (game.<serial>.battle_speed).
    int battle_speed = game.battle_speed > 1 ? game.battle_speed : 1;  // F2 changes it live
    const uint32_t scene_mode_addr = SceneModeAddress(engine.StateDiscId());
    if (battle_speed > 1 && !scene_mode_addr)
        std::fprintf(stderr, "[gameplay] battle_speed=%d: no battle flag known for disc %s, ignored\n", battle_speed,
                     engine.DiscSerial().empty() ? "(unrecognized)" : engine.DiscSerial().c_str());
    else if (battle_speed > 1) std::printf("[gameplay] battle_speed=%d\n", battle_speed);
    // Achievements (docs/ACHIEVEMENTS.md): <save folder>/achievements-<game>.json. Only a player's run unlocks them: a
    // --hidden one (tests, tools) does not, unless PRM_ACHIEVEMENTS is set.
    const std::string& serial = engine.DiscSerial();
    const std::string ach_game = serial == "SLPS-02785" || serial == "SLUS-01158" ? "p2ep" : serial == "SLPS-02100" ? "p2is" : "";
    ach::Mode ach_mode = ach::ParseMode(eff.achievements);  // the in-game menu may change it
    ach::Tracker achievements;
    ach::Toaster toaster;
    ach::P2Detector ach_detector;
    const P2StateAddrs p2_addrs = P2StateAddresses(engine.StateDiscId());
    auto in_game = [&](uint32_t& mode, uint32_t& area, uint32_t& level) {
        mode = engine.Read(scene_mode_addr, 4), area = engine.Read(p2_addrs.area, 2), level = engine.Read(p2_addrs.party + 9, 1);
        return host::AutosaveClock::InGame(mode, area, level, p2_addrs.game_over);
    };
    std::vector<uint8_t> card_seen;  // memory card 1's save blocks as last seen: a change is the game saving
    auto open_achievements = [&] {
        if (achievements.Active() || ach_game.empty() || ach_mode == ach::Mode::kOff || !scene_mode_addr || (hidden && !std::getenv("PRM_ACHIEVEMENTS"))) return;
        std::vector<ach::Def> defs;
        std::string err;
        std::error_code ec;
        const char* base = SDL_GetBasePath();
        if (ach::LoadDefs(ach_game, {fs::u8path(base ? base : ""), fs::current_path(ec)}, &defs, &err))
            achievements.Open(ach_game, std::move(defs), fs::u8path(state_dir) / ("achievements-" + ach_game + ".json"));
        else std::fprintf(stderr, "[achievements] off: %s\n", err.c_str());
    };
    open_achievements();

    // Hotkeys (input.hotkeys / input.gamepad_hotkeys): every host action, "Ctrl+S"-style chords on the keyboard,
    // hotkey button + another on a gamepad. F1-F4 cycle a gameplay option live and write it to settings.json.
    struct HotkeyBind { SDL_Scancode code; unsigned mods; std::string action; };
    std::vector<HotkeyBind> hotkeys;
    for (const host::HostAction& a : host::HostActions()) {
        std::string name; unsigned mods = 0;
        host::ParseKeyChord(cfg.hotkeys.at(a.name), name, mods);
        if (SDL_Scancode sc = SDL_GetScancodeFromName(name.c_str()); sc != SDL_SCANCODE_UNKNOWN) hotkeys.push_back({sc, mods, a.name});
        else std::fprintf(stderr, "[settings] input.hotkeys.%s: unknown key \"%s\"\n", a.name, name.c_str());
    }
    auto mods_of = [](SDL_Keymod m) {
        return (m & SDL_KMOD_CTRL ? host::kModCtrl : 0u) | (m & SDL_KMOD_SHIFT ? host::kModShift : 0u) |
               (m & SDL_KMOD_ALT ? host::kModAlt : 0u) | (m & SDL_KMOD_GUI ? host::kModGui : 0u);
    };
    auto chord_held = [&](const char* action, const bool* ks) {
        const unsigned held = mods_of(SDL_GetModState());
        for (const HotkeyBind& b : hotkeys) if (b.action == action && ks[b.code] && b.mods == held) return true;
        return false;
    };
    host::PadHotkeys pad_hk;
    {
        std::vector<std::pair<std::string, int>> binds;
        for (const host::HostAction& a : host::HostActions()) {
            const std::string& n = cfg.pad_hotkeys.at(a.name);
            if (!n.empty()) binds.push_back({a.name, host::PadButtonId(n)});
        }
        pad_hk.Configure(host::PadButtonId(cfg.pad_modifier), binds);
    }
    const int pad_ff_alone = host::PadButtonId(cfg.pad_hotkeys.at("fast_forward_alone"));
    uint32_t text_default = 0;  // the game's own text delay, seen while text_speed was normal
    auto toggle_option = [&](host::Hotkey h, const host::GameSettings* to = nullptr) {  // to: the in-game menu's value
        const std::string image = engine.StateDiscId();  // "<serial>#<boot EXE hash>": patches are per image
        if (engine.DiscSerial().empty()) { notify("hotkeys: disc not recognised"); return; }
        const uint32_t text_addr = TextSpeedGlobal(image);
        if (text_addr && (game.text_speed.empty() || game.text_speed == "normal")) {
            if (const uint32_t v = engine.Read(text_addr, 4)) text_default = v;
        }
        for (const GamePatch& r : BuildRevertPatches(option_patches)) engine.ApplyPatchNow(r);  // undo rewritten code
        std::string value;
        if (!to) value = host::CycleGameOption(game, h);
        else if (h == host::Hotkey::EncounterRate) game.encounter_rate = to->encounter_rate, value = game.encounter_rate.empty() ? "normal" : game.encounter_rate;
        else if (h == host::Hotkey::TextSpeed) game.text_speed = to->text_speed, value = game.text_speed.empty() ? "normal" : game.text_speed;
        else if (h == host::Hotkey::SkipFmv) game.skip_fmv = to->skip_fmv, value = game.skip_fmv.value_or(false) ? "on" : "off";
        else game.battle_speed = to->battle_speed, value = std::to_string(std::max(1, game.battle_speed));
        if (!pm.serial.empty()) pm.edit.games[pm.serial] = game;  // a hotkey's change shows in the menu too
        ParseTextSpeed(game.text_speed.empty() ? "normal" : game.text_speed, gameplay.text_speed);
        ParseEncounterRate(game.encounter_rate.empty() ? "normal" : game.encounter_rate, gameplay.encounter_rate);
        gameplay.skip_fmv = game.skip_fmv.value_or(false);
        option_patches = BuildGamePatches(image, gameplay);
        text_force = TextWindowFlags(image, gameplay.text_speed);
        std::vector<GamePatch> all = option_patches;
        all.insert(all.end(), file_patches.begin(), file_patches.end());
        engine.SetGamePatches(std::move(all));
        bool live = false, built = false;
        for (const GamePatch& g : option_patches)
            if (g.name.rfind(host::HotkeyAction(h), 0) == 0) built = true, live |= engine.ApplyPatchNow(g);
        std::string note;
        switch (h) {
            case host::Hotkey::EncounterRate:
                note = "encounters: " + value + (value == "normal" || live ? "" : built ? " (applies from the next area)" : " (not supported on this disc)");
                break;
            case host::Hotkey::SkipFmv:
                note = std::string("skip movies: ") + value +
                       (value == "off" || live ? "" : built ? " (applies from the next movie)" : " (not supported on this disc)");
                break;
            case host::Hotkey::TextSpeed:
                note = "text speed: " + value;
                if (value == "normal" && text_default) engine.Write(text_addr, text_default, 4);
                else if (value == "normal" && text_addr) note += " (applies after restart)";
                else if (!built) note += " (not supported on this disc)";
                break;
            case host::Hotkey::BattleSpeed:
                battle_speed = game.battle_speed;
                note = "battle speed: x" + value + (scene_mode_addr ? "" : " (not supported on this disc)");
                break;
        }
        std::string err;  // persist only this game's key, onto the file as it is now (the launcher may have edited it)
        host::Settings disk = settings_path.empty() ? host::DefaultSettings() : host::LoadSettings(settings_path, nullptr);
        host::GameSettings& dg = disk.games[engine.DiscSerial()];
        if (h == host::Hotkey::EncounterRate) dg.encounter_rate = game.encounter_rate;
        else if (h == host::Hotkey::TextSpeed) dg.text_speed = game.text_speed;
        else if (h == host::Hotkey::SkipFmv) dg.skip_fmv = game.skip_fmv;
        else dg.battle_speed = game.battle_speed;
        if (settings_path.empty() || !host::SaveSettings(settings_path, disk, &err)) note += " [not saved]";
        notify(note);
    };

    // One place for every action, whatever pressed it (key chord or pad combo). fast_forward is polled, not dispatched.
    // The in-game menu (src/ui/ingame_menu.h, docs/SETTINGS.md): Esc (input.hotkeys.quit) or the hotkey button tapped
    // alone opens it over a copy of the last picture; the game stands still and silent while it is open.
    ui::Menu menu;
    ui::Input menu_in;
    bool menu_wanted = false, quit_all = false, modifier_alone = false;
    SDL_Texture* menu_snap = nullptr;
    size_t menu_nav_at = 0;
    bool menu_qa_done = false;
    const int pad_modifier = host::PadButtonId(cfg.pad_modifier);
    pm.title = engine.DiscSerial().empty() ? "PlayStation disc" : "Persona 2 (" + engine.DiscSerial() + ")";
    pm.how = native_on ? "Running its recompiled code" : "Running interpreted";
    pm.from_launcher = std::getenv("PRM_LAUNCHER") != nullptr;
    auto file_age = [&](const std::string& path) -> int64_t {
        std::error_code ec;
        const auto t = fs::last_write_time(path, ec);
        return ec ? -1 : std::chrono::duration_cast<std::chrono::seconds>(fs::file_time_type::clock::now() - t).count();
    };
    pm.slot_age = [&](int slot) { return file_age(save_file(".state" + std::to_string(slot))); };
    pm.autosave_age = [&] { return file_age(save_file(".autosave")); };
    pm.key_name = [](int sc) { return ui::KeyName(sc); };
    pm.pad_name = [](int code) -> std::string {
        if (code >= ui::Input::kTriggerBase) return SDL_GetGamepadStringForAxis(SDL_GamepadAxis(code - ui::Input::kTriggerBase));
        const char* n = SDL_GetGamepadStringForButton(SDL_GamepadButton(code));
        return n ? n : "";
    };
    auto dispatch = [&](const std::string& a) {
        if (a == "save_state") save_state();
        else if (a == "load_state") load_state();
        else if (a == "next_slot") change_slot(1);
        else if (a == "prev_slot") change_slot(-1);
        else if (a == "toggle_fullscreen") {
            if (hidden) return;  // leave fullscreen / enter the configured (else borderless) one
            if (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) window_mode = "windowed";
            else window_mode = cfg.video.window_mode == "windowed" ? "borderless" : cfg.video.window_mode;
            apply_mode(window_mode);
        } else if (a == "quit") {
            menu_wanted = true;  // Esc: the in-game menu (its Quit quits), from the next picture shown
        } else for (host::Hotkey h : host::kHotkeys)
            if (a == host::HotkeyAction(h)) toggle_option(h);
    };
    std::vector<uint8_t> boot_state;  // the in-game menu's Reset: back to the game's first frame
    engine.SaveState(boot_state);
    if (opt.load_slot >= 0) { state_slot = opt.load_slot; load_state(); }  // reproduce a reported moment
    while (!quit && engine.GetState() == EngineState::Running && (!max_frames || engine.GetFrameCount() < max_frames)) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (menu.Blocking()) ui::AddEvent(ev, renderer, &menu_in);
            const bool for_menu = menu.IsOpen() && (ev.type == SDL_EVENT_KEY_DOWN || ev.type == SDL_EVENT_KEY_UP ||
                                                    ev.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN || ev.type == SDL_EVENT_GAMEPAD_BUTTON_UP);
            if (ev.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) modifier_alone = !for_menu && ev.gbutton.button == pad_modifier;
            if (for_menu) continue;
            if (pad_lost && (ev.type == SDL_EVENT_KEY_DOWN || ev.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN || ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN)) {
                pad_lost = false, modifier_alone = false;  // played on without it
                set_gain(false), next = SDL_GetTicksNS();
                continue;
            }
            if (ev.type == SDL_EVENT_QUIT) quit = true;
            else if (ev.type == SDL_EVENT_GAMEPAD_BUTTON_UP && modifier_alone && ev.gbutton.button == pad_modifier) {
                modifier_alone = false;  // the hotkey button tapped on its own
                menu_wanted = true;
            } else if (ev.type == SDL_EVENT_KEY_DOWN && !ev.key.repeat) {
                const unsigned held = mods_of(ev.key.mod);
                for (const HotkeyBind& b : hotkeys)
                    if (b.code == ev.key.scancode && b.mods == held && b.action != "fast_forward") dispatch(b.action);
            } else if (ev.type == SDL_EVENT_WINDOW_FOCUS_LOST && pm.edit.pause_on_focus_loss) {
                paused = true;  // never minimize or grab focus back: just stop emulating and go quiet
                set_gain(true);
                if (audio) SDL_ClearAudioStream(audio);
            } else if (ev.type == SDL_EVENT_WINDOW_FOCUS_GAINED && paused) {
                paused = false;
                set_gain(false);
                next = SDL_GetTicksNS();
            } else if (ev.type == SDL_EVENT_WINDOW_DISPLAY_CHANGED || ev.type == SDL_EVENT_DISPLAY_CURRENT_MODE_CHANGED) {
                update_display();
                next = SDL_GetTicksNS();  // the pacing clock starts over
            } else if (ev.type == SDL_EVENT_GAMEPAD_ADDED) {
                if (SDL_Gamepad* g = SDL_OpenGamepad(ev.gdevice.which)) {
                    gamepads.push_back(g);
                    if (pad_lost) pad_lost = false, set_gain(false), next = SDL_GetTicksNS();
                }
            } else if (ev.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
                bool mapped = false;
                for (const PadBit& p : pad_bits) mapped |= p.button == SDL_GamepadButton(ev.gbutton.button);
                std::printf("[pad] %s%s\n", SDL_GetGamepadStringForButton(SDL_GamepadButton(ev.gbutton.button)),
                            mapped ? "" : " (not mapped; see input.gamepad in docs/SETTINGS.md)");
            } else if (ev.type == SDL_EVENT_GAMEPAD_REMOVED) {
                for (size_t i = 0; i < gamepads.size(); ++i)
                    if (SDL_GetGamepadID(gamepads[i]) == ev.gdevice.which) {
                        SDL_CloseGamepad(gamepads[i]);
                        gamepads.erase(gamepads.begin() + i);
                        pad_lost = true, pad_lost_shot = false;
                        set_gain(true);
                        if (audio) SDL_ClearAudioStream(audio);
                        break;
                    }
            }
        }

        if (paused) { SDL_Delay(16); continue; }

        if (menu.IsOpen()) {  // the in-game menu over the last picture; nothing emulated
            float mw = 0, mh = 0;
            ui::OutputSize(renderer, &mw, &mh);
            SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
            SDL_RenderClear(renderer);
            if (menu_snap) SDL_RenderTexture(renderer, menu_snap, nullptr, nullptr);
            pm.fullscreen = SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN;
            pm.slot = state_slot;
            const char* qa_nav = std::getenv("PRM_MENU_NAV");  // QA: ".ddo" = a frame, down, down, OK (u l r b)
            if (qa_nav && qa_nav[menu_nav_at]) {  // '.' = a frame without input
                static const std::string kKeys = "udlrob";
                if (const size_t k = kKeys.find(qa_nav[menu_nav_at++]); k != std::string::npos) menu_in.nav.push_back(ui::Nav(k));
            }
            menu.Begin(menu_in, mw, mh);
            host::BuildP2Menu(menu, pm);
            menu.End();
            menu_in = ui::Input();
            ui::Render(renderer, menu.Commands());
            if (window_shot && !window_shot_done && std::getenv("PRM_MENU_AT") && !(qa_nav && qa_nav[menu_nav_at]))  // QA: the menu, hidden
                if (SDL_Surface* shot = SDL_RenderReadPixels(renderer, nullptr))
                    window_shot_done = quit = SDL_SaveBMP(shot, window_shot), SDL_DestroySurface(shot);
            SDL_RenderPresent(renderer);
            state_slot = pm.slot;
            const std::string& act = pm.action;
            if (act == "resume") menu.Close();
            else if (act == "reset") {
                std::string err;
                if (engine.LoadState(boot_state, &err)) {
                    if (audio) SDL_ClearAudioStream(audio);
                    cmd_log.clear();
                    interp = interp::FrameInterpolator();
                    interp.Scratch().SetPrecisionReplay(pgxp);
                    interp.Scratch().SetTextureFilter(tex_filter, nullptr);
                    autosave_clock.Forget();
                    notify("reset");
                    menu.Close();
                } else notify("could not reset: " + err);
            } else if (act == "fullscreen") dispatch("toggle_fullscreen");
            else if (act == "save_state") save_state();
            else if (act == "load_state") load_state(), menu.Close();
            else if (act == "load_autosave") load_autosave(), menu.Close();
            else if (act == "launcher") quit = true;
            else if (act == "quit") quit = quit_all = true;
            if (!pm.changed.empty()) {  // live where the host can, saved for the launcher and the next run
                host::Settings disk = settings_path.empty() ? host::DefaultSettings() : host::LoadSettings(settings_path, nullptr);
                for (const std::string& k : pm.changed) {
                    host::CopySetting(pm.edit, disk, pm.serial, k);
                    const host::GameSettings g = pm.edit.games[pm.serial];
                    if (k == "video.window_mode" && !hidden) apply_mode(window_mode = pm.edit.video.window_mode);
                    else if (k == "input.keyboard" || k == "input.gamepad") bind_inputs(pm.edit);
                    else if (k == "game.fast_loading") engine.SetFastLoading((game.fast_loading = g.fast_loading).value_or(false));
                    else if (k == "game.text_speed") toggle_option(host::Hotkey::TextSpeed, &g);
                    else if (k == "game.encounter_rate") toggle_option(host::Hotkey::EncounterRate, &g);
                    else if (k == "game.battle_speed") toggle_option(host::Hotkey::BattleSpeed, &g);
                    else if (k == "game.skip_fmv") toggle_option(host::Hotkey::SkipFmv, &g);
                    else if (k == "general.achievements") ach_mode = ach::ParseMode(pm.edit.achievements), open_achievements();
                }
                std::string err;
                if (settings_path.empty() || !host::SaveSettings(settings_path, disk, &err)) std::fprintf(stderr, "[settings] not saved: %s\n", err.c_str());
            }
            if (!menu.IsOpen()) set_gain(false), next = SDL_GetTicksNS();
            else if (!vsync) SDL_Delay(15);
            continue;
        }
        if (menu.Blocking()) menu.Feed(menu_in), menu_in = ui::Input();
        if (pad_lost && pad_lost_shot) {
            if (quit) break;  // the last picture and why it stands still; nothing emulated
            float ww = 0, wh = 0;
            ui::OutputSize(renderer, &ww, &wh);
            SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
            SDL_RenderClear(renderer);
            if (menu_snap) SDL_RenderTexture(renderer, menu_snap, nullptr, nullptr);
            ui::Render(renderer, ui::ControllerLost(ww, wh));
            SDL_RenderPresent(renderer);
            SDL_Delay(16);
            continue;
        }

        // Gamepad hotkeys: hold the hotkey button + another; those combo buttons never reach the game.
        uint32_t pad_down = 0;
        for (SDL_Gamepad* g : gamepads) {
            for (int id = 0; id <= 20; ++id) pad_down |= uint32_t(SDL_GetGamepadButton(g, SDL_GamepadButton(id))) << id;
            pad_down |= uint32_t(SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) > 16384) << 30;
            pad_down |= uint32_t(SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > 16384) << 31;
        }
        const host::PadHotkeys::Result pad_res = pad_hk.Step(pad_down);
        for (const std::string& a : pad_res.pressed) dispatch(a);
        if (quit) break;
        uint16_t mask = 0;  // all 16 digital pad buttons
        const bool* ks = SDL_GetKeyboardState(nullptr);
        const unsigned held_mods = mods_of(SDL_GetModState());
        for (const KeyBit& k : keys) {  // a Ctrl+S style hotkey holds S back from the game too
            bool taken = false;
            for (const HotkeyBind& b : hotkeys) taken |= b.mods && b.mods == held_mods && b.code == k.code;
            if (ks[k.code] && !taken) mask |= k.bit;
        }
        for (SDL_Gamepad* g : gamepads)
            for (const PadBit& p : pad_bits) {
                const int axis_id = p.axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER ? 30 : p.axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER ? 31 : -1;
                const int id = p.button != SDL_GAMEPAD_BUTTON_INVALID ? int(p.button) : axis_id;
                if (id >= 0 && (pad_res.swallow >> id & 1)) continue;
                if (p.button != SDL_GAMEPAD_BUTTON_INVALID && SDL_GetGamepadButton(g, p.button)) mask |= p.bit;
                if (p.axis != SDL_GAMEPAD_AXIS_INVALID && SDL_GetGamepadAxis(g, p.axis) > 16384) mask |= p.bit;
            }
        for (SDL_Gamepad* g : gamepads)  // the game reads a digital pad: the left stick drives the d-pad too
            mask |= host::StickToDpad(SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTX), SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTY));
        engine.SetPadButtons(menu.Blocking() ? 0 : mask);
        bool ff = chord_held("fast_forward", ks) || pad_res.fast_forward;
        if (pad_ff_alone >= 0) ff |= bool(pad_down >> pad_ff_alone & 1);
        if (title_until && SDL_GetTicksNS() > title_until) { SDL_SetWindowTitle(window, "PersonaRM"); title_until = 0; }
        const bool in_battle = scene_mode_addr && IsBattleScene(engine.Read(scene_mode_addr, 4));
        const int speed = host::FrameSpeed(ff, ff_max, in_battle, battle_speed);
        const uint64_t slot_ns = frame_ns / uint64_t(speed);  // wall time per emulated frame
        auto pace = [&](uint64_t ns) {
            if (unthrottled) return;
            if (vsync_paced) { next += ns; return; }  // the pacer times the presents; `next` = the next frame's start
            const uint64_t now = SDL_GetTicksNS();  // wait for this slot's deadline, then book the next one
            if (now < next) SDL_DelayPrecise(next - now);
            else if (now - next > 6 * frame_ns) next = now;  // too far behind: drop the debt instead of racing
            next += ns;
        };
        if (!opt.record_input.empty()) {
            recorder.Frame(engine.GetFrameCount(), mask | engine.ScriptedButtons());
            if (engine.GetFrameCount() % 600 == 599) write_recording(engine.GetFrameCount() + 1);
        }

        const uint64_t run_t0 = SDL_GetTicksNS();
        engine.RunFrame();  // with --resolution-scale this includes the scaled raster pass
        // The motors, renewed each frame with a short life: they stop by themselves whenever no frame runs
        // (pause, focus loss, menu, controller lost); closing a pad on quit or unplug stops it too.
        {
            const bool on = !hidden && !ff && (SDL_GetWindowFlags(window) & SDL_WINDOW_INPUT_FOCUS);
            const auto [low, high] = host::RumbleStrength(engine.Pad().small_motor, engine.Pad().large_motor,
                                                          on ? pm.edit.vibration : 0);
            for (SDL_Gamepad* g : gamepads) SDL_RumbleGamepad(g, low, high, 100);
        }
        ForceTextWindows(text_force, [&](uint32_t a, int n) { return engine.Read(a, uint32_t(n)); },
                         [&](uint32_t a, uint32_t v, int n) { engine.Write(a, v, uint32_t(n)); });
        run_ns += SDL_GetTicksNS() - run_t0;
        if (uint32_t mode, area, level; p2_addrs.area && pm.edit.autosave && autosave_run && in_game(mode, area, level) &&
                                        autosave_clock.Due(mode, area, level, int64_t(SDL_GetTicks() / 1000)))
            autosave();
        if (achievements.Active() && ach_mode != ach::Mode::kOff) {
            bool saved = false;
            if (!card_path[0].empty()) {
                // blocks 1-15 only: the game also writes a frame of block 0 (the directory's) at boot
                const std::vector<uint8_t>& d = cards[0].Data();
                const size_t from = 64 * MemoryCard::kFrameSize;
                saved = !card_seen.empty() && !std::equal(d.begin() + from, d.end(), card_seen.begin());
                if (saved || card_seen.empty()) card_seen.assign(d.begin() + from, d.end());
            }
            const int64_t now_s = int64_t(std::time(nullptr));
            ach::P2State st;
            st.scene_mode = engine.Read(scene_mode_addr, 4), st.card_written = saved;
            if (p2_addrs.money) {
                st.money = engine.Read(p2_addrs.money, 4), st.level = engine.Read(p2_addrs.party + 9, 1);
                st.exp = engine.Read(p2_addrs.party + 0x18, 4), st.area = engine.Read(p2_addrs.area, 2);
            }
            static std::string seen;  // PRM_ACHIEVEMENTS=trace: what the detectors read, when it changes
            char now_seen[128];
            std::snprintf(now_seen, sizeof now_seen, "scene mode 0x%X, area %u, level %u, exp %u, yen %u", st.scene_mode, st.area, st.level, st.exp, st.money);
            if (!std::strcmp(std::getenv("PRM_ACHIEVEMENTS") ? std::getenv("PRM_ACHIEVEMENTS") : "", "trace") && (now_seen != seen || saved))
                seen = now_seen, std::printf("[achievements] frame %llu: %s%s\n", (unsigned long long)engine.GetFrameCount(), now_seen, saved ? ", card saved" : "");
            ach_detector.Step(achievements, st, now_s);
            achievements.Play(1.0 / 60, now_s);
            if (!achievements.toasts.empty()) std::printf("[achievements] at frame %llu\n", (unsigned long long)engine.GetFrameCount());
            for (; !achievements.toasts.empty(); achievements.toasts.pop_front())
                if (ach_mode == ach::Mode::kOn) toaster.Push(achievements.toasts.front());
        }

        engine.TakeAudio(pcm);
        audio_samples += pcm.size();
        if (ff) pcm.clear(), speed_up.Reset();  // fast-forward: dropped
        else if (speed == 1 || !audio) speed_up.Process(pcm, speed);
        else  // the full speed with 150 ms queued, less when the PC falls behind it: the sound follows what it reaches
            speed_up.Process(pcm, 1.01 + (speed - 1.01) * std::min(1.0, SDL_GetAudioStreamQueued(audio) / (0.15 * 44100 * 4)));
        if (audio && !pcm.empty()) {
            // Keep latency bounded if the emulator ran ahead of the device clock (> 0.25 s queued).
            if (SDL_GetAudioStreamQueued(audio) > 44100 * 4 / 4) SDL_ClearAudioStream(audio);
            SDL_PutAudioStreamData(audio, pcm.data(), int(pcm.size() * sizeof(int16_t)));
        }

        Ps1Gpu& gpu = engine.GetGpu();
        const uint64_t frame = engine.GetFrameCount();
        // shortcut: a frame is "3D" if the GTE projected anything in the last 30 frames (the same rule the
        // GPU uses to squeeze 2D); 2D-only screens (title, FMV, menus without a scene) keep their 4:3 picture.
        const Widescreen2D* ws = engine.GetWidescreen2D();
        const bool wide_now = ws && ws->Wide() && !gpu.GetDisplayArea().is_24bit;
        if (interp_hz && interp.Consume(cmd_log, gpu, frame)) {  // the GPU renderer snapshotted it at the flip (OnFlip)
            if (interp.Active(frame)) {
                ++pairs;
                pairs_ok += interp.PairOk();
            }
        }
        if (stats) {  // flips = display start changes; pictures = emulated frames whose display area changed
            const GpuDisplayArea& d = gpu.GetDisplayArea();
            host::DisplayToRgba(gpu.GetVram(), d.x, d.y, d.width ? d.width : 320, d.height ? d.height : 240,
                                d.is_24bit, rgba);
            uint64_t hash = 1469598103934665603ull;
            for (uint32_t p : rgba) hash = (hash ^ p) * 1099511628211ull;
            changes += hash != last_hash;
            last_hash = hash;
            const uint32_t start = d.x | uint32_t(d.y) << 16;
            flips += start != last_start;
            last_start = start;
            if (frame % 60 == 0) {
                std::printf("[stats] f=%llu flips/s=%u pictures/s=%u interp_pairs=%u/%u %ux%u%s frame_ms=%.2f",
                            (unsigned long long)frame, flips, changes, pairs_ok, pairs, d.width, d.height,
                            d.is_24bit ? " 24bpp" : "", double(run_ns) / 60e6);
                const uint64_t now = SDL_GetTicksNS();  // whole loop per emulated frame (emulation + present)
                std::printf(" wall_ms=%.2f", double(now - wall_t0) / 60e6);
                wall_t0 = now;
                if (use_gpu)  // host GPU submission per presented picture (+ readback when dumping)
                    std::printf(" gpu_ms=%.2f max_draws=%u", double(gpu_ns) / 60e6, gpu_draws);
                if (presents) {  // presented pictures per second and the wall gap between them (even pacing: min ~ mean ~ max)
                    const double mean = gap_sum / presents;
                    std::printf(" presents/s=%u gap_ms=%.2f/%.2f/%.2f sd=%.2f", presents + 1, gap_min, mean, gap_max,
                                std::sqrt(std::max(0.0, gap_sq / presents - mean * mean)));
                    if (display_rate || vsync_paced) std::printf(" refresh=%.3f missed=%u", refresh, missed);
                }
                std::printf("\n");
                std::fflush(stdout);
                presents = missed = 0, gap_min = 1e9, gap_max = gap_sum = gap_sq = 0;
                flips = changes = pairs_ok = pairs = 0, run_ns = 0, gpu_ns = 0, gpu_draws = 0;
            }
        }

        // QA hook: PRM_STATE_AT=N:file writes a save state at the end of frame N (host options such as
        // video.fmv_quality must leave it bit-identical).
        if (const char* sa = std::getenv("PRM_STATE_AT"); sa && std::strtoull(sa, nullptr, 10) == frame && std::strchr(sa, ':')) {
            std::vector<uint8_t> buf;
            engine.SaveState(buf);
            std::ofstream(std::strchr(sa, ':') + 1, std::ios::binary).write(reinterpret_cast<const char*>(buf.data()), std::streamsize(buf.size()));
        }
        // Fast-forward presents one emulated frame out of ff_max (the display rate stays ~60 Hz, vsync or not).
        if (speed > 1 && ++ff_frames % uint64_t(speed) != 0 && !(max_frames && frame >= max_frames)) {
            pace(slot_ns);
            continue;
        }
        std::vector<double> phases;  // fps_target 30: {} on skipped frames
        if (!vsync_paced) phases = host::PresentPhases(present_hz, frame);
        else if (const double p = pacer.Phase(SDL_GetTicksNS(), next, slot_ns); p >= 0) phases = {p};
        else if (!(max_frames && frame >= max_frames)) {  // no vblank falls in this frame: emulate the next one at once
            if (use_gpu) gpu_renderer.Present(gpu.GetDisplayArea(), false, nullptr, GpuRenderer::kLive);  // flush its work
            continue;
        }
        // 30 skips the picture (and its conversion); the GPU renderer must flush its recorded work every frame, and
        // the last frame is always shown for --screenshot.
        if (phases.empty() && (use_gpu || (max_frames && frame >= max_frames && !screenshot.empty()))) phases = {0.0};
        if (phases.empty()) { pace(slot_ns); continue; }
        int sub = int(phases.size());
        const uint64_t sub_ns = uint64_t(double(slot_ns * 60) / std::max(present_hz, 60.0));  // one present period
        for (int s = 0; s < sub; ++s) {
            if (!vsync_paced && !unthrottled && !(max_frames && frame >= max_frames) &&
                host::DropLatePicture(s, SDL_GetTicksNS(), next, sub_ns)) {
                next += sub_ns;  // its slot passes unshown: the game clock keeps the wall clock
                continue;
            }
            const std::vector<uint16_t>* vram = &gpu.GetVram();
            const std::vector<uint8_t>* drawn = &gpu.GetDrawn();
            GpuDisplayArea d = gpu.GetDisplayArea();
            bool off = (gpu.ReadGPUSTAT() >> 23) & 1;
            double t = -1;
            GpuRenderer::Source src = GpuRenderer::kLive;
            if (interp_hz && interp.Active(frame)) {
                t = interp.Fraction(double(frame) + phases[s]);
                const uint64_t t0 = SDL_GetTicksNS();
                const bool lerp = t > 0 && t < 1 && interp.PairOk();  // else Render shows one of the two frames
                src = lerp ? GpuRenderer::kReplay : t >= 1 || !interp.PairOk() ? GpuRenderer::kCur : GpuRenderer::kPrev;
                if (lerp && use_gpu) gpu_renderer.BeginReplay(interp.Scratch());  // the replay draws at s x too
                interp.Render(t, vram, d);
                drawn = &interp.Drawn();
                if (lerp && use_gpu) gpu_renderer.EndReplay();
                if (lerp) interp_ns += SDL_GetTicksNS() - t0, ++interp_frames;
                off = false;
            }
            // 24bpp (FMV) is shown at 1x and stretched by the presenter.
            bool gpu_frame = use_gpu && !d.is_24bit;  // 24bpp (FMV): software at 1x, GPU work only flushed
            const bool dump = !dump_dir.empty() && frame >= dump_from && frame <= dump_to;
            // Direct: the GPU picture stays on the GPU and is drawn by the window's renderer; read back to dump only.
            bool direct = gpu_direct && gpu_frame && !off && !dump && gpu_renderer.SharedDevice();
            if (use_gpu) {  // runs even with the display off: the recorded work must be flushed
                const uint64_t gpu_t0 = SDL_GetTicksNS();
                if (!gpu_renderer.Present(d, gpu_frame && !off, gpu_frame && !off && !direct ? &rgba : nullptr, src)) {
                    std::fprintf(stderr, "[gpu] present failed (%s): software renderer at 1x\n", SDL_GetError());
                    gpu_renderer.Shutdown();
                    use_gpu = gpu_frame = direct = false;
                    scale = 1;
                }
                gpu_ns += SDL_GetTicksNS() - gpu_t0;
                gpu_draws = std::max(gpu_draws, gpu_renderer.LastDrawCalls());
            }
            SDL_Texture* shown = direct ? gpu_renderer.OutputTexture(renderer) : nullptr;
            if (direct && !shown) {  // cannot wrap the GPU texture: read back from now on
                std::fprintf(stderr, "[gpu] direct present unavailable (%s): reading pictures back\n", SDL_GetError());
                gpu_direct = direct = false;
                gpu_renderer.Present(d, true, &rgba, src);  // nothing queued: display pass + readback only
            }
            const uint32_t hs = scale > 1 && !d.is_24bit ? uint32_t(scale) : 1;
            const uint32_t w = (d.width ? d.width : 320) * hs, h = (d.height ? d.height : 240) * hs;
            if (direct) {  // non-black check on the 1x picture
                bool lit = false;
                for (uint32_t y = 0; y < h / hs && !lit; ++y)
                    for (uint32_t x = 0; x < w / hs && !lit; ++x) lit = ((*vram)[((d.y + y) & 511) * 1024 + ((d.x + x) & 1023)] & 0x7FFF) != 0;
                lit_frames += lit;
            } else {
                if (off) rgba.assign(size_t(w) * h, 0xFF000000u);  // display disabled
                else if (gpu_frame) {}  // rgba already holds the GPU picture
                else if (hs > 1) host::DisplayToRgba(gpu.GetScaledVram(), d.x, d.y, w / hs, h / hs, false, rgba, hs);
                else host::DisplayToRgba(*vram, d.x, d.y, w, h, d.is_24bit, rgba);
                for (uint32_t p : rgba)
                    if (p & 0xFFFFFFu) { ++lit_frames; break; }
            }
            // video.fmv_quality enhanced: the movie picture from the display-only decode (rgba stays the exact one).
            bool movie_new = false;
            const bool movie_now = fmv_enhanced && d.is_24bit && !off;
            if (!movie_now) movie_src.clear();
            // Above 60 Hz the first present waits for the emulation, the next one is idle: keep the previous picture
            // until then, so a new one is made in idle time and appears on an even beat (dumps stay in step).
            else if (s == 0 && sub > 1 && !dump && movie_ok && movie_src.size() == rgba.size()) rgba = movie_src;
            if (movie_now && rgba != movie_src) {  // a new picture (movies change every 2-4 frames)
                const uint64_t t0 = SDL_GetTicksNS();
                movie_src = rgba;
                movie_ok = movie.Render(*vram, d.x, d.y, w, h, movie_rgba);
                movie_new = true;
                if (movie_ok) movie_ns += SDL_GetTicksNS() - t0, ++movie_pictures, movie_hits += movie.LastHits(), movie_tiles += movie.LastTiles();
            }
            const bool show_movie = movie_now && movie_ok;
            if (dump) {  // t999 = live, not interpolated
                char name[64];
                std::snprintf(name, sizeof name, "/f%06llu_%d_t%03d.png", (unsigned long long)frame, s,
                              t < 0 ? 999 : int(t * 100 + 0.5));
                PngCodec::EncodeToFile(dump_dir + name, w, h, reinterpret_cast<const uint8_t*>(rgba.data()));
                if (show_movie)  // the enhanced picture at 1x next to the exact one
                    PngCodec::EncodeToFile(dump_dir + std::string(name).insert(std::strlen(name) - 4, "_e"), w, h,
                                           reinterpret_cast<const uint8_t*>(movie_rgba.data()));
            }
            if (!shown && !show_movie) {
                if (!texture || tex_w != int(w) || tex_h != int(h)) {
                    if (texture) SDL_DestroyTexture(texture);
                    texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, int(w), int(h));
                    SDL_SetTextureScaleMode(texture, SDL_SCALEMODE_LINEAR);
                    tex_w = int(w), tex_h = int(h);
                }
                SDL_UpdateTexture(texture, nullptr, rgba.data(), int(w * 4));
                shown = texture;
            }

            int win_w = 0, win_h = 0;
            SDL_GetRenderOutputSize(renderer, &win_w, &win_h);
            // video.fmv_fill: a movie (24bpp, the same test as wide_now) fills the widescreen box.
            const bool fmv_fill = widescreen && d.is_24bit && cfg.video.fmv_fill != "off";
            if (fmv_fill && cfg.video.fmv_fill == "zoom") {  // zoom keeps the non-black rows seen since the last black picture
                int ct = 0, cb = 0;
                host::ContentRows(rgba, int(w), int(h), ct, cb);
                if (ct == cb) fmv_top = fmv_bottom = 0;  // all black: the next shot starts over
                else if (fmv_top == fmv_bottom) fmv_top = ct, fmv_bottom = cb;
                else fmv_top = std::min(fmv_top, ct), fmv_bottom = std::max(fmv_bottom, cb);  // only grows: no jitter
            } else fmv_top = fmv_bottom = 0;
            const host::Rect sr = host::FmvSourceRect(fmv_fill ? cfg.video.fmv_fill : "off", int(w), int(h), win_aw, win_ah,
                                                      fmv_top, fmv_bottom);
            const host::Rect r = host::PresentRect(win_w, win_h, cfg.video.aspect == "stretch", cfg.video.integer_scaling, sr.h,
                                                   wide_now || fmv_fill ? win_aw : 4, wide_now || fmv_fill ? win_ah : 3);
            const SDL_FRect dst{float(r.x), float(r.y), float(r.w), float(r.h)};
            SDL_FRect crop{float(sr.x), float(sr.y), float(sr.w), float(sr.h)};
            if (show_movie) {  // Catmull-Rom up to a whole multiple near the shown size; the window scaler does the rest
                const int f = std::clamp(r.h / std::max(sr.h, 1), 1, 4);
                if (movie_new || f != movie_f || !movie_tex) {
                    const uint64_t t0 = SDL_GetTicksNS();
                    MovieEnhancer::Upscale(movie_rgba, int(w), int(h), f, movie_big);
                    if (!movie_tex || movie_tw != int(w) * f || movie_th != int(h) * f) {
                        if (movie_tex) SDL_DestroyTexture(movie_tex);
                        movie_tw = int(w) * f, movie_th = int(h) * f;
                        movie_tex = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, movie_tw, movie_th);
                        SDL_SetTextureScaleMode(movie_tex, SDL_SCALEMODE_LINEAR);
                    }
                    SDL_UpdateTexture(movie_tex, nullptr, movie_big.data(), movie_tw * 4);
                    movie_f = f;
                    movie_up_ns += SDL_GetTicksNS() - t0;
                }
                shown = movie_tex;
                crop = {crop.x * f, crop.y * f, crop.w * f, crop.h * f};
            }
            SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
            SDL_RenderClear(renderer);
            SDL_RenderTexture(renderer, shown, fmv_fill ? &crop : nullptr, &dst);
            if (edge_glow && wide_now && !d.is_24bit && !off) {
                const uint64_t t0 = SDL_GetTicksNS();
                const int ew = d.width ? d.width : 320, eh = d.height ? d.height : 240;
                if (EdgeGlow(*vram, *drawn, d.x, d.y, ew, eh, ws->Num(), ws->Den(), edge_rgba)) {
                    if (!edge_tex || edge_w != ew || edge_h != eh) {
                        if (edge_tex) SDL_DestroyTexture(edge_tex);
                        edge_tex = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, ew, eh);
                        SDL_SetTextureScaleMode(edge_tex, SDL_SCALEMODE_LINEAR);
                        // MAX: a tinted void or a set's edge keeps the brighter of the two; a renderer without it adds.
                        const SDL_BlendMode most = SDL_ComposeCustomBlendMode(SDL_BLENDFACTOR_ONE, SDL_BLENDFACTOR_ONE, SDL_BLENDOPERATION_MAXIMUM,
                                                                              SDL_BLENDFACTOR_ONE, SDL_BLENDFACTOR_ONE, SDL_BLENDOPERATION_MAXIMUM);
                        if (!SDL_SetTextureBlendMode(edge_tex, most)) SDL_SetTextureBlendMode(edge_tex, SDL_BLENDMODE_ADD);
                        edge_w = ew, edge_h = eh;
                    }
                    SDL_UpdateTexture(edge_tex, nullptr, edge_rgba.data(), ew * 4);
                    SDL_RenderTexture(renderer, edge_tex, nullptr, &dst);
                }
                edge_ns += SDL_GetTicksNS() - t0, ++edge_pictures;
            }
            // Controller glyphs over the game's icons (before --screenshot reads the window: they are part of the picture).
            const std::string glyph_layout =
                host::GlyphLayout(cfg.glyphs, gamepads.empty() ? "" : SDL_GetGamepadStringForType(SDL_GetGamepadType(gamepads[0])));
            if (!glyph_layout.empty() && !d.is_24bit && !off) {
                static const char* const kIconAction[] = {"cross", "circle", "square", "triangle", "l1", "r1"};  // PadIcon order
                const GpuDisplayArea& ld = gpu.GetDisplayArea();  // the hits are in the live VRAM (an interpolated picture is the same HUD)
                const float sx = float(r.w) / float(ld.width ? ld.width : 320), sy = float(r.h) / float(ld.height ? ld.height : 240);
                for (const GlyphSpotter::Hit& g : glyph_spotter.Visible(gpu.GetVram(), ld)) {
                    const GlyphImage& gi = glyph_texture(host::GlyphFile(glyph_layout, host::PadButtonFor(cfg.gamepad, kIconAction[int(g.icon)])));
                    if (!gi.tex) continue;  // a button without a glyph: the game's icon stays
                    float o[4];
                    host::GlyphCover(r.x + float(g.x - ld.x) * sx, r.y + float(g.y - ld.y) * sy, g.w * sx, g.h * sy, gi.box[0], gi.box[1],
                                     gi.box[2], gi.box[3], o);
                    const SDL_FRect gr{o[0], o[1], o[2], o[3]};
                    SDL_RenderTexture(renderer, gi.tex, nullptr, &gr);
                }
            }
            const bool last = s == sub - 1 && !screenshot.empty() && (quit || (max_frames && frame >= max_frames));
            if (last) {
                if (SDL_Surface* shot = SDL_RenderReadPixels(renderer, nullptr)) {
                    if (!SDL_SaveBMP(shot, screenshot.c_str())) std::fprintf(stderr, "SDL_SaveBMP: %s\n", SDL_GetError());
                    SDL_DestroySurface(shot);
                }
            }
            // the picture the in-game menu or the lost controller's note shows behind it, without the host overlay
            if ((menu_wanted || (pad_lost && !pad_lost_shot)) && !quit) {
                if (SDL_Surface* shot = SDL_RenderReadPixels(renderer, nullptr)) {
                    if (menu_snap) SDL_DestroyTexture(menu_snap);
                    menu_snap = SDL_CreateTextureFromSurface(renderer, shot);
                    SDL_DestroySurface(shot);
                }
                pad_lost_shot = pad_lost;
              if (menu_wanted) {
                menu_wanted = false;
                menu.Open("paused");
                menu_in = ui::Input();
                if (const char* at = std::getenv("PRM_MENU_AT"); at && std::strchr(at, ':'))  // QA: "N:settings/video"
                    for (std::string rest = std::strchr(at, ':') + 1; !rest.empty();) {
                        const size_t slash = rest.find('/');
                        menu.Push(rest.substr(0, slash));
                        menu.Begin(ui::Input(), 640, 480), host::BuildP2Menu(menu, pm), menu.End();  // a frame to take the page
                        rest = slash == std::string::npos ? "" : rest.substr(slash + 1);
                    }
                set_gain(true);
                if (audio) SDL_ClearAudioStream(audio);
              }
            }
            if (const char* at = std::getenv("PRM_MENU_AT"); at && !menu_qa_done && frame == std::strtoull(at, nullptr, 10))
                menu_wanted = menu_qa_done = true;  // once: Reset and Load state go back before this frame
            {   // Host overlay: drawn after the screenshot read above, so it is never in --screenshot / --dump-dir.
                const uint64_t now = SDL_GetTicksNS();
                std::vector<std::string> badges;
                if (pm.edit.video.show_status_icons)
                    badges = host::StatusBadges(game.encounter_rate, battle_speed, game.skip_fmv.value_or(false), game.text_speed, ff);
                if (slot_badge_until > now) badges.push_back("SLOT " + std::to_string(state_slot));
                const float ta = toast_until > now ? host::ToastAlpha(int64_t((toast_until - now) / 1000000)) : 0.f;
                if (!badges.empty() || ta > 0.f) {
                    // 8 px debug glyphs, scaled to the window height: x2 at 1080p, x4 at 4K.
                    const float sc = std::max(1.f, float(win_h / 540));
                    SDL_SetRenderScale(renderer, sc, sc);
                    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
                    const float vw = float(win_w) / sc, pad = 3.f;
                    float y = 4.f;
                    for (const std::string& b : badges) {
                        const float bw = float(b.size()) * 8.f + 2 * pad;
                        SDL_SetRenderDrawColor(renderer, 0, 0, 0, 140);
                        const SDL_FRect box{vw - bw - 4.f, y, bw, 8.f + 2 * pad};
                        SDL_RenderFillRect(renderer, &box);
                        SDL_SetRenderDrawColor(renderer, 255, 255, 255, 200);
                        SDL_RenderDebugText(renderer, box.x + pad, y + pad, b.c_str());
                        y += box.h + 2.f;
                    }
                    if (ta > 0.f) {  // bottom-centre
                        const float tw = std::min(float(toast_text.size()) * 8.f, vw - 16.f) + 2 * pad;
                        const SDL_FRect box{(vw - tw) / 2, float(win_h) / sc - 8.f - 2 * pad - 24.f, tw, 8.f + 2 * pad};
                        SDL_SetRenderDrawColor(renderer, 0, 0, 0, Uint8(170 * ta));
                        SDL_RenderFillRect(renderer, &box);
                        SDL_SetRenderDrawColor(renderer, 255, 255, 255, Uint8(255 * ta));
                        SDL_RenderDebugText(renderer, box.x + pad, box.y + pad, toast_text.c_str());
                    }
                    SDL_SetRenderScale(renderer, 1.f, 1.f);
                }
                if (toaster.Busy()) ui::Render(renderer, toaster.Frame(SDL_GetTicks(), float(win_w), float(win_h)));  // achievement pop-up
                if (window_shot && (window_shot_frame ? frame >= window_shot_frame : ta > 0.9f) && !window_shot_done)  // hidden QA hook, after the overlay
                    if (SDL_Surface* shot = SDL_RenderReadPixels(renderer, nullptr)) {
                        window_shot_done = SDL_SaveBMP(shot, window_shot), SDL_DestroySurface(shot);
                    }
            }
            if (!vsync_paced)  // before the present: even spacing at 90 (whole rates: = the integer division)
                pace(sub_ns);
            else if (const uint64_t wait = pacer.Wait(SDL_GetTicksNS())) SDL_DelayPrecise(wait);  // 2 vblanks ahead
            if (stats) {
                const uint64_t tp = SDL_GetTicksNS();
                if (last_present_ns) {
                    const double g = double(tp - last_present_ns) / 1e6;
                    gap_min = std::min(gap_min, g), gap_max = std::max(gap_max, g), gap_sum += g, gap_sq += g * g;
                    missed += g > 1500.0 / refresh;
                    ++presents;
                }
                last_present_ns = tp;
            }
            SDL_RenderPresent(renderer);
            if (vsync_paced) {  // the next vblank may still show this frame: one more picture of it
                pacer.Presented();
                if (s == sub - 1 && !(max_frames && frame >= max_frames))
                    if (const double p = pacer.Phase(SDL_GetTicksNS(), next, slot_ns); p >= 0) phases.push_back(p), ++sub;
            }
        }
    }

    write_recording(engine.GetFrameCount());
    // Quit from the menu or the window closed; not from the title screen, which would replace a game's autosave.
    if (uint32_t mode, area, level; quit && p2_addrs.area && pm.edit.autosave && autosave_run && in_game(mode, area, level))
        autosave();
    achievements.Save();  // the play time since the last minute
    if (interp_frames)
        std::printf("[interp] %llu synthesized pictures, %.3f ms each\n", (unsigned long long)interp_frames,
                    double(interp_ns) / 1e6 / double(interp_frames));
    if (edge_pictures)
        std::printf("[edges] %llu pictures, %.3f ms each\n", (unsigned long long)edge_pictures, double(edge_ns) / 1e6 / double(edge_pictures));
    if (movie_pictures)
        std::printf("[movies] %llu enhanced pictures: display decode %.3f ms + upscale %.3f ms each, %llu macroblocks tapped, %.1f%% of tiles from them\n",
                    (unsigned long long)movie_pictures, double(movie_ns) / 1e6 / double(movie_pictures),
                    double(movie_up_ns) / 1e6 / double(movie_pictures), (unsigned long long)movie.Tapped(),
                    100.0 * double(movie_hits) / double(std::max<uint64_t>(movie_tiles, 1)));
    std::printf("[SDL] frames=%llu non-black=%llu audio_samples=%llu\n", (unsigned long long)engine.GetFrameCount(),
                (unsigned long long)lit_frames, (unsigned long long)audio_samples);
    engine.GetGpu().SetCommandLog(nullptr);
    gpu_renderer.Shutdown();
    if (!opt.texture_dump.empty() || !game.mods.empty()) {
        std::printf("[textures] uploads=%zu dumped=%zu replaced=%zu\n", texture_hook.UploadCount(),
                    texture_hook.DumpedCount(), texture_hook.ReplacedUploadCount());
        engine.GetGpu().SetTextureHook(nullptr);
    }
    if (!engine.FlushMemoryCards()) std::fprintf(stderr, "a memory card could not be written\n");
    engine.SetMemoryCard(0, nullptr);
    engine.SetMemoryCard(1, nullptr);
    engine.SetMdecTap(nullptr);
    engine.Shutdown();
    for (auto& [name, g] : glyph_tex)
        if (g.tex) SDL_DestroyTexture(g.tex);
    for (SDL_Gamepad* g : gamepads) SDL_CloseGamepad(g);
    if (texture) SDL_DestroyTexture(texture);
    if (movie_tex) SDL_DestroyTexture(movie_tex);
    if (edge_tex) SDL_DestroyTexture(edge_tex);
    if (menu_snap) SDL_DestroyTexture(menu_snap);
    if (audio) SDL_DestroyAudioStream(audio);
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return quit_all && std::getenv("PRM_LAUNCHER") ? ui::kExitQuitAll : EXIT_SUCCESS;  // Quit: the launcher stays closed
}
