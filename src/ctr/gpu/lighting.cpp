// Fragment lighting (pica.h): per pixel, the lights set up in the lighting registers shade the surface whose
// orientation the vertex shader hands over as a quaternion, and the combiners read the result as the primary
// (diffuse) and secondary (specular) fragment colors. Registers from 3dbrew.org ("GPU/Internal Registers"); how each
// term comes out of the lookup tables follows Zakuro's zakuro-gpu/src/lighting.rs (Copyright (c) fearkov, MIT, see
// THIRD_PARTY_NOTICES.md), which has it from Citra.

#include <algorithm>
#include <cmath>
#include <cstring>

#include "ctr/gpu/pica.h"

namespace personarm::ctr::gpu {

namespace {
enum : uint32_t {
    kEnable = 0x08F, kLights = 0x140, kGlobalAmbient = 0x1C0, kLightCount = 0x1C2, kConfig0 = 0x1C3, kConfig1 = 0x1C4,
    kTableIndex = 0x1C5, kDisable = 0x1C6, kTableAbsolute = 0x1D0, kTableInput = 0x1D1, kTableScale = 0x1D2, kSlots = 0x1D9,
};
// the tables: the specular distributions, fresnel, the reflections, then a spotlight and a distance table per light
enum { kD0 = 0, kD1 = 1, kFresnel = 3, kReflectBlue = 4, kReflectGreen = 5, kReflectRed = 6, kSpot = 8, kDistance = 16 };

using V3 = std::array<float, 3>;
float Dot(const V3& a, const V3& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
V3 Cross(const V3& a, const V3& b) { return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]}; }
V3 Normalized(const V3& v) { const float l = std::sqrt(Dot(v, v)); return {v[0] / l, v[1] / l, v[2] / l}; }
// v turned by the unit quaternion q
V3 Rotate(const float q[4], const V3& v) {
    const V3 axis = {q[0], q[1], q[2]}, inner = Cross(axis, v);
    const V3 turn = Cross(axis, {inner[0] + v[0] * q[3], inner[1] + v[1] * q[3], inner[2] + v[2] * q[3]});
    return {v[0] + 2 * turn[0], v[1] + 2 * turn[1], v[2] + 2 * turn[2]};
}
// floor of a value already clamped to a table's index range: std::floor is a library call without SSE4.1
float Floor(float x) { const float t = float(int(x)); return t > x ? t - 1 : t; }
// a light color: three 10-bit fields where 255 stands for one
V3 LightColor(uint32_t v) { return {float(v >> 20 & 0x3FF) / 255, float(v >> 10 & 0x3FF) / 255, float(v & 0x3FF) / 255}; }
// a spotlight direction component, signed 1.11 fixed point
float Fixed(uint32_t v) { return float(int32_t(v << 19) >> 19) / 2047.0f; }
// which tables a lighting configuration has room for
bool Supported(uint32_t config, int table) {
    switch (table) {
    case kD0: return config != 1;
    case kD1: return config != 0 && config != 1 && config != 5;
    case kSpot: return config != 2 && config != 3;
    case kFresnel: return config != 0 && config != 2 && config != 4;
    case kReflectRed: return config != 3;
    default: return config == 4 || config == 5 || config == 8;
    }
}
} // namespace

float PicaFloat(uint32_t bits, uint32_t mantissa, uint32_t exponent) {
    const uint32_t width = mantissa + exponent + 1, sign = (bits >> (mantissa + exponent) & 1) << 31;
    uint32_t out = sign;
    if (bits & ((1u << (width - 1)) - 1)) {
        uint32_t biased = bits >> mantissa & ((1u << exponent) - 1);
        biased = biased == (1u << exponent) - 1 ? 255 : biased + 128 - (1u << (exponent - 1));
        out = sign | (bits & ((1u << mantissa) - 1)) << (23 - mantissa) | biased << 23;
    }
    float f;
    std::memcpy(&f, &out, 4);
    return f;
}

void LightTables::Write(uint32_t* regs, uint32_t value) {
    const uint32_t index = regs[kTableIndex], entry = index & 0xFF, table = index >> 8 & 0x1F;
    if (table < 24) {  // a 0.12 value and the step to the next, an 11-bit magnitude with its sign above
        const float step = float(value >> 12 & 0x7FF) / 2047.0f;
        entries[table][entry][0] = float(value & 0xFFF) / 4095.0f;
        entries[table][entry][1] = value >> 23 & 1 ? -step : step;
    }
    regs[kTableIndex] = (index & ~0xFFu) | ((entry + 1) & 0xFF);
    ++version;
}

bool Lighting::Read(const uint32_t* regs) {
    if (!(regs[kEnable] & 1) || (regs[kDisable] & 1)) return false;
    const uint32_t c0 = regs[kConfig0], c1 = regs[kConfig1];
    config = c0 >> 4 & 0xF;
    const uint32_t absolute = regs[kTableAbsolute], inputs = regs[kTableInput], scales = regs[kTableScale];
    auto lookup = [&](uint32_t field, bool on) {
        static const float kScale[8] = {1, 2, 4, 8, 0, 0, 0.25f, 0.5f};
        return Lookup{on, inputs >> (field * 4) & 7, !(absolute >> (field * 4 + 1) & 1), kScale[scales >> (field * 4) & 7]};
    };
    auto table = [&](int t, uint32_t disabled, uint32_t field) { return lookup(field, !(c1 >> disabled & 1) && Supported(config, t)); };
    count = int(regs[kLightCount] & 7) + 1;
    for (int slot = 0; slot < count; ++slot) {
        Light& l = lights[slot];
        l.number = int(regs[kSlots] >> (slot * 4) & 7);
        const uint32_t* b = regs + kLights + l.number * 0x10;
        auto half = [](uint32_t v) { return PicaFloat(v & 0xFFFF, 10, 5); };
        l.specular0 = LightColor(b[0]); l.specular1 = LightColor(b[1]); l.diffuse = LightColor(b[2]); l.ambient = LightColor(b[3]);
        l.position = {half(b[4]), half(b[4] >> 16), half(b[5])};
        l.direction = Normalized(l.position);
        l.spot = {Fixed(b[6]), Fixed(b[6] >> 16), Fixed(b[7])};
        l.directional = b[9] & 1; l.two_sided = b[9] & 2; l.geometric0 = b[9] & 4; l.geometric1 = b[9] & 8;
        l.distance = !(c1 >> (24 + l.number) & 1);
        l.bias = PicaFloat(b[10] & 0xFFFFF, 12, 7);
        l.scale = PicaFloat(b[11] & 0xFFFFF, 12, 7);
        l.spotlight = !(c1 >> (8 + l.number) & 1) && Supported(config, kSpot);
        l.shadowed = !(c1 >> l.number & 1);
    }
    bump = c0 >> 28 & 3;  // 1 normal map, 2 tangent map
    bump_unit = int(c0 >> 22 & 3);
    bump_rebuild = !(c0 >> 30 & 1);
    shadow = c0 & 1;
    shadow_unit = int(c0 >> 24 & 3);
    shadow_invert = c0 >> 18 & 1; shadow_primary = c0 >> 16 & 1; shadow_secondary = c0 >> 17 & 1; shadow_alpha = c0 >> 19 & 1;
    d0 = table(kD0, 16, 0); d1 = table(kD1, 17, 1); fresnel = table(kFresnel, 19, 3);
    reflect[0] = table(kReflectRed, 20, 6); reflect[1] = table(kReflectGreen, 21, 5); reflect[2] = table(kReflectBlue, 22, 4);
    spotlight = lookup(2, true);
    fresnel_primary = c0 >> 2 & 1; fresnel_secondary = c0 >> 3 & 1; clamp_highlights = c0 >> 27 & 1;
    global_ambient = LightColor(regs[kGlobalAmbient]);
    // whether anything reads the half vector or the unit view vector, which most draws skip normalising
    bool half_input = false, view_input = false, any_spot = false, geometric = false;
    for (int i = 0; i < count; ++i) { any_spot |= lights[i].spotlight; geometric |= lights[i].geometric0 || lights[i].geometric1; }
    for (const Lookup* l : {&d0, &d1, &fresnel, &reflect[0], &reflect[1], &reflect[2], any_spot ? &spotlight : nullptr}) {
        if (!l || !l->on) continue;
        half_input |= l->input == 0 || l->input == 1 || (l->input == 5 && config == 8);
        view_input |= l->input == 1 || l->input == 2;
    }
    needs_half = geometric || half_input;
    needs_view = needs_half || view_input;
    // per light: only those with a spotlight read its table, so a spotlight's half vector is not everyone's
    auto half_of = [&](const Lookup& l) { return l.on && (l.input == 0 || l.input == 1 || (l.input == 5 && config == 8)); };
    bool shared = false;
    for (const Lookup* l : {&d0, &d1, &fresnel, &reflect[0], &reflect[1], &reflect[2]}) shared |= half_of(*l);
    for (int i = 0; i < count; ++i)
        lights[i].half = shared || lights[i].geometric0 || lights[i].geometric1 || (lights[i].spotlight && half_of(spotlight));
    return true;
}

void Lighting::Normal(const float quat_in[4], float normal[3]) {
    float q[4] = {0, 0, 0, 1};
    const float len = std::sqrt(quat_in[0] * quat_in[0] + quat_in[1] * quat_in[1] + quat_in[2] * quat_in[2] + quat_in[3] * quat_in[3]);
    if (len > 0) for (int i = 0; i < 4; ++i) q[i] = quat_in[i] / len;
    const V3 n = Rotate(q, {0, 0, 1});
    for (int i = 0; i < 3; ++i) normal[i] = n[i];
}

void Lighting::Shade(const LightTables& t, const float quat_in[4], const float view_in[3], const float tex[4][4], float primary[4],
                     float secondary[4], const float* fixed_normal) const {
    float q[4] = {0, 0, 0, 1};
    if (!fixed_normal) {
        const float len = std::sqrt(quat_in[0] * quat_in[0] + quat_in[1] * quat_in[1] + quat_in[2] * quat_in[2] + quat_in[3] * quat_in[3]);
        if (len > 0) for (int i = 0; i < 4; ++i) q[i] = quat_in[i] / len;
    }
    const V3 view = {view_in[0], view_in[1], view_in[2]};
    float sh[4] = {1, 1, 1, 1};
    if (shadow) for (int i = 0; i < 4; ++i) sh[i] = shadow_invert ? 1 - tex[shadow_unit][i] : tex[shadow_unit][i];
    V3 surface_normal = {0, 0, 1}, surface_tangent = {1, 0, 0};
    if (bump == 1) {
        for (int i = 0; i < 3; ++i) surface_normal[i] = tex[bump_unit][i] * 2 - 1;
        if (bump_rebuild) surface_normal[2] = std::sqrt(std::max(0.0f, 1 - (surface_normal[0] * surface_normal[0] + surface_normal[1] * surface_normal[1])));
    } else if (bump == 2) {
        for (int i = 0; i < 3; ++i) surface_tangent[i] = tex[bump_unit][i] * 2 - 1;
    }
    const V3 normal = fixed_normal ? V3{fixed_normal[0], fixed_normal[1], fixed_normal[2]} : Rotate(q, surface_normal);
    const V3 tangent = config == 8 ? Rotate(q, surface_tangent) : surface_tangent;  // only the last configuration reads it
    const V3 norm_view = needs_view ? Normalized(view) : V3{};
    float diffuse_sum[4] = {0, 0, 0, 1}, specular_sum[4] = {0, 0, 0, 1};
    for (int slot = 0; slot < count; ++slot) {
        const Light& l = lights[slot];
        // the light's way from the surface; its length is also the distance the attenuation reads
        const V3 to = {l.position[0] + view[0], l.position[1] + view[1], l.position[2] + view[2]};
        const float far = l.directional && !l.distance ? 0.0f : std::sqrt(Dot(to, to));
        const V3 lv = l.directional ? l.direction : V3{to[0] / far, to[1] / far, to[2] / far};
        V3 half{}, half_unit{};
        if (l.half) { half = {norm_view[0] + lv[0], norm_view[1] + lv[1], norm_view[2] + lv[2]}; half_unit = Normalized(half); }
        float distance = 1;
        if (l.distance) {
            const float place = std::clamp(l.scale * far + l.bias, 0.0f, 1.0f);
            const float entry = Floor(std::min(place * 256, 255.0f));
            distance = t.Lookup(kDistance + l.number, uint8_t(entry), place * 256 - entry);
        }
        auto value = [&](const Lookup& k, int table) {
            float r = 0;
            switch (k.input) {
            case 0: r = Dot(normal, half_unit); break;
            case 1: r = Dot(norm_view, half_unit); break;
            case 2: r = Dot(normal, norm_view); break;
            case 3: r = Dot(lv, normal); break;
            case 4: r = Dot(lv, l.spot); break;
            case 5:
                if (config == 8) {
                    const float along = Dot(normal, half_unit);
                    r = Dot({half_unit[0] - normal[0] * along, half_unit[1] - normal[1] * along, half_unit[2] - normal[2] * along}, tangent);
                }
                break;
            default: break;
            }
            uint8_t entry;
            float delta;
            if (k.absolute) {
                r = l.two_sided ? std::fabs(r) : std::max(r, 0.0f);
                const float e = Floor(std::clamp(r * 256, 0.0f, 255.0f));
                entry = uint8_t(e);
                delta = r * 256 - e;
            } else {  // the signed index wraps into the upper half of the table
                const float e = Floor(std::clamp(r * 128, -128.0f, 127.0f));
                entry = uint8_t(int8_t(e));
                delta = r * 128 - e;
            }
            return k.scale * t.Lookup(table, entry, delta);
        };
        const float spot = l.spotlight ? value(spotlight, kSpot + l.number) : 1;
        const float dist0 = d0.on ? value(d0, kD0) : 1, dist1 = d1.on ? value(d1, kD1) : 1;
        const float red = reflect[0].on ? value(reflect[0], kReflectRed) : 1;
        const float refl[3] = {red, reflect[1].on ? value(reflect[1], kReflectGreen) : red, reflect[2].on ? value(reflect[2], kReflectBlue) : red};
        float spec0[3], spec1[3];
        for (int i = 0; i < 3; ++i) { spec0[i] = l.specular0[i] * dist0; spec1[i] = dist1 * refl[i] * l.specular1[i]; }
        if (slot == count - 1 && fresnel.on) {  // only the last light applies fresnel
            const float f = value(fresnel, kFresnel);
            if (fresnel_primary) diffuse_sum[3] = f;
            if (fresnel_secondary) specular_sum[3] = f;
        }
        float facing = Dot(lv, normal);
        facing = l.two_sided ? std::fabs(facing) : std::max(facing, 0.0f);
        const float highlights = clamp_highlights && facing == 0 ? 0.0f : 1.0f;
        if (l.geometric0 || l.geometric1) {
            const float hl = Dot(half, half), factor = hl == 0 ? 0.0f : std::min(facing / hl, 1.0f);
            for (int i = 0; i < 3; ++i) { if (l.geometric0) spec0[i] *= factor; if (l.geometric1) spec1[i] *= factor; }
        }
        for (int i = 0; i < 3; ++i) {
            const float sp = shadow && shadow_primary && l.shadowed ? sh[i] : 1, ss = shadow && shadow_secondary && l.shadowed ? sh[i] : 1;
            diffuse_sum[i] += (l.diffuse[i] * facing + l.ambient[i]) * distance * spot * sp;
            specular_sum[i] += (spec0[i] + spec1[i]) * highlights * distance * spot * ss;
        }
    }
    if (shadow && shadow_alpha) {
        if (fresnel_primary) diffuse_sum[3] *= sh[3];
        if (fresnel_secondary) specular_sum[3] *= sh[3];
    }
    for (int i = 0; i < 3; ++i) diffuse_sum[i] += global_ambient[i];
    for (int i = 0; i < 4; ++i) {  // the unit hands the combiners 8-bit colors
        primary[i] = std::clamp(diffuse_sum[i], 0.0f, 1.0f);
        secondary[i] = std::clamp(specular_sum[i], 0.0f, 1.0f);
    }
}

} // namespace personarm::ctr::gpu
