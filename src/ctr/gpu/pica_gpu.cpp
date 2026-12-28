// The PICA200's pixel stage on the host GPU (pica_gpu.h, docs/CTR_GPU.md "Drawing on the host GPU").
//
// The shader does what Pica::Rasterize does per pixel, in the same integer steps where the software has them
// (texture filtering in 1/256ths, the combiners on 0..255), so the two backends draw the same pictures up to
// rounding: the GPU rasterizes and interpolates in its own precision, blends in floats and keeps every color buffer
// in 8 bits per channel. The combiners, fog and fragment lighting follow the software path (and so Zakuro's
// zakuro-gpu, MIT, THIRD_PARTY_NOTICES.md); shadow and cube textures follow Azahar (GPLv3 or later, the same file).
//
// Coordinates: a surface's row r is the buffer's row r in memory (TiledOffset's y), which is the window's row
// height - 1 - y; so uploads, readbacks and display transfers copy rows straight.

#include "ctr/gpu/pica_gpu.h"
#include "ctr/gpu/texture_pack.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "rendering/gpu_device.h"

#if defined(PRM_GPU_SPIRV)
#include "pica_spirv.h"
#endif

namespace personarm::ctr::gpu {
namespace {

const char* kShaderVs = R"(
struct VIn { float4 pos : TEXCOORD0; float4 col : TEXCOORD1; float4 uv01 : TEXCOORD2; float4 uv2 : TEXCOORD3; float4 quat : TEXCOORD4;
             float4 view : TEXCOORD5; };
struct VOut { float4 pos : SV_Position; float4 col : TEXCOORD0; float4 uv01 : TEXCOORD1; float3 uv2 : TEXCOORD2; float4 quat : TEXCOORD3;
              float3 view : TEXCOORD4; noperspective float2 zi : TEXCOORD5; };
VOut main(VIn i) {
    VOut o;
    o.pos = i.pos; o.col = i.col; o.uv01 = i.uv01; o.uv2 = i.uv2.xyz; o.quat = i.quat; o.view = i.view.xyz; o.zi = float2(i.view.w, i.uv2.w);
    return o;
}
)";

// Pica::Rasterize per pixel. zi: z/w and 1/w, interpolated linearly on the window as the software does.
const char* kShaderPs = R"(
struct VOut { float4 pos : SV_Position; float4 col : TEXCOORD0; float4 uv01 : TEXCOORD1; float3 uv2 : TEXCOORD2; float4 quat : TEXCOORD3;
              float3 view : TEXCOORD4; noperspective float2 zi : TEXCOORD5; };
struct POut { float4 color : SV_Target; float depth : SV_Depth; };
cbuffer State : register(b0, space3) {
    uint4 tev[6]; uint4 konst[2]; uint4 misc; uint4 texp[3]; uint4 texl[3]; float4 depth; uint4 extra;
    float4 fog[64]; uint4 lcfg; uint4 lookup[8]; float4 lscale[2]; float4 ambient; float4 light[64];
};
Texture2D<float4> tex0 : register(t0, space2);
Texture2D<float4> tex1 : register(t1, space2);
Texture2D<float4> tex2 : register(t2, space2);
Texture2D<float4> lut : register(t3, space2);
SamplerState smp0 : register(s0, space2);
SamplerState smp1 : register(s1, space2);
SamplerState smp2 : register(s2, space2);
SamplerState smp3 : register(s3, space2);

int4 Unpack(uint v) { return int4(v & 255u, (v >> 8) & 255u, (v >> 16) & 255u, v >> 24); }
bool Compare(uint f, float a, float b) {
    f &= 7u;
    return f == 1u || (f == 2u && a == b) || (f == 3u && a != b) || (f == 4u && a < b) || (f == 5u && a <= b) || (f == 6u && a > b) ||
           (f == 7u && a >= b);
}
// a movie picture (PicaGpu::movie_filter), pw x ph texels from the texture's first in memory (p.z, p.w bits 16-30;
// upright, its bottom-left corner):
// Catmull-Rom over 4x4 texels (p.z bit 31) or bilinear, in floats, never reading past the picture's edge
float4 CatmullRom(float f) {
    float f2 = f * f, f3 = f2 * f;
    return float4(-f3 + 2 * f2 - f, 3 * f3 - 5 * f2 + 2, -3 * f3 + 4 * f2 + f, f3 - f2) * 0.5;
}
int4 Movie(Texture2D<float4> t, uint4 p, float2 st) {
    int w = int(p.z & 0xFFFFu), h = int(p.w & 0xFFFFu), pw = int((p.z >> 16) & 0x7FFFu), ph = int((p.w >> 16) & 0x7FFFu);
    float u = st.x * w - 0.5, v = st.y * h - 0.5;
    int x0 = int(floor(u)), y0 = int(floor(v));
    float fx = u - x0, fy = v - y0;
    bool cubic = (p.z >> 31) != 0u;
    float4 wx = cubic ? CatmullRom(fx) : float4(0, 1 - fx, fx, 0), wy = cubic ? CatmullRom(fy) : float4(0, 1 - fy, fy, 0);
    float4 c = float4(0, 0, 0, 0);
    [unroll] for (int j = 0; j < 4; ++j) {
        int y = clamp(y0 - 1 + j, h - ph, h - 1);
        float4 row = float4(0, 0, 0, 0);
        [unroll] for (int i = 0; i < 4; ++i) row += t.Load(int3(clamp(x0 - 1 + i, 0, pw - 1), y, 0)) * wx[i];
        c += row * wy[j];
    }
    return int4(saturate(c) * 255.0 + 0.5);
}
// a coordinate through its wrap mode; -1 off a texture clamped to the border
int Wrap(int i, int size, uint mode) {
    mode &= 3u;
    if (mode == 1u && (i < 0 || i >= size)) return -1;
    if (mode == 2u) return ((i % size) + size) % size;
    if (mode == 3u) { int m = ((i % (2 * size)) + 2 * size) % (2 * size); return m < size ? m : 2 * size - 1 - m; }
    return clamp(i, 0, size - 1);
}
int4 Texel(Texture2D<float4> t, int x, int y, uint border, int m) {
    if (x < 0 || y < 0) return Unpack(border);
    return int4(t.Load(int3(x, y, m)) * 255.0 + 0.5);
}
// a shadow texel (Pica's ShadowTest): its density where nothing nearer than z was drawn, 0 in the shadow; lit off the texture
int ShadowTexel(Texture2D<float4> t, int x, int y, int z) {
    if (x < 0 || y < 0) return 255;
    int4 c = int4(t.Load(int3(x, y, 0)) * 255.0 + 0.5);
    return (c.a << 16 | c.b << 8 | c.g) >= z ? c.r : 0;
}
// one mip level m, nearest or bilinear (level 0 the w x h texture; face >= 0 that face of the six stacked from +x down)
int4 SampleLevel(Texture2D<float4> t, uint4 p, float2 st, int face, int m, bool filtered) {
    int w = max(int(p.z) >> m, 1), h = max(int(p.w) >> m, 1);
    if (face >= 0) h /= 6;
    int row = face >= 0 ? face * h : 0;
    uint ws = (p.x >> 12) & 7u, wt = (p.x >> 8) & 7u;
    float u = st.x * w, v = st.y * h;
    if (!filtered) {
        int ny = Wrap(int(floor(v)), h, wt);
        return Texel(t, Wrap(int(floor(u)), w, ws), ny < 0 ? -1 : ny + row, p.y, m);
    }
    float fu = u - 0.5, fv = v - 0.5;
    int x0 = int(floor(fu)), y0 = int(floor(fv));
    int ax = int((fu - x0) * 256), ay = int((fv - y0) * 256);
    int xa = Wrap(x0, w, ws), xb = Wrap(x0 + 1, w, ws), ya = Wrap(y0, h, wt), yb = Wrap(y0 + 1, h, wt);
    if (ya >= 0) ya += row;
    if (yb >= 0) yb += row;
    int4 top = Texel(t, xa, ya, p.y, m) * (256 - ax) + Texel(t, xb, ya, p.y, m) * ax;
    int4 bottom = Texel(t, xa, yb, p.y, m) * (256 - ax) + Texel(t, xb, yb, p.y, m) * ax;
    return (top * (256 - ay) + bottom * ay + 32768) >> 16;
}
// face >= 0: of that cube face (six stacked from +x down); z >= 0: a shadow texture's texels tested against z.
// l: texl (LOD register, levels, log2 of console pixels to ours, an HD pack's own mips); lod_on: 2D, as the software
int4 Sample(Texture2D<float4> t, uint4 p, uint4 l, float2 st, int face, int z, bool lod_on) {
    if ((p.z >> 16) != 0u) return Movie(t, p, st);
    int w = int(p.z), h = int(p.w);
    if (w == 0) return int4(0, 0, 0, 0);
    // the footprint, before any branch on the pixel (derivatives)
    float2 dx = ddx(st * float2(w, h)), dy = ddy(st * float2(w, h));
    float rho2 = max(dot(dx, dx), dot(dy, dy));
    if (z >= 0) {  // shadow textures: always filtered, as the software
        if (face >= 0) h /= 6;
        int row = face >= 0 ? face * h : 0;
        uint zs = (p.x >> 12) & 7u, zt = (p.x >> 8) & 7u;
        float zu = st.x * w - 0.5, zv = st.y * h - 0.5;
        int zx = int(floor(zu)), zy = int(floor(zv));
        int zax = int((zu - zx) * 256), zay = int((zv - zy) * 256);
        int xa = Wrap(zx, w, zs), xb = Wrap(zx + 1, w, zs), ya = Wrap(zy, h, zt), yb = Wrap(zy + 1, h, zt);
        int sa = ya < 0 ? -1 : ya + row, sb = yb < 0 ? -1 : yb + row;
        int top = ShadowTexel(t, xa, sa, z) * (256 - zax) + ShadowTexel(t, xb, sa, z) * zax;
        int bottom = ShadowTexel(t, xa, sb, z) * (256 - zax) + ShadowTexel(t, xb, sb, z) * zax;
        return int4(1, 1, 1, 1) * ((top * (256 - zay) + bottom * zay + 32768) >> 16);
    }
    bool mag = ((p.x >> 1) & 1u) != 0u;
    if (l.w != 0u) {
        // an HD pack's replacement has mipmaps (made on the GPU): the level the pixel's footprint asks for, so a big
        // picture drawn small does not shimmer, with the game's mag filter
        uint tw, th, levels;
        t.GetDimensions(0, tw, th, levels);
        int m = int(clamp(floor(0.5 * log2(max(rho2, 1.0))), 0.0, float(levels - 1u)));
        return SampleLevel(t, p, st, face, m, mag);
    }
    // the game's own levels (Pica::Sample): log2 of the footprint in console pixels plus the bias; above 0 minified
    uint levels = l.y, r = l.x;
    if (!lod_on || (levels < 2u && mag == (((p.x >> 2) & 1u) != 0u))) return SampleLevel(t, p, st, face, 0, mag);
    float lod = 0.5 * log2(max(rho2, 1e-12)) + asfloat(l.z) + float(int(r << 19) >> 19) / 256.0;
    bool filtered = lod > 0 ? ((p.x >> 2) & 1u) != 0u : mag;
    float hi = min(float((r >> 16) & 15u), float(levels) - 1), lv = clamp(lod, min(float((r >> 24) & 15u), hi), hi);
    if (((p.x >> 24) & 1u) == 0u) return SampleLevel(t, p, st, face, int(lv + 0.5), filtered);
    int k = int(lv), a = int((lv - k) * 256);
    int4 c0 = SampleLevel(t, p, st, face, k, filtered);
    if (a == 0) return c0;
    return (c0 * (256 - a) + SampleLevel(t, p, st, face, k + 1, filtered) * a + 128) >> 8;
}

float3 Rotate(float4 q, float3 v) { float3 inner = cross(q.xyz, v); return v + 2 * cross(q.xyz, inner + v * q.w); }
float Lut(uint table, uint entry, float delta) { float2 e = lut.Load(int3(entry, table, 0)).xy; return e.x + e.y * delta; }
float Scale(uint k) { return lscale[k >> 2][k & 3u]; }
// a lookup table's value for an input (lighting.cpp, Lighting::Shade's value)
float Value(uint k, uint table, bool two, float3 normal, float3 hu, float3 nv, float3 lv, float3 spot, float3 tangent) {
    uint input = lookup[k].y;
    float r = 0;
    if (input == 0u) r = dot(normal, hu);
    else if (input == 1u) r = dot(nv, hu);
    else if (input == 2u) r = dot(normal, nv);
    else if (input == 3u) r = dot(lv, normal);
    else if (input == 4u) r = dot(lv, spot);
    else if (input == 5u && lcfg.x == 8u) { float along = dot(normal, hu); r = dot(hu - normal * along, tangent); }
    uint entry;
    float delta;
    if (lookup[k].z != 0u) {
        r = two ? abs(r) : max(r, 0.0);
        float e = floor(clamp(r * 256, 0.0, 255.0));
        entry = uint(e);
        delta = r * 256 - e;
    } else {
        float e = floor(clamp(r * 128, -128.0, 127.0));
        entry = uint(int(e)) & 255u;
        delta = r * 128 - e;
    }
    return Scale(k) * Lut(table, entry, delta);
}
void Shade(float4 quat, float3 view, int4 t0, int4 t1, int4 t2, out float4 primary, out float4 secondary) {
    uint config = lcfg.x, bump = lcfg.z & 3u, bunit = (lcfg.z >> 4) & 3u, sb = lcfg.w, sunit = (sb >> 8) & 3u;
    bool shadow = (sb & 1u) != 0u;
    float len = length(quat);
    float4 q = len > 0 ? quat / len : float4(0, 0, 0, 1);
    int4 tb = bunit == 0u ? t0 : bunit == 1u ? t1 : t2, ts = sunit == 0u ? t0 : sunit == 1u ? t1 : t2;
    float4 sh = float4(1, 1, 1, 1);
    if (shadow) { sh = float4(ts) / 255; if (sb & 2u) sh = 1 - sh; }
    float3 sn = float3(0, 0, 1), st = float3(1, 0, 0);
    if (bump == 1u) {
        sn = float3(tb.rgb) / 255 * 2 - 1;
        if ((lcfg.z >> 8) & 1u) sn.z = sqrt(max(0.0, 1 - dot(sn.xy, sn.xy)));
    } else if (bump == 2u) {
        st = float3(tb.rgb) / 255 * 2 - 1;
    }
    float3 normal = Rotate(q, sn), tangent = config == 8u ? Rotate(q, st) : st;
    float3 nv = dot(view, view) > 0 ? normalize(view) : float3(0, 0, 0);
    float4 dsum = float4(0, 0, 0, 1), ssum = float4(0, 0, 0, 1);
    [loop] for (uint slot = 0; slot < min(lcfg.y, 8u); ++slot) {
        float4 S0 = light[slot * 8], S1 = light[slot * 8 + 1], D = light[slot * 8 + 2], A = light[slot * 8 + 3];
        float4 P = light[slot * 8 + 4], Dir = light[slot * 8 + 5], Sp = light[slot * 8 + 6], M = light[slot * 8 + 7];
        uint fl = asuint(M.z), num = asuint(M.w);
        bool directional = fl & 1u, two = (fl & 2u) != 0u, distance = (fl & 16u) != 0u;
        float3 to = P.xyz + view;
        float far = directional && !distance ? 0.0 : length(to);
        float3 lv = directional ? Dir.xyz : to / far;
        float3 hv = float3(0, 0, 0), hu = float3(0, 0, 0);
        if (fl & 128u) { hv = nv + lv; hu = normalize(hv); }
        float dist = 1;
        if (distance) {
            float place = saturate(M.y * far + M.x), e = floor(min(place * 256, 255.0));
            dist = Lut(16u + num, uint(e), place * 256 - e);
        }
        float spot = (fl & 32u) ? Value(6u, 8u + num, two, normal, hu, nv, lv, Sp.xyz, tangent) : 1.0;
        float d0 = lookup[0].x ? Value(0u, 0u, two, normal, hu, nv, lv, Sp.xyz, tangent) : 1.0;
        float d1 = lookup[1].x ? Value(1u, 1u, two, normal, hu, nv, lv, Sp.xyz, tangent) : 1.0;
        float red = lookup[3].x ? Value(3u, 6u, two, normal, hu, nv, lv, Sp.xyz, tangent) : 1.0;
        float3 refl = float3(red, lookup[4].x ? Value(4u, 5u, two, normal, hu, nv, lv, Sp.xyz, tangent) : red,
                             lookup[5].x ? Value(5u, 4u, two, normal, hu, nv, lv, Sp.xyz, tangent) : red);
        float3 spec0 = S0.rgb * d0, spec1 = d1 * refl * S1.rgb;
        if (slot == lcfg.y - 1u && lookup[2].x) {
            float f = Value(2u, 3u, two, normal, hu, nv, lv, Sp.xyz, tangent);
            if (lookup[7].x) dsum.a = f;
            if (lookup[7].y) ssum.a = f;
        }
        float facing = dot(lv, normal);
        facing = two ? abs(facing) : max(facing, 0.0);
        float highlights = lookup[7].z && facing == 0 ? 0.0 : 1.0;
        if (fl & 12u) {
            float hl = dot(hv, hv), factor = hl == 0 ? 0.0 : min(facing / hl, 1.0);
            if (fl & 4u) spec0 *= factor;
            if (fl & 8u) spec1 *= factor;
        }
        bool shadowed = shadow && (fl & 64u);
        float3 sp = shadowed && (sb & 4u) ? sh.rgb : float3(1, 1, 1), ss = shadowed && (sb & 8u) ? sh.rgb : float3(1, 1, 1);
        dsum.rgb += (D.rgb * facing + A.rgb) * dist * spot * sp;
        ssum.rgb += (spec0 + spec1) * highlights * dist * spot * ss;
    }
    if (shadow && (sb & 16u)) {
        if (lookup[7].x) dsum.a *= sh.a;
        if (lookup[7].y) ssum.a *= sh.a;
    }
    dsum.rgb += ambient.rgb;
    primary = saturate(dsum);
    secondary = saturate(ssum);
}

int3 Combine(uint op, int3 x, int3 y, int3 z) {
    if (op == 1u) return x * y / 255;
    if (op == 2u) return min(x + y, 255);
    if (op == 3u) return clamp(x + y - 128, 0, 255);
    if (op == 4u) return (x * z + y * (255 - z)) / 255;
    if (op == 5u) return max(x - y, 0);
    if (op == 8u) return min(x * y / 255 + z, 255);
    if (op == 9u) return min(x + y, 255) * z / 255;
    return x;
}

POut main(VOut i) {
    POut o;
    // depth: the software's, quantised to the buffer's bits so equal values compare equal
    float z = i.zi.x * depth.x + depth.y;
    if (depth.z != 0) z /= i.zi.y;
    z = saturate(z);
    o.depth = depth.w != 0 ? floor(z * depth.w) / depth.w : 0;

    int4 primary = int4(saturate(i.col) * 255 + 0.5);
    uint cfg = misc.w;
    int4 t0 = int4(0, 0, 0, 0), t1 = t0, t2 = t0;
    if (cfg & 1u) {  // unit 0's types as Pica::Rasterize; extra.y: GPUREG_TEXUNIT0_SHADOW
        float2 st = i.uv01.xy;
        float q = i.uv2.z, zref = abs(q);
        uint type = (texp[0].x >> 28) & 7u;
        int face = -1, z = -1;
        if (type == 3u || (type == 2u && (extra.y & 1u) == 0u)) st /= q;  // projected; a shadow texture unless orthographic
        if (type == 1u || type == 4u) {  // the cube face as CubeFace
            float3 c = float3(st, q), a = abs(c);
            float2 uv;
            if (a.x > a.y && a.x > a.z) { face = c.x > 0 ? 0 : 1; zref = a.x; uv = float2(c.x > 0 ? -c.z : c.z, -c.y); }
            else if (a.y > a.z) { face = c.y > 0 ? 2 : 3; zref = a.y; uv = float2(c.x, c.y > 0 ? c.z : -c.z); }
            else { face = c.z > 0 ? 4 : 5; zref = a.z; uv = float2(c.z > 0 ? c.x : -c.x, -c.y); }
            if (zref == 0) zref = 1;
            st = uv / zref * 0.5 + 0.5;
        }
        if (type == 2u || type == 4u) z = max(0, int(min(zref, 1.0) * 16777215.0) - int((extra.y >> 1) & 0x7FFFFFu) * 2);
        if (type != 5u) t0 = Sample(tex0, texp[0], texl[0], st, face, z, type == 0u);
    }
    if (cfg & 2u) t1 = Sample(tex1, texp[1], texl[1], i.uv01.zw, -1, -1, true);
    if (cfg & 4u) t2 = Sample(tex2, texp[2], texl[2], (cfg >> 13) & 1u ? i.uv01.zw : i.uv2.xy, -1, -1, true);

    int4 frag0 = primary, frag1 = int4(0, 0, 0, 255);
    if (extra.z != 0u) {
        float4 p, s;
        Shade(i.quat, i.view, t0, t1, t2, p, s);
        frag0 = int4(p * 255);
        frag1 = int4(s * 255);
    }
    int4 prev = primary, buffer = int4(0, 0, 0, 0), next = Unpack(misc.y);
    uint update = misc.x;
    [unroll] for (uint n = 0; n < 6; ++n) {
        uint4 st = tev[n];
        int4 k = Unpack(konst[n >> 2][n & 3u]);
        int3 rgb[3];
        int al[3];
        [unroll] for (uint j = 0; j < 3; ++j) {
            // selects, not an array indexed at run time: that spills to memory and was six times slower
            uint ci = (st.x >> (4 * j)) & 15u, ai = (st.x >> (16 + 4 * j)) & 15u;
            int4 c = ci == 0u ? primary : ci == 1u ? frag0 : ci == 2u ? frag1 : ci == 3u ? t0 : ci == 4u ? t1 : ci == 5u ? t2 :
                     ci == 13u ? buffer : ci == 14u ? k : ci == 15u ? prev : int4(0, 0, 0, 0);
            int4 a = ai == 0u ? primary : ai == 1u ? frag0 : ai == 2u ? frag1 : ai == 3u ? t0 : ai == 4u ? t1 : ai == 5u ? t2 :
                     ai == 13u ? buffer : ai == 14u ? k : ai == 15u ? prev : int4(0, 0, 0, 0);
            uint op = (st.y >> (4 * j)) & 15u, sel = op >> 1;
            int3 ch = sel == 0u ? c.rgb : sel == 1u ? c.aaa : sel == 2u ? c.rrr : sel == 4u ? c.ggg : sel == 6u ? c.bbb : int3(0, 0, 0);
            rgb[j] = (op & 1u) ? 255 - ch : ch;
            uint ao = (st.y >> (12 + 4 * j)) & 7u, as = ao >> 1;
            int av = as == 0u ? a.a : as == 1u ? a.r : as == 2u ? a.g : a.b;
            al[j] = (ao & 1u) ? 255 - av : av;
        }
        uint cop = st.z & 15u, aop = (st.z >> 16) & 15u;
        int4 r;
        if (cop == 6u || cop == 7u) {  // dot3
            int3 d3 = ((rgb[0] * 2 - 255) * (rgb[1] * 2 - 255) + 128) / 256;
            r.rgb = clamp(d3.x + d3.y + d3.z, 0, 255);
        } else {
            r.rgb = Combine(cop, rgb[0], rgb[1], rgb[2]);
        }
        r.a = cop == 7u ? r.r : Combine(aop, int3(al[0], 0, 0), int3(al[1], 0, 0), int3(al[2], 0, 0)).x;
        r.rgb = min(r.rgb * (1 << min(st.w & 3u, 2u)), 255);
        r.a = min(r.a * (1 << min((st.w >> 16) & 3u, 2u)), 255);
        prev = r;
        buffer = next;
        if (n < 4u) {
            if ((update >> (8 + n)) & 1u) next.rgb = r.rgb;
            if ((update >> (12 + n)) & 1u) next.a = r.a;
        }
    }
    uint at = misc.z;
    if ((at & 1u) && !Compare(at >> 4, float(prev.a), float((at >> 8) & 255u))) discard;
    if ((misc.x & 7u) == 5u) {  // fog by depth through the table
        float index = ((misc.x >> 16) & 1u ? 1 - z : z) * 128, e = clamp(floor(index), 0.0, 127.0);
        uint ei = uint(e);
        float4 row = fog[ei >> 1];
        float2 fe = (ei & 1u) ? row.zw : row.xy;
        float f = saturate(fe.x + fe.y * (index - e));
        int4 fc = Unpack(extra.x);
        prev.rgb = int3(f * float3(prev.rgb) + (1 - f) * float3(fc.rgb));
    }
    o.color = float4(prev) / 255.0;
    if (extra.w == 4u) o.color = float4(prev.rgb >> int3(3, 2, 3), 0) / float4(31, 63, 31, 1);         // RGB565
    else if (extra.w == 3u) o.color = float4(prev >> int4(3, 3, 3, 7)) / float4(31, 31, 31, 1);     // RGB5A1
    else if (extra.w == 5u) o.color = float4(prev >> 4) / 15.0;                                     // RGBA4
    return o;
}
)";

// A whole-target triangle for the copies below.
const char* kShaderBlitVs = R"(
float4 main(uint id : SV_VertexID) : SV_Position { float2 p = float2((id << 1) & 2u, id & 2u); return float4(p * 2 - 1, 0, 1); }
)";

// Copies between surfaces: each target pixel reads source texels ax * x + ay * y + org (pixel centres), n.x by n.y
// of them averaged (a display transfer's downscale, a readback to 1x), clamped to the source.
const char* kShaderBlitPs = R"(
cbuffer Blit : register(b0, space3) { float4 ax; float4 ay; float4 org; uint4 n; };
Texture2D<float4> src : register(t0, space2);
SamplerState smp : register(s0, space2);
float4 main(float4 pos : SV_Position) : SV_Target {
    float2 c = ax.xy * pos.x + ay.xy * pos.y + org.xy;
    uint w, h;
    src.GetDimensions(w, h);
    float4 sum = float4(0, 0, 0, 0);
    for (uint j = 0; j < n.y; ++j)
        for (uint i = 0; i < n.x; ++i) sum += src.Load(int3(clamp(int2(floor(c + float2(i, j))), int2(0, 0), int2(w - 1, h - 1)), 0));
    return sum / float(n.x * n.y);
}
)";

// The same into a depth buffer, from depth values in a float texture (a depth buffer's upload from memory).
const char* kShaderBlitDepthPs = R"(
cbuffer Blit : register(b0, space3) { float4 ax; float4 ay; float4 org; uint4 n; };
Texture2D<float4> src : register(t0, space2);
SamplerState smp : register(s0, space2);
float main(float4 pos : SV_Position) : SV_Depth {
    float2 c = ax.xy * pos.x + ay.xy * pos.y + org.xy;
    uint w, h;
    src.GetDimensions(w, h);
    return src.Load(int3(clamp(int2(floor(c)), int2(0, 0), int2(w - 1, h - 1)), 0)).x;
}
)";

#if defined(PRM_GPU_SPIRV)
#define PRM_SPIRV(name) name##_spv, sizeof name##_spv
#else
#define PRM_SPIRV(name) nullptr, 0
#endif

enum : uint32_t {
    kTexConfig = 0x080, kTevBuffer = 0x0E0, kFogColor = 0x0E1, kTevBufferColor = 0x0FD, kColorOp = 0x100, kBlend = 0x101,
    kBlendColor = 0x103, kAlphaTest = 0x104, kDepthColorMask = 0x107, kColorWrite = 0x113, kDepthWrite = 0x115,
    kDepthFormat = 0x116, kColorFormat = 0x117, kDepthAddr = 0x11C, kColorAddr = 0x11D, kFbSize = 0x11E,
    kScissor = 0x065, kDepthScale = 0x04D, kDepthOffset = 0x04E, kDepthMap = 0x06D,
};
const uint32_t kTevStage[6] = {0xC0, 0xC8, 0xD0, 0xD8, 0xF0, 0xF8};
const uint32_t kTexRegs[3][5] = {{0x81, 0x82, 0x83, 0x85, 0x8E}, {0x91, 0x92, 0x93, 0x95, 0x96}, {0x99, 0x9A, 0x9B, 0x9D, 0x9E}};

uint32_t Align(uint32_t v, uint32_t a) { return (v + a - 1) / a * a; }
uint32_t DepthBytes(uint32_t f) { return f == 0 ? 2 : f == 3 ? 4 : 3; }

// The PICA's min and max compare both sides times their factors; a host GPU's ignore the factors. With a side times
// zero they are sums: min is 0, max the other side.
// shortcut: min and max with factors other than zero and one ignore them; scale in the shader when a game uses those
uint32_t HostBlend(uint32_t blend) {
    for (int s : {0, 8}) {  // color, alpha
        const uint32_t eq = blend >> s & 7, factors = 0xFFu << (16 + s), f = (blend & factors) >> (16 + s);
        if ((eq != 3 && eq != 4) || (f & 0xF && f >> 4)) continue;
        blend &= ~(7u << s);
        if (eq == 3) blend &= ~factors;
    }
    return blend;
}

SDL_GPUBlendFactor Factor(uint32_t f) {
    static const SDL_GPUBlendFactor k[16] = {
        SDL_GPU_BLENDFACTOR_ZERO, SDL_GPU_BLENDFACTOR_ONE, SDL_GPU_BLENDFACTOR_SRC_COLOR, SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_COLOR,
        SDL_GPU_BLENDFACTOR_DST_COLOR, SDL_GPU_BLENDFACTOR_ONE_MINUS_DST_COLOR, SDL_GPU_BLENDFACTOR_SRC_ALPHA,
        SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA, SDL_GPU_BLENDFACTOR_DST_ALPHA, SDL_GPU_BLENDFACTOR_ONE_MINUS_DST_ALPHA,
        SDL_GPU_BLENDFACTOR_CONSTANT_COLOR, SDL_GPU_BLENDFACTOR_ONE_MINUS_CONSTANT_COLOR,
        // constant alpha: the blend constant is set to the alpha in all four (shortcut: wrong if a draw also reads the constant color)
        SDL_GPU_BLENDFACTOR_CONSTANT_COLOR, SDL_GPU_BLENDFACTOR_ONE_MINUS_CONSTANT_COLOR, SDL_GPU_BLENDFACTOR_SRC_ALPHA_SATURATE,
        SDL_GPU_BLENDFACTOR_SRC_ALPHA_SATURATE};
    return k[f & 15];
}
SDL_GPUBlendOp Equation(uint32_t e) {
    switch (e & 7) {
    case 1: return SDL_GPU_BLENDOP_SUBTRACT;
    case 2: return SDL_GPU_BLENDOP_REVERSE_SUBTRACT;
    case 3: return SDL_GPU_BLENDOP_MIN;
    case 4: return SDL_GPU_BLENDOP_MAX;
    default: return SDL_GPU_BLENDOP_ADD;
    }
}
SDL_GPUCompareOp DepthFunc(uint32_t f) {
    static const SDL_GPUCompareOp k[8] = {SDL_GPU_COMPAREOP_NEVER, SDL_GPU_COMPAREOP_ALWAYS, SDL_GPU_COMPAREOP_EQUAL, SDL_GPU_COMPAREOP_NOT_EQUAL,
                                          SDL_GPU_COMPAREOP_LESS, SDL_GPU_COMPAREOP_LESS_OR_EQUAL, SDL_GPU_COMPAREOP_GREATER,
                                          SDL_GPU_COMPAREOP_GREATER_OR_EQUAL};
    return k[f & 7];
}
} // namespace

// -- state ---------------------------------------------------------------------------------------------------------

uint64_t HashBytes(const void* p, size_t n) {
    uint64_t h = 1469598103934665603ull;
    const auto* b = static_cast<const uint8_t*>(p);
    for (size_t i = 0; i < n; ++i) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}

bool CombinersReadLighting(const uint32_t* regs) {
    // as Pica::Rasterize's uses_fragment: a stage that hands the previous one on untouched reads nothing, nor does an
    // input its operation ignores
    auto inputs = [](uint32_t op) { return op == 0 ? 1u : op == 4 || op == 8 || op == 9 ? 3u : 2u; };
    for (int i = 0; i < 6; ++i) {
        const uint32_t* r = regs + kTevStage[i];
        const bool passthrough = (r[0] & 0xF) == 0xF && (r[0] >> 16 & 0xF) == 0xF && (r[1] & 0xF00F) == 0 && (r[2] & 0xF000F) == 0 &&
                                 (r[4] & 0x30003) == 0 && !(i < 4 && (regs[kTevBuffer] >> (8 + i) & 0x11));
        if (passthrough) continue;
        for (uint32_t k = 0; k < 3; ++k) {
            const uint32_t rgb = k < inputs(r[2] & 0xF) ? r[0] >> (4 * k) & 0xF : 0xF, alpha = k < inputs(r[2] >> 16 & 0xF) ? r[0] >> (16 + 4 * k) & 0xF : 0xF;
            if (rgb == 1 || rgb == 2 || alpha == 1 || alpha == 2) return true;
        }
    }
    return false;
}

void ReadFragState(const uint32_t* regs, const float fog[128][2], const BoundTexture tex[3], const Lighting* lit, FragState* s, uint32_t scale) {
    *s = FragState();
    for (int i = 0; i < 6; ++i) {
        const uint32_t* r = regs + kTevStage[i];
        s->tev[i][0] = r[0], s->tev[i][1] = r[1], s->tev[i][2] = r[2], s->tev[i][3] = r[4];
        s->konst[i] = r[3];
    }
    s->misc[0] = regs[kTevBuffer], s->misc[1] = regs[kTevBufferColor], s->misc[2] = regs[kAlphaTest], s->misc[3] = regs[kTexConfig];
    for (int u = 0; u < 3; ++u) {
        if (!(regs[kTexConfig] >> u & 1) || (!tex[u].texels && !tex[u].gpu)) continue;
        s->tex[u][0] = tex[u].params, s->tex[u][1] = tex[u].border, s->tex[u][2] = uint32_t(tex[u].w), s->tex[u][3] = uint32_t(tex[u].h);
        // a texture the GPU drew is sized at the internal resolution already, the game's at the console's
        const float lod_offset = tex[u].gpu ? 0.0f : std::log2(float(scale));
        s->texl[u][0] = tex[u].lod, s->texl[u][1] = uint32_t(tex[u].levels), s->texl[u][3] = (tex[u].id & BoundTexture::kReplaced) ? 1 : 0;
        std::memcpy(&s->texl[u][2], &lod_offset, 4);
    }
    const uint32_t dcm = regs[kDepthColorMask];
    const bool depth = (dcm & 1) || ((dcm >> 12 & 1) && (regs[kDepthWrite] & 3));
    const uint32_t df = regs[kDepthFormat] & 3;
    s->depth[0] = F24(regs[kDepthScale]), s->depth[1] = F24(regs[kDepthOffset]), s->depth[2] = (regs[kDepthMap] & 1) ? 0.0f : 1.0f;
    s->depth[3] = depth ? (df == 0 ? 65535.0f : 16777215.0f) : 0.0f;
    s->extra[0] = regs[kFogColor];
    const uint32_t type0 = s->tex[0][0] >> 28 & 7;  // unit 0's type; a shadow texture's parameters
    s->extra[1] = type0 == kTexShadow2D || type0 == kTexShadowCube ? regs[0x08B] : 0;
    if ((regs[kTevBuffer] & 7) == 5) std::memcpy(s->fog, fog, sizeof s->fog);
    if (!lit) return;
    const Lighting& l = *lit;
    s->extra[2] = 1;
    s->light_config[0] = l.config, s->light_config[1] = uint32_t(l.count);
    s->light_config[2] = l.bump | uint32_t(l.bump_unit) << 4 | uint32_t(l.bump_rebuild) << 8;
    s->light_config[3] = uint32_t(l.shadow) | uint32_t(l.shadow_invert) << 1 | uint32_t(l.shadow_primary) << 2 |
                         uint32_t(l.shadow_secondary) << 3 | uint32_t(l.shadow_alpha) << 4 | uint32_t(l.shadow_unit) << 8;
    const Lighting::Lookup* k[7] = {&l.d0, &l.d1, &l.fresnel, &l.reflect[0], &l.reflect[1], &l.reflect[2], &l.spotlight};
    for (int i = 0; i < 7; ++i) {
        s->lookup[i][0] = k[i]->on, s->lookup[i][1] = k[i]->input, s->lookup[i][2] = k[i]->absolute;
        s->lookup_scale[i] = k[i]->scale;
    }
    s->lookup[7][0] = l.fresnel_primary, s->lookup[7][1] = l.fresnel_secondary, s->lookup[7][2] = l.clamp_highlights;
    for (int i = 0; i < 3; ++i) s->ambient[i] = l.global_ambient[size_t(i)];
    for (int i = 0; i < l.count; ++i) {
        const Lighting::Light& li = l.lights[i];
        const std::array<float, 3>* v[7] = {&li.specular0, &li.specular1, &li.diffuse, &li.ambient, &li.position, &li.direction, &li.spot};
        for (int j = 0; j < 7; ++j)
            for (int c = 0; c < 3; ++c) s->light[i][j][c] = (*v[j])[size_t(c)];
        const uint32_t flags = uint32_t(li.directional) | uint32_t(li.two_sided) << 1 | uint32_t(li.geometric0) << 2 | uint32_t(li.geometric1) << 3 |
                               uint32_t(li.distance) << 4 | uint32_t(li.spotlight) << 5 | uint32_t(li.shadowed) << 6 | uint32_t(li.half) << 7;
        const uint32_t number = uint32_t(li.number);
        s->light[i][7][0] = li.bias, s->light[i][7][1] = li.scale;
        std::memcpy(&s->light[i][7][2], &flags, 4);
        std::memcpy(&s->light[i][7][3], &number, 4);
    }
}

uint64_t PipelineKey(const uint32_t* regs, bool depth, bool alpha) {
    const uint32_t dcm = regs[kDepthColorMask];
    const bool blending = regs[kColorOp] >> 8 & 1;
    uint64_t mask = (regs[kColorWrite] & 0xF) ? dcm >> 8 & 0xF : 0;
    if (!alpha) mask &= 7;
    uint64_t key = (blending ? uint64_t(HostBlend(regs[kBlend])) & 0xFFFF0707u : 0) | uint64_t(blending) << 32 | mask << 33;
    if (depth) {
        const bool test = dcm & 1, write = (dcm >> 12 & 1) && (regs[kDepthWrite] & 3);
        key |= uint64_t(test ? dcm >> 4 & 7 : 1) << 37 | uint64_t(write) << 40 | 1ull << 41;
    }
    return key;
}

uint32_t Surface::BytesPerPixel() const { return kind == kDepth ? DepthBytes(format) : uint32_t(gpu::BytesPerPixel(Color(format))); }

// -- device --------------------------------------------------------------------------------------------------------

PicaGpu::~PicaGpu() { Shutdown(); }

const char* PicaGpu::Driver() const { return dev_ ? SDL_GetGPUDeviceDriver(dev_) : "none"; }

bool PicaGpu::Init(uint32_t scale, std::string* err, SDL_GPUDevice* device) {
    scale_ = std::clamp<uint32_t>(scale, 1, 8);
    dev_ = gpu_device::Open(device, &own_, err);
    if (!dev_) return false;
    // R32G32_FLOAT tables and D32_FLOAT depth must be there; every D3D12 and Vulkan device has them
    if (!SDL_GPUTextureSupportsFormat(dev_, SDL_GPU_TEXTUREFORMAT_D32_FLOAT, SDL_GPU_TEXTURETYPE_2D,
                                      SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET)) {
        *err = "no 32-bit depth buffers";
        Shutdown();
        return false;
    }
    vs_ = gpu_device::Compile(dev_, kShaderVs, PRM_SPIRV(kShaderVs), true, 0, 0, err);
    ps_ = vs_ ? gpu_device::Compile(dev_, kShaderPs, PRM_SPIRV(kShaderPs), false, 4, 1, err) : nullptr;
    blit_vs_ = ps_ ? gpu_device::Compile(dev_, kShaderBlitVs, PRM_SPIRV(kShaderBlitVs), true, 0, 0, err) : nullptr;
    blit_ps_ = blit_vs_ ? gpu_device::Compile(dev_, kShaderBlitPs, PRM_SPIRV(kShaderBlitPs), false, 1, 1, err) : nullptr;
    blit_depth_ps_ = blit_ps_ ? gpu_device::Compile(dev_, kShaderBlitDepthPs, PRM_SPIRV(kShaderBlitDepthPs), false, 1, 1, err) : nullptr;
    if (!blit_depth_ps_) { Shutdown(); return false; }

    SDL_GPUGraphicsPipelineCreateInfo pi{};
    pi.vertex_shader = blit_vs_;
    pi.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    pi.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    pi.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    pi.fragment_shader = blit_depth_ps_;
    pi.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
    pi.target_info.has_depth_stencil_target = true;
    pi.depth_stencil_state.enable_depth_test = true;
    pi.depth_stencil_state.enable_depth_write = true;
    pi.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_ALWAYS;
    blit_depth_pipe_ = SDL_CreateGPUGraphicsPipeline(dev_, &pi);

    SDL_GPUSamplerCreateInfo si{};
    si.min_filter = si.mag_filter = SDL_GPU_FILTER_NEAREST;
    si.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
    si.address_mode_u = si.address_mode_v = si.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    sampler_ = SDL_CreateGPUSampler(dev_, &si);
    dummy_ = gpu_device::MakeTexture(dev_, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, SDL_GPU_TEXTUREUSAGE_SAMPLER, 1, 1);
    // 16-bit buffers on textures of their bits: each draw and blend rounds as the console's (software's) do
    const std::pair<Color, SDL_GPUTextureFormat> small[] = {{Color::RGB565, SDL_GPU_TEXTUREFORMAT_B5G6R5_UNORM},
                                                            {Color::RGB5A1, SDL_GPU_TEXTUREFORMAT_B5G5R5A1_UNORM},
                                                            {Color::RGBA4, SDL_GPU_TEXTUREFORMAT_B4G4R4A4_UNORM}};
    for (const auto& [c, f] : small)
        small_targets_[int(c)] = SDL_GPUTextureSupportsFormat(dev_, f, SDL_GPU_TEXTURETYPE_2D,
                                                              SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET);
    if (!BlitPipeline(SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM) || !blit_depth_pipe_ || !sampler_ || !dummy_ || !Pipeline(0)) {
        *err = std::string("SDL_gpu resources: ") + SDL_GetError();
        Shutdown();
        return false;
    }
    return true;
}

void PicaGpu::Shutdown() {
    if (!dev_) return;
    if (!ops_.empty()) Flush(true);
    if (fence_) SDL_WaitForGPUFences(dev_, true, &fence_, 1), SDL_ReleaseGPUFence(dev_, fence_), fence_ = nullptr;
    for (auto& t : present_sdl_) if (t) SDL_DestroyTexture(t), t = nullptr;
    for (auto& t : present_) if (t) SDL_ReleaseGPUTexture(dev_, t), t = nullptr;
    for (auto& s : surfaces_) {
        SDL_ReleaseGPUTexture(dev_, s->tex);
        if (s->sampled) SDL_ReleaseGPUTexture(dev_, s->sampled);
    }
    surfaces_.clear();
    for (auto* m : {&textures_, &temps_}) {
        for (auto& [k, c] : *m) SDL_ReleaseGPUTexture(dev_, c.tex);
        m->clear();
        texture_bytes_ = 0;
    }
    for (auto& l : luts_) SDL_ReleaseGPUTexture(dev_, l.c.tex);
    luts_.clear();
    for (auto& [k, p] : pipes_) if (p) SDL_ReleaseGPUGraphicsPipeline(dev_, p);
    pipes_.clear();
    if (blit_depth_pipe_) SDL_ReleaseGPUGraphicsPipeline(dev_, blit_depth_pipe_), blit_depth_pipe_ = nullptr;
    for (auto** s : {&vs_, &ps_, &blit_vs_, &blit_ps_, &blit_depth_ps_}) if (*s) SDL_ReleaseGPUShader(dev_, *s), *s = nullptr;
    if (sampler_) SDL_ReleaseGPUSampler(dev_, sampler_), sampler_ = nullptr;
    if (dummy_) SDL_ReleaseGPUTexture(dev_, dummy_), dummy_ = nullptr;
    if (vbuf_) SDL_ReleaseGPUBuffer(dev_, vbuf_), vbuf_ = nullptr;
    if (up_) SDL_ReleaseGPUTransferBuffer(dev_, up_), up_ = nullptr;
    if (down_) SDL_ReleaseGPUTransferBuffer(dev_, down_), down_ = nullptr;
    vbuf_size_ = up_size_ = down_size_ = 0;
    if (own_) SDL_DestroyGPUDevice(dev_);
    dev_ = nullptr;
    cur_valid_ = false;
}

SDL_GPUTextureFormat PicaGpu::HostFormat(Surface::Kind kind, uint32_t format) const {
    if (kind == Surface::kDepth) return SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
    if (kind == Surface::kColor && format < 5 && small_targets_[format])
        return Color(format) == Color::RGB565 ? SDL_GPU_TEXTUREFORMAT_B5G6R5_UNORM
               : Color(format) == Color::RGB5A1 ? SDL_GPU_TEXTUREFORMAT_B5G5R5A1_UNORM : SDL_GPU_TEXTUREFORMAT_B4G4R4A4_UNORM;
    return SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
}

SDL_GPUGraphicsPipeline* PicaGpu::BlitPipeline(SDL_GPUTextureFormat f) {
    const uint64_t key = 1ull << 63 | uint64_t(f);  // in pipes_ with the draws', apart from them
    auto it = pipes_.find(key);
    if (it != pipes_.end()) return it->second;
    SDL_GPUGraphicsPipelineCreateInfo pi{};
    pi.vertex_shader = blit_vs_;
    pi.fragment_shader = blit_ps_;
    pi.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    pi.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    pi.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    SDL_GPUColorTargetDescription ct{};
    ct.format = f;
    pi.target_info.color_target_descriptions = &ct;
    pi.target_info.num_color_targets = 1;
    return pipes_[key] = SDL_CreateGPUGraphicsPipeline(dev_, &pi);
}

SDL_GPUGraphicsPipeline* PicaGpu::Pipeline(uint64_t key) {
    auto it = pipes_.find(key);
    if (it != pipes_.end()) return it->second;
    static const SDL_GPUVertexBufferDescription vb{0, sizeof(GpuVertex), SDL_GPU_VERTEXINPUTRATE_VERTEX, 0};
    SDL_GPUVertexAttribute va[6];
    for (uint32_t i = 0; i < 6; ++i) va[i] = {i, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, i * 16};
    SDL_GPUColorTargetDescription ct{};
    ct.format = key >> 42 & 0xFF ? SDL_GPUTextureFormat(key >> 42 & 0xFF) : SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    SDL_GPUColorTargetBlendState& b = ct.blend_state;
    const uint32_t blend = uint32_t(key);
    b.enable_blend = key >> 32 & 1;
    b.color_blend_op = Equation(blend), b.alpha_blend_op = Equation(blend >> 8);
    b.src_color_blendfactor = Factor(blend >> 16), b.dst_color_blendfactor = Factor(blend >> 20);
    b.src_alpha_blendfactor = Factor(blend >> 24), b.dst_alpha_blendfactor = Factor(blend >> 28);
    if (b.src_alpha_blendfactor == SDL_GPU_BLENDFACTOR_SRC_ALPHA_SATURATE) b.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;  // as the software: 255 in alpha
    if (b.dst_alpha_blendfactor == SDL_GPU_BLENDFACTOR_SRC_ALPHA_SATURATE) b.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    b.enable_color_write_mask = true;
    b.color_write_mask = SDL_GPUColorComponentFlags(key >> 33 & 0xF);
    SDL_GPUGraphicsPipelineCreateInfo pi{};
    pi.vertex_shader = vs_;
    pi.fragment_shader = ps_;
    pi.vertex_input_state = {&vb, 1, va, 6};
    pi.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    pi.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    pi.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;  // culled on the CPU
    const bool depth = key >> 41 & 1;
    pi.target_info.color_target_descriptions = &ct;
    pi.target_info.num_color_targets = 1;
    pi.target_info.depth_stencil_format = depth ? SDL_GPU_TEXTUREFORMAT_D32_FLOAT : SDL_GPU_TEXTUREFORMAT_INVALID;
    pi.target_info.has_depth_stencil_target = depth;
    if (depth) {
        pi.depth_stencil_state.enable_depth_test = true;
        pi.depth_stencil_state.enable_depth_write = key >> 40 & 1;
        pi.depth_stencil_state.compare_op = DepthFunc(uint32_t(key >> 37));
    }
    SDL_GPUGraphicsPipeline* p = SDL_CreateGPUGraphicsPipeline(dev_, &pi);
    if (p) ++counters.pipelines;
    pipes_[key] = p;
    return p;
}

// -- recording -----------------------------------------------------------------------------------------------------

uint32_t PicaGpu::Stage(const void* rows, uint32_t row_bytes, uint32_t h, uint32_t pitch_bytes) {
    const uint32_t off = Align(uint32_t(staging_.size()), 512);  // D3D12's copy placement alignment
    staging_.resize(size_t(off) + size_t(pitch_bytes) * h);
    for (uint32_t y = 0; y < h; ++y) std::memcpy(&staging_[off + size_t(y) * pitch_bytes], static_cast<const uint8_t*>(rows) + size_t(y) * row_bytes, row_bytes);
    return off;
}

SDL_GPUTexture* PicaGpu::Temp(uint32_t w, uint32_t h, bool depth) {
    Cached& c = temps_[uint64_t(w) << 32 | uint64_t(h) << 1 | uint64_t(depth)];
    if (!c.tex)
        c.tex = gpu_device::MakeTexture(dev_, depth ? SDL_GPU_TEXTUREFORMAT_R32_FLOAT : SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                                        SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET, w, h);
    c.used = flush_id_;
    return c.tex;
}

void PicaGpu::Blit(SDL_GPUTexture* src, SDL_GPUTexture* dst, uint32_t dw, uint32_t dh, const BlitParams& b, bool depth,
                   SDL_GPUTextureFormat f) {
    Op op;
    op.kind = Op::kBlit;
    op.pipe = uint64_t(f);
    (depth ? op.depth : op.dst) = dst;
    op.src = src;
    op.w = dw, op.h = dh;
    op.blit = b;
    ops_.push_back(op);
}

// Memory into the surface: decoded at 1x, then copied up to the internal resolution.
void PicaGpu::Upload(Surface* s) {
    const uint8_t* mem = pica_ ? pica_->Memory(s->addr, s->Bytes()) : nullptr;
    s->stale = s->gpu_newer = false;
    ++s->version;
    if (!mem) return;
    ++counters.uploads;
    const uint32_t pitch = Align(s->w, 64), bpp = s->BytesPerPixel();
    std::vector<uint32_t> px(size_t(s->w) * s->h);
    for (uint32_t y = 0; y < s->h; ++y)
        for (uint32_t x = 0; x < s->w; ++x) {
            const uint32_t off = s->kind == Surface::kLinear ? (y * s->w + x) * bpp : TiledOffset(x, y, s->w, bpp);
            const uint8_t* p = mem + off;
            uint32_t v;
            if (s->kind == Surface::kDepth) {
                const uint32_t d = p[0] | p[1] << 8 | (bpp > 2 ? p[2] << 16 : 0);
                const float f = float(d) / (bpp == 2 ? 65535.0f : 16777215.0f);
                std::memcpy(&v, &f, 4);
            } else {
                v = DecodeColor(Color(s->format), p);
            }
            px[size_t(y) * s->w + x] = v;
        }
    const bool depth = s->kind == Surface::kDepth;
    SDL_GPUTexture* t = Temp(s->w, s->h, depth);
    Op up;
    up.kind = Op::kUpload;
    up.dst = t;
    up.first = Stage(px.data(), s->w * 4, s->h, pitch * 4);
    up.count = pitch;
    up.w = s->w, up.h = s->h;
    ops_.push_back(up);
    const float k = 1.0f / float(scale_);
    BlitParams b{{k, 0, 0, 0}, {0, k, 0, 0}, {0, 0, 0, 0}, {1, 1, 0, 0}};
    Blit(t, s->tex, s->w * scale_, s->h * scale_, b, depth, s->host);
}

void PicaGpu::Readback(Surface* s) {
    if (s->kind == Surface::kDepth) { s->gpu_newer = false; return; }  // shortcut: depth is not read back; nothing has read it yet
    uint8_t* mem = pica_ ? pica_->Memory(s->addr, s->Bytes()) : nullptr;
    s->gpu_newer = false;
    if (!mem) return;
    ++counters.readbacks;
    const float k = float(scale_);
    SDL_GPUTexture* t = Temp(s->w, s->h, false);
    BlitParams b{{k, 0, 0, 0}, {0, k, 0, 0}, {0.5f - 0.5f * k, 0.5f - 0.5f * k, 0, 0}, {scale_, scale_, 0, 0}};
    Blit(s->tex, t, s->w, s->h, b, false);
    const uint32_t pitch = Align(s->w, 64);
    Op dl;
    dl.kind = Op::kDownload;
    dl.src = t;
    dl.first = 0;
    dl.count = pitch;
    dl.w = s->w, dl.h = s->h;
    down_bytes_ = pitch * 4 * s->h;
    ops_.push_back(dl);
    Flush(true);
    const auto* px = static_cast<const uint32_t*>(SDL_MapGPUTransferBuffer(dev_, down_, false));
    if (!px) return;
    const uint32_t bpp = s->BytesPerPixel();
    for (uint32_t y = 0; y < s->h; ++y)
        for (uint32_t x = 0; x < s->w; ++x) {
            const uint32_t off = s->kind == Surface::kLinear ? (y * s->w + x) * bpp : TiledOffset(x, y, s->w, bpp);
            EncodeColor(Color(s->format), px[size_t(y) * pitch + x], mem + off);
        }
    SDL_UnmapGPUTransferBuffer(dev_, down_);
}

void PicaGpu::Remove(Surface* s) {
    if (s->gpu_newer) Readback(s);
    if (!ops_.empty()) Flush();  // recorded work may still use it
    SDL_ReleaseGPUTexture(dev_, s->tex);
    if (s->sampled) SDL_ReleaseGPUTexture(dev_, s->sampled);
    if (cur_color_ == s || cur_depth_ == s) cur_valid_ = false;
    surfaces_.erase(std::remove_if(surfaces_.begin(), surfaces_.end(), [s](const auto& u) { return u.get() == s; }), surfaces_.end());
}

// The GPU writes s: other shapes of the same bytes (SMT IV draws both screens at one address, bloom shrinks a buffer
// in place) are no longer written back, so memory gets s's bytes. They keep their pictures for their next use, which
// in these cases draws or fills them anew. shortcut: a shape used again without that shows its own old bytes where s
// drew over it, not s's; copying across shapes would fix it, should a game show that.
void PicaGpu::Overwrite(Surface* s) {
    for (auto& o : surfaces_)
        if (o.get() != s && o->Overlaps(s->addr, s->Bytes())) o->gpu_newer = false;
    s->stale = false;
    ++s->version;
}

// A surface for these bytes in this shape: kept ones as they are (brought up to date first when `fresh` and memory
// holds newer bytes), a new one made out of date (copied from memory at its first use, unless a fill covers it first).
Surface* PicaGpu::GetSurface(uint32_t addr, uint32_t w, uint32_t h, uint32_t format, Surface::Kind kind, bool fresh) {
    Surface* s = nullptr;
    for (auto& u : surfaces_)
        if (u->Same(addr, w, h, format, kind)) s = u.get();
    if (!s) {
        if (surfaces_.size() >= 48) {  // the one unused longest goes
            Surface* old = nullptr;
            for (auto& u : surfaces_)
                if (u.get() != cur_color_ && u.get() != cur_depth_ && (!old || u->used < old->used)) old = u.get();
            if (old) Remove(old);
        }
        auto n = std::make_unique<Surface>();
        n->addr = addr, n->w = w, n->h = h, n->format = format, n->kind = kind, n->stale = true;
        n->host = HostFormat(kind, format);
        const bool depth = kind == Surface::kDepth;
        n->tex = gpu_device::MakeTexture(dev_, n->host,
                                         SDL_GPU_TEXTUREUSAGE_SAMPLER | (depth ? SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET : SDL_GPU_TEXTUREUSAGE_COLOR_TARGET),
                                         w * scale_, h * scale_);
        if (!n->tex) return nullptr;
        surfaces_.push_back(std::move(n));
        s = surfaces_.back().get();
    }
    s->used = flush_id_;
    if (fresh && s->stale) {
        Sync(s->addr, s->Bytes());  // another shape's newer bytes into memory first
        Upload(s);
    }
    return s;
}

// A color buffer the GPU drew, sampled by a later draw (bloom, reflections, mipmaps the game shrinks itself): copied
// upright, as Pica decodes textures (row 0 the bottom one), at the internal resolution, instead of read back.
bool PicaGpu::DrawnTexture(uint32_t addr, uint32_t format, BoundTexture* t) {
    if (format > uint32_t(Color::RGBA4)) return false;  // the texture formats 0-4 are the color formats
    for (auto& s : surfaces_)
        if (s->kind == Surface::kColor && s->gpu_newer && s->addr == addr && s->format == format && s->w == uint32_t(t->w) &&
            s->h <= uint32_t(t->h)) {  // rows past the buffer (a 512x400 picture in a 512x512 texture) are its last row's
            t->gpu = s.get();
            t->w *= int(scale_), t->h *= int(scale_);  // sampled at the internal resolution
            t->id = 0;
            return true;
        }
    return false;
}

SDL_GPUTexture* PicaGpu::Texture(const BoundTexture& t) {
    if (t.gpu) {
        auto* s = const_cast<Surface*>(static_cast<const Surface*>(t.gpu));
        const uint32_t w = uint32_t(t.w), h = uint32_t(t.h);
        if (s->sampled && (s->sampled_w != w || s->sampled_h != h)) {
            if (!ops_.empty()) Flush();
            SDL_ReleaseGPUTexture(dev_, s->sampled), s->sampled = nullptr;
        }
        if (!s->sampled) {
            s->sampled = gpu_device::MakeTexture(dev_, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                                                 SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET, w, h);
            s->sampled_w = w, s->sampled_h = h, s->sampled_version = ~0ull;
            if (!s->sampled) return dummy_;
        }
        if (s->sampled_version != s->version) {  // flipped: texel row y is the buffer's row h - 1 - y
            BlitParams b{{1, 0, 0, 0}, {0, -1, 0, 0}, {0, float(h), 0, 0}, {1, 1, 0, 0}};
            Blit(s->tex, s->sampled, w, h, b, false);
            s->sampled_version = s->version;
        }
        return s->sampled;
    }
    if (!t.texels) return dummy_;
    Cached& c = textures_[t.id];
    c.used = flush_id_;
    if (c.tex) return c.tex;
    // the game's own mip levels are uploaded as they are; an HD replacement (Pica::Bind) gets every mip level, made on
    // the GPU after the upload
    const bool hd = t.id & BoundTexture::kReplaced;
    uint32_t levels = uint32_t(t.levels);
    while (hd && (uint32_t(std::max(t.w, t.h)) >> levels)) ++levels;
    SDL_GPUTextureCreateInfo ti{};
    ti.type = SDL_GPU_TEXTURETYPE_2D;
    ti.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    ti.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | (hd ? SDL_GPU_TEXTUREUSAGE_COLOR_TARGET : 0);
    ti.width = uint32_t(t.w), ti.height = uint32_t(t.h), ti.layer_count_or_depth = 1, ti.num_levels = levels;
    c.tex = SDL_CreateGPUTexture(dev_, &ti);
    if (!c.tex) return dummy_;
    c.bytes = uint64_t(t.w) * uint64_t(t.h) * (levels > 1 ? 16 : 12) / 3;  // the mips add a third
    texture_bytes_ += c.bytes;
    ++counters.textures;
    for (int k = 0; k < t.levels; ++k) {
        const uint32_t w = uint32_t(t.w) >> k, h = uint32_t(t.h) >> k, pitch = Align(w, 64);
        Op up;
        up.kind = Op::kUpload;
        up.dst = c.tex;
        up.state = uint32_t(k);
        up.first = Stage(t.texels + TextureLevelOffset(t.w, t.h, k), w * 4, h, pitch * 4);
        up.count = pitch;
        up.w = w, up.h = h;
        ops_.push_back(up);
    }
    if (hd) {
        Op mips;
        mips.kind = Op::kMips;
        mips.dst = c.tex;
        ops_.push_back(mips);
    }
    return c.tex;
}


SDL_GPUTexture* PicaGpu::LutTexture(const LightTables& t) {
    for (auto& l : luts_)
        if (l.c.tex && l.version == t.version) { l.c.used = flush_id_; return l.c.tex; }
    Lut* free = nullptr;
    for (auto& l : luts_)
        if (l.c.used < flush_id_) { free = &l; break; }  // none of this flush's draws reads it
    if (!free) {
        luts_.emplace_back();
        free = &luts_.back();
        free->c.tex = gpu_device::MakeTexture(dev_, SDL_GPU_TEXTUREFORMAT_R32G32_FLOAT, SDL_GPU_TEXTUREUSAGE_SAMPLER, 256, 24);
        if (!free->c.tex) return dummy_;
    }
    free->version = t.version;
    free->c.used = flush_id_;
    Op up;
    up.kind = Op::kUpload;
    up.dst = free->c.tex;
    up.first = Stage(t.entries, 256 * 8, 24, 256 * 8);
    up.count = 256;
    up.w = 256, up.h = 24;
    ops_.push_back(up);
    return free->c.tex;
}

void PicaGpu::Attach(Pica* p) {
    if (pica_) pica_->backend = nullptr;
    pica_ = p;
    if (p) p->backend = this, p->state_dirty = true;
    cur_valid_ = false;
}

void PicaGpu::NewState(Pica& p) {
    const uint32_t* regs = p.regs;
    cur_valid_ = false;
    const uint32_t fb = regs[kFbSize], width = fb & 0x7FF, height = (fb >> 12 & 0x3FF) + 1;
    if (width < 8) return;
    // the textures first: one the GPU drew is written back to memory before it is read (Pica::Bind syncs)
    BoundTexture tex[3];
    for (int u = 0; u < 3; ++u)
        if (regs[kTexConfig] >> u & 1) tex[u] = p.Bind(u);
    Lighting lighting;
    const bool lit = CombinersReadLighting(regs) && lighting.Read(regs);
    FragState st;
    ReadFragState(regs, p.fog_table(), tex, lit ? &lighting : nullptr, &st, scale_);

    int mw = 0, mh = 0;
    for (int u = 0; u < 3; ++u)  // a movie picture: its size and the filter, for the shader's Movie
        if (movie_filter && st.tex[u][2] && p.MovieAt(u, &mw, &mh))
            st.tex[u][2] |= uint32_t(mw) << 16 | uint32_t(movie_filter == 2) << 31, st.tex[u][3] |= uint32_t(mh) << 16;
    const Color format = BufferFormat(regs[kColorFormat] >> 16);
    const uint32_t color_addr = (regs[kColorAddr] & 0x0FFFFFFF) << 3, depth_addr = (regs[kDepthAddr] & 0x0FFFFFFF) << 3;
    const uint32_t dcm = regs[kDepthColorMask], depth_format = regs[kDepthFormat] & 3;
    bool uses_depth = (dcm & 1) || ((dcm >> 12 & 1) && (regs[kDepthWrite] & 3));
    // a depth buffer over the color buffer is a game's mistake: drawn without it
    const uint32_t cbytes = width * height * uint32_t(BytesPerPixel(format)), dbytes = width * height * DepthBytes(depth_format);
    if (uses_depth && depth_addr < color_addr + cbytes && color_addr < depth_addr + dbytes) uses_depth = false;
    Surface* depth = uses_depth ? GetSurface(depth_addr, width, height, depth_format, Surface::kDepth, true) : nullptr;
    Surface* color = GetSurface(color_addr, width, height, uint32_t(format), Surface::kColor, true);
    if (!color || (uses_depth && (!depth || depth->stale))) return;
    Overwrite(color);
    if (depth) Overwrite(depth);

    Op op;
    op.kind = Op::kDraw;
    op.dst = color->tex;
    op.depth = depth ? depth->tex : nullptr;
    op.w = width * scale_, op.h = height * scale_;
    op.pipe = PipelineKey(regs, depth != nullptr, format == Color::RGBA8 || format == Color::RGB5A1 || format == Color::RGBA4) |
              (color->host == SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM ? 0 : uint64_t(color->host) << 42);
    // unblended into a buffer of fewer bits: rounded down in the shader, as the console truncates (blends round to nearest)
    if (!(op.pipe >> 32 & 1) && color->host != SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM) st.extra[3] = uint32_t(format) + 1;
    const uint64_t h = HashBytes(&st, sizeof st);
    if (states_.empty() || h != cur_hash_) states_.push_back(st), cur_hash_ = h;
    op.state = uint32_t(states_.size() - 1);
    for (int u = 0; u < 3; ++u) op.tex[u] = regs[kTexConfig] >> u & 1 ? Texture(tex[u]) : dummy_;
    op.tex[3] = lit ? LutTexture(p.light_tables()) : dummy_;
    int x0 = 0, y0 = 0, x1 = int(width) - 1, y1 = int(height) - 1;
    if ((regs[kScissor] & 3) == 3) {  // inside the rectangle, as the software
        x0 = std::max(x0, int(regs[kScissor + 1] & 0x3FF));
        y0 = std::max(y0, int(regs[kScissor + 1] >> 16 & 0x3FF));
        x1 = std::min(x1, int(regs[kScissor + 2] & 0x3FF));
        y1 = std::min(y1, int(regs[kScissor + 2] >> 16 & 0x3FF));
    }
    if (x0 > x1 || y0 > y1) return;  // nothing to draw until the state changes
    const int k = int(scale_);
    op.scissor[0] = x0 * k, op.scissor[1] = (int(height) - 1 - y1) * k, op.scissor[2] = (x1 - x0 + 1) * k, op.scissor[3] = (y1 - y0 + 1) * k;
    const uint32_t bc = regs[kBlendColor], blend = regs[kBlend];
    const bool const_alpha = (regs[kColorOp] >> 8 & 1) && [&] {
        for (int s = 16; s < 32; s += 4)
            if ((blend >> s & 0xF) == 12 || (blend >> s & 0xF) == 13) return true;
        return false;
    }();
    for (int c = 0; c < 4; ++c) op.color[c] = float(const_alpha ? bc >> 24 : bc >> (8 * c) & 0xFF) / 255.0f;
    // the same draw as the last one: its triangles go on in the same batch
    const bool same = cur_.dst == op.dst && cur_.depth == op.depth && cur_.pipe == op.pipe && cur_.state == op.state &&
                      !std::memcmp(cur_.tex, op.tex, sizeof op.tex) && !std::memcmp(cur_.scissor, op.scissor, sizeof op.scissor) &&
                      !std::memcmp(cur_.color, op.color, sizeof op.color);
    op.batch = same ? cur_.batch : ++batches_;
    cur_ = op;
    cur_color_ = color;
    cur_depth_ = depth;
    lit_ = lit;
    cur_valid_ = true;
}

void PicaGpu::Triangle(Pica& p, const Vertex* v, const float win[3][4]) {
    if (p.state_dirty || !cur_valid_) {
        p.state_dirty = false;
        NewState(p);
    }
    if (!cur_valid_) return;
    if (ops_.empty() || ops_.back().kind != Op::kDraw || ops_.back().batch != cur_.batch) {
        Op op = cur_;
        op.first = uint32_t(verts_.size());
        op.count = 0;
        ops_.push_back(op);
    }
    ops_.back().count += 3;
    cur_color_->gpu_newer = true, cur_color_->synced_to = 0;
    if (cur_depth_) cur_depth_->gpu_newer = true, cur_depth_->synced_to = 0;
    const float W = float(cur_color_->w), H = float(cur_color_->h);
    for (int i = 0; i < 3; ++i) {
        const Vertex& x = v[i];
        GpuVertex g;
        const float w = x.pos[3];
        // the snapped window position back to clip space: the GPU divides by w again and interpolates as the software
        g.pos[0] = (win[i][0] / W * 2 - 1) * w, g.pos[1] = (win[i][1] / H * 2 - 1) * w, g.pos[2] = 0.5f * w, g.pos[3] = w;
        std::memcpy(g.color, x.color, 16);
        g.uv01[0] = x.uv[0][0], g.uv01[1] = x.uv[0][1], g.uv01[2] = x.uv[1][0], g.uv01[3] = x.uv[1][1];
        g.uv2[0] = x.uv[2][0], g.uv2[1] = x.uv[2][1], g.uv2[2] = x.uv0w, g.uv2[3] = win[i][3];
        std::memcpy(g.quat, x.quat, 16);
        // q and -q are the same orientation, but halfway between them is not: all go to the side of the first one
        if (lit_ && i > 0 && x.quat[0] * v[0].quat[0] + x.quat[1] * v[0].quat[1] + x.quat[2] * v[0].quat[2] + x.quat[3] * v[0].quat[3] < 0)
            for (float& c : g.quat) c = -c;
        g.view[0] = x.view[0], g.view[1] = x.view[1], g.view[2] = x.view[2], g.view[3] = win[i][2];
        verts_.push_back(g);
    }
    if (verts_.size() >= (1u << 21)) Flush();
}

// -- memory and the engines -----------------------------------------------------------------------------------------

bool PicaGpu::Sync(uint32_t addr, uint32_t size) {
    bool wrote = false;
    for (auto& s : surfaces_)
        if (s->gpu_newer && s->Overlaps(addr, size) && !(addr >= s->addr + s->synced_from && addr + size <= s->addr + s->synced_to))
            Readback(s.get()), wrote = true;
    return wrote;
}

void PicaGpu::Written(uint32_t addr, uint32_t size) {
    for (auto& s : surfaces_)
        if (s->Overlaps(addr, size)) s->stale = true, s->gpu_newer = false, cur_valid_ = false;
}

void PicaGpu::Fill(Pica&, uint32_t start, uint32_t end, uint32_t value, uint32_t control) {
    const uint32_t width = (control & 0x300) == 0 ? 2 : (control & 0x300) == 0x100 ? 3 : 4;
    cur_valid_ = false;
    std::vector<Surface*> whole;  // every shape of exactly these bytes holds the fill afterwards
    for (auto& sp : surfaces_)
        if (start == sp->addr && end == sp->addr + sp->Bytes() && sp->kind != Surface::kLinear && width == sp->BytesPerPixel()) whole.push_back(sp.get());
    if (!whole.empty()) {
        Overwrite(whole[0]);
        for (Surface* s : whole) {
            Op op;  // the whole buffer: cleared on the GPU too, both then hold the fill
            op.kind = Op::kClear;
            op.w = s->w * scale_, op.h = s->h * scale_;
            if (s->kind == Surface::kDepth) {
                op.depth = s->tex;
                op.color[0] = float(value & (width == 2 ? 0xFFFFu : 0xFFFFFFu)) / (width == 2 ? 65535.0f : 16777215.0f);
            } else {
                op.dst = s->tex;
                uint8_t b[4];
                std::memcpy(b, &value, 4);
                const uint32_t c = DecodeColor(Color(s->format), b);
                for (int i = 0; i < 4; ++i) op.color[i] = float(c >> (8 * i) & 0xFF) / 255.0f;
            }
            ops_.push_back(op);
            s->stale = s->gpu_newer = false;  // memory gets the same fill
        }
        return;
    }
    // a band of whole rows of the one buffer there, in step with memory or newer (SMT IV clears 160 of its 400 rows
    // under a movie each picture): filled on the GPU through the scissor, instead of read back, filled and sent again
    Surface* band = nullptr;
    int others = 0;
    for (auto& sp : surfaces_)
        if (sp->Overlaps(start, end - start)) band = sp.get(), ++others;
    const uint32_t strip = band ? band->w * 8 * band->BytesPerPixel() : 0;
    if (others == 1 && band->kind != Surface::kLinear && width == band->BytesPerPixel() && !band->stale && start >= band->addr &&
        end <= band->addr + band->Bytes() && (start - band->addr) % strip == 0 && (end - band->addr) % strip == 0) {
        const bool depth = band->kind == Surface::kDepth;
        uint32_t texel;
        if (depth) {
            const float f = float(value & (width == 2 ? 0xFFFFu : 0xFFFFFFu)) / (width == 2 ? 65535.0f : 16777215.0f);
            std::memcpy(&texel, &f, 4);
        } else {
            uint8_t b[4];
            std::memcpy(b, &value, 4);
            texel = DecodeColor(Color(band->format), b);
        }
        Op up;
        up.kind = Op::kUpload;
        up.dst = Temp(1, 1, depth);
        up.first = Stage(&texel, 4, 1, 64 * 4);
        up.count = 64;
        up.w = up.h = 1;
        ops_.push_back(up);
        const BlitParams b{{0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {1, 1, 0, 0}};  // every pixel the one texel
        Blit(up.dst, band->tex, band->w * scale_, band->h * scale_, b, depth, band->host);
        // rows straight (the file's head): memory's strip k is the surface's rows 8k-8k+7
        const uint32_t r0 = (start - band->addr) / strip * 8, r1 = (end - band->addr) / strip * 8;
        ops_.back().scissor[1] = int32_t(r0 * scale_), ops_.back().scissor[2] = int32_t(band->w * scale_), ops_.back().scissor[3] = int32_t((r1 - r0) * scale_);
        ++band->version;
        // memory gets the fill too (Pica::MemoryFill): those bytes need no reading back (SMT IV sends that band, black,
        // to the bottom screen under a movie)
        const uint32_t from = start - band->addr, to = end - band->addr;
        if (band->gpu_newer && band->synced_to && from <= band->synced_to && to >= band->synced_from)
            band->synced_from = std::min(band->synced_from, from), band->synced_to = std::max(band->synced_to, to);
        else if (band->gpu_newer)
            band->synced_from = from, band->synced_to = to;
        return;
    }
    Sync(start, end - start);  // a part of what the GPU holds: in memory, the fill goes over it there
    Written(start, end - start);
}

bool PicaGpu::Transfer(Pica&, uint32_t in, uint32_t out, uint32_t in_size, uint32_t out_size, uint32_t flags) {
    cur_valid_ = false;
    const uint32_t iw = in_size & 0xFFFF, ih = in_size >> 16;
    const bool flipv = flags & 1, in_linear = flags >> 1 & 1, out_tiled = in_linear != bool(flags >> 5 & 1);
    if (in_linear || (flags >> 2 & 1)) return false;  // texture uploads and crops: in memory
    const Color fi = ScreenFormat(flags >> 8), fo = ScreenFormat(flags >> 12);
    const uint32_t down = flags >> 24 & 3, sx = down ? 2 : 1, sy = down == 2 ? 2 : 1;
    const uint32_t ow = (out_size & 0xFFFF) / sx, oh = (out_size >> 16) / sy;
    if (!ow || !oh || iw / sx != ow || ih / sy != oh) return false;
    Surface* src = nullptr;
    for (auto& s : surfaces_)  // the buffer, or one with fewer rows (a copy's, Copy), the rows past it left as they are
        if (s->kind == Surface::kColor && s->addr == in && s->w == iw && s->h <= ih && s->format == uint32_t(fi) && !s->stale &&
            (!src || s->h > src->h))
            src = s.get();
    if (!src || !pica_ || !pica_->Memory(out, ow * oh * uint32_t(BytesPerPixel(fo))) || (flipv && src->h != ih)) return false;
    const uint32_t rows = src->h / sy;  // oh, or fewer from a shorter buffer
    // tiled out (a smaller copy for bloom or mipmaps, often in place): another color buffer, kept on the GPU
    const Surface::Kind kind = out_tiled ? Surface::kColor : Surface::kLinear;
    if (src->Same(out, ow, oh, uint32_t(fo), kind)) return !flipv && sx == 1 && sy == 1;  // onto itself unchanged
    Surface* dst = GetSurface(out, ow, oh, uint32_t(fo), kind, false);
    if (!dst) return false;
    const float k = float(scale_), fx = float(sx), fy = float(sy);
    BlitParams b{{fx, 0, 0, 0}, {0, flipv ? -fy : fy, 0, 0}, {0.5f - 0.5f * fx, (flipv ? float(oh) * k * fy : 0.0f) + 0.5f - 0.5f * fy, 0, 0}, {sx, sy, 0, 0}};
    Blit(src->tex, dst->tex, ow * scale_, rows * scale_, b, false, dst->host);
    Overwrite(dst);
    dst->gpu_newer = true, dst->synced_to = 0;
    if (!out_tiled) Flush();  // a picture is done: the GPU starts on it
    return true;
}

// A texture copy of a whole color buffer into a wider one, strip of 8 rows by strip (SMT IV copies its 480x400 top
// screen into a 512-wide buffer for its bloom): a blit into the top rows of a buffer that wide, as tall as the copy.
bool PicaGpu::Copy(Pica& p, uint32_t in, uint32_t out, uint32_t size, uint32_t in_gap, uint32_t out_gap) {
    const uint32_t iw = (in_gap & 0xFFFF) * 16, is = (in_gap >> 16) * 16, ow = (out_gap & 0xFFFF) * 16, os = (out_gap >> 16) * 16;
    if (!iw || iw != ow || is) return false;
    Surface* src = nullptr;
    for (auto& s : surfaces_)
        if (s->kind == Surface::kColor && s->addr == in && s->Bytes() == size && s->w * 8 * s->BytesPerPixel() == iw && !s->stale) src = s.get();
    const uint32_t strip = src ? 8 * src->BytesPerPixel() : 0;
    const uint32_t span = src ? size / iw * (ow + os) : 0;
    if (!src || (ow + os) % strip || !p.Memory(out, span)) return false;
    if (out < src->addr + src->Bytes() && src->addr < out + span) return false;
    // shortcut: the buffer is only as tall as the copy, so the rows below it (memory's) are not on the GPU; bloom
    // shrinks just the copied rows (Transfer). A game drawing there too would need the copy put into a taller buffer.
    Surface* dst = GetSurface(out, (ow + os) / strip, src->h, src->format, Surface::kColor, false);
    if (!dst) return false;
    BlitParams b{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 0, 0}, {1, 1, 0, 0}};
    Blit(src->tex, dst->tex, src->w * scale_, src->h * scale_, b, false, dst->host);
    Overwrite(dst);
    dst->gpu_newer = true, dst->synced_to = 0;
    p.Invalidate(out, span);
    return true;
}

SDL_Texture* PicaGpu::ScreenTexture(int screen, uint32_t addr, Color format, uint32_t stride, uint32_t columns, SDL_Renderer* r) {
    const uint32_t bpp = uint32_t(BytesPerPixel(format));
    if (!dev_ || !bpp || stride != 240 * bpp) return nullptr;
    Surface* s = nullptr;
    for (auto& u : surfaces_)
        if (u->kind == Surface::kLinear && u->addr == addr && u->w == 240 && u->h >= columns && u->format == uint32_t(format) && !u->stale) s = u.get();
    if (!s) return nullptr;
    screen &= 1;
    const uint32_t W = columns * scale_, H = 240 * scale_;
    if (present_[screen] && present_w_[screen] != W) {
        if (present_sdl_[screen]) SDL_DestroyTexture(present_sdl_[screen]), present_sdl_[screen] = nullptr;
        SDL_ReleaseGPUTexture(dev_, present_[screen]), present_[screen] = nullptr;
    }
    if (!present_[screen]) {
        present_[screen] = gpu_device::MakeTexture(dev_, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                                                   SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET, W, H);
        present_w_[screen] = W;
        if (!present_[screen]) return nullptr;
    }
    // stored a column at a time, each from the bottom of the screen up (Runtime::Screen)
    const float k = float(scale_);
    BlitParams b{{0, 1, 0, 0}, {-1, 0, 0, 0}, {240 * k, 0, 0, 0}, {1, 1, 0, 0}};
    Blit(s->tex, present_[screen], W, H, b, false);
    Flush();
    if (present_ren_ != r) {
        for (auto& t : present_sdl_) if (t) SDL_DestroyTexture(t), t = nullptr;
        present_ren_ = r;
    }
    if (!present_sdl_[screen]) {
        const SDL_PropertiesID p = SDL_CreateProperties();
        SDL_SetNumberProperty(p, SDL_PROP_TEXTURE_CREATE_FORMAT_NUMBER, SDL_PIXELFORMAT_ABGR8888);
        SDL_SetNumberProperty(p, SDL_PROP_TEXTURE_CREATE_ACCESS_NUMBER, SDL_TEXTUREACCESS_STATIC);
        SDL_SetNumberProperty(p, SDL_PROP_TEXTURE_CREATE_WIDTH_NUMBER, W);
        SDL_SetNumberProperty(p, SDL_PROP_TEXTURE_CREATE_HEIGHT_NUMBER, H);
        SDL_SetPointerProperty(p, SDL_PROP_TEXTURE_CREATE_GPU_TEXTURE_POINTER, present_[screen]);
        present_sdl_[screen] = SDL_CreateTextureWithProperties(r, p);
        SDL_DestroyProperties(p);
        // shown opaque whatever the picture's alpha (the CPU path sets it to 255 too)
        if (present_sdl_[screen]) SDL_SetTextureBlendMode(present_sdl_[screen], SDL_BLENDMODE_NONE);
    }
    return present_sdl_[screen];
}

// -- submission ----------------------------------------------------------------------------------------------------

void PicaGpu::Flush(bool wait) {
    if (ops_.empty() || !dev_) return;
    ++counters.flushes;
    const uint32_t vbytes = uint32_t(verts_.size() * sizeof(GpuVertex)), soff = Align(vbytes, 512);
    const uint32_t total = soff + uint32_t(staging_.size());
    bool ok = gpu_device::GrowTransfer(dev_, up_, up_size_, std::max(total, 4u), SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD);
    if (vbytes) ok = ok && gpu_device::GrowBuffer(dev_, vbuf_, vbuf_size_, vbytes, SDL_GPU_BUFFERUSAGE_VERTEX);
    if (down_bytes_) ok = ok && gpu_device::GrowTransfer(dev_, down_, down_size_, down_bytes_, SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD);
    if (ok && total) {
        auto* map = static_cast<uint8_t*>(SDL_MapGPUTransferBuffer(dev_, up_, true));
        ok = map != nullptr;
        if (map) {
            if (vbytes) std::memcpy(map, verts_.data(), vbytes);
            if (!staging_.empty()) std::memcpy(map + soff, staging_.data(), staging_.size());
            SDL_UnmapGPUTransferBuffer(dev_, up_);
        }
    }
    SDL_GPUCommandBuffer* cb = ok ? SDL_AcquireGPUCommandBuffer(dev_) : nullptr;
    if (!cb) std::fprintf(stderr, "[gpu] cannot submit: %s\n", SDL_GetError());
    if (cb) {
        SDL_GPUCopyPass* cp = nullptr;
        SDL_GPURenderPass* rp = nullptr;
        SDL_GPUTexture *rp_color = nullptr, *rp_depth = nullptr;
        SDL_GPUGraphicsPipeline* bound = nullptr;
        int64_t pushed = -1;
        auto end_rp = [&] { if (rp) SDL_EndGPURenderPass(rp), rp = nullptr; };
        auto end_cp = [&] { if (cp) SDL_EndGPUCopyPass(cp), cp = nullptr; };
        auto copy = [&] { end_rp(); if (!cp) cp = SDL_BeginGPUCopyPass(cb); };
        auto begin = [&](SDL_GPUTexture* c, SDL_GPUTexture* d, uint32_t w, uint32_t h, const Op* clear) {
            end_cp();
            end_rp();
            SDL_GPUColorTargetInfo ci{};
            ci.texture = c;
            ci.load_op = clear ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;
            ci.store_op = SDL_GPU_STOREOP_STORE;
            if (clear) ci.clear_color = {clear->color[0], clear->color[1], clear->color[2], clear->color[3]};
            SDL_GPUDepthStencilTargetInfo di{};
            di.texture = d;
            di.load_op = clear ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;
            di.store_op = SDL_GPU_STOREOP_STORE;
            di.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
            di.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
            di.clear_depth = clear ? clear->color[0] : 0.0f;
            rp = SDL_BeginGPURenderPass(cb, c ? &ci : nullptr, c ? 1 : 0, d ? &di : nullptr);
            rp_color = c, rp_depth = d, bound = nullptr;
            const SDL_GPUViewport vp{0, 0, float(w), float(h), 0, 1};
            SDL_SetGPUViewport(rp, &vp);
        };
        if (vbytes) {
            copy();
            const SDL_GPUTransferBufferLocation src{up_, 0};
            const SDL_GPUBufferRegion dst{vbuf_, 0, vbytes};
            SDL_UploadToGPUBuffer(cp, &src, &dst, true);
        }
        for (const Op& op : ops_) {
            switch (op.kind) {
            case Op::kUpload: {
                copy();
                const SDL_GPUTextureTransferInfo src{up_, soff + op.first, op.count, op.h};
                const SDL_GPUTextureRegion dst{op.dst, op.state, 0, 0, 0, 0, op.w, op.h, 1};
                SDL_UploadToGPUTexture(cp, &src, &dst, false);
                break;
            }
            case Op::kDownload: {
                copy();
                const SDL_GPUTextureRegion src{op.src, 0, 0, 0, 0, 0, op.w, op.h, 1};
                const SDL_GPUTextureTransferInfo dst{down_, op.first, op.count, op.h};
                SDL_DownloadFromGPUTexture(cp, &src, &dst);
                break;
            }
            case Op::kMips: end_cp(), end_rp(), SDL_GenerateMipmapsForGPUTexture(cb, op.dst); break;
            case Op::kClear: begin(op.dst, op.depth, op.w, op.h, &op); break;
            case Op::kBlit: {
                begin(op.dst, op.depth, op.w, op.h, nullptr);
                SDL_GPUGraphicsPipeline* bp = op.depth ? blit_depth_pipe_ : BlitPipeline(SDL_GPUTextureFormat(op.pipe));
                if (!bp) { end_rp(); break; }
                SDL_BindGPUGraphicsPipeline(rp, bp);
                if (op.scissor[2]) {  // a band (Fill)
                    const SDL_Rect sc{op.scissor[0], op.scissor[1], op.scissor[2], op.scissor[3]};
                    SDL_SetGPUScissor(rp, &sc);
                }
                const SDL_GPUTextureSamplerBinding sb{op.src, sampler_};
                SDL_BindGPUFragmentSamplers(rp, 0, &sb, 1);
                SDL_PushGPUFragmentUniformData(cb, 0, &op.blit, sizeof op.blit);
                pushed = -1;
                SDL_DrawGPUPrimitives(rp, 3, 1, 0, 0);
                end_rp();
                break;
            }
            case Op::kDraw: {
                if (!op.count) break;
                SDL_GPUGraphicsPipeline* pipe = Pipeline(op.pipe);
                if (!pipe) break;
                if (!rp || rp_color != op.dst || rp_depth != op.depth) begin(op.dst, op.depth, op.w, op.h, nullptr);
                if (pipe != bound) {
                    SDL_BindGPUGraphicsPipeline(rp, pipe);
                    const SDL_GPUBufferBinding vb{vbuf_, 0};
                    SDL_BindGPUVertexBuffers(rp, 0, &vb, 1);
                    bound = pipe;
                }
                const SDL_GPUTextureSamplerBinding sb[4] = {{op.tex[0], sampler_}, {op.tex[1], sampler_}, {op.tex[2], sampler_}, {op.tex[3], sampler_}};
                SDL_BindGPUFragmentSamplers(rp, 0, sb, 4);
                if (pushed != int64_t(op.state)) {
                    SDL_PushGPUFragmentUniformData(cb, 0, &states_[op.state], sizeof(FragState));
                    pushed = op.state;
                }
                const SDL_Rect sc{op.scissor[0], op.scissor[1], op.scissor[2], op.scissor[3]};
                SDL_SetGPUScissor(rp, &sc);
                SDL_SetGPUBlendConstants(rp, SDL_FColor{op.color[0], op.color[1], op.color[2], op.color[3]});
                SDL_DrawGPUPrimitives(rp, op.count, 1, op.first, 0);
                ++counters.draws;
                break;
            }
            }
        }
        end_cp();
        end_rp();
        // one submission in flight at most: the next frame is recorded while the GPU draws this one
        if (fence_) SDL_WaitForGPUFences(dev_, true, &fence_, 1), SDL_ReleaseGPUFence(dev_, fence_), fence_ = nullptr;
        fence_ = SDL_SubmitGPUCommandBufferAndAcquireFence(cb);
        if (wait && fence_) SDL_WaitForGPUFences(dev_, true, &fence_, 1), SDL_ReleaseGPUFence(dev_, fence_), fence_ = nullptr;
    }
    verts_.clear();
    staging_.clear();
    states_.clear();
    ops_.clear();
    down_bytes_ = 0;
    cur_hash_ = 0;
    cur_valid_ = false;
    ++flush_id_;
    // textures no draw has bound for a while go (decoded anew they come back under a new id)
    auto release = [&](std::unordered_map<uint64_t, Cached>::iterator it) {
        texture_bytes_ -= it->second.bytes;
        SDL_ReleaseGPUTexture(dev_, it->second.tex);
        return textures_.erase(it);
    };
    if (textures_.size() > 512)
        for (auto it = textures_.begin(); it != textures_.end();) it = it->second.used + 600 < flush_id_ ? release(it) : std::next(it);
    // and over the memory budget (HD packs), the least recently drawn, all but the last flush's
    if (texture_bytes_ > texture_budget) {
        std::vector<CacheUse> uses;
        uses.reserve(textures_.size());
        for (const auto& [key, c] : textures_) uses.push_back({key, c.used, c.bytes});
        for (const uint64_t k : Evict(std::move(uses), texture_budget, flush_id_ - 1)) release(textures_.find(k));
    }
}

} // namespace personarm::ctr::gpu
