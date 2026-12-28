// The in-game menu every PersonaRM game host shares (docs/SETTINGS.md, "In-game menu"): a page stack (Paused ->
// Settings -> a section) of rows built each frame in immediate mode. Pure logic, no SDL: the host turns its window
// events into an Input (ingame_menu_sdl.h), declares the page's widgets between Begin and End, then draws the
// commands over the presented picture, never into the game's framebuffer, a screenshot or a frame dump.
// Unit-tested in tests/unit/test_ingame_menu.cpp.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace personarm::ui {

/// A game's exit code when the player chose Quit in a game the launcher started (PRM_LAUNCHER set): the launcher
/// does not come back. "Back to the launcher" exits with 0, after which it does.
constexpr int kExitQuitAll = 3;

struct Color { uint8_t r, g, b, a; };
// PersonaRM's palette (launcher/src/main.rs): ink, paper and the site's red.
constexpr Color kInk{0x07, 0x07, 0x0b, 255}, kInk2{0x0e, 0x0e, 0x15, 255}, kInk3{0x17, 0x17, 0x20, 255};
constexpr Color kPaper{0xec, 0xe8, 0xe1, 255}, kMuted{0x9b, 0x98, 0xa3, 255}, kLine{0x2c, 0x2a, 0x34, 255};
constexpr Color kRed{0xd7, 0x17, 0x2a, 255}, kRedHi{0xff, 0x33, 0x47, 255}, kRedDeep{0x6e, 0x0b, 0x14, 255};

/// One thing to draw, in window pixels. kSlant: a fill whose right end is cut at an angle (the site's angular cuts);
/// kText: `text` in the 8x8 debug font, each glyph cell w x h pixels (taller than wide = the condensed headings).
struct DrawCmd {
    enum Kind { kFill, kSlant, kText } kind;
    float x, y, w, h;
    Color color;
    std::string text;
};

enum class Nav : uint8_t { kUp, kDown, kLeft, kRight, kOk, kBack };

/// What the player did since the last frame. Codes: a key is its scancode (USB HID usage), a controller button
/// its SDL_GamepadButton, a trigger kTriggerBase + its SDL_GamepadAxis.
struct Input {
    static constexpr int kTriggerBase = 1000, kEscape = 41;
    std::vector<Nav> nav;
    float mouse_x = -1, mouse_y = -1, wheel = 0;  // window pixels; wheel > 0 scrolls up
    bool mouse_moved = false, click = false;
    int key = 0, button = -1;  // the last key / button pressed: what a binding field takes
    std::vector<int> released;  // keys let go (scancode) and buttons (-1 - button)
    int last_down = 0;          // the last key (scancode) or button (-1 - button) pressed, 0 none
};

class Menu {
public:
    bool IsOpen() const { return !stack_.empty(); }
    /// Opens on `root` ("paused"). Close: the game runs again.
    void Open(const std::string& root);
    void Close();
    /// The next page (from the next frame); Pop goes back and closes the menu from its first page.
    void Push(const std::string& page);
    void Pop();
    const std::string& Page() const;
    /// Open, or just closed with the key or button that closed it still held: the game gets no input.
    bool Blocking() const { return IsOpen() || release_ != 0; }
    /// While closed: the input of a frame, so Blocking() ends once that key or button is let go.
    void Feed(const Input& in);
    /// A binding field waits for a key or button: the host must not act on keys itself.
    bool Capturing() const { return capture_ >= 0; }

    /// A frame of the page: Begin, its widgets in order, End. w x h: the window in pixels. Every row is focused by
    /// the D-pad, the stick, the arrow keys or the mouse; OK (Enter, A, a click) chooses, left / right change.
    void Begin(const Input& in, float w, float h);
    void Header(const std::string& title, const std::string& line1 = "", const std::string& line2 = "");
    void Section(const std::string& label);
    bool Button(const std::string& label, const std::string& value = "");
    bool Toggle(const std::string& label, bool* on, const std::string& note = "");
    bool Choice(const std::string& label, int* index, const std::vector<std::string>& options, const std::string& note = "");
    bool Slider(const std::string& label, int* value, int lo, int hi, int step, const std::string& suffix = "");
    /// A binding: `shown` is what it is now. Chosen, it waits for the next key (pad = false) or controller button
    /// (pad = true); Esc cancels. True once one came, in *code.
    bool Bind(const std::string& label, const std::string& shown, bool pad, int* code);
    void Note(const std::string& text);
    void End();

    const std::vector<DrawCmd>& Commands() const { return cmds_; }
    int Focus() const { return stack_.empty() ? 0 : stack_.back().focus; }
    int TextScale() const { return s_; }

private:
    struct PageState { std::string id; int focus = 0; float scroll = 0; };
    struct Row { float y0, y1; };  // content coordinates, unscrolled
    float Scroll() const { return stack_.empty() ? 0 : stack_.back().scroll; }
    bool Item(float height, float* y);  // the next focusable row: its top in window pixels; true if focused
    bool Hit(float y, float h) const;
    void Text(float x, float y, const std::string& t, Color c, int sx = 1, int sy = 1);
    void Fill(float x, float y, float w, float h, Color c, bool slant = false);
    void RowFrame(float y, float h, bool focused);
    std::string Fit(const std::string& t, float width, int sx = 1) const;

    std::vector<PageState> stack_;
    std::string pending_;  // Push: the page of the next frame
    bool pop_ = false;
    int release_ = 0;      // Input::last_down of the input that closed the menu, until let go
    int capture_ = -1;     // the binding row waiting for a key, -1 none
    bool capture_armed_ = false;  // the press that started the capture has gone by
    std::vector<DrawCmd> cmds_;
    Input in_;
    float w_ = 0, h_ = 0, x0_ = 0, x1_ = 0, top_ = 0, bottom_ = 0, cursor_ = 0;
    int s_ = 1, index_ = 0, count_ = 0, ok_ = 0, side_ = 0;
    std::vector<Row> rows_;
    bool clicked_ = false, follow_ = false;
};

std::string Upper(std::string s);  // ASCII
/// What stands over the paused game while the controller it was played with is unplugged, for a w x h window.
std::vector<DrawCmd> ControllerLost(float w, float h);
/// A controller button by its Input code, as the menu shows it: "A/CROSS", "D-PAD UP", "LT/L2"; "" if unknown.
std::string ButtonLabel(int code);

} // namespace personarm::ui
