#pragma once
// Native's autosave (docs/CTR_RUNTIME.md, "Autosave"): when it is due, over Persona 2's host::AutosaveClock.
#include <cstdint>

#include "host/host_logic.h"

namespace personarm::ctr {

/// What says a game is running, per title. field / battle: the words where it keeps its field object
/// (docs/SMT4_MAP_TOUR.md: +0x24 the field's state, 0x15 while walking, +0x2C / +0x30 the map and its sub-map) and its
/// battle object. hp: the hero's HP in the save block (0 = dead, the game over; 1 on the title menu after it).
/// session: a word 0 from boot until the first battle and set from then on, for towns and scenes, where neither object
/// is. field 0: no known sign, so no autosave.
// shortcut: SMT IV USA and Japan only (Apocalypse's words are not found yet); Japan has no hp/session word checked, so
// only its field and battles count
struct GameSign { uint32_t field = 0, battle = 0, hp = 0, session = 0; };
inline GameSign GameSignOf(uint64_t title_id) {
    if (title_id == 0x00040000000E5C00ull) return {0x00447E28u, 0x0049356Cu, 0x08291CBAu, 0x00493570u};
    if (title_id == 0x0004000000088A00ull) return {0x00448C98u, 0x0049456Cu};  // the same code's words in its code.bin
    return {};
}

struct AutosaveTrigger {
    static constexpr int64_t kPatience = 30;  // seconds a timed save waits for a moment where its pause does not show
    GameSign sign;
    host::AutosaveClock clock;
    bool started = false;  // a game has been seen since the boot, the last load or the game over
    bool over = false;     // the hero died: nothing is written until the field or a battle is back
    bool running = false;  // a game in progress, as of the last frame
    int64_t pending = -1;  // when a timed save became due, until it is written
    uint32_t area = 0;     // the map last walked in or being loaded
    /// A game in progress: not the title menu, the opening, a new game before its field, or after a game over.
    bool InGame() const { return running; }
    /// A timed save that is waiting, taken: for a moment the game stands still (the pause menu).
    bool Take() {
        const bool due = pending >= 0 && running;
        if (due) pending = -1;
        return due;
    }
    /// Once per emulated frame (none while paused): true when to write now. `read(address)` is a word of the game's
    /// memory, 0 when unmapped. A new map is written as it loads (a black screen); a timed save at the next new map,
    /// menu or scene, or after kPatience.
    template <typename Read> bool Due(const Read& read, int64_t now_s) {
        const uint32_t object = sign.field ? read(sign.field) : 0, battle = sign.field ? read(sign.battle) : 0;
        const uint32_t state = object ? read(object + 0x24) : 0;
        const bool walking = state == 0x15, loading = state >= 0x54 && state <= 0x57;
        const uint32_t hp = sign.hp ? read(sign.hp) & 0xFFFF : 0;
        const bool session = sign.session && read(sign.session);
        if (sign.hp && !hp && (session || started)) over = true, started = false, pending = -1;
        else if (hp && (object || battle)) over = false;
        if (!over && (walking || (hp && battle) || (hp > 1 && session))) started = true;
        running = started && !over && (sign.hp ? hp != 0 : object || battle);
        if (!running) return false;
        if (walking || loading) area = (read(object + 0x2C) << 8 | (read(object + 0x30) & 0xFF)) & 0x7FFFFFFF;
        const bool changed = clock.last_area >= 0 && clock.last_area != area;
        if (clock.Due(1, area, 1, now_s)) {  // 1, 1: AutosaveClock's "in the field, a party in memory"
            if (changed) return pending = -1, true;
            pending = now_s;
        }
        const bool quiet = !walking && !battle;  // a menu, a town, a scene, a transition
        return pending >= 0 && (quiet || now_s - pending >= kPatience) && Take();
    }
    /// A state was loaded or the game reset: not a change of map, the count restarts.
    void Forget() { clock.Forget(), started = over = running = false, pending = -1; }
};

} // namespace personarm::ctr
