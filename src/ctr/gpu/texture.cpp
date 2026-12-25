// Pixel and texel formats of the PICA200 and its tiled layout (3dbrew.org, "GPU/Textures"; ETC1 as Khronos
// specifies it, stored as a little-endian 64-bit word).

#include <algorithm>
#include <cstring>

#include "ctr/gpu/pica.h"

namespace personarm::ctr::gpu {

namespace {
uint32_t E4(uint32_t v) { return v * 17; }
uint32_t E5(uint32_t v) { return (v << 3) | (v >> 2); }
uint32_t E6(uint32_t v) { return (v << 2) | (v >> 4); }
uint32_t Rgba(uint32_t r, uint32_t g, uint32_t b, uint32_t a) { return r | g << 8 | b << 16 | a << 24; }
uint16_t U16(const uint8_t* p) { return uint16_t(p[0] | p[1] << 8); }

/// Interleaves the low three bits of x and y: the texel's place in its 8x8 tile.
uint32_t Morton(uint32_t x, uint32_t y) {
    return (x & 1) | (y & 1) << 1 | (x & 2) << 1 | (y & 2) << 2 | (x & 4) << 2 | (y & 4) << 3;
}

uint32_t Etc1(uint64_t block, uint32_t x, uint32_t y) {
    static const int kModifiers[8][2] = {{2, 8}, {5, 17}, {9, 29}, {13, 42}, {18, 60}, {24, 80}, {33, 106}, {47, 183}};
    const uint32_t texel = x * 4 + y;
    if (block >> 32 & 1) std::swap(x, y);  // flip: the two halves are top and bottom
    const bool second = x >= 2;
    int c[3];
    for (int i = 0; i < 3; ++i) {
        const uint32_t shift = 59 - 8 * uint32_t(i);  // r, g, b
        if (block >> 33 & 1) {                        // differential
            int base = int(block >> shift & 0x1F);
            if (second) {
                int delta = int(block >> (shift - 3) & 7);
                base += delta >= 4 ? delta - 8 : delta;
            }
            c[i] = int(E5(uint32_t(base) & 0x1F));
        } else {
            c[i] = int(E4(uint32_t(block >> (second ? shift - 3 : shift + 1) & 0xF)));
        }
    }
    const uint32_t table = uint32_t(block >> (second ? 34 : 37) & 7);
    int m = kModifiers[table][block >> texel & 1];
    if (block >> (16 + texel) & 1) m = -m;
    return Rgba(uint32_t(std::clamp(c[0] + m, 0, 255)), uint32_t(std::clamp(c[1] + m, 0, 255)), uint32_t(std::clamp(c[2] + m, 0, 255)), 255);
}
} // namespace

float F24(uint32_t raw) {
    raw &= 0xFFFFFF;
    uint32_t bits;
    if ((raw & 0x7FFFFF) == 0) bits = (raw & 0x800000) << 8;
    else {
        uint32_t e = raw >> 16 & 0x7F;
        e = e == 0x7F ? 0xFF : e + 64;
        bits = (raw & 0x800000) << 8 | e << 23 | (raw & 0xFFFF) << 7;
    }
    float f;
    std::memcpy(&f, &bits, 4);
    return f;
}

Color ScreenFormat(uint32_t raw) {
    switch (raw & 7) {
    case 0: return Color::RGBA8;
    case 1: return Color::RGB8;
    case 2: return Color::RGB565;
    case 3: return Color::RGB5A1;
    default: return Color::RGBA4;
    }
}
Color BufferFormat(uint32_t raw) { return (raw & 7) >= 4 ? Color::RGBA4 : Color(raw & 7); }
int BytesPerPixel(Color c) { return c == Color::RGBA8 ? 4 : c == Color::RGB8 ? 3 : 2; }

uint32_t DecodeColor(Color c, const uint8_t* p) {
    switch (c) {
    case Color::RGBA8: return Rgba(p[3], p[2], p[1], p[0]);
    case Color::RGB8: return Rgba(p[2], p[1], p[0], 255);
    case Color::RGB565: { const uint32_t v = U16(p); return Rgba(E5(v >> 11), E6(v >> 5 & 0x3F), E5(v & 0x1F), 255); }
    case Color::RGB5A1: { const uint32_t v = U16(p); return Rgba(E5(v >> 11), E5(v >> 6 & 0x1F), E5(v >> 1 & 0x1F), v & 1 ? 255 : 0); }
    case Color::RGBA4: { const uint32_t v = U16(p); return Rgba(E4(v >> 12), E4(v >> 8 & 0xF), E4(v >> 4 & 0xF), E4(v & 0xF)); }
    }
    return 0;
}

void EncodeColor(Color c, uint32_t rgba, uint8_t* p) {
    const uint32_t r = rgba & 0xFF, g = rgba >> 8 & 0xFF, b = rgba >> 16 & 0xFF, a = rgba >> 24;
    uint32_t v = 0;
    switch (c) {
    case Color::RGBA8: p[0] = uint8_t(a); p[1] = uint8_t(b); p[2] = uint8_t(g); p[3] = uint8_t(r); return;
    case Color::RGB8: p[0] = uint8_t(b); p[1] = uint8_t(g); p[2] = uint8_t(r); return;
    case Color::RGB565: v = (r >> 3) << 11 | (g >> 2) << 5 | b >> 3; break;
    case Color::RGB5A1: v = (r >> 3) << 11 | (g >> 3) << 6 | (b >> 3) << 1 | a >> 7; break;
    case Color::RGBA4: v = (r >> 4) << 12 | (g >> 4) << 8 | (b >> 4) << 4 | a >> 4; break;
    }
    p[0] = uint8_t(v);
    p[1] = uint8_t(v >> 8);
}

uint32_t TiledOffset(uint32_t x, uint32_t y, uint32_t width, uint32_t bpp) {
    return ((y >> 3) * (width >> 3) * 64 + (x >> 3) * 64 + Morton(x, y)) * bpp;
}

int TexelBits(uint32_t format) {
    static const int kBits[14] = {32, 24, 16, 16, 16, 16, 16, 8, 8, 8, 4, 4, 4, 8};
    return format < 14 ? kBits[format] : 0;
}

uint32_t DecodeTexel(uint32_t format, const uint8_t* data, uint32_t width, uint32_t x, uint32_t y) {
    if (format == ETC1 || format == ETC1A4) {
        const bool alpha = format == ETC1A4;
        // an 8x8 tile is four 4x4 blocks of 8 bytes (16 with alpha)
        const uint8_t* block = data + ((y >> 3) * (width >> 3) + (x >> 3)) * (alpha ? 64 : 32)
                               + ((x & 7) >> 2 | ((y & 7) >> 2) << 1) * (alpha ? 16 : 8);
        x &= 3;
        y &= 3;
        uint32_t a = 255;
        if (alpha) {
            uint64_t bits;
            std::memcpy(&bits, block, 8);
            a = E4(uint32_t(bits >> (4 * (x * 4 + y)) & 0xF));
            block += 8;
        }
        uint64_t bits;
        std::memcpy(&bits, block, 8);
        return (Etc1(bits, x, y) & 0xFFFFFF) | a << 24;
    }
    const uint32_t index = (y >> 3) * (width >> 3) * 64 + (x >> 3) * 64 + Morton(x, y);
    const int bits = TexelBits(format);
    const uint8_t* p = data + size_t(index) * uint32_t(bits) / 8;
    const uint32_t nibble = bits == 4 ? (index & 1 ? p[0] >> 4 : p[0] & 0xF) : 0;
    switch (format) {
    case RGBA8: return DecodeColor(Color::RGBA8, p);
    case RGB8: return DecodeColor(Color::RGB8, p);
    case RGB5A1: return DecodeColor(Color::RGB5A1, p);
    case RGB565: return DecodeColor(Color::RGB565, p);
    case RGBA4: return DecodeColor(Color::RGBA4, p);
    case IA8: return Rgba(p[1], p[1], p[1], p[0]);
    case HILO8: return Rgba(p[1], p[0], 0, 255);
    case I8: return Rgba(p[0], p[0], p[0], 255);
    case A8: return Rgba(0, 0, 0, p[0]);
    case IA4: return Rgba(E4(p[0] >> 4), E4(p[0] >> 4), E4(p[0] >> 4), E4(p[0] & 0xF));
    case I4: return Rgba(E4(nibble), E4(nibble), E4(nibble), 255);
    case A4: return Rgba(0, 0, 0, E4(nibble));
    }
    return 0;
}

} // namespace personarm::ctr::gpu
