// personarm_ctr run's teardown (tools/personarm_ctr/main.cpp): the sound (audio_out.h) and the window close in either
// order without freeing anything twice. SDL's dummy audio and video drivers: nothing is shown or heard, no game data.
// A double free shows as a crash (0xC0000374 on Windows), or under ASan / the debug CRT.
#undef NDEBUG
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <vector>

#include <SDL3/SDL.h>

#include "audio_out.h"

using personarm::ctr::AudioOut;

static int g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); std::abort(); } } while (0)

struct Window {
    SDL_Window* win = nullptr;
    SDL_Renderer* ren = nullptr;
    SDL_Texture* tex = nullptr;
    void Open() {
        CHECK(SDL_InitSubSystem(SDL_INIT_VIDEO));
        CHECK(SDL_CreateWindowAndRenderer("teardown", 400, 480, SDL_WINDOW_HIDDEN, &win, &ren));
        CHECK((tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, 400, 240)));
    }
    void Close() {  // as main.cpp does at the end of a run: video only
        SDL_DestroyTexture(tex);
        SDL_DestroyRenderer(ren);
        SDL_DestroyWindow(win);
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
    }
};

static void Feed(AudioOut& a) {
    std::vector<int16_t> pcm(2 * 547, 100);  // a frame's worth
    for (int i = 0; i < 5; ++i) { a.Put(pcm); CHECK(pcm.empty()); pcm.assign(2 * 547, int16_t(-100)); }
}

int main() {
    SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy");
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
    const std::filesystem::path wav = std::filesystem::temp_directory_path() / "prm_teardown_test.wav";

    // the end of a run, Back to the launcher, Quit: the window closes, then the sound
    {
        Window w;
        AudioOut a;
        CHECK(a.Open(wav.string(), false, 0.5f));
        CHECK(SDL_WasInit(SDL_INIT_AUDIO));
        w.Open();
        Feed(a);
        a.Gain(0.0f);
        w.Close();
        CHECK(SDL_WasInit(SDL_INIT_AUDIO));  // the window's teardown leaves the sound's stream alone
    }
    CHECK(!SDL_WasInit(SDL_INIT_AUDIO));
    CHECK(std::filesystem::file_size(wav) == 44 + 5 * 2 * 547 * 2);

    // a run that returns early (a frame dump it cannot write): the sound closes with the window still open
    {
        Window w;
        w.Open();
        {
            AudioOut a;
            CHECK(a.Open("", false, 1.0f));
            Feed(a);
        }
        CHECK(!SDL_WasInit(SDL_INIT_AUDIO));
        CHECK(SDL_WasInit(SDL_INIT_VIDEO) && SDL_GetWindowID(w.win) != 0);  // its own subsystem only
        SDL_RenderClear(w.ren);
        CHECK(SDL_RenderPresent(w.ren));
        w.Close();
    }

    // muted: no stream, nothing of SDL's touched; a WAV still written
    {
        AudioOut a;
        CHECK(a.Open(wav.string(), true, 1.0f));
        Feed(a);
        CHECK(!SDL_WasInit(SDL_INIT_AUDIO));
    }
    CHECK(std::filesystem::file_size(wav) == 44 + 5 * 2 * 547 * 2);
    std::filesystem::remove(wav);
    SDL_Quit();
    std::printf("ctr teardown: %d checks passed\n", g_checks);
    return 0;
}
