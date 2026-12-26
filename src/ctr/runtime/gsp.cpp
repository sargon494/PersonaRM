// gsp::Gpu, the GPU service: its commands, the GX command queue in its shared memory and the interrupts it relays,
// the screens' registers, and the GPU (src/ctr/gpu) that runs what the queue asks for. Commands from 3dbrew.org
// ("GSP Services"); what each answers follows Zakuro's (crates/zakuro-core/src/services/gsp.rs; Copyright (c)
// fearkov, MIT, see THIRD_PARTY_NOTICES.md). docs/CTR_GPU.md has the design.

#include <chrono>
#include <cstring>

#include "ctr/runtime/runtime.h"

namespace personarm::ctr {

namespace {
constexpr uint32_t kGspBlockSize = 0x1000;
enum Interrupt : uint8_t { kPsc0, kPsc1, kPdc0, kPdc1, kPpf, kP3d, kDma };
// the screens' registers, bytes from 0x1EF00000 (3dbrew.org, "LCD Registers"): top, bottom, then per screen
constexpr uint32_t kLcdBase[2] = {0x400, 0x500};
constexpr uint32_t kFbALeft = 0x68, kFbARight = 0x6C, kFbFormat = 0x70, kFbSelect = 0x78, kFbStride = 0x90, kFbBLeft = 0x94,
                   kFbBRight = 0x98;
constexpr uint32_t kLcdRegsOffset = 0x400000;  // GSP's register offsets start at 0x1EB00000
} // namespace

gpu::Pica& Runtime::Gpu() {
    if (!pica) {
        pica = std::make_unique<gpu::Pica>([this](uint32_t pa, uint32_t size) -> uint8_t* {
            // the whole range in one memory, else nothing
            for (auto [base, length] : {std::pair{kFcramPaddr, kFcramSize}, {kVramPaddr, kVramSize}, {kDspPaddr, kDspSize}, {kAxiPaddr, kAxiSize}})
                if (pa - base < length && size <= length - (pa - base)) return mem.HostOf(pa);
            return nullptr;
        });
    }
    return *pica;
}

bool Runtime::GspRequest(uint32_t cmd) {
    const uint32_t buf = Current()->tls + kIpcOffset;
    auto get = [&](uint32_t i) { return mem.Read32(buf + i * 4); };
    auto set = [&](uint32_t i, uint32_t v) { mem.Write32(buf + i * 4, v); };
    auto reply = [&] { set(0, IpcHeader(cmd, 1, 0)); set(1, 0); };
    // a guest address of the linear heap or VRAM as the GPU takes it
    auto pa = [&](uint32_t va) { return mem.PhysicalOf(va); };
    auto lcd_write = [&](uint32_t byte, uint32_t value) { if (byte / 4 < lcd.size()) lcd[byte / 4] = value; };
    switch (cmd) {
    case 0x0001: case 0x0002: {  // WriteHwRegs(offset, size, source) / WithMask(..., mask)
        const uint32_t offset = get(1), size = get(2), source = get(4), mask = get(6);
        for (uint32_t i = 0; i < size / 4 && i < 0x20; ++i) {
            const uint32_t byte = offset + i * 4 - kLcdRegsOffset;
            if (byte / 4 >= lcd.size()) continue;  // shortcut: only the screens' registers are kept
            uint32_t v = mem.Read32(source + i * 4);
            if (cmd == 0x0002) { const uint32_t m = mem.Read32(mask + i * 4); v = (lcd[byte / 4] & ~m) | (v & m); }
            lcd_write(byte, v);
        }
        reply();
        return true;
    }
    case 0x0005: {  // SetBufferSwap(screen, active, left, right, stride, format, ...)
        const uint32_t screen = get(1) & 1, active = get(2) & 1, base = kLcdBase[screen];
        if (pica && pica->TakeSkipped(pa(get(3)))) { reply(); return true; }  // a skipped picture: the screen keeps its own
        lcd_write(base + (active ? kFbBLeft : kFbALeft), pa(get(3)));
        lcd_write(base + (active ? kFbBRight : kFbARight), pa(get(4)));
        lcd_write(base + kFbStride, get(5));
        lcd_write(base + kFbFormat, get(6));
        lcd_write(base + kFbSelect, active);
        ++swaps;
        reply();
        return true;
    }
    case 0x000B: lcd_black = (get(1) & 0xFF) != 0; reply(); return true;  // SetLcdForceBlack: a u8
    case 0x0003: case 0x0008: case 0x0009: case 0x000A: case 0x0010: case 0x0011: case 0x0015: case 0x0016:
    case 0x0017: case 0x001C: case 0x001E: case 0x001F:
        // register repeats, cache maintenance (memory is coherent here), rights, LED and priority switches
        reply();
        return true;
    case 0x000C:  // TriggerCmdReqQueue
        if (!GspOutdrawn()) GspRunQueue();
        reply();
        return true;
    case 0x0013: {  // RegisterInterruptRelayQueue(flags, event) -> index, shared memory
        const int e = Resolve(get(3));
        if (e >= 0) objects[e].refs++;  // kept while registered
        gsp_event = e;
        if (gsp_block < 0) {
            uint32_t p = 0;
            if (!mem.Allocate(Region::Base, kGspBlockSize, false, &p)) { Stop("out of memory for a shared block"); return true; }
            std::memset(mem.HostOf(p), 0, kGspBlockSize);
            gsp_block = int(NewObject(Kind::SharedMemory, "GSP"));
            objects[gsp_block].size = kGspBlockSize;
            objects[gsp_block].paddr = p;
            gsp_handle = NewHandle(uint32_t(gsp_block));
        }
        // 0x2A07: the GPU was already initialized, so the caller skips its own setup
        set(0, IpcHeader(cmd, 2, 2)); set(1, 0x2A07); set(2, 0); set(3, 0); set(4, gsp_handle);
        return true;
    }
    default: return false;
    }
}

void Runtime::GspInterrupt(uint8_t id) {
    if (!gsp_address) return;
    const uint32_t q = gsp_address;  // client 0's queue
    uint8_t head[2];
    mem.Read(q, head, 2);
    if (head[1] >= 0x34) { const uint8_t one = 1; mem.Write(q + 2, &one, 1); return; }  // full: dropped
    const uint8_t count = uint8_t(head[1] + 1);
    mem.Write(q + 0xC + (head[0] + head[1]) % 0x34, &id, 1);
    mem.Write(q + 1, &count, 1);
    if (gsp_event >= 0) SignalEvent(uint32_t(gsp_event));
}

bool Runtime::GspOutdrawn() {
    // a picture set over one the screens have not shown yet holds the queue until the next refresh, as a GPU
    // that takes its time would (a title that waits for each refresh is never held)
    if (!gsp_address || gsp_held) return gsp_held;
    for (int s = 0; s < 2; ++s) {
        const uint32_t record = gsp_address + 0x200 + uint32_t(s) * 0x40, head = mem.Read32(record);
        if (!((head >> 8) & 0xFF)) continue;
        const uint32_t index = head & 0xFF, left = mem.Read32(record + 4 + index * 0x1C + 4);
        if (!gsp_waiting_set[s]) { gsp_waiting_set[s] = true; gsp_waiting[s] = {index, left}; }
        else if (gsp_waiting[s] != std::make_pair(index, left)) gsp_held = true;
    }
    return gsp_held;
}

void Runtime::GspRunQueue() {
    if (!gsp_address) return;
    const auto t0 = std::chrono::steady_clock::now();
    const uint32_t ring = gsp_address + 0x800;
    for (uint32_t control; ((control = mem.Read32(ring)) >> 8 & 0xFF) && stop.empty();) {
        const uint32_t index = control & 0xFF, count = control >> 8 & 0xFF, entry = ring + 0x20 + index % 15 * 0x20;
        uint32_t w[8];
        mem.Read(entry, w, sizeof w);
        mem.Write32(ring, (index + 1) % 15 | (count - 1) << 8);  // taken before it runs
        const uint32_t id = w[0] & 0xFF, *d = w + 1;
        Trace("gx command 0x%02X: [%08X, %08X, %08X, %08X, %08X]", id, d[0], d[1], d[2], d[3], d[4]);
        if (id == 0x00) {  // RequestDma(source, destination, size)
            std::vector<uint8_t> bytes(std::min(d[2], 0x1000000u));
            const uint32_t n = uint32_t(bytes.size());
            if (pica) pica->SyncMemory(mem.PhysicalOf(d[0]), n), pica->SyncMemory(mem.PhysicalOf(d[1]), n);
            mem.Read(d[0], bytes.data(), n);
            mem.Write(d[1], bytes.data(), n, true);
            if (pica) pica->Wrote(mem.PhysicalOf(d[1]), n);
            GspInterrupt(kDma);
        } else if (id == 0x01) {  // ProcessCommandList(address, size)
            Gpu().RunList(mem.PhysicalOf(d[0] & ~7u), d[1] & ~3u);
            GspInterrupt(kP3d);
        } else if (id == 0x02) {  // MemoryFill(start, value, end) per bank that has one, controls in d[6]
            for (uint32_t bank = 0; bank < 2; ++bank) {
                const uint32_t start = d[bank * 3], value = d[bank * 3 + 1], end = d[bank * 3 + 2];
                if (!start || end <= start) continue;
                const uint32_t p = mem.PhysicalOf(start);
                Gpu().MemoryFill(p, p + (end - start), value, d[6] >> (16 * bank));
                GspInterrupt(bank ? kPsc1 : kPsc0);
            }
        } else if (id == 0x03) {  // DisplayTransfer(input, output, input size, output size, flags)
            Gpu().DisplayTransfer(mem.PhysicalOf(d[0]), mem.PhysicalOf(d[1]), d[2], d[3], d[4]);
            GspInterrupt(kPpf);
        } else if (id == 0x04) {  // TextureCopy(input, output, size, input gap, output gap)
            Gpu().TextureCopy(mem.PhysicalOf(d[0]), mem.PhysicalOf(d[1]), d[2], d[3], d[4]);
            GspInterrupt(kPpf);
        } else if (id != 0x05) {  // 0x05: cache flush, memory is coherent here
            char b[48];
            std::snprintf(b, sizeof b, "gx command 0x%02X is not implemented", id);
            Stop(b);
        }
    }
    gpu_ns += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count());
}

void Runtime::GspRefresh() {
    // the screens take the pictures queued in GSP's shared memory, then a queue held for them runs
    if (gsp_address) {
        for (uint32_t s = 0; s < 2; ++s) {
            const uint32_t record = gsp_address + 0x200 + s * 0x40, head = mem.Read32(record);
            if (!((head >> 8) & 0xFF)) continue;
            const uint32_t index = head & 0xFF, entry = record + 4 + index * 0x1C, base = kLcdBase[s];
            mem.Write32(record, index);
            if (pica && pica->TakeSkipped(mem.PhysicalOf(mem.Read32(entry + 4)))) continue;  // a skipped picture: the screen keeps its own
            lcd[(base + (index & 1 ? kFbBLeft : kFbALeft)) / 4] = mem.PhysicalOf(mem.Read32(entry + 4));
            lcd[(base + (index & 1 ? kFbBRight : kFbARight)) / 4] = mem.PhysicalOf(mem.Read32(entry + 8));
            lcd[(base + kFbStride) / 4] = mem.Read32(entry + 0xC);
            lcd[(base + kFbFormat) / 4] = mem.Read32(entry + 0x10);
            lcd[(base + kFbSelect) / 4] = index & 1;
            ++swaps;
        }
    }
    gsp_waiting_set[0] = gsp_waiting_set[1] = false;
    if (gsp_held) { gsp_held = false; GspRunQueue(); }
    GspInterrupt(kPdc0);
    GspInterrupt(kPdc1);
}

bool Runtime::ScreenBuffer(int screen, uint32_t* address, gpu::Color* format, uint32_t* stride) const {
    const uint32_t base = kLcdBase[screen & 1];
    auto reg = [&](uint32_t r) { return lcd[(base + r) / 4]; };
    *address = reg(kFbSelect) & 1 ? reg(kFbBLeft) : reg(kFbALeft);
    *format = gpu::ScreenFormat(reg(kFbFormat));
    *stride = reg(kFbStride) ? reg(kFbStride) : 240 * uint32_t(gpu::BytesPerPixel(*format));
    return !lcd_black && *address;
}

std::vector<uint32_t> Runtime::Screen(int screen) {
    const uint32_t width = screen ? 320 : 400, height = 240;
    std::vector<uint32_t> out(width * height, 0xFF000000);
    uint32_t address = 0, stride = 0;
    gpu::Color format{};
    if (!ScreenBuffer(screen, &address, &format, &stride)) return out;
    const uint32_t bpp = uint32_t(gpu::BytesPerPixel(format));
    if (pica) pica->SyncMemory(address, stride * width);  // a picture the host GPU holds
    const uint8_t* p = mem.HostOf(address);
    if (!p || !mem.HostOf(address + stride * width - 1)) return out;
    // stored a column at a time, each from the bottom of the screen up
    for (uint32_t x = 0; x < width; ++x)
        for (uint32_t y = 0; y < height; ++y)
            out[y * width + x] = gpu::DecodeColor(format, p + x * stride + (height - 1 - y) * bpp) | 0xFF000000;
    return out;
}

} // namespace personarm::ctr
