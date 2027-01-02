// The PICA200's command lists, vertex pipeline and pixel pipeline in software (pica.h, docs/CTR_GPU.md).
//
// shortcut: no gas, procedural textures, stencil, logic ops other than copy or geometry shaders; the title
// screen needs none. Each is a Stats::unknown count or a plain fallback, upgrade when a scene past the title shows the gap.

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <thread>
#include <unordered_map>

#include "ctr/gpu/pica.h"

namespace personarm::ctr::gpu {

namespace {
// internal registers (3dbrew.org, "GPU/Internal Registers")
enum : uint32_t {
    kCull = 0x040, kViewW = 0x041, kViewH = 0x043, kDepthScale = 0x04D, kDepthOffset = 0x04E, kOutTotal = 0x04F,
    kOutMap = 0x050, kScissor = 0x065, kViewXY = 0x068, kDepthMap = 0x06D, kTexConfig = 0x080, kTevBuffer = 0x0E0,
    kTevBufferColor = 0x0FD, kColorOp = 0x100, kBlend = 0x101, kBlendColor = 0x103, kAlphaTest = 0x104,
    kDepthColorMask = 0x107, kColorWrite = 0x113, kDepthWrite = 0x115, kDepthFormat = 0x116, kColorFormat = 0x117,
    kDepthAddr = 0x11C, kColorAddr = 0x11D, kFbSize = 0x11E, kAttribBase = 0x200, kAttribFmtLo = 0x201,
    kAttribFmtHi = 0x202, kLoaders = 0x203, kIndex = 0x227, kCount = 0x228, kGeoStage = 0x229, kFirst = 0x22A,
    kDrawArrays = 0x22E, kDrawElements = 0x22F, kFixedIndex = 0x232, kJumpSize = 0x238, kJumpAddr = 0x23A,
    kJump = 0x23C, kInputs = 0x242, kTopology = 0x25E, kRestart = 0x25F, kVsBool = 0x2B0, kVsInt = 0x2B1,
    kVsEntry = 0x2BA, kVsInMap = 0x2BB, kVsOutMask = 0x2BD, kVsUniformIndex = 0x2C0, kVsCodeIndex = 0x2CB,
    kVsSwizzleIndex = 0x2D5,
};
constexpr int64_t kParallelPixels = 1024;  // a smaller triangle is drawn on one thread, cheaper than waking the others
constexpr size_t kParallelVertices = 32;   // the same for a draw's vertices
const uint32_t kTevStage[6] = {0xC0, 0xC8, 0xD0, 0xD8, 0xF0, 0xF8};
// per texture unit: border, size, parameters, address, format
const uint32_t kTexRegs[3][5] = {{0x81, 0x82, 0x83, 0x85, 0x8E}, {0x91, 0x92, 0x93, 0x95, 0x96}, {0x99, 0x9A, 0x9B, 0x9D, 0x9E}};

struct Rgba8 { int c[4]; };
Rgba8 Unpack(uint32_t v) { return {{int(v & 0xFF), int(v >> 8 & 0xFF), int(v >> 16 & 0xFF), int(v >> 24)}}; }
uint32_t Pack(const Rgba8& v) {
    auto k = [](int x) { return uint32_t(std::clamp(x, 0, 255)); };
    return k(v.c[0]) | k(v.c[1]) << 8 | k(v.c[2]) << 16 | k(v.c[3]) << 24;
}

bool Compare(uint32_t func, float a, float b) {
    switch (func & 7) {
    case 0: return false;
    case 1: return true;
    case 2: return a == b;
    case 3: return a != b;
    case 4: return a < b;
    case 5: return a <= b;
    case 6: return a > b;
    default: return a >= b;
    }
}

// a coordinate through a wrap mode, texels
int Wrap(int i, int size, uint32_t mode) {
    if ((mode & 2) && !(size & (size - 1))) return mode & 1 ? ((i & size) ? ~i : i) & (size - 1) : i & (size - 1);  // the same, no division
    switch (mode & 3) {
    case 2: return ((i % size) + size) % size;  // repeat
    case 3: {                                    // mirrored repeat
        int m = ((i % (2 * size)) + 2 * size) % (2 * size);
        return m < size ? m : 2 * size - 1 - m;
    }
    default: return std::clamp(i, 0, size - 1);  // to the edge (and the border, sampled apart)
    }
}
} // namespace

/// Runs a job on the calling thread and on helpers at once, for the rasterizer's rows: Run(f) calls f(part, parts)
/// once for each part and returns when all are done. Helpers spin a little before they sleep, as triangles come
/// in quick succession.
struct Pica::Pool {
    Pool() : parts(int(std::clamp(std::thread::hardware_concurrency(), 1u, 8u))) {
        for (int i = 1; i < parts; ++i) threads.emplace_back([this, i] { Help(i); });
    }
    ~Pool() {
        { std::lock_guard<std::mutex> l(m); quit = true; ++epoch; }
        wake.notify_all();
        for (auto& t : threads) t.join();
    }
    template <class F> void Run(F& f) {
        const std::function<void(int, int)> call = [&f](int part, int n) { f(part, n); };
        { std::lock_guard<std::mutex> l(m); job = &call; left = parts - 1; ++epoch; }
        wake.notify_all();
        f(0, parts);
        for (int spin = 0; left.load() != 0 && spin < kSpins; ++spin) std::this_thread::yield();
        std::unique_lock<std::mutex> l(m);
        done.wait(l, [&] { return left.load() == 0; });
    }

private:
    static constexpr int kSpins = 2000;
    void Help(int part) {
        for (uint64_t seen = 0;;) {
            for (int spin = 0; epoch.load() == seen && spin < kSpins; ++spin) std::this_thread::yield();
            std::unique_lock<std::mutex> l(m);
            wake.wait(l, [&] { return epoch.load() != seen; });
            seen = epoch.load();
            if (quit) return;
            const auto* f = job;
            l.unlock();
            (*f)(part, parts);
            if (left.fetch_sub(1) == 1) { std::lock_guard<std::mutex> g(m); done.notify_one(); }
        }
    }
    const int parts;
    std::vector<std::thread> threads;
    std::mutex m;
    std::condition_variable wake, done;
    const std::function<void(int, int)>* job = nullptr;
    std::atomic<uint64_t> epoch{0};
    std::atomic<int> left{0};
    bool quit = false;
};

Pica::Pica(Host host) : host_(std::move(host)) { Reset(); }
Pica::~Pica() = default;

void Pica::Reset() {
    std::memset(regs, 0, sizeof regs);
    for (auto& f : fixed_) { f[0] = f[1] = f[2] = 0; f[3] = 1; }
    fixed_count_ = immediate_count_ = 0;
    strip_count_ = strip_slot_ = list_count_ = 0;
    for (Movie& m : movies_) m = Movie();
}

void Pica::MoviePicture(uint32_t paddr, uint32_t format, int w, int h) {
    // oldest first: this address's earlier picture and the empty slots go, then the oldest when all four are taken
    Movie* end = std::remove_if(movies_, movies_ + 4, [&](const Movie& m) { return !m.w || m.paddr == paddr; });
    if (end == movies_ + 4) end = std::move(movies_ + 1, movies_ + 4, movies_);
    *end = Movie{paddr, format, w, h};
    std::fill(end + 1, movies_ + 4, Movie());
}

bool Pica::MovieAt(int unit, int* w, int* h) const {
    const uint32_t* r = kTexRegs[unit];
    const uint32_t size = regs[r[1]], paddr = (regs[r[3]] & 0x0FFFFFFF) << 3, format = regs[r[4]] & 0xF;
    for (const Movie& m : movies_)
        if (m.w && m.paddr == paddr && m.format == format && m.w <= int(size >> 16 & 0x7FF) && m.h <= int(size & 0x7FF))
            return *w = m.w, *h = m.h, true;
    return false;
}

void Pica::RunList(uint32_t paddr, uint32_t size) {
    ++stats.lists;
    ++generation_;
    state_dirty = true;  // the CPU may have written textures since
    std::vector<uint32_t> words;
    // the bound only ends a list that jumps in circles: a busy scene of Apocalypse follows more than 256
    for (int jumps = 0; jumps < 65536; ++jumps) {
        const uint8_t* p = host_(paddr, size);
        if (!p || size < 8) return;
        words.assign(size / 4, 0);
        std::memcpy(words.data(), p, words.size() * 4);
        jump_ = false;
        for (size_t i = 0; i + 1 < words.size() && !jump_;) {
            const uint32_t data = words[i], header = words[i + 1];
            i += 2;
            uint32_t id = header & 0xFFFF;
            const uint32_t mask = header >> 16 & 0xF, extra = header >> 20 & 0xFF;
            const bool consecutive = header >> 31;
            if (id >= 0x300) return;  // out of step with the list: nothing real lives there
            Write(id, data, mask);
            for (uint32_t k = 0; k < extra && i < words.size(); ++k) {
                if (consecutive) ++id;
                if (id >= 0x300) return;
                Write(id, words[i++], mask);
            }
            if (extra & 1) ++i;  // commands are padded to 8 bytes
        }
        if (!jump_) return;
        paddr = jump_addr_;
        size = jump_size_;
    }
}

void Pica::Write(uint32_t id, uint32_t value, uint32_t mask) {
    uint32_t m = 0;
    for (int b = 0; b < 4; ++b)
        if (mask >> b & 1) m |= 0xFFu << (8 * b);
    value = regs[id] = (regs[id] & ~m) | (value & m);
    if (id < 0x200) state_dirty = true;  // the pixel stage's registers; the vertex stage's are above
    switch (id) {
    case kDrawArrays: Draw(false); break;
    case kDrawElements: Draw(true); break;
    case kFixedIndex: fixed_count_ = 0; immediate_count_ = 0; break;
    case 0x233: case 0x234: case 0x235: FixedAttribute(value); break;
    case kJump: case kJump + 1: {
        const uint32_t c = id - kJump;
        jump_ = true;
        jump_addr_ = (regs[kJumpAddr + c] & 0x1FFFFFFF) << 3;
        jump_size_ = (regs[kJumpSize + c] & 0x1FFFFF) << 3;
        break;
    }
    case kRestart: strip_count_ = strip_slot_ = list_count_ = 0; break;
    case 0x0E8: case 0x0E9: case 0x0EA: case 0x0EB: case 0x0EC: case 0x0ED: case 0x0EE: case 0x0EF: {
        // fog table: the factor in 0.11 above a 13-bit signed step to the next entry
        float* e = fog_table_[regs[0x0E6] % 128];
        e[0] = float(value >> 13 & 0x7FF) / 2048.0f;
        e[1] = float(int32_t(value << 19) >> 19) / 2048.0f;
        regs[0x0E6]++;
        break;
    }
    case 0x1C8: case 0x1C9: case 0x1CA: case 0x1CB: case 0x1CC: case 0x1CD: case 0x1CE: case 0x1CF: light_tables_.Write(regs, value); break;
    case kVsBool: vs.b = uint16_t(value); break;
    case kVsInt: case kVsInt + 1: case kVsInt + 2: case kVsInt + 3:
        for (int c = 0; c < 4; ++c) vs.i[id - kVsInt][c] = uint8_t(value >> (8 * c));
        break;
    case kVsUniformIndex: vs.uniform_at = value & 0xFF; vs.uniform_f32 = value >> 31; vs.uniform_words = 0; break;
    case kVsCodeIndex: vs.code_at = value & 511; break;
    case kVsSwizzleIndex: vs.swizzle_at = value & 127; break;
    default:
        if (id > kVsUniformIndex && id <= kVsUniformIndex + 8) {
            vs.staging[vs.uniform_words++] = value;
            if (vs.uniform_words < (vs.uniform_f32 ? 4u : 3u)) break;
            vs.uniform_words = 0;
            float v[4];
            const uint32_t* w = vs.staging;
            if (vs.uniform_f32) {
                for (int c = 0; c < 4; ++c) std::memcpy(&v[3 - c], &w[c], 4);  // w, z, y, x
            } else {
                v[3] = F24(w[0] >> 8);
                v[2] = F24((w[0] & 0xFF) << 16 | w[1] >> 16);
                v[1] = F24((w[1] & 0xFFFF) << 8 | w[2] >> 24);
                v[0] = F24(w[2]);
            }
            if (vs.uniform_at < 96) std::memcpy(vs.f[vs.uniform_at], v, 16);
            ++vs.uniform_at;
        } else if (id > kVsCodeIndex && id <= kVsCodeIndex + 8) {
            vs.code[vs.code_at++ & 511] = value;
        } else if (id > kVsSwizzleIndex && id <= kVsSwizzleIndex + 8) {
            vs.swizzle[vs.swizzle_at++ & 127] = value;
        }
    }
}

void Pica::FixedAttribute(uint32_t word) {
    fixed_words_[fixed_count_++] = word;
    if (fixed_count_ < 3) return;
    fixed_count_ = 0;
    const uint32_t* w = fixed_words_;
    const float v[4] = {F24(w[2]), F24((w[1] & 0xFFFF) << 8 | w[2] >> 24), F24((w[0] & 0xFF) << 16 | w[1] >> 16), F24(w[0] >> 8)};
    const uint32_t index = regs[kFixedIndex] & 0xF;
    if (index != 0xF) {
        std::memcpy(fixed_[index], v, 16);
        regs[kFixedIndex] = (regs[kFixedIndex] & ~0xFu) | ((index + 1) & 0xF);
        return;
    }
    // immediate mode: attributes in order, each full set one vertex
    std::memcpy(immediate_[immediate_count_], v, 16);
    if (++immediate_count_ < (regs[kInputs] & 0xF) + 1) return;
    immediate_count_ = 0;
    float r[kShaderRegs][4] = {};
    const uint64_t map = regs[kVsInMap] | uint64_t(regs[kVsInMap + 1]) << 32;
    for (uint32_t a = 0; a <= (regs[kInputs] & 0xF); ++a) std::memcpy(r[map >> (4 * a) & 0xF], immediate_[a], 16);
    if (skip_draws || skipping_) return;
    NoteMissing();
    program_.Load(vs);
    std::memcpy(r[0x20], vs.f, sizeof vs.f);
    Vertex vx;
    if (!Shade(r, &vx)) { ++stats.unknown; stats.missing |= kMissingShaderLimit; }
    Assemble(vx);
}

void Pica::LoadVertex(uint32_t index, float in[16][4]) const {
    float attr[12][4];
    for (int a = 0; a < 12; ++a) std::memcpy(attr[a], fixed_[a], 16);
    const uint32_t base = (regs[kAttribBase] & 0x1FFFFFFE) << 3;
    const uint64_t formats = regs[kAttribFmtLo] | uint64_t(regs[kAttribFmtHi] & 0xFFFF) << 32;
    const uint32_t fixed = regs[kAttribFmtHi] >> 16 & 0xFFF;
    static const uint32_t kSize[4] = {1, 1, 2, 4};
    for (uint32_t l = 0; l < 12; ++l) {
        const uint32_t* r = regs + kLoaders + 3 * l;
        const uint32_t comps = r[2] >> 28, stride = r[2] >> 16 & 0xFF;
        if (!comps) continue;
        const uint64_t order = r[1] | uint64_t(r[2] & 0xFFFF) << 32;
        const uint32_t start = base + r[0] + index * stride;
        uint32_t offset = 0;
        for (uint32_t c = 0; c < comps; ++c) {
            const uint32_t a = order >> (4 * c) & 0xF;
            if (a >= 12) { offset = ((offset + 3) & ~3u) + (a - 11) * 4; continue; }  // padding
            const uint32_t f = formats >> (4 * a) & 0xF, type = f & 3, n = (f >> 2) + 1, size = kSize[type];
            offset = (offset + size - 1) & ~(size - 1);
            const uint8_t* p = (fixed >> a & 1) ? nullptr : host_(start + offset, n * size);
            offset += n * size;
            if (!p) continue;
            float v[4] = {0, 0, 0, 1};
            for (uint32_t k = 0; k < n; ++k) {
                switch (type) {
                case 0: v[k] = float(int8_t(p[k])); break;
                case 1: v[k] = float(p[k]); break;
                case 2: { int16_t s; std::memcpy(&s, p + 2 * k, 2); v[k] = float(s); break; }
                default: std::memcpy(&v[k], p + 4 * k, 4);
                }
            }
            std::memcpy(attr[a], v, 16);
        }
    }
    const uint64_t map = regs[kVsInMap] | uint64_t(regs[kVsInMap + 1]) << 32;
    for (uint32_t a = 0; a <= (regs[kInputs] & 0xF) && a < 12; ++a) std::memcpy(in[map >> (4 * a) & 0xF], attr[a], 16);
}

bool Pica::Shade(float (*r)[4], Vertex* v) const {
    const bool ok = program_.Run(vs, regs[kVsEntry] & 0xFFFF, r);
    Output(r + kShaderOut, v);
    return ok;
}

void Pica::Output(const float (*out)[4], Vertex* v) const {
    float sem[24] = {};
    const uint32_t mask = regs[kVsOutMask], total = regs[kOutTotal] & 7;
    for (uint32_t i = 0, k = 0; i < 16 && k < total; ++i) {
        if (!(mask >> i & 1)) continue;
        const uint32_t m = regs[kOutMap + k++];
        for (int c = 0; c < 4; ++c) {
            const uint32_t s = m >> (8 * c) & 0x1F;
            if (s < 24) sem[s] = out[i][c];
        }
    }
    std::memcpy(v->pos, sem, 16);
    for (int c = 0; c < 4; ++c) v->color[c] = std::min(std::fabs(sem[8 + c]), 1.0f);  // as the PICA saturates them
    v->uv[0][0] = sem[12]; v->uv[0][1] = sem[13];
    v->uv[1][0] = sem[14]; v->uv[1][1] = sem[15];
    v->uv[2][0] = sem[22]; v->uv[2][1] = sem[23];
    v->uv0w = sem[16];
    std::memcpy(v->quat, sem + 4, 16);
    std::memcpy(v->view, sem + 18, 12);
}

void Pica::Draw(bool indexed) {
    ++stats.draws;
    strip_count_ = strip_slot_ = list_count_ = 0;
    if (skip_draws || skipping_) return;
    NoteMissing();
    for (int u = 0; u < 3; ++u) {
        const uint32_t* r = kTexRegs[u];
        const uint32_t params = regs[r[2]], size = regs[r[1]];
        if ((regs[kTexConfig] >> u & 1) && (u || !(params >> 28 & 7)) &&
            (TextureLevels(int(size >> 16 & 0x7FF), int(size & 0x7FF), regs[r[2] + 1]) > 1 || (params >> 1 & 1) != (params >> 2 & 1))) {
            ++stats.mipmapped;
            break;
        }
    }
    if ((regs[kGeoStage] & 3) == 2) { ++stats.unknown; stats.missing |= kMissingGeometry; return; }  // a geometry shader
    const uint32_t count = regs[kCount], base = (regs[kAttribBase] & 0x1FFFFFFE) << 3;
    const bool wide = regs[kIndex] >> 31;
    const uint32_t indices = base + (regs[kIndex] & 0x0FFFFFFF);
    const uint8_t* ip = indexed ? host_(indices, count * (wide ? 2 : 1)) : nullptr;
    if (indexed && !ip) return;
    // each distinct vertex shaded once, on several threads when there are many, then assembled in order
    std::vector<uint32_t> unique, slots(count);
    if (indexed) {
        if (slot_of_.empty()) slot_of_.assign(0x10000, ~0u);  // index -> its place in `unique`, ~0 for none yet
        for (uint32_t i = 0; i < count; ++i) {
            const uint32_t index = wide ? uint32_t(ip[2 * i] | ip[2 * i + 1] << 8) : ip[i];
            if (slot_of_[index] == ~0u) { slot_of_[index] = uint32_t(unique.size()); unique.push_back(index); }
            slots[i] = slot_of_[index];
        }
        for (uint32_t index : unique) slot_of_[index] = ~0u;
    } else {
        unique.resize(count);
        for (uint32_t i = 0; i < count; ++i) unique[i] = slots[i] = i;
        for (uint32_t& index : unique) index += regs[kFirst];
    }
    program_.Load(vs);

    // the attribute loaders read straight from memory, each found once for the draw's range of indices (LoadVertex
    // looks every attribute of every vertex up); LoadVertex itself where a loader's range is not all there
    struct Source { const uint8_t* p; uint32_t stride, attr, type, n; };
    Source sources[12 * 12];
    int nsources = 0;
    bool direct = !unique.empty();
    uint32_t lo = ~0u, hi = 0;
    {
        for (uint32_t index : unique) { lo = std::min(lo, index); hi = std::max(hi, index); }
        const uint64_t formats = regs[kAttribFmtLo] | uint64_t(regs[kAttribFmtHi] & 0xFFFF) << 32;
        const uint32_t fixed = regs[kAttribFmtHi] >> 16 & 0xFFF;
        static const uint32_t kSize[4] = {1, 1, 2, 4};
        for (uint32_t l = 0; l < 12 && direct; ++l) {
            const uint32_t* r = regs + kLoaders + 3 * l;
            const uint32_t comps = r[2] >> 28, stride = r[2] >> 16 & 0xFF;
            if (!comps) continue;
            const uint64_t order = r[1] | uint64_t(r[2] & 0xFFFF) << 32;
            uint32_t offset = 0;
            for (uint32_t c = 0; c < comps; ++c) {
                const uint32_t a = order >> (4 * c) & 0xF;
                if (a >= 12) { offset = ((offset + 3) & ~3u) + (a - 11) * 4; continue; }  // padding
                const uint32_t f = formats >> (4 * a) & 0xF, type = f & 3, n = (f >> 2) + 1, size = kSize[type];
                offset = (offset + size - 1) & ~(size - 1);
                if (!(fixed >> a & 1)) {
                    const uint32_t first = base + r[0] + lo * stride + offset;
                    const uint8_t* p = host_(first, (hi - lo) * stride + n * size);
                    if (!p) { direct = false; break; }
                    sources[nsources++] = {p, stride, a, type, n};
                }
                offset += n * size;
            }
        }
    }
    const uint64_t in_map = regs[kVsInMap] | uint64_t(regs[kVsInMap + 1]) << 32;
    auto load = [&](uint32_t index, float in[16][4]) {
        if (!direct) { LoadVertex(index, in); return; }
        float attr[12][4];
        std::memcpy(attr, fixed_, sizeof attr);
        for (int k = 0; k < nsources; ++k) {
            const Source& src = sources[k];
            const uint8_t* p = src.p + size_t(index - lo) * src.stride;
            float* v = attr[src.attr];
            v[0] = 0; v[1] = 0; v[2] = 0; v[3] = 1;
            for (uint32_t i = 0; i < src.n; ++i) {
                switch (src.type) {
                case 0: v[i] = float(int8_t(p[i])); break;
                case 1: v[i] = float(p[i]); break;
                case 2: { int16_t h; std::memcpy(&h, p + 2 * i, 2); v[i] = float(h); break; }
                default: std::memcpy(&v[i], p + 4 * i, 4);
                }
            }
        }
        for (uint32_t a = 0; a <= (regs[kInputs] & 0xF) && a < 12; ++a) std::memcpy(in[in_map >> (4 * a) & 0xF], attr[a], 16);
    };
    std::vector<Vertex> shaded(unique.size());
    std::atomic<uint64_t> failed{0};
    // kShaderLanes vertices at a time (ShaderProgram::RunBatch), one by one where they cannot run together
    auto shade = [&](int part, int parts) {
        const uint32_t entry = regs[kVsEntry] & 0xFFFF;
        const size_t n = unique.size();
        ShaderBatch b;
        for (int q = 0x20; q < 0x80; ++q)
            for (int c = 0; c < 4; ++c)
                for (int l = 0; l < kShaderLanes; ++l) b.r[q][c][l] = vs.f[q - 0x20][c];
        float r[kShaderRegs][4];
        std::memcpy(r[0x20], vs.f, sizeof vs.f);
        for (size_t k0 = size_t(part) * kShaderLanes; k0 < n; k0 += size_t(parts) * kShaderLanes) {
            std::memset(b.r, 0, sizeof b.r[0] * 0x20);  // inputs not loaded and temporaries start at 0, as do outputs
            std::memset(b.r[kShaderOut], 0, sizeof b.r[0] * 16);
            for (int l = 0; l < kShaderLanes; ++l) {  // a short last batch repeats its last vertex
                float in[16][4] = {};
                load(unique[std::min(k0 + size_t(l), n - 1)], in);
                for (int q = 0; q < 16; ++q)
                    for (int c = 0; c < 4; ++c) b.r[q][c][l] = in[q][c];
            }
            const bool together = program_.RunBatch(vs, entry, b);
            for (size_t k = k0; k < std::min(k0 + kShaderLanes, n); ++k) {
                if (together) {
                    float out[16][4];
                    for (int q = 0; q < 16; ++q)
                        for (int c = 0; c < 4; ++c) out[q][c] = b.r[kShaderOut + q][c][k - k0];
                    Output(out, &shaded[k]);
                    continue;
                }
                std::memset(r, 0, 0x20 * 16);
                std::memset(r[kShaderOut], 0, 16 * 16);
                load(unique[k], r);
                if (!Shade(r, &shaded[k])) ++failed;
            }
        }
    };
    if (unique.size() < kParallelVertices) shade(0, 1);
    else {
        if (!pool_) pool_ = std::make_unique<Pool>();
        pool_->Run(shade);
    }
    stats.unknown += uint32_t(failed);
    if (failed) stats.missing |= kMissingShaderLimit;
    for (uint32_t i = 0; i < count; ++i) Assemble(shaded[slots[i]]);
}

std::string MissingNames(uint32_t bits) {
    static const char* const kNames[] = {"lighting", "fog", "gas", "stencil", "procedural-texture", "cube/shadow/projection-texture",
                                         "logic-op", "geometry-shader", "long-vertex-shader"};
    std::string out;
    for (int i = 0; i < 9; ++i)
        if (bits >> i & 1) out += (out.empty() ? "" : " ") + std::string(kNames[i]);
    return out;
}

void Pica::NoteMissing() {
    uint32_t m = 0;
    if ((regs[kTevBuffer] & 7) == 7) m |= kMissingGas;
    if (regs[0x105] & 1) m |= kMissingStencil;
    if (regs[kTexConfig] >> 3 & 1) m |= kMissingProcTex;
    if (!(regs[kColorOp] >> 8 & 1) && (regs[0x102] & 0xF) != 3) m |= kMissingLogicOp;  // logic ops instead of blending
    stats.missing |= m;
}

void Pica::Assemble(const Vertex& v) {
    const uint32_t topology = regs[kTopology] >> 8 & 3;
    if (topology == 0 || topology == 3) {  // list (3: a geometry shader's, also a list)
        list_[list_count_++] = v;
        if (list_count_ == 3) { list_count_ = 0; Triangle(list_[0], list_[1], list_[2]); }
        return;
    }
    if (strip_count_ >= 2) Triangle(strip_[0], strip_[1], v);
    strip_[strip_slot_] = v;
    ++strip_count_;
    strip_slot_ = topology == 1 ? strip_slot_ ^ 1 : 1;  // a strip alternates, a fan keeps its first
}

void Pica::Triangle(const Vertex& a, const Vertex& b, const Vertex& c) {
    // clipped to w > 0 and -w <= z <= 0, the volume the PICA draws; x and y are left to the scissor
    auto dist = [](const Vertex& v, int plane) {
        return plane == 0 ? v.pos[3] - 1e-5f : plane == 1 ? -v.pos[2] : v.pos[2] + v.pos[3];
    };
    auto held = [](Vertex v) {  // 2D on the near or far plane misses it only by rounding
        const float zw = v.pos[2] / v.pos[3];
        if (zw > 0 && zw < 1e-6f) v.pos[2] = 0;
        else if (zw < -1 && zw > -1.00001f) v.pos[2] = -v.pos[3];
        return v;
    };
    {  // most triangles are inside: drawn as they are, without the polygon lists
        const Vertex t[3] = {held(a), held(b), held(c)};
        bool inside = true;
        for (int plane = 0; plane < 3 && inside; ++plane)
            for (const Vertex& v : t) inside = inside && dist(v, plane) >= 0;
        if (inside) { Rasterize(t); return; }
    }
    std::vector<Vertex> poly = {held(a), held(b), held(c)}, next;
    for (int plane = 0; plane < 3 && !poly.empty(); ++plane) {
        next.clear();
        for (size_t i = 0; i < poly.size(); ++i) {
            const Vertex &p = poly[i], &q = poly[(i + 1) % poly.size()];
            const float dp = dist(p, plane), dq = dist(q, plane);
            if (dp >= 0) next.push_back(p);
            if ((dp >= 0) != (dq >= 0)) {
                const float t = dp / (dp - dq);
                Vertex m;
                auto lerp = [t](const float* x, const float* y, float* o, int n) { for (int k = 0; k < n; ++k) o[k] = x[k] + (y[k] - x[k]) * t; };
                lerp(p.pos, q.pos, m.pos, 4);
                lerp(p.color, q.color, m.color, 4);
                lerp(&p.uv[0][0], &q.uv[0][0], &m.uv[0][0], 6);
                lerp(&p.uv0w, &q.uv0w, &m.uv0w, 8);  // and the quaternion and view vector after it
                next.push_back(m);
            }
        }
        poly.swap(next);
    }
    for (size_t i = 1; i + 1 < poly.size(); ++i) {
        const Vertex t[3] = {poly[0], poly[i], poly[i + 1]};
        Rasterize(t);
    }
}

// decoded textures' ids, across every Pica: a host GPU's cache outlives the Pica it drew for (a new one, the tests)
static std::atomic<uint64_t> g_decodes{0};

Pica::Texture Pica::Bind(int unit) {
    const uint32_t* r = kTexRegs[unit];
    Texture t;
    const uint32_t size = regs[r[1]];
    t.params = regs[r[2]];
    const uint32_t format = regs[r[4]] & 0xF;
    t.border = regs[r[0]];
    t.h = int(size & 0x7FF);
    t.w = int(size >> 16 & 0x7FF);
    const int bits = TexelBits(format);
    if (!t.w || !t.h || !bits) return t;
    const uint32_t type = unit == 0 ? t.params >> 28 & 7 : kTex2D;
    const bool cube = type == kTexCube || type == kTexShadowCube;
    const uint32_t paddr = (regs[r[3]] & 0x0FFFFFFF) << 3;
    t.lod = regs[r[2] + 1];
    // shortcut: shadow textures are read at their first level, as the console's soft shadows always filter it
    int levels = type == kTexShadow2D || type == kTexShadowCube ? 1 : TextureLevels(t.w, t.h, t.lod);
    // each face's bytes, its levels after the first
    uint32_t bytes = uint32_t(TextureLevelOffset(t.w, t.h, levels) * uint32_t(bits) / 8);
    // a cube map's six faces, stacked in one picture from +x down (rows face * h on); faces 1-5 share bits 22-27 of
    // the first face's address
    uint32_t faces[6] = {paddr};
    if (cube)
        for (int f = 1; f < 6; ++f) faces[f] = ((regs[0x85] & 0x0FC00000) | (regs[0x85 + f] & 0x3FFFFF)) << 3;
    const int count = cube ? 6 : 1;
    if (!cube && backend && backend->DrawnTexture(paddr, format, &t)) return t;
    const uint8_t* data[6] = {};
    for (int f = 0; f < count; ++f) {
        SyncMemory(faces[f], bytes);  // a texture the host GPU drew
        if (!(data[f] = host_(faces[f], bytes)) && levels > 1) {  // levels past the end of memory: the first alone
            levels = 1, bytes = uint32_t(t.w) * uint32_t(t.h) * uint32_t(bits) / 8, f = -1;
            continue;
        }
        if (!data[f]) return t;
    }
    stats.texture_formats |= 1u << format;
    if (on_texture) for (int f = 0; f < count; ++f) on_texture(faces[f], t.w, t.h, format, data[f]);
    const uint64_t key = uint64_t(paddr) << 26 | uint64_t(t.w) << 15 | uint64_t(t.h) << 4 | format | uint64_t(cube) << 60 |
                         uint64_t(levels - 1) << 61;
    // shortcut: all go when full, a size cap if memory shows. Only at a draw's first enabled unit (draws bind 0, 1, 2 in
    // order): a lower unit's texels are still to be sampled, so the cache may run two over until the next draw.
    const bool first = !(regs[kTexConfig] & ((1u << unit) - 1));
    if (first && decoded_.size() >= 256 && !decoded_.count(key)) decoded_.clear();
    Decoded& d = decoded_[key];
    if (d.checked != generation_) {
        bool same = d.raw.size() == bytes * uint32_t(count);
        for (int f = 0; f < count && same; ++f) same = std::memcmp(d.raw.data() + size_t(f) * bytes, data[f], bytes) == 0;
        if (!same) {
            d.raw.resize(size_t(bytes) * size_t(count));
            d.texels.resize(TextureLevelOffset(t.w, t.h, levels) * size_t(count));
            for (int f = 0; f < count; ++f) std::memcpy(d.raw.data() + size_t(f) * bytes, data[f], bytes);
            // level by level, the faces stacked in each (level k: w >> k wide, count * h >> k high)
            for (int k = 0; k < levels; ++k) {
                const int lw = t.w >> k, lh = t.h >> k;
                const size_t at = TextureLevelOffset(t.w, t.h, k);
                for (int f = 0; f < count; ++f) {
                    const uint8_t* in = data[f] + at * size_t(bits) / 8;
                    uint32_t* out = d.texels.data() + at * size_t(count) + size_t(f) * size_t(lw) * size_t(lh);
                    for (int y = 0; y < lh; ++y)  // upright: stored from the bottom up
                        for (int x = 0; x < lw; ++x) out[size_t(y) * size_t(lw) + size_t(x)] = DecodeTexel(format, in, uint32_t(lw), uint32_t(x), uint32_t(lh - 1 - y));
                }
            }
            // shortcut: HD packs replace 2D textures only, cube maps and shadow textures are the game's
            d.hd = replace_texture && type != kTexShadow2D && !cube ? replace_texture(format, t.w, t.h, data[0], d.texels.data()) : nullptr;
            d.id = ++g_decodes;
        }
        d.paddr = paddr;
        d.checked = generation_;
    }
    t.h *= count;
    t.texels = d.texels.data();
    t.id = d.id;
    t.levels = levels;
    if (d.hd && d.hd->ready.load(std::memory_order_acquire)) {  // sampled at its own size: the coordinates are fractions
        t.texels = d.hd->texels.data();
        t.w = d.hd->w;
        t.h = d.hd->h;
        t.levels = 1;  // shortcut: the software samples a replacement's one level; the GPU makes its own mips
        t.id |= BoundTexture::kReplaced;  // another picture than the original's under the same decode
    }
    return t;
}

uint32_t Pica::Sample(const Texture& tex, float s, float t, int face, int64_t shadow_z, float lod) {
    if (!tex.texels) return 0;
    const uint32_t params = tex.params;
    const bool linear = lod > 0 ? params >> 2 & 1 : params >> 1 & 1;  // the min filter, else the mag filter
    if (tex.levels < 2) return SampleLevel(tex, 0, linear, s, t, face, shadow_z);
    const float level = TextureLevel(lod, tex.lod, tex.levels);
    if (!(params >> 24 & 1)) return SampleLevel(tex, int(level + 0.5f), linear, s, t, face, shadow_z);  // the nearest level
    // between the two nearest levels, in 1/256ths as the bilinear filter
    const int k = int(level), a = int((level - float(k)) * 256);
    const uint32_t c0 = SampleLevel(tex, k, linear, s, t, face, shadow_z);
    if (!a) return c0;
    const Rgba8 p = Unpack(c0), q = Unpack(SampleLevel(tex, k + 1, linear, s, t, face, shadow_z));
    Rgba8 o;
    for (int c = 0; c < 4; ++c) o.c[c] = (p.c[c] * (256 - a) + q.c[c] * a + 128) >> 8;
    return Pack(o);
}

uint32_t Pica::SampleLevel(const Texture& tex, int level, bool linear, float s, float t, int face, int64_t shadow_z) {
    // a cube map: face `face` of the six stacked; a shadow texture: each texel tested against shadow_z
    const int w = tex.w >> level, h = face >= 0 ? (tex.h >> level) / 6 : tex.h >> level;
    const size_t first = TextureLevelOffset(tex.w, tex.h, level) + (face >= 0 ? size_t(face) * size_t(h) * size_t(w) : 0);
    const bool shadow = shadow_z >= 0;
    const uint32_t params = tex.params;
    const uint32_t ws = params >> 12 & 7, wt = params >> 8 & 7;
    // a coordinate through its wrap mode, each once; -1 off a texture clamped to the border, whose color it reads
    // (a shadow texture is lit there)
    auto wrap = [](int i, int size, uint32_t mode) { return (mode & 3) == 1 && (i < 0 || i >= size) ? -1 : Wrap(i, size, mode); };
    auto texel = [&](int x, int y) {
        if (shadow) return x < 0 || y < 0 ? 0xFFFFFFFFu : ShadowTest(tex.texels[first + size_t(y) * size_t(w) + size_t(x)], shadow_z) * 0x01010101u;
        return x < 0 || y < 0 ? tex.border : tex.texels[first + size_t(y) * size_t(w) + size_t(x)];
    };
    const float u = s * float(w), v = t * float(h);
    // shortcut: shadow textures are always filtered (as the console's soft shadows), whatever their filter says
    if (!linear && !shadow) return texel(wrap(int(std::floor(u)), w, ws), wrap(int(std::floor(v)), h, wt));  // nearest
    const float fu = u - 0.5f, fv = v - 0.5f;
    const int x0 = int(std::floor(fu)), y0 = int(std::floor(fv));
    const int ax = int((fu - float(x0)) * 256), ay = int((fv - float(y0)) * 256);
    const int xa = wrap(x0, w, ws), xb = wrap(x0 + 1, w, ws), ya = wrap(y0, h, wt), yb = wrap(y0 + 1, h, wt);
    const Rgba8 p[4] = {Unpack(texel(xa, ya)), Unpack(texel(xb, ya)), Unpack(texel(xa, yb)), Unpack(texel(xb, yb))};
    Rgba8 o;
    for (int c = 0; c < 4; ++c) {
        const int top = p[0].c[c] * (256 - ax) + p[1].c[c] * ax, bottom = p[2].c[c] * (256 - ax) + p[3].c[c] * ax;
        o.c[c] = (top * (256 - ay) + bottom * ay + 32768) >> 16;
    }
    return Pack(o);
}

void Pica::Rasterize(const Vertex* v) {
    const uint32_t fb = regs[kFbSize];
    const int width = int(fb & 0x7FF), height = int((fb >> 12 & 0x3FF) + 1);
    // shadow mode: each pixel's depth and density into the color buffer, 4 bytes a pixel (ShadowWrite), nothing else
    const bool shadow_pass = (regs[kColorOp] & 3) == 3;
    const Color format = shadow_pass ? Color::RGBA8 : BufferFormat(regs[kColorFormat] >> 16);
    const int bpp = BytesPerPixel(format);
    const uint32_t color_addr = (regs[kColorAddr] & 0x0FFFFFFF) << 3;
    uint8_t* color = host_(color_addr, uint32_t(width * height * bpp));
    if (!color || width < 8) return;
    const uint32_t depth_format = regs[kDepthFormat] & 3;
    const int dbpp = depth_format == 0 ? 2 : depth_format == 3 ? 4 : 3;
    const uint32_t dcm = regs[kDepthColorMask];
    const bool depth_test = (dcm & 1) && !shadow_pass, depth_write = (dcm >> 12 & 1) && (regs[kDepthWrite] & 3) && !shadow_pass;
    uint8_t* depth = depth_test || depth_write ? host_((regs[kDepthAddr] & 0x0FFFFFFF) << 3, uint32_t(width * height * dbpp)) : nullptr;

    // to the window: y up from the bottom of the buffer, on a sixteenth of a pixel
    auto signed10 = [](uint32_t x) { return float(int32_t(x << 22) >> 22); };
    const float vx = signed10(regs[kViewXY]), vy = signed10(regs[kViewXY] >> 16);
    const float vw = F24(regs[kViewW]), vh = F24(regs[kViewH]);
    const bool flip = !(fb >> 24 & 1);
    struct S { float x, y, z, iw; };
    S s[3];
    for (int i = 0; i < 3; ++i) {
        const float iw = 1.0f / v[i].pos[3];
        float x = vx + (v[i].pos[0] * iw + 1) * vw, y = vy + (v[i].pos[1] * iw + 1) * vh;
        x = std::round(x * 16) / 16;
        y = std::round(y * 16) / 16;
        if (flip) y = float(height) - y;
        s[i] = {x, y, v[i].pos[2] * iw, iw};
    }
    float area = (s[1].x - s[0].x) * (s[2].y - s[0].y) - (s[1].y - s[0].y) * (s[2].x - s[0].x);
    if (area == 0) return;
    const uint32_t cull = regs[kCull] & 3;
    if (cull && ((area > 0) != flip) == (cull == 1)) return;
    // shortcut: a host GPU has no read-modify-write of a 24-bit depth in a color buffer, so shadow passes are drawn
    // here, in memory, and the backend told; upgrade if a scene draws big shadow maps
    if (shadow_pass && backend) SyncMemory(color_addr, uint32_t(width * height * bpp));
    if (backend && !shadow_pass) {
        const float win[3][4] = {{s[0].x, s[0].y, s[0].z, s[0].iw}, {s[1].x, s[1].y, s[1].z, s[1].iw}, {s[2].x, s[2].y, s[2].z, s[2].iw}};
        ++stats.triangles;
        backend->Triangle(*this, v, win);
        return;
    }
    int order[3] = {0, 1, 2};
    if (area < 0) { std::swap(order[1], order[2]); area = -area; }

    int x0 = 0, y0 = 0, x1 = width - 1, y1 = height - 1;
    if ((regs[kScissor] & 3) == 3) {  // inside the rectangle
        x0 = std::max(x0, int(regs[kScissor + 1] & 0x3FF));
        y0 = std::max(y0, int(regs[kScissor + 1] >> 16 & 0x3FF));
        x1 = std::min(x1, int(regs[kScissor + 2] & 0x3FF));
        y1 = std::min(y1, int(regs[kScissor + 2] >> 16 & 0x3FF));
    }
    x0 = std::max(x0, int(std::floor(std::min({s[0].x, s[1].x, s[2].x}))));
    x1 = std::min(x1, int(std::ceil(std::max({s[0].x, s[1].x, s[2].x}))));
    y0 = std::max(y0, int(std::floor(std::min({s[0].y, s[1].y, s[2].y}))));
    y1 = std::min(y1, int(std::ceil(std::max({s[0].y, s[1].y, s[2].y}))));
    if (x0 > x1 || y0 > y1) return;
    ++stats.triangles;

    // edges in sixteenths, exact: a pixel on an edge two triangles share is drawn by one of them
    int64_t X[3], Y[3];
    for (int i = 0; i < 3; ++i) { X[i] = std::llround(s[order[i]].x * 16); Y[i] = std::llround(s[order[i]].y * 16); }
    const float depth_scale = F24(regs[kDepthScale]), depth_offset = F24(regs[kDepthOffset]);
    const bool w_buffer = !(regs[kDepthMap] & 1);

    // the texture combiners' stages, read once
    struct Stage { uint32_t src, op, comb, konst, scale; };
    Stage stages[6];
    for (int i = 0; i < 6; ++i) {
        const uint32_t* r = regs + kTevStage[i];
        stages[i] = {r[0], r[1], r[2], r[3], r[4]};
    }
    // a stage that hands the previous one's output on untouched, and updates no buffer, can be skipped
    bool passthrough[6];
    for (int i = 0; i < 6; ++i) {
        const Stage& st = stages[i];
        passthrough[i] = (st.src & 0xF) == 0xF && (st.src >> 16 & 0xF) == 0xF && (st.op & 0xF00F) == 0 && (st.comb & 0xF000F) == 0
                         && (st.scale & 0x30003) == 0 && !(i < 4 && (regs[kTevBuffer] >> (8 + i) & 0x11));
    }
    bool uses_primary = false;  // else its four divisions a pixel are skipped
    bool uses_fragment = false;  // the fragment lighting colors (sources 1 and 2): else lighting is not worked out
    for (int i = 0; i < 6; ++i)
        for (int k = 0; k < 3 && !passthrough[i]; ++k) {
            // an input the operation ignores (the second and third of a replace) is not read
            auto inputs = [](uint32_t op) { return op == 0 ? 1 : op == 4 || op == 8 || op == 9 ? 3 : 2; };
            const uint32_t rgb = stages[i].src >> (4 * k) & 0xF, alpha = stages[i].src >> (16 + 4 * k) & 0xF;
            for (const uint32_t src : {k < inputs(stages[i].comb & 0xF) ? rgb : 0xFu, k < inputs(stages[i].comb >> 16 & 0xF) ? alpha : 0xFu}) {
                uses_primary |= src < 2;
                uses_fragment |= src == 1 || src == 2;
            }
        }
    const uint32_t tex_config = regs[kTexConfig], update = regs[kTevBuffer];
    const uint32_t alpha_test = regs[kAlphaTest], blend = regs[kBlend];
    const bool blending = regs[kColorOp] >> 8 & 1, write_color = regs[kColorWrite] & 0xF;
    const Rgba8 blend_color = Unpack(regs[kBlendColor]);
    const uint32_t write_mask = dcm >> 8 & 0xF;
    Texture textures[3];
    for (int u = 0; u < 3; ++u)
        if (tex_config >> u & 1) textures[u] = Bind(u);
    const uint32_t type0 = textures[0].params >> 28 & 7, shadow_tex = regs[0x08B];
    Lighting lighting;
    const bool lit = uses_fragment && lighting.Read(regs);  // the title menu leaves lighting on for draws that never read it
    // fog: mixed in after the combiners by the fragment's depth, through the table
    const bool fog = (regs[kTevBuffer] & 7) == 5, fog_flip = regs[kTevBuffer] >> 16 & 1;
    const Rgba8 fog_color = Unpack(regs[0x0E1]);
    int64_t DX[3], DY[3];
    bool tie[3];  // a pixel on the edge is in when the edge is a top or left one
    for (int i = 0; i < 3; ++i) {
        const int j = (i + 1) % 3;
        DX[i] = X[j] - X[i];
        DY[i] = Y[j] - Y[i];
        tie[i] = DY[i] > 0 || (DY[i] == 0 && DX[i] < 0);
    }
    // q and -q are the same orientation, but halfway between them is not: all go to the side of the first one
    Vertex flipped[3] = {v[order[0]], v[order[1]], v[order[2]]};
    for (int k = 1; k < 3 && lit; ++k) {
        float d = 0;
        for (int c = 0; c < 4; ++c) d += flipped[k].quat[c] * flipped[0].quat[c];
        if (d < 0) for (float& c : flipped[k].quat) c = -c;
    }
    const Vertex* w[3] = {&flipped[0], &flipped[1], &flipped[2]};
    // corners that share their quaternion (a flat surface, as the title menu's lit sprites) give every pixel the same
    // normal: worked out once, unless a bump map changes it per pixel
    float normal[3] = {};
    const bool same_normal = lit && !lighting.bump && !std::memcmp(w[0]->quat, w[1]->quat, sizeof w[0]->quat) &&
                             !std::memcmp(w[0]->quat, w[2]->quat, sizeof w[0]->quat);
    if (same_normal) Lighting::Normal(w[0]->quat, normal);
    const S* sv[3] = {&s[order[0]], &s[order[1]], &s[order[2]]};
    // mipmaps and the min filter: a pixel's footprint on the texture, from how its coordinates change a pixel right
    // and a pixel up. The weights l (below) change by constant steps; u = sum(l iw u) / sum(l iw) by
    // (sum(dl iw u) - u sum(dl iw)) / sum(l iw). shortcut: 2D textures only, other types of unit 0 at level 0.
    struct Grad { bool on = false; float ax[2], ay[2], bx, by; } grad[3];
    {
        double tot = 0;
        for (int i = 0; i < 3; ++i) tot += double(DY[i]) * double(X[i]) - double(DX[i]) * double(Y[i]);
        for (int u = 0; u < 3; ++u) {
            const Texture& t = textures[u];
            if (!t.texels || tot == 0 || (t.id & BoundTexture::kReplaced) || (u == 0 && type0 != kTex2D) ||
                (t.levels < 2 && (t.params >> 1 & 1) == (t.params >> 2 & 1)))
                continue;
            const int set = u == 2 && (tex_config >> 13 & 1) ? 1 : u;
            Grad& g = grad[u];
            g = {true, {0, 0}, {0, 0}, 0, 0};
            for (int k = 0; k < 3; ++k) {
                const int i = (k + 1) % 3;  // l[k] is edge i's function over tot
                const float dx = float(-double(DY[i]) * 16 / tot) * sv[k]->iw, dy = float(double(DX[i]) * 16 / tot) * sv[k]->iw;
                g.bx += dx, g.by += dy;
                for (int c = 0; c < 2; ++c) g.ax[c] += dx * w[k]->uv[set][c], g.ay[c] += dy * w[k]->uv[set][c];
            }
        }
    }
    const Rgba8 buffer_color = Unpack(regs[kTevBufferColor]);
    const Rgba8 konst[6] = {Unpack(stages[0].konst), Unpack(stages[1].konst), Unpack(stages[2].konst), Unpack(stages[3].konst),
                            Unpack(stages[4].konst), Unpack(stages[5].konst)};

    // the rows in bands of 4, which the threads take as they get free: each pixel has one owner, which draws it in
    // the triangles' order, so the picture is the same however the bands are shared out
    std::atomic<uint64_t> drawn{0};
    std::atomic<int> next_band{y0 >> 2};
    auto fill = [&](int, int) {
        uint64_t n = 0;
        // the combiners' inputs by source number; without fragment lighting its colors are the vertex's
        Rgba8 primary, tex[3] = {}, prev, buffer, frag[2];
        const Rgba8 black = {{0, 0, 0, 255}}, none = {};
        const Rgba8* source[16];
        for (auto& src : source) src = &none;
        source[0] = source[1] = &primary;
        source[2] = &black;
        source[3] = &tex[0];
        source[4] = &tex[1];
        source[5] = &tex[2];
        source[0xD] = &buffer;
        source[0xF] = &prev;
        for (int band; (band = next_band++) <= y1 >> 2;)
        for (int py = std::max(y0, band * 4); py <= std::min(y1, band * 4 + 3); ++py) {
            // the edge functions stepped along the row; a triangle covers one run of each row
            const int64_t cy = py * 16 + 8, cx0 = x0 * 16 + 8;
            int64_t e[3];
            for (int i = 0; i < 3; ++i) e[i] = DX[i] * (cy - Y[i]) - DY[i] * (cx0 - X[i]);
            bool entered = false;
            for (int px = x0; px <= x1; ++px, e[0] -= DY[0] * 16, e[1] -= DY[1] * 16, e[2] -= DY[2] * 16) {
                if (!((e[0] > 0 || (e[0] == 0 && tie[0])) && (e[1] > 0 || (e[1] == 0 && tie[1])) && (e[2] > 0 || (e[2] == 0 && tie[2])))) {
                    if (entered) break;
                    continue;
                }
                entered = true;
                // e[i] weighs the vertex opposite edge i
                const float tot = float(e[0] + e[1] + e[2]);
                const float l[3] = {float(e[1]) / tot, float(e[2]) / tot, float(e[0]) / tot};
                const float li[3] = {l[0] * sv[0]->iw, l[1] * sv[1]->iw, l[2] * sv[2]->iw};
                const float iw = li[0] + li[1] + li[2];
                auto attr = [&](size_t off) {  // perspective-correct
                    float sum = 0;
                    for (int k = 0; k < 3; ++k) sum += li[k] * *reinterpret_cast<const float*>(reinterpret_cast<const char*>(w[k]) + off);
                    return sum / iw;
                };
                const int row = height - 1 - py;
                const uint32_t off = TiledOffset(uint32_t(px), uint32_t(row), uint32_t(width), 1);

                uint8_t* dp = depth ? depth + size_t(off) * size_t(dbpp) : nullptr;
                uint32_t dz = 0;
                float z = 0;
                if (dp || fog || shadow_pass) {
                    // from one vertex on: a flat triangle's depth is the vertices' own, so what is drawn over it passes "equal"
                    auto linear = [&](float S::*m) { return sv[0]->*m + l[1] * (sv[1]->*m - sv[0]->*m) + l[2] * (sv[2]->*m - sv[0]->*m); };
                    z = linear(&S::z) * depth_scale + depth_offset;
                    if (w_buffer) z /= linear(&S::iw);
                    z = std::clamp(z, 0.0f, 1.0f);
                }
                if (dp) {
                    dz = uint32_t(z * float(dbpp == 2 ? 0xFFFF : 0xFFFFFF));
                    if (depth_test) {
                        uint32_t old = dp[0] | dp[1] << 8 | (dbpp > 2 ? dp[2] << 16 : 0);
                        if (!Compare(dcm >> 4, float(dz), float(old))) continue;
                    }
                }

                if (uses_primary)
                    for (int c = 0; c < 4; ++c) primary.c[c] = int(attr(offsetof(Vertex, color) + 4 * c) * 255 + 0.5f);
                for (int u = 0; u < 3; ++u) {
                    if (!(tex_config >> u & 1)) continue;
                    const int set = u == 2 && (tex_config >> 13 & 1) ? 1 : u;
                    float su = attr(offsetof(Vertex, uv) + 8 * set), tv = attr(offsetof(Vertex, uv) + 8 * set + 4);
                    int face = -1;
                    int64_t shadow_z = -1;
                    float lod = 0;
                    if (grad[u].on) {
                        const Grad& g = grad[u];
                        const float W = float(textures[u].w), H = float(textures[u].h);
                        const float ux = (g.ax[0] - su * g.bx) / iw * W, vx = (g.ax[1] - tv * g.bx) / iw * H;
                        const float uy = (g.ay[0] - su * g.by) / iw * W, vy = (g.ay[1] - tv * g.by) / iw * H;
                        lod = TextureLod(std::sqrt(std::max(ux * ux + vx * vx, uy * uy + vy * vy)), textures[u].lod);
                    }
                    if (u == 0 && type0 != kTex2D) {  // unit 0's other types read coordinate set 0's w too
                        const float q = attr(offsetof(Vertex, uv0w));
                        if (type0 == kTexDisabled) { tex[0] = {}; continue; }
                        if (type0 == kTexProjection || (type0 == kTexShadow2D && !(shadow_tex & 1))) su /= q, tv /= q;  // bit 0: orthographic
                        float depth_ref = std::fabs(q);
                        if (type0 == kTexCube || type0 == kTexShadowCube) face = CubeFace(su, tv, q, &su, &tv, &depth_ref);
                        if (type0 == kTexShadow2D || type0 == kTexShadowCube)
                            shadow_z = std::max<int64_t>(0, int64_t(std::min(depth_ref, 1.0f) * 0xFFFFFF) - int64_t(shadow_tex >> 1 & 0x7FFFFF) * 2);
                    }
                    tex[u] = Unpack(Sample(textures[u], su, tv, face, shadow_z, lod));
                }

                if (lit) {  // the fragment colors for sources 1 and 2
                    float q[4] = {}, view[3], t[4][4] = {}, out[2][4];
                    if (!same_normal)
                        for (int c = 0; c < 4; ++c) q[c] = attr(offsetof(Vertex, quat) + 4 * c);
                    for (int c = 0; c < 3; ++c) view[c] = attr(offsetof(Vertex, view) + 4 * c);
                    if (lighting.bump || lighting.shadow)  // the only terms that read the textures
                        for (int u = 0; u < 3; ++u)
                            for (int c = 0; c < 4; ++c) t[u][c] = float(tex[u].c[c]) / 255;
                    lighting.Shade(light_tables_, q, view, t, out[0], out[1], same_normal ? normal : nullptr);
                    for (int k = 0; k < 2; ++k)
                        for (int c = 0; c < 4; ++c) frag[k].c[c] = int(out[k][c] * 255);
                    source[1] = &frag[0];
                    source[2] = &frag[1];
                }
                // texture combiners
                prev = primary;
                buffer = {};
                Rgba8 next = buffer_color;
                for (int i = 0; i < 6; ++i) {
                    const Stage& st = stages[i];
                    if (passthrough[i]) { buffer = next; continue; }  // stages 4 and 5 never update the buffer
                    source[0xE] = &konst[i];
                    int rgb[3][3], al[3];
                    for (int k = 0; k < 3; ++k) {
                        const Rgba8 &c = *source[st.src >> (4 * k) & 0xF], &a = *source[st.src >> (16 + 4 * k) & 0xF];
                        const uint32_t o = st.op >> (4 * k) & 0xF;
                        int ch[3];
                        switch (o >> 1) {
                        case 0: ch[0] = c.c[0]; ch[1] = c.c[1]; ch[2] = c.c[2]; break;
                        case 1: ch[0] = ch[1] = ch[2] = c.c[3]; break;
                        case 2: ch[0] = ch[1] = ch[2] = c.c[0]; break;
                        case 4: ch[0] = ch[1] = ch[2] = c.c[1]; break;
                        case 6: ch[0] = ch[1] = ch[2] = c.c[2]; break;
                        default: ch[0] = ch[1] = ch[2] = 0;
                        }
                        for (int q = 0; q < 3; ++q) rgb[k][q] = o & 1 ? 255 - ch[q] : ch[q];
                        const uint32_t ao = st.op >> (12 + 4 * k) & 7;
                        const int av = a.c[ao >> 1 == 0 ? 3 : (ao >> 1) - 1];
                        al[k] = ao & 1 ? 255 - av : av;
                    }
                    auto combine = [](uint32_t op, int x, int y, int z) {
                        switch (op) {
                        case 0: return x;
                        case 1: return x * y / 255;
                        case 2: return std::min(x + y, 255);
                        case 3: return std::clamp(x + y - 128, 0, 255);
                        case 4: return (x * z + y * (255 - z)) / 255;
                        case 5: return std::max(x - y, 0);
                        case 8: return std::min(x * y / 255 + z, 255);
                        case 9: return std::min(x + y, 255) * z / 255;
                        default: return x;
                        }
                    };
                    const uint32_t cop = st.comb & 0xF, aop = st.comb >> 16 & 0xF;
                    const int cs = 1 << std::min(st.scale & 3, 2u), as = 1 << std::min(st.scale >> 16 & 3, 2u);
                    Rgba8 out;
                    if (cop == 6 || cop == 7) {  // dot3
                        int d = 0;
                        for (int q = 0; q < 3; ++q) d += ((rgb[0][q] * 2 - 255) * (rgb[1][q] * 2 - 255) + 128) / 256;
                        d = std::clamp(d, 0, 255);
                        out.c[0] = out.c[1] = out.c[2] = d;
                    } else {
                        for (int q = 0; q < 3; ++q) out.c[q] = combine(cop, rgb[0][q], rgb[1][q], rgb[2][q]);
                    }
                    out.c[3] = cop == 7 ? out.c[0] : combine(aop, al[0], al[1], al[2]);  // dot3 in alpha passes its first input
                    for (int q = 0; q < 3; ++q) out.c[q] = std::min(out.c[q] * cs, 255);
                    out.c[3] = std::min(out.c[3] * as, 255);
                    prev = out;
                    buffer = next;
                    if (i < 4) {
                        if (update >> (8 + i) & 1) for (int q = 0; q < 3; ++q) next.c[q] = out.c[q];
                        if (update >> (12 + i) & 1) next.c[3] = out.c[3];
                    }
                }

                if ((alpha_test & 1) && !Compare(alpha_test >> 4, float(prev.c[3]), float(alpha_test >> 8 & 0xFF))) continue;
                if (shadow_pass) {  // the density from the combiners' green
                    ShadowWrite(color + size_t(off) * 4, uint32_t(z * float(0xFFFFFF)), uint32_t(prev.c[1]), regs[0x130]);
                    ++n;
                    continue;
                }
                if (fog) {
                    const float index = (fog_flip ? 1 - z : z) * 128, entry = std::clamp(std::floor(index), 0.0f, 127.0f);
                    const float* fe = fog_table_[int(entry)];
                    const float f = std::clamp(fe[0] + fe[1] * (index - entry), 0.0f, 1.0f);
                    for (int c = 0; c < 3; ++c) prev.c[c] = int(f * float(prev.c[c]) + (1 - f) * float(fog_color.c[c]));
                }
                if (dp && depth_write) {
                    dp[0] = uint8_t(dz);
                    dp[1] = uint8_t(dz >> 8);
                    if (dbpp > 2) dp[2] = uint8_t(dz >> 16);
                }
                if (!write_color || !write_mask) continue;
                uint8_t* cp = color + size_t(off) * size_t(bpp);
                const Rgba8 dst = blending || write_mask != 0xF ? Unpack(DecodeColor(format, cp)) : Rgba8{};  // read only when used
                Rgba8 res = prev;
                if (blending) {
                    auto factor = [&](uint32_t f, int c) {
                        const bool a = c == 3;
                        switch (f & 0xF) {
                        case 0: return 0;
                        case 1: return 255;
                        case 2: return prev.c[c];
                        case 3: return 255 - prev.c[c];
                        case 4: return dst.c[c];
                        case 5: return 255 - dst.c[c];
                        case 6: return prev.c[3];
                        case 7: return 255 - prev.c[3];
                        case 8: return dst.c[3];
                        case 9: return 255 - dst.c[3];
                        case 10: return blend_color.c[c];
                        case 11: return 255 - blend_color.c[c];
                        case 12: return blend_color.c[3];
                        case 13: return 255 - blend_color.c[3];
                        default: return a ? 255 : std::min(prev.c[3], 255 - dst.c[3]);  // source alpha saturate
                        }
                    };
                    for (int c = 0; c < 4; ++c) {
                        const bool a = c == 3;
                        const uint32_t eq = a ? blend >> 8 & 7 : blend & 7;
                        const int sf = factor(a ? blend >> 24 : blend >> 16, c), df = factor(a ? blend >> 28 : blend >> 20, c);
                        const int src_part = prev.c[c] * sf, dst_part = dst.c[c] * df;
                        int r;
                        switch (eq) {
                        case 1: r = (src_part - dst_part) / 255; break;
                        case 2: r = (dst_part - src_part) / 255; break;
                        case 3: r = std::min(src_part, dst_part) / 255; break;  // the factors count, unlike on a host GPU
                        case 4: r = std::max(src_part, dst_part) / 255; break;
                        default: r = (src_part + dst_part) / 255;
                        }
                        res.c[c] = std::clamp(r, 0, 255);
                    }
                }
                for (int c = 0; c < 4; ++c)
                    if (!(write_mask >> c & 1)) res.c[c] = dst.c[c];
                EncodeColor(format, Pack(res), cp);
                ++n;
            }
        }
        drawn += n;
    };
    if (int64_t(x1 - x0 + 1) * (y1 - y0 + 1) < kParallelPixels) fill(0, 1);
    else {
        if (!pool_) pool_ = std::make_unique<Pool>();
        pool_->Run(fill);
    }
    stats.pixels += drawn;

    // a texture this draw wrote over is compared again at its next use
    Invalidate(color_addr, uint32_t(width * height * bpp));
    if (shadow_pass && backend) backend->Written(color_addr, uint32_t(width * height * bpp));  // its copy is older now
    if (depth) Invalidate((regs[kDepthAddr] & 0x0FFFFFFF) << 3, uint32_t(width * height * dbpp));
}

void Pica::Invalidate(uint32_t addr, uint32_t size) {
    for (auto& [key, d] : decoded_)
        if (d.paddr < addr + size && addr < d.paddr + uint32_t(d.raw.size())) d.checked = 0;
}

void Pica::SyncMemory(uint32_t addr, uint32_t size) {
    if (backend && size && backend->Sync(addr, size)) Invalidate(addr, size);
}

// -- the engines GSP drives ---------------------------------------------------------------------------------------

void Pica::MemoryFill(uint32_t start, uint32_t end, uint32_t value, uint32_t control) {
    if (end <= start) return;
    uint8_t* p = host_(start, end - start);
    if (!p) return;
    ++stats.fills;
    if (backend) backend->Fill(*this, start, end, value, control);
    Invalidate(start, end - start);
    const uint32_t width = (control & 0x300) == 0 ? 2 : (control & 0x300) == 0x100 ? 3 : 4;
    const uint32_t n = end - start;
    std::memcpy(p, &value, std::min(width, n));
    for (uint32_t done = std::min(width, n); done < n;) {  // the pattern doubled until it fills the range
        const uint32_t k = std::min(done, n - done);
        std::memcpy(p + done, p, k);
        done += k;
    }
}

void Pica::DisplayTransfer(uint32_t in, uint32_t out, uint32_t in_size, uint32_t out_size, uint32_t flags) {
    // flags: 0 flip, 1 linear in (tiled out), 2 crop, 3 raw copy, 5 keep the layout, 8-10 input format,
    // 12-14 output format, 24-25 downscale
    const uint32_t iw = in_size & 0xFFFF, ih = in_size >> 16;
    const bool flipv = flags & 1, in_linear = flags >> 1 & 1, out_tiled = in_linear != bool(flags >> 5 & 1);
    if (!in_linear) {  // a picture on its way to a screen; texture uploads (linear in) always run
        const bool skip = skip_draws || skipping_;
        if (!out_tiled) skipping_ = skip_picture && skip_picture();  // a picture ends at a screen, not at a bloom copy
        if (skip) {
            stats.skipped += !skip_draws;
            if (!skip_draws && std::find(skipped_.begin(), skipped_.end(), out) == skipped_.end()) skipped_.push_back(out);
            return;
        }
    }
    skipped_.erase(std::remove(skipped_.begin(), skipped_.end(), out), skipped_.end());
    if (backend && backend->Transfer(*this, in, out, in_size, out_size, flags)) { ++stats.transfers; return; }
    const Color fi = ScreenFormat(flags >> 8), fo = ScreenFormat(flags >> 12);
    const uint32_t ib = uint32_t(BytesPerPixel(fi)), ob = uint32_t(BytesPerPixel(fo));
    const uint32_t down = flags >> 24 & 3, sx = down ? 2 : 1, sy = down == 2 ? 2 : 1;
    const uint32_t ow = (out_size & 0xFFFF) / sx, oh = (out_size >> 16) / sy;
    const uint32_t cw = std::min(ow, iw / sx), ch = std::min(oh, ih / sy);
    if (flipv && (flags >> 2 & 1)) out += (iw - std::min(iw, out_size & 0xFFFF)) * (oh ? oh - 1 : 0) * ob;
    SyncMemory(in, iw * ih * ib);
    SyncMemory(out, ow * oh * ob);  // a part of a GPU copy the transfer leaves as it was
    const uint8_t* src = host_(in, iw * ih * ib);
    uint8_t* dst = host_(out, ow * oh * ob);
    if (!src || !dst || !cw || !ch) return;
    ++stats.transfers;
    if (backend) backend->Written(out, ow * oh * ob);
    Invalidate(out, ow * oh * ob);
    auto rows = [&](int part, int parts) {  // rows in bands of 8, as Rasterize
        for (uint32_t y = 0; y < ch; ++y) {
            if (int(y >> 3) % parts != part) { y |= 7; continue; }
            const uint32_t oy = flipv ? oh - 1 - y : y;
            for (uint32_t x = 0; x < cw; ++x) {
                const uint32_t d = out_tiled ? TiledOffset(x, oy, ow, ob) : (oy * ow + x) * ob;
                int sum[4] = {};
                for (uint32_t dy = 0; dy < sy; ++dy)
                    for (uint32_t dx = 0; dx < sx; ++dx) {
                        const uint32_t X = x * sx + dx, Y = y * sy + dy;
                        const uint32_t o = in_linear ? (Y * iw + X) * ib : TiledOffset(X, Y, iw, ib);
                        const Rgba8 p = Unpack(DecodeColor(fi, src + o));
                        for (int c = 0; c < 4; ++c) sum[c] += p.c[c];
                    }
                const int n = int(sx * sy);
                const Rgba8 avg = {{(sum[0] + n / 2) / n, (sum[1] + n / 2) / n, (sum[2] + n / 2) / n, (sum[3] + n / 2) / n}};
                EncodeColor(fo, Pack(avg), dst + d);
            }
        }
    };
    if (src < dst + ow * oh * ob && dst < src + iw * ih * ib) rows(0, 1);  // in place: in order, as one engine would
    else {
        if (!pool_) pool_ = std::make_unique<Pool>();
        pool_->Run(rows);
    }
}

bool Pica::TakeSkipped(uint32_t paddr) {
    const auto i = std::find(skipped_.begin(), skipped_.end(), paddr);
    if (i == skipped_.end()) return refused_ = 0, false;
    skipped_.erase(i);
    if (++refused_ > 2) return ++stats.stale, refused_ = 0, false;
    return ++stats.refused, true;
}

void Pica::TextureCopy(uint32_t in, uint32_t out, uint32_t size, uint32_t in_gap, uint32_t out_gap) {
    const uint32_t iw = (in_gap & 0xFFFF) * 16, is = (in_gap >> 16) * 16, ow = (out_gap & 0xFFFF) * 16, os = (out_gap >> 16) * 16;
    ++stats.copies;
    if (backend && backend->Copy(*this, in, out, size, in_gap, out_gap)) return;
    {  // the bytes it reads and writes, gaps included
        const uint32_t in_span = iw && ow ? (size + iw - 1) / iw * (iw + is) : size;
        const uint32_t out_span = iw && ow ? (size + ow - 1) / ow * (ow + os) : size;
        SyncMemory(in, in_span);
        SyncMemory(out, out_span);
        if (backend) backend->Written(out, out_span);
        Invalidate(out, out_span);
    }
    if (!iw || !ow) {
        const uint8_t* s = host_(in, size);
        uint8_t* d = host_(out, size);
        if (s && d) std::memmove(d, s, size);
        return;
    }
    // the input and output lines are counted apart: a line of one side can end in the middle of the other's
    for (uint32_t done = 0, in_left = iw, out_left = ow; done < size;) {
        const uint32_t chunk = std::min({in_left, out_left, size - done});
        const uint8_t* s = host_(in, chunk);
        uint8_t* d = host_(out, chunk);
        if (!s || !d) return;
        std::memmove(d, s, chunk);
        done += chunk, in += chunk, out += chunk, in_left -= chunk, out_left -= chunk;
        if (!in_left) in_left = iw, in += is;
        if (!out_left) out_left = ow, out += os;
    }
}

} // namespace personarm::ctr::gpu
