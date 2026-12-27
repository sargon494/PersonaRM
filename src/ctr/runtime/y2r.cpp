// y2r:u, the hardware that turns YUV video frames into RGB images, which SMT IV plays its movies through. A
// conversion runs as soon as it starts and signals its end at once. Commands from 3dbrew.org ("Y2R Services"); the
// arithmetic and what each command answers follow Zakuro's services/y2r.rs (Copyright (c) fearkov, MIT, see
// THIRD_PARTY_NOTICES.md), which has it from Citra's measurements of the hardware.

#include <algorithm>
#include <cstring>

#include "ctr/gpu/pica.h"
#include "ctr/runtime/runtime.h"

namespace personarm::ctr {

namespace {
// the coefficients of the four standard conversions: ITU-R BT.601 and 709, full range and scaled
constexpr int32_t kStandard[4][8] = {
    {0x100, 0x166, 0xB6, 0x58, 0x1C5, -0x166F, 0x10EE, -0x1C5B},
    {0x100, 0x193, 0x77, 0x2F, 0x1DB, -0x1933, 0xA7C, -0x1D51},
    {0x12A, 0x198, 0xD0, 0x64, 0x204, -0x1BDE, 0x10F2, -0x229B},
    {0x12A, 0x1CA, 0x88, 0x36, 0x21C, -0x1F04, 0x99C, -0x2421},
};
} // namespace

Y2r::Y2r() { std::memcpy(coefficients, kStandard[0], sizeof coefficients); }

std::vector<uint8_t> Y2rConvert(const Y2r& s, const std::vector<uint8_t>& y, const std::vector<uint8_t>& u, const std::vector<uint8_t>& v) {
    const size_t width = s.line_width, lines = s.lines;
    const int bytes = s.output_format == 0 ? 4 : s.output_format == 1 ? 3 : 2;
    std::vector<uint8_t> out(width * lines * size_t(bytes));
    const int32_t* c = s.coefficients;
    // a channel: the terms of Y, U and V and the channel's offset, shifted down eight and clamped to a byte (the
    // hardware shifts down three, adds the offset, then five more: ((a >> 3) + k) >> 5 is (a + 8k) >> 8)
    auto channel = [](int32_t sum) { return uint32_t(std::clamp(sum >> 8, 0, 255)); };
    const int32_t kr = (c[5] + 0x18) * 8, kg = (c[6] + 0x18) * 8, kb = (c[7] + 0x18) * 8;
    const bool yuyv = s.input_format == 4, quarter = s.input_format == 1 || s.input_format == 3;  // 4:2:0
    for (size_t row = 0; row < lines; ++row) {
        const uint8_t* yr = yuyv ? &y[row * width * 2] : &y[row * width];
        const uint8_t* ur = yuyv ? yr + 1 : &u[(quarter ? row / 2 : row) * (width / 2)];
        const uint8_t* vr = yuyv ? yr + 3 : &v[(quarter ? row / 2 : row) * (width / 2)];
        const size_t chroma_step = yuyv ? 4 : 1;
        // rows, or 8x8 tiles in a texture's order (a last strip of fewer lines keeps its rows' places)
        const size_t row_at = s.tiled ? row / 8 * width * 8 + gpu::format::Morton(0, uint32_t(row)) : row * width;
        for (size_t x = 0; x < width; ++x) {
            const int32_t Y = yuyv ? yr[(x & ~size_t(1)) * 2 + (x & 1) * 2] : yr[x];
            const int32_t U = ur[(x / 2) * chroma_step], V = vr[(x / 2) * chroma_step];
            const int32_t l = c[0] * Y;
            const uint32_t r = channel(l + c[1] * V + kr);
            const uint32_t g = channel(l - c[2] * V - c[3] * U + kg);
            const uint32_t b = channel(l + c[4] * U + kb);
            uint32_t px;
            switch (s.output_format) {
            case 0: px = (s.alpha & 0xFF) | b << 8 | g << 16 | r << 24; break;  // RGBA8 as the GPU stores it
            case 1: px = b | g << 8 | r << 16; break;
            case 2: px = (r >> 3) << 11 | (g >> 3) << 6 | (b >> 3) << 1 | ((s.alpha & 0xFF) >= 0x80); break;
            default: px = (r >> 3) << 11 | (g >> 2) << 5 | b >> 3;
            }
            const size_t at = s.tiled ? row_at + x / 8 * 64 + gpu::format::Morton(uint32_t(x), 0) : row_at + x;
            uint8_t* to = &out[at * size_t(bytes)];
            if (bytes == 4) std::memcpy(to, &px, 4);  // little-endian, as the loop below
            else for (int k = 0; k < bytes; ++k) to[k] = uint8_t(px >> (8 * k));
        }
    }
    return out;
}

bool Runtime::Y2rRequest(uint32_t cmd) {
    const uint32_t buf = Current()->tls + kIpcOffset;
    auto get = [&](uint32_t i) { return mem.Read32(buf + i * 4); };
    auto set = [&](uint32_t i, uint32_t v) { mem.Write32(buf + i * 4, v); };
    auto reply = [&](std::initializer_list<uint32_t> values) {
        set(0, IpcHeader(cmd, uint32_t(values.size()) + 1, 0));
        set(1, 0);
        uint32_t i = 2;
        for (uint32_t v : values) set(i++, v);
    };
    auto coefficients = [&](const int32_t* c) {
        auto h = [&](int i) { return uint32_t(uint16_t(c[i])); };
        reply({h(0) | h(1) << 16, h(2) | h(3) << 16, h(4) | h(5) << 16, h(6) | h(7) << 16});
    };
    Y2r& s = y2r;
    switch (cmd) {
    case 0x0001: s.input_format = get(1) & 0xFF; reply({}); break;
    case 0x0002: reply({s.input_format}); break;
    case 0x0003: s.output_format = get(1) & 0xFF; reply({}); break;
    case 0x0004: reply({s.output_format}); break;
    case 0x0005: s.rotation = get(1) & 0xFF; reply({}); break;
    case 0x0006: reply({s.rotation}); break;
    case 0x0007: s.tiled = (get(1) & 0xFF) != 0; reply({}); break;  // SetBlockAlignment
    case 0x0008: reply({s.tiled}); break;
    case 0x0009: case 0x000B: s.dithering[(cmd - 0x0009) / 2] = get(1) & 0xFF; reply({}); break;  // spacial / temporal
    case 0x000A: case 0x000C: reply({s.dithering[(cmd - 0x000A) / 2]}); break;
    case 0x000D: s.end_interrupt = (get(1) & 0xFF) != 0; reply({}); break;
    case 0x000E: reply({s.end_interrupt}); break;
    case 0x000F: {  // GetTransferEndEvent
        if (s.event < 0) {
            s.event = int(NewObject(Kind::Event, "y2r:u end"));
            objects[uint32_t(s.event)].refs++;  // kept for the next conversion whatever the title does with its handle
        }
        set(0, IpcHeader(cmd, 1, 2)); set(1, 0); set(2, 0); set(3, NewHandle(uint32_t(s.event)));
        break;
    }
    case 0x0010: case 0x0011: case 0x0012: case 0x0013: case 0x0018: {  // SetSendingY/U/V/YUYV, SetReceiving
        Y2r::Buffer b{get(1), uint16_t(get(3)), uint16_t(get(4))};  // address, (image size), transfer unit, gap
        (cmd == 0x0010 ? s.y : cmd == 0x0011 ? s.u : cmd == 0x0012 ? s.v : cmd == 0x0013 ? s.yuyv : s.out) = b;
        reply({});
        break;
    }
    case 0x0014: case 0x0015: case 0x0016: case 0x0017: case 0x0019: reply({1}); break;  // finished, done at the start
    case 0x001A: s.line_width = get(1) & 0xFFFF; reply({}); break;
    case 0x001B: reply({s.line_width}); break;
    case 0x001C: s.lines = get(1) & 0xFFFF; reply({}); break;
    case 0x001D: reply({s.lines}); break;
    case 0x001E:  // SetCoefficient: eight signed halfwords
        for (int i = 0; i < 8; ++i) s.coefficients[i] = int16_t(get(1 + uint32_t(i) / 2) >> (16 * (i % 2)));
        reply({});
        break;
    case 0x001F: coefficients(s.coefficients); break;
    case 0x0020: s.standard = get(1) & 0xFF; std::memcpy(s.coefficients, kStandard[s.standard % 4], sizeof s.coefficients); reply({}); break;
    case 0x0021: coefficients(kStandard[get(1) & 3]); break;
    case 0x0022: s.alpha = get(1) & 0xFFFF; reply({}); break;
    case 0x0023: reply({s.alpha}); break;
    case 0x0024: reply({}); break;                     // SetDitheringWeightParams: dithering is not done
    case 0x0025: reply({0, 0, 0, 0, 0, 0, 0, 0}); break;
    case 0x0026:                                       // StartConversion
        Y2rRun();
        if (s.event >= 0) SignalEvent(uint32_t(s.event));
        reply({});
        break;
    case 0x0027: reply({}); break;                     // StopConversion
    case 0x0028: reply({0}); break;                    // IsBusyConversion
    case 0x002A: reply({0}); break;                    // PingProcess
    case 0x0029: {                                     // SetPackageParameter
        const uint32_t a = get(1), b = get(2), c = get(3);
        s.input_format = a & 0xFF; s.output_format = a >> 8 & 0xFF; s.rotation = a >> 16 & 0xFF; s.tiled = (a >> 24 & 0xFF) != 0;
        s.line_width = b & 0xFFFF; s.lines = b >> 16;
        s.standard = c & 0xFF; std::memcpy(s.coefficients, kStandard[c & 3], sizeof s.coefficients); s.alpha = c >> 16;
        reply({});
        break;
    }
    case 0x002B: case 0x002C: {                        // DriverInitialize / DriverFinalize: back to the defaults
        const int event = s.event;
        s = Y2r();
        s.event = event;
        reply({});
        break;
    }
    case 0x002D:                                       // GetPackageParameter
        reply({s.input_format | s.output_format << 8 | s.rotation << 16 | uint32_t(s.tiled) << 24, s.line_width | s.lines << 16,
               s.standard | s.alpha << 16});
        break;
    default: return false;
    }
    return true;
}

void Runtime::Y2rRun() {
    const Y2r& s = y2r;
    const size_t width = s.line_width, lines = s.lines, pixels = width * lines;
    if (!width || !lines || width % 8) return;  // nothing the hardware would convert
    // shortcut: rotation is not done (the image comes out upright); no title seen asks for it yet
    // count samples of a buffer, a transfer at a time with the gaps skipped; 16-bit samples keep their low byte
    auto gather = [&](const Y2r::Buffer& from, size_t count, size_t sample) {
        const size_t transfer = std::max<size_t>(from.transfer, sample);
        std::vector<uint8_t> out(count), piece(transfer);
        uint32_t address = from.address;
        for (size_t n = 0; n < count;) {
            if (sample == 1) {  // straight into place
                const size_t k = std::min(transfer, count - n);
                mem.Read(address, out.data() + n, uint32_t(k));
                n += k;
            } else {
                mem.Read(address, piece.data(), uint32_t(transfer));
                for (size_t i = 0; i < transfer && n < count; i += sample) out[n++] = piece[i];
            }
            address += uint32_t(transfer) + from.gap;
        }
        return out;
    };
    const size_t sample = s.input_format == 2 || s.input_format == 3 ? 2 : 1;
    std::vector<uint8_t> y, u, v;
    if (s.input_format == 4) {
        y = gather(s.yuyv, pixels * 2, 1);
    } else {
        const size_t chroma = s.input_format == 1 || s.input_format == 3 ? pixels / 4 : pixels / 2;
        y = gather(s.y, pixels, sample);
        u = gather(s.u, chroma, sample);
        v = gather(s.v, chroma, sample);
    }
    const std::vector<uint8_t> out = Y2rConvert(s, y, u, v);
    const size_t transfer = std::max<size_t>(s.out.transfer, 1);
    uint32_t address = s.out.address;
    for (size_t at = 0; at < out.size(); at += transfer) {
        mem.Write(address, out.data() + at, uint32_t(std::min(transfer, out.size() - at)));
        address += uint32_t(transfer) + s.out.gap;
    }
    if (s.tiled && pica) pica->MoviePicture(mem.PhysicalOf(s.out.address), s.output_format, int(width), int(lines));
}

} // namespace personarm::ctr
