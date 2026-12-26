// Pixel and texel formats of the PICA200 and its tiled layout (3dbrew.org, "GPU/Textures"; ETC1 as Khronos
// specifies it, stored as a little-endian 64-bit word). Cube faces and shadow textures as Azahar draws them
// (src/video_core/renderer_software, GPLv3 or later, THIRD_PARTY_NOTICES.md).

#include <algorithm>
#include <cmath>
#include <cstring>

#include "ctr/gpu/pica.h"

namespace personarm::ctr::gpu {

namespace {
using namespace format;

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

int CubeFace(float u, float v, float w, float* s, float* t, float* major) {
    const float au = std::fabs(u), av = std::fabs(v), aw = std::fabs(w);
    int face;
    float x, y, m;
    if (au > av && au > aw) { face = u > 0 ? 0 : 1; m = au; x = u > 0 ? -w : w; y = -v; }
    else if (av > aw) { face = v > 0 ? 2 : 3; m = av; x = u; y = v > 0 ? w : -w; }
    else { face = w > 0 ? 4 : 5; m = aw; x = w > 0 ? u : -u; y = -v; }
    if (m == 0) m = 1;  // no direction: the middle of face 4
    *s = x / m * 0.5f + 0.5f;
    *t = y / m * 0.5f + 0.5f;
    *major = m;
    return face;
}

void ShadowWrite(uint8_t* p, uint32_t depth, uint32_t density, uint32_t reg) {
    const uint32_t ref_z = uint32_t(p[0]) << 16 | uint32_t(p[1]) << 8 | p[2], ref_s = p[3];
    if (depth >= ref_z) return;
    if (density == 0) {
        p[0] = uint8_t(depth >> 16), p[1] = uint8_t(depth >> 8), p[2] = uint8_t(depth);
        return;
    }
    const float constant = PicaFloat(reg & 0xFFFF, 10, 5), linear = PicaFloat(reg >> 16, 10, 5);
    const float s = std::clamp(float(density) / (constant + linear * (float(depth) / float(ref_z))), 0.0f, 255.0f);
    if (uint32_t(s) < ref_s) p[3] = uint8_t(s);
}

} // namespace personarm::ctr::gpu
