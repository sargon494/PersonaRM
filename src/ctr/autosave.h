#pragma once
// Native's autosave (docs/CTR_RUNTIME.md, "Autosave"): when it is due, over Persona 2's host::AutosaveClock.
#include <cstdint>

#include "host/host_logic.h"

namespace personarm::ctr {

/// What says a game is running: the words where the title keeps its field object (docs/SMT4_MAP_TOUR.md: +0x24 the
/// field's state, 0x15 while walking, +0x2C / +0x30 the map and its sub-map) and its battle object, which takes the
/// field's place during a battle. Both 0 at the title menu. field 0: no known sign, so no autosave.
// shortcut: SMT IV USA and Japan only (Apocalypse's objects are not found yet); town maps and scenes outside the
// field and battles are neither counted nor saved on quit, until a sign of them is checked against a game over
struct GameSign { uint32_t field = 0, battle = 0; };
inline GameSign GameSignOf(uint64_t title_id) {
    if (title_id == 0x00040000000E5C00ull) return {0x00447E28u, 0x0049356Cu};
    if (title_id == 0x0004000000088A00ull) return {0x00448C98u, 0x0049456Cu};  // the same code's words in its code.bin
    return {};
}

struct AutosaveTrigger {
    GameSign sign;
    host::AutosaveClock clock;
    bool started = false;  // the player has walked in the field since the boot or the last load
    bool running = false;  // in the field or a battle, as of the last frame
    uint32_t area = 0;     // the map walked in last
    /// A game in progress: not the title menu, the opening or a new game before its field.
    bool InGame() const { return running; }
    /// Once per emulated frame (none while paused). `read(address)` is a word of the game's memory, 0 when unmapped.
    template <typename Read> bool Due(const Read& read, int64_t now_s) {
        const uint32_t object = sign.field ? read(sign.field) : 0;
        if (object && read(object + 0x24) == 0x15) started = true, area = (read(object + 0x2C) << 8 | (read(object + 0x30) & 0xFF)) & 0x7FFFFFFF;
        running = started && (object || read(sign.battle));
        return running && clock.Due(1, area, 1, now_s);  // 1, 1: AutosaveClock's "in the field, a party in memory"
    }
    /// A state was loaded or the game reset: not a change of map, the count restarts.
    void Forget() { clock.Forget(), started = running = false; }
};

} // namespace personarm::ctr
