#pragma once

// The pad on /JOY1: a DualShock in digital mode (ID 41h, two button bytes), with the config mode that
// turns its motors on (psx-spx "Controllers - Configuration Commands" / "Vibration/Rumble Control").

#include <cstdint>

namespace personarm {

struct Ps1Pad {
    bool config = false;
    // 4Dh motor mapping: what each 42h data byte drives (00h small motor, 01h large, FFh nothing).
    // Not in save states, and a state does not repeat 4Dh: start with the mapping libpad games set.
    uint8_t map[6] = {0x00, 0x01, 0xFF, 0xFF, 0xFF, 0xFF};
    uint8_t small_motor = 0, large_motor = 0;  // 0/1 and 0..255, as of the game's last 42h
    uint8_t arg = 0;                           // first data byte of the current command

    /// One byte after the 01h address. `step` is 1 for the command byte; returns /ACK and advances it
    /// (`done` = the value that ends the transfer). `buttons`: bit set = pressed.
    bool Exchange(uint32_t& step, uint32_t done, uint8_t tx, uint8_t& rx, uint16_t buttons) {
        if (step == 1) {
            const bool ok = tx == 0x42 || tx == 0x43 || (config && tx >= 0x44 && tx <= 0x4D);
            rx = ok ? (config ? 0xF3 : 0x41) : 0xFF;
            // A plain digital read keeps the steps 2, 3, 4 that existing save states hold.
            step = ok ? (((tx ^ 0x42u) | (config ? 0x100u : 0u)) << 8) | 2 : done;
            return ok;
        }
        const uint32_t pos = step & 0xFF;
        const uint8_t cmd = static_cast<uint8_t>((step >> 8) ^ 0x42);
        const bool cfg = (step & 0x10000) != 0;
        if (pos == 2) { rx = 0x5A; ++step; return true; }
        const uint32_t i = pos - 3, len = cfg ? 6 : 2;
        if (i >= len) { step = done; return false; }
        if (i == 0) arg = tx;
        rx = 0x00;
        if (!cfg || cmd == 0x42) {
            rx = i < 2 ? static_cast<uint8_t>(~buttons >> (8 * i)) : 0xFF;
        } else if (cmd == 0x45) {  // DualShock, 2 modes, current: digital, 2 actuators, 1 combination
            static const uint8_t r[6] = {0x01, 0x02, 0x00, 0x02, 0x01, 0x00};
            rx = r[i];
        } else if (cmd == 0x46) {  // actuator info, by index
            static const uint8_t r[2][6] = {{0, 0, 0x01, 0x02, 0x00, 0x0A}, {0, 0, 0x01, 0x01, 0x01, 0x14}};
            if (arg < 2) rx = r[arg][i];
        } else if (cmd == 0x47) {
            static const uint8_t r[6] = {0, 0, 0x02, 0x00, 0x01, 0x00};
            if (arg == 0) rx = r[i];
        } else if (cmd == 0x4C) {
            if (arg < 2 && i == 3) rx = arg ? 0x07 : 0x04;
        } else if (cmd == 0x4D) {
            rx = map[i];
            map[i] = tx;
        }  // 43h in config mode: zeros. 44h: acknowledged, but the pad stays digital (the player's controls).
        if (cmd == 0x42) {
            if (map[i] == 0x00) small_motor = tx & 1;
            if (map[i] == 0x01) large_motor = tx;
        }
        const bool last = i + 1 == len;
        if (last && cmd == 0x43) {
            config = arg == 0x01;
            if (config) small_motor = large_motor = 0;
        }
        step = last ? done : step + 1;
        return !last;
    }
};

}  // namespace personarm
