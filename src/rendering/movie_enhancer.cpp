#include "rendering/movie_enhancer.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#if defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#define PRM_MOVIE_SSE2 1
#endif

namespace personarm {

namespace {

// IDCT basis in the layout of the MDEC(3) scale table, divided as mdec::Idct divides it (scale / 65536):
// S[x + z*8] = C(z) * cos((2x+1) z pi / 16) / 2.
struct Basis {
    float s[64];
    Basis() {
        for (int z = 0; z < 8; ++z)
            for (int x = 0; x < 8; ++x)
                s[x + z * 8] = float((z ? 1.0 : 1.0 / std::sqrt(2.0)) * 0.5 * std::cos((2 * x + 1) * z * 3.14159265358979323846 / 16));
    }
};
const Basis kBasis;

// mdec::YuvToRgb's fixed-point factors (10 fractional bits), so colours match the exact decode.
constexpr float kR = 1436 / 1024.f, kGb = -352 / 1024.f, kGr = -731 / 1024.f, kB = 1815 / 1024.f;

// Its inverse, for tiles shown from their exact VRAM pixels: RGB (signed) -> Y, Cb, Cr.
struct Inverse {
    float m[3][3];
    Inverse() {
        const double a[3][3] = {{1, 0, kR}, {1, kGb, kGr}, {1, kB, 0}};  // (Y, Cb, Cr) -> (R, G, B)
        const double det = a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) - a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0]) +
                           a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]);
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j) {  // adjugate / det
                const int r0 = (j + 1) % 3, r1 = (j + 2) % 3, c0 = (i + 1) % 3, c1 = (i + 2) % 3;
                m[i][j] = float((a[r0][c0] * a[r1][c1] - a[r0][c1] * a[r1][c0]) / det);
            }
    }
};
const Inverse kInv;

uint8_t VramByte(const std::vector<uint16_t>& v, uint32_t row, int64_t b) {
    b &= 2047;
    const uint16_t h = v[size_t(row & 511) * 1024 + size_t(b >> 1)];
    return uint8_t(b & 1 ? h >> 8 : h);
}

// The 16x16 24bpp tile at display pixel (px, py) of the display at VRAM (x halfwords, y), as the MDEC wrote it.
void ReadTile(const std::vector<uint16_t>& v, uint32_t x, uint32_t y, int px, int py, uint8_t out[768]) {
    for (int r = 0; r < 16; ++r) {
        const uint32_t row = uint32_t(int(y) + py + r) & 511;
        const int64_t base = (int64_t(x) * 2 + int64_t(px) * 3) & 2047;
        if (!(base & 1) && base + 48 <= 2048)  // VRAM halfwords are little-endian bytes: one copy per row
            std::memcpy(out + r * 48, &v[size_t(row) * 1024 + size_t(base >> 1)], 48);
        else
            for (int b = 0; b < 48; ++b) out[r * 48 + b] = VramByte(v, row, base + b);
    }
}

int GridStart(int phase) { return phase ? phase - 16 : 0; }

uint8_t ToByte(float v) { return uint8_t(std::min(std::max(v + 128.f, 0.f), 255.f) + 0.5f); }

// Upscale's two inner loops (RGBX floats). The SSE2 and plain versions give the same bytes.
#ifdef PRM_MOVIE_SSE2
__m128 Sum4(const __m128 k[4], const float* a, const float* b, const float* c, const float* d) {
    const __m128 ab = _mm_add_ps(_mm_mul_ps(k[0], _mm_loadu_ps(a)), _mm_mul_ps(k[1], _mm_loadu_ps(b)));
    return _mm_add_ps(_mm_add_ps(ab, _mm_mul_ps(k[2], _mm_loadu_ps(c))), _mm_mul_ps(k[3], _mm_loadu_ps(d)));
}
#endif

// One widened pixel from four neighbouring ones.
void WidenPixel(const float* s, const float k[4], float* out) {
#ifdef PRM_MOVIE_SSE2
    const __m128 v[4] = {_mm_set1_ps(k[0]), _mm_set1_ps(k[1]), _mm_set1_ps(k[2]), _mm_set1_ps(k[3])};
    _mm_storeu_ps(out, Sum4(v, s, s + 4, s + 8, s + 12));
#else
    for (int c = 0; c < 4; ++c) out[c] = k[0] * s[c] + k[1] * s[4 + c] + k[2] * s[8 + c] + k[3] * s[12 + c];
#endif
}

// n bytes from four widened rows, clamped and rounded.
void BlendRows(const float* const r[4], const float k[4], int n, uint8_t* out) {
    int i = 0;
#ifdef PRM_MOVIE_SSE2
    const __m128 v[4] = {_mm_set1_ps(k[0]), _mm_set1_ps(k[1]), _mm_set1_ps(k[2]), _mm_set1_ps(k[3])}, half = _mm_set1_ps(0.5f);
    const float *a = r[0], *b = r[1], *c = r[2], *d = r[3];
    auto four = [&](int j) { return _mm_cvttps_epi32(_mm_add_ps(Sum4(v, a + j, b + j, c + j, d + j), half)); };
    for (; i + 16 <= n; i += 16)  // the saturating packs clamp
        _mm_storeu_si128(reinterpret_cast<__m128i*>(out + i),
                         _mm_packus_epi16(_mm_packs_epi32(four(i), four(i + 4)), _mm_packs_epi32(four(i + 8), four(i + 12))));
#endif
    for (; i < n; ++i)
        out[i] = uint8_t(std::min(std::max(k[0] * r[0][i] + k[1] * r[1][i] + k[2] * r[2][i] + k[3] * r[3][i], 0.f), 255.f) + 0.5f);
}

} // namespace

uint64_t MovieEnhancer::HashTile(const uint8_t* bytes, size_t n) {
    uint64_t h = 1469598103934665603ull;
    size_t i = 0;
    for (uint64_t v; i + 8 <= n; i += 8) {  // FNV-1a on 8-byte words; the shift brings their high bytes back down
        std::memcpy(&v, bytes + i, 8);
        h = (h ^ v) * 1099511628211ull;
        h ^= h >> 32;
    }
    for (; i < n; ++i) h = (h ^ bytes[i]) * 1099511628211ull;
    return h;
}

void MovieEnhancer::FloatIdct(const int16_t coef[64], float out[64]) {
    float a[64], b[64];
    for (int i = 0; i < 64; ++i) a[i] = coef[i];
    float* src = a;
    float* dst = b;
    for (int pass = 0; pass < 2; ++pass) {  // mdec::Idct's two transposing passes, without the integer rounding
        for (int y = 0; y < 8; ++y) {  // x innermost: the compiler vectorizes it, the sums are the same
            float sum[8] = {};
            for (int z = 0; z < 8; ++z) {
                const float c = src[y + z * 8];
                for (int x = 0; x < 8; ++x) sum[x] += c * kBasis.s[x + z * 8];
            }
            std::memcpy(dst + y * 8, sum, sizeof sum);
        }
        std::swap(src, dst);
    }
    std::memcpy(out, src, sizeof(float) * 64);
}

void MovieEnhancer::OnMacroblock(const int16_t coef[6][64], const uint8_t qscale[6], const uint8_t out[768]) {
    if (m_ring.empty()) m_ring.resize(kCapacity), m_ring_key.assign(kCapacity, 0);  // allocated on first use (~6 MB)
    ++m_tapped;
    const uint64_t key = HashTile(out, 768);
    uint32_t slot;
    if (auto it = m_index.find(key); it != m_index.end()) {
        slot = it->second;  // the same picture again: keep one copy
    } else {
        slot = uint32_t(m_next);
        m_next = (m_next + 1) % kCapacity;
        if (auto old = m_index.find(m_ring_key[slot]); old != m_index.end() && old->second == slot) m_index.erase(old);
        m_ring_key[slot] = key;
        m_index[key] = slot;
    }
    Macroblock& mb = m_ring[slot];
    FloatIdct(coef[0], mb.cr);
    FloatIdct(coef[1], mb.cb);
    float blk[64];
    for (int i = 0; i < 4; ++i) {
        FloatIdct(coef[2 + i], blk);
        const int xx = (i & 1) * 8, yy = (i >> 1) * 8;
        for (int r = 0; r < 8; ++r) std::memcpy(mb.y + (yy + r) * 16 + xx, blk + r * 8, sizeof(float) * 8);
    }
    mb.q = *std::max_element(qscale, qscale + 6);
}

const MovieEnhancer::Macroblock* MovieEnhancer::Find(uint64_t key) const {
    const auto it = m_index.find(key);
    return it == m_index.end() ? nullptr : &m_ring[it->second];
}

uint32_t MovieEnhancer::CountHits(const std::vector<uint16_t>& vram, uint32_t x, uint32_t y, int ox, int oy, int i0,
                                  int i1, int j0, int j1) const {
    uint8_t tile[768];
    uint32_t hits = 0;
    for (int j = j0; j < j1; ++j)
        for (int i = i0; i < i1; ++i) {
            ReadTile(vram, x, y, GridStart(ox) + 16 * i, GridStart(oy) + 16 * j, tile);
            hits += Find(HashTile(tile, 768)) != nullptr;
        }
    return hits;
}

void MovieEnhancer::DeblockEdge(float* p, float* q, int step, int q_scale) {
    // A coarse quantizer leaves steps of a few q_scale at block edges; larger steps or textured sides are
    // real picture edges and stay.
    const float alpha = 4.f + 3.f * float(q_scale), beta = 2.f + float(q_scale);  // tuned on the opening movies, docs/MOVIES.md
    const float p0 = p[0], p1 = p[-step], q0 = q[0], q1 = q[step];
    if (std::fabs(q0 - p0) >= alpha || std::fabs(p1 - p0) >= beta || std::fabs(q1 - q0) >= beta) return;
    const float s = (q0 - p0) - 0.5f * ((p0 - p1) + (q1 - q0));  // the jump beyond the local slope
    p[-2 * step] += s / 7, p[-step] += 2 * s / 7, p[0] += 3 * s / 7;  // an even ramp over three pixels each side
    q[0] -= 3 * s / 7, q[step] -= 2 * s / 7, q[2 * step] -= s / 7;
}

bool MovieEnhancer::Render(const std::vector<uint16_t>& vram, uint32_t x, uint32_t y, uint32_t w, uint32_t h,
                           std::vector<uint32_t>& rgba) {
    m_last_hits = m_last_tiles = 0;
    if (m_index.empty() || w == 0 || h == 0 || vram.size() < 1024 * 512) return false;
    auto grid = [&](int ox, int oy, int& nx, int& ny) {
        nx = (int(w) - GridStart(ox) + 15) / 16, ny = (int(h) - GridStart(oy) + 15) / 16;
    };
    int nx, ny;
    grid(m_ox, m_oy, nx, ny);
    uint32_t hits = CountHits(vram, x, y, m_ox, m_oy, 0, nx, 0, ny);
    if (hits * 2 < uint32_t(nx * ny) && m_tapped != m_tapped_at_search &&
        (m_tapped_at_search == 0 || m_tapped - m_tapped_at_search >= 1024)) {
        // Find where the movie's macroblocks sit: try every phase on the middle row and column of tiles.
        m_tapped_at_search = m_tapped;
        int best_ox = m_ox, best_oy = m_oy;
        uint32_t best = 0;
        for (int oy = 0; oy < 16; ++oy)
            for (int ox = 0; ox < 16; ++ox) {
                int gx, gy;
                grid(ox, oy, gx, gy);
                const uint32_t n = CountHits(vram, x, y, ox, oy, 0, gx, gy / 2, gy / 2 + 1) +
                                   CountHits(vram, x, y, ox, oy, gx / 2, gx / 2 + 1, 0, gy);
                if (n > best) best = n, best_ox = ox, best_oy = oy;
            }
        if (best_ox != m_ox || best_oy != m_oy) {
            m_ox = best_ox, m_oy = best_oy;
            grid(m_ox, m_oy, nx, ny);
            hits = CountHits(vram, x, y, m_ox, m_oy, 0, nx, 0, ny);
        }
    }
    m_last_hits = hits, m_last_tiles = uint32_t(nx * ny);
    if (!hits) return false;

    // Planes over the whole tile grid: luma GW x GH, chroma half that.
    const int GW = nx * 16, GH = ny * 16, CW = GW / 2, CH = GH / 2, gx0 = GridStart(m_ox), gy0 = GridStart(m_oy);
    m_y.assign(size_t(GW) * GH, 0.f), m_cb.assign(size_t(CW) * CH, 0.f), m_cr.assign(size_t(CW) * CH, 0.f);
    m_q.assign(size_t(nx) * ny, 0), m_hit.assign(size_t(nx) * ny, 0);
    uint8_t tile[768];
    for (int j = 0; j < ny; ++j)
        for (int i = 0; i < nx; ++i) {
            ReadTile(vram, x, y, gx0 + 16 * i, gy0 + 16 * j, tile);
            float* Y = &m_y[size_t(j) * 16 * GW + i * 16];
            float* Cb = &m_cb[size_t(j) * 8 * CW + i * 8];
            float* Cr = &m_cr[size_t(j) * 8 * CW + i * 8];
            if (const Macroblock* mb = Find(HashTile(tile, 768))) {
                for (int r = 0; r < 16; ++r) std::memcpy(Y + r * GW, mb->y + r * 16, sizeof(float) * 16);
                for (int r = 0; r < 8; ++r)
                    std::memcpy(Cb + r * CW, mb->cb + r * 8, sizeof(float) * 8), std::memcpy(Cr + r * CW, mb->cr + r * 8, sizeof(float) * 8);
                m_q[size_t(j) * nx + i] = mb->q, m_hit[size_t(j) * nx + i] = 1;
                continue;
            }
            // Not a decoded macroblock (drawn over, or not from the MDEC): its exact pixels, chroma averaged 2x2.
            for (int r = 0; r < 16; ++r)
                for (int c = 0; c < 16; ++c) {
                    const uint8_t* px = tile + r * 48 + c * 3;
                    const float R = px[0] - 128.f, G = px[1] - 128.f, B = px[2] - 128.f;
                    Y[r * GW + c] = kInv.m[0][0] * R + kInv.m[0][1] * G + kInv.m[0][2] * B;
                    Cb[(r / 2) * CW + c / 2] += (kInv.m[1][0] * R + kInv.m[1][1] * G + kInv.m[1][2] * B) / 4;
                    Cr[(r / 2) * CW + c / 2] += (kInv.m[2][0] * R + kInv.m[2][1] * G + kInv.m[2][2] * B) / 4;
                }
        }

    // Deblocking: 8x8 luma block edges and chroma (macroblock) edges between two decoded macroblocks.
    auto both = [&](int ta, int tb) { return m_hit[ta] && m_hit[tb]; };
    auto q_of = [&](int ta, int tb) { return std::max(m_q[ta], m_q[tb]); };
    for (int e = 8; e < GW; e += 8)  // vertical edges, left to right
        for (int r = 0; r < GH; ++r) {
            const int ta = (r / 16) * nx + (e - 1) / 16, tb = (r / 16) * nx + e / 16;
            if (both(ta, tb)) DeblockEdge(&m_y[size_t(r) * GW + e - 1], &m_y[size_t(r) * GW + e], 1, q_of(ta, tb));
        }
    for (int e = 8; e < GH; e += 8)  // horizontal edges
        for (int c = 0; c < GW; ++c) {
            const int ta = ((e - 1) / 16) * nx + c / 16, tb = (e / 16) * nx + c / 16;
            if (both(ta, tb)) DeblockEdge(&m_y[size_t(e - 1) * GW + c], &m_y[size_t(e) * GW + c], GW, q_of(ta, tb));
        }
    for (float* C : {m_cb.data(), m_cr.data()}) {
        for (int e = 8; e < CW; e += 8)
            for (int r = 0; r < CH; ++r) {
                const int ta = (r / 8) * nx + e / 8 - 1, tb = (r / 8) * nx + e / 8;
                if (both(ta, tb)) DeblockEdge(C + size_t(r) * CW + e - 1, C + size_t(r) * CW + e, 1, q_of(ta, tb));
            }
        for (int e = 8; e < CH; e += 8)
            for (int c = 0; c < CW; ++c) {
                const int ta = (e / 8 - 1) * nx + c / 8, tb = (e / 8) * nx + c / 8;
                if (both(ta, tb)) DeblockEdge(C + size_t(e - 1) * CW + c, C + size_t(e) * CW + c, CW, q_of(ta, tb));
            }
    }

    // Bilinear 4:2:0 chroma (sample j sits between luma 2j and 2j+1) and the float colour conversion.
    rgba.resize(size_t(w) * h);
    for (uint32_t dy = 0; dy < h; ++dy) {
        const int gy = int(dy) - gy0;
        const float cy = std::clamp(gy * 0.5f - 0.25f, 0.f, float(CH - 1));
        const int y0 = int(cy), y1 = std::min(y0 + 1, CH - 1);
        const float fy = cy - float(y0);
        for (uint32_t dx = 0; dx < w; ++dx) {
            const int gx = int(dx) - gx0;
            const float cx = std::clamp(gx * 0.5f - 0.25f, 0.f, float(CW - 1));
            const int x0 = int(cx), x1 = std::min(x0 + 1, CW - 1);
            const float fx = cx - float(x0);
            auto lerp = [&](const std::vector<float>& P) {
                const float a = P[size_t(y0) * CW + x0] + (P[size_t(y0) * CW + x1] - P[size_t(y0) * CW + x0]) * fx;
                const float b = P[size_t(y1) * CW + x0] + (P[size_t(y1) * CW + x1] - P[size_t(y1) * CW + x0]) * fx;
                return a + (b - a) * fy;
            };
            const float Y = m_y[size_t(gy) * GW + gx], cb = lerp(m_cb), cr = lerp(m_cr);
            rgba[size_t(dy) * w + dx] = 0xFF000000u | uint32_t(ToByte(Y + kB * cb)) << 16 |
                                        uint32_t(ToByte(Y + kGb * cb + kGr * cr)) << 8 | ToByte(Y + kR * cr);
        }
    }
    return true;
}

void MovieEnhancer::Upscale(const std::vector<uint32_t>& src, int w, int h, int f, std::vector<uint32_t>& dst) {
    if (f <= 1 || w <= 0 || h <= 0) { dst = src; return; }
    struct Tap { int i; float k[4]; };  // first source sample (from -2), Catmull-Rom weights
    auto tap = [f](int o) {
        const float s = (float(o) + 0.5f) / float(f) - 0.5f, b = std::floor(s), u = s - b;
        return Tap{int(b) - 1, {u * ((2 - u) * u - 1) / 2, (u * u * (3 * u - 5) + 2) / 2, u * ((4 - 3 * u) * u + 1) / 2, u * u * (u - 1) / 2}};
    };
    const int W = w * f, H = h * f, n = W * 4;
    std::vector<Tap> tx;
    for (int o = 0; o < W; ++o) tx.push_back(tap(o));
    // One thread, a few rows at a time: only the last four widened source rows are kept, so all of it stays in cache.
    std::vector<float> in(size_t(w + 4) * 4), ring(size_t(n) * 4);
    dst.resize(size_t(W) * H);
    int widened = 0;  // source rows done
    for (int o = 0; o < H; ++o) {
        const Tap t = tap(o);
        for (; widened <= std::min(t.i + 3, h - 1); ++widened) {
            for (int x = -2; x < w + 2; ++x) {  // edge samples repeat
                const uint32_t c = src[size_t(widened) * w + std::clamp(x, 0, w - 1)];
                for (int ch = 0; ch < 4; ++ch) in[size_t(x + 2) * 4 + ch] = float(c >> (8 * ch) & 0xFF);
            }
            float* d = &ring[size_t(widened & 3) * n];
            for (int X = 0; X < W; ++X) WidenPixel(&in[size_t(tx[X].i + 2) * 4], tx[X].k, d + X * 4);
        }
        const float* r[4];
        for (int j = 0; j < 4; ++j) r[j] = &ring[size_t(std::clamp(t.i + j, 0, h - 1) & 3) * n];
        BlendRows(r, t.k, n, reinterpret_cast<uint8_t*>(&dst[size_t(o) * W]));
    }
}

} // namespace personarm
