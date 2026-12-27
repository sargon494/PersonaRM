// The services the title screen asks for (docs/CTR_RUNTIME.md, "What SMT IV asks for"): srv:, APT:U, fs:USER and
// its file sessions, gsp::Gpu (gsp.cpp), hid:USER (hid.cpp), dsp::DSP
// (in dsp.cpp), y2r:u (y2r.cpp), cfg:u, ptm:u, ndm:u, ac:u, am:app and nim:aoc. Commands and replies from 3dbrew.org; what each answers
// follows Zakuro's services (crates/zakuro-core/src/services; Copyright (c) fearkov, MIT, see
// THIRD_PARTY_NOTICES.md). A command not here stops the run with its service and number.

#include <algorithm>
#include <cstring>

#include "ctr/cartridge.h"
#include "ctr/runtime/runtime.h"

namespace personarm::ctr {

namespace {
constexpr uint32_t kNoParameter = 0xC8A0CFFC, kNotConnected = 0xC8809C0C;

uint32_t Handles(uint32_t n) { return (n - 1) << 26; }
uint32_t MoveHandles(uint32_t n) { return (n - 1) << 26 | 0x10; }
uint32_t StaticBuffer(uint32_t size, uint32_t id) { return size << 14 | id << 10 | 2; }

} // namespace

std::vector<uint8_t> BuildRomFs(const std::vector<std::pair<std::string, std::vector<uint8_t>>>& files) {
    // shortcut: flat files in the root directory only, what the system archives need
    auto put = [](std::vector<uint8_t>& v, uint32_t x) { for (int i = 0; i < 4; ++i) v.push_back(uint8_t(x >> (8 * i))); };
    auto name16 = [](const std::string& s) { std::vector<uint8_t> b; for (char c : s) { b.push_back(uint8_t(c)); b.push_back(0); } return b; };
    auto hash = [](uint32_t parent, const std::string& s) {
        uint32_t h = parent ^ 123456789u;
        for (char c : s) h = ((h >> 5) | (h << 27)) ^ uint8_t(c);
        return h;
    };
    auto buckets = [](size_t n) {
        uint32_t c = uint32_t(std::max<size_t>(n, 1));
        if (c < 3) return 3u;
        if (c < 19) return c | 1;
        auto composite = [](uint32_t x) { for (uint32_t p : {2u, 3u, 5u, 7u, 11u, 13u, 17u}) if (x % p == 0) return true; return false; };
        while (composite(c)) ++c;
        return c;
    };
    const uint32_t kNone = ~0u;
    const uint32_t dir_buckets = buckets(1), file_buckets = buckets(files.size());
    std::vector<uint32_t> dir_hash(dir_buckets, kNone), file_hash(file_buckets, kNone);
    std::vector<uint32_t> file_offsets;
    uint32_t meta = 0;
    for (auto& f : files) { file_offsets.push_back(meta); meta += 0x20 + uint32_t((f.first.size() * 2 + 3) & ~3u); }
    std::vector<uint8_t> dirs, fmeta, data;
    put(dirs, 0);                                // the root: its own parent
    put(dirs, kNone);                            // next sibling
    put(dirs, kNone);                            // first child
    put(dirs, files.empty() ? kNone : 0);        // first file
    put(dirs, kNone);                            // next in its hash bucket
    put(dirs, 0);                                // name length
    dir_hash[hash(0, "") % dir_buckets] = 0;
    for (size_t i = 0; i < files.size(); ++i) {
        while (data.size() % 16) data.push_back(0);
        const uint32_t bucket = hash(0, files[i].first) % file_buckets;
        put(fmeta, 0);
        put(fmeta, i + 1 < files.size() ? file_offsets[i + 1] : kNone);
        put(fmeta, uint32_t(data.size())); put(fmeta, 0);
        put(fmeta, uint32_t(files[i].second.size())); put(fmeta, 0);
        put(fmeta, file_hash[bucket]);
        file_hash[bucket] = file_offsets[i];
        const std::vector<uint8_t> n = name16(files[i].first);
        put(fmeta, uint32_t(n.size()));
        fmeta.insert(fmeta.end(), n.begin(), n.end());
        while (fmeta.size() % 4) fmeta.push_back(0);
        data.insert(data.end(), files[i].second.begin(), files[i].second.end());
    }
    const uint32_t dh = 0x28, dm = dh + dir_buckets * 4, fh = dm + uint32_t(dirs.size()), fm = fh + file_buckets * 4;
    const uint32_t fd = (fm + uint32_t(fmeta.size()) + 15) & ~15u;
    std::vector<uint8_t> out;
    for (uint32_t x : {0x28u, dh, dir_buckets * 4, dm, uint32_t(dirs.size()), fh, file_buckets * 4, fm, uint32_t(fmeta.size()), fd}) put(out, x);
    for (uint32_t x : dir_hash) put(out, x);
    out.insert(out.end(), dirs.begin(), dirs.end());
    for (uint32_t x : file_hash) put(out, x);
    out.insert(out.end(), fmeta.begin(), fmeta.end());
    out.resize(fd);
    out.insert(out.end(), data.begin(), data.end());
    return out;
}

void Runtime::Request(const Object& session) {
    const std::string service = session.name;  // copies: replies make objects, which may move the table
    const uint32_t sub = session.sub;
    Thread& t = *Current();
    const uint32_t buf = t.tls + kIpcOffset;
    auto get = [&](uint32_t i) { return mem.Read32(buf + i * 4); };
    auto set = [&](uint32_t i, uint32_t v) { mem.Write32(buf + i * 4, v); };
    const uint32_t header = get(0), cmd = header >> 16;
    Trace("IPC %s cmd 0x%04X (%u normal, %u translate)", service.c_str(), cmd, (header >> 6) & 0x3F, header & 0x3F);
    auto reply = [&](std::initializer_list<uint32_t> values) {
        set(0, IpcHeader(cmd, uint32_t(values.size()) + 1, 0));
        set(1, 0);
        uint32_t i = 2;
        for (uint32_t v : values) set(i++, v);
    };
    auto error = [&](uint32_t code) { set(0, IpcHeader(cmd, 1, 0)); set(1, code); };
    auto reply_handle = [&](uint32_t handle) {
        set(0, IpcHeader(cmd, 1, 2)); set(1, 0); set(2, MoveHandles(1)); set(3, handle);
    };
    auto event = [&](Reset reset, const char* name) {
        const uint32_t o = NewObject(Kind::Event, name);
        objects[o].reset = reset;
        return o;
    };
    auto block = [&](const char* name, uint32_t size) {
        uint32_t pa = 0;
        if (!mem.Allocate(Region::Base, size, false, &pa)) { Stop("out of memory for a shared block"); return 0u; }
        std::memset(mem.HostOf(pa), 0, (size + 0xFFF) & ~0xFFFu);
        const uint32_t o = NewObject(Kind::SharedMemory, name);
        objects[o].size = size;
        objects[o].paddr = pa;
        return o;
    };
    // the static buffer the caller set for receiving: (address, capacity)
    auto receive_buffer = [&]() { return std::make_pair(mem.Read32(t.tls + kStaticBuffersOffset + 4), (mem.Read32(t.tls + kStaticBuffersOffset) >> 14) & 0x3FFFF); };
    bool handled = true;

    if (service == "srv:") {
        switch (cmd) {
        case 0x0001: reply({}); break;  // RegisterClient
        case 0x0002:                    // EnableNotification -> a semaphore
            if (srv_semaphore < 0) {
                const uint32_t o = NewObject(Kind::Semaphore, "srv:notification");
                objects[o].max = 16;
                srv_semaphore = int(NewHandle(o));
            }
            reply_handle(uint32_t(srv_semaphore));
            break;
        case 0x0005: {  // GetServiceHandle(name[8], length, flags)
            char name[9] = {};
            const uint32_t w[2] = {get(1), get(2)};
            std::memcpy(name, w, 8);
            name[std::min<uint32_t>(get(3), 8)] = 0;
            static const char* const known[] = {"APT:U", "APT:A", "fs:USER", "gsp::Gpu", "hid:USER", "dsp::DSP", "cfg:u",
                                                "ptm:u", "ndm:u", "ac:u", "am:app", "nim:aoc", "y2r:u", "ssl:C"};
            if (std::none_of(std::begin(known), std::end(known), [&](const char* k) { return !std::strcmp(k, name); })) {
                Stop(std::string("service ") + name + " is not implemented");
                return;
            }
            const uint32_t h = NewHandle(NewObject(Kind::Session, name));
            Trace("srv:GetServiceHandle(\"%s\") -> 0x%X", name, h);
            reply_handle(h);
            break;
        }
        case 0x0009: case 0x000A: reply({}); break;  // Subscribe / Unsubscribe
        case 0x000B: reply({0}); break;              // ReceiveNotification: none
        case 0x000E: reply({1}); break;              // IsServiceRegistered
        default: handled = false;
        }
    } else if (service == "APT:U" || service == "APT:A") {  // the same commands; IV: Apocalypse opens APT:A
        switch (cmd) {
        case 0x0001: {  // GetLockHandle(flags) -> attributes, power state, lock
            if (apt_lock < 0) apt_lock = int(NewHandle(NewObject(Kind::Mutex, "APT:lock")));
            const uint32_t attributes = get(1);
            set(0, IpcHeader(cmd, 3, 2)); set(1, 0); set(2, attributes); set(3, 0); set(4, Handles(1)); set(5, uint32_t(apt_lock));
            break;
        }
        case 0x0002: {  // Initialize(app id, attributes) -> notification and parameter events
            const uint32_t notification = NewHandle(event(Reset::OneShot, "APT:notification"));
            const uint32_t parameter_object = event(Reset::OneShot, "APT:parameter");
            const uint32_t parameter = NewHandle(parameter_object);
            apt_parameter_event = int(parameter_object);
            // the application starts on a Wakeup parameter, waiting for it now
            apt_parameter = true;
            apt_destination = get(1);
            SignalEvent(parameter_object);
            set(0, IpcHeader(cmd, 1, 3)); set(1, 0); set(2, Handles(2)); set(3, notification); set(4, parameter);
            break;
        }
        case 0x0003: case 0x0004: reply({}); break;       // Enable / Finalize
        case 0x0005: reply({0, 0, 0x101, 0x300}); break;  // GetAppletManInfo
        case 0x0009: reply({get(1) != 0x400}); break;     // IsRegistered: no library applet runs
        case 0x000B: reply({0}); break;                   // InquireNotification: none
        case 0x000D: case 0x000E: {                       // ReceiveParameter / GlanceParameter
            if (!apt_parameter) { error(kNoParameter); break; }
            if (cmd == 0x000D) apt_parameter = false;
            const uint32_t ptr = receive_buffer().first;
            set(0, IpcHeader(cmd, 4, 4)); set(1, 0); set(2, 0); set(3, 1 /* Wakeup */); set(4, 0);
            set(5, MoveHandles(1)); set(6, 0); set(7, StaticBuffer(0, 0)); set(8, ptr);
            break;
        }
        case 0x000F: apt_parameter = false; reply({1}); break;  // CancelParameter
        case 0x0031: {  // PrepareToDoApplicationJump(flags, title id, media type): IV: Apocalypse restarts after a IV save bonus
            const uint64_t title = get(2) | uint64_t(get(3)) << 32, self = cart_ ? cart_->program_id : 0;
            Trace("APT: prepare to jump (flags %u) to %016llX", get(1), static_cast<unsigned long long>(title));
            if (get(1) != 2 && title != self) { Stop("APT: a jump to another title is not implemented"); return; }
            reply({});
            break;
        }
        case 0x0032: jump_to_self = true; reply({}); break;  // DoApplicationJump: personarm_ctr restarts the game
        case 0x003E: case 0x003F: case 0x0043: case 0x0055: reply({}); break;  // sleep replies, NotifyToWait, ...
        case 0x004B: reply({0}); break;                   // AppletUtility
        case 0x0056: reply({1}); break;                   // GetScreenCapPostPermission
        case 0x0101: case 0x0102: reply({0}); break;      // CheckNew3DSApp / CheckNew3DS
        case 0x0103: reply({1}); break;                   // the platform: a 3DS
        default: handled = false;
        }
    } else if (service == "ndm:u") {
        handled = cmd == 0x01 || cmd == 0x02 || (cmd >= 0x06 && cmd <= 0x0A) || cmd == 0x0E || cmd == 0x14;
        if (handled) reply({});  // exclusive state, suspend and resume daemons: nothing to do offline
    } else if (service == "ptm:u") {
        if (cmd == 0x05 || cmd == 0x06) reply({1});    // adapter plugged in, shell open
        else if (cmd == 0x07) reply({5});              // battery full
        else if (cmd == 0x08 || cmd == 0x09 || cmd == 0x0C) reply({0});  // not charging, no pedometer, no steps
        else handled = false;
    } else if (service == "ac:u") {
        if (cmd == 0x0D || cmd == 0x0A || cmd == 0x0E || cmd == 0x3E) reply({0});  // not connected
        else if (cmd == 0x05 || cmd == 0x08 || cmd == 0x30 || cmd == 0x40) reply({});
        else error(kNotConnected);
    } else if (service == "ssl:C") {  // IV: Apocalypse opens it while it looks for a IV save
        if (cmd == 0x0001) reply({});     // Initialize
        else if (cmd == 0x0011) {         // GenerateRandomData(size, buffer)
            static uint32_t seed = 0x9E3779B9u;  // the same bytes each run, as --fixed-clock wants
            std::vector<uint8_t> d(std::min(get(1), 0x10000u));
            for (uint8_t& b : d) { seed = seed * 1664525u + 1013904223u; b = uint8_t(seed >> 24); }
            mem.Write(get(3), d.data(), uint32_t(d.size()));
            set(0, IpcHeader(cmd, 1, 2)); set(1, 0); set(2, get(2)); set(3, get(3));
        } else error(kNotConnected);      // no network: contexts and connections fail
    } else if (service == "nim:aoc") {
        error(kNotConnected);  // no network: an honest "not connected" rather than success
    } else if (service == "cfg:u") {
        const uint32_t region = cart_ && !cart_->product_code.empty() ?
            (cart_->product_code.back() == 'J' ? 0 : cart_->product_code.back() == 'P' ? 2 : 1) : 1;
        switch (cmd) {
        case 0x0001: {  // GetConfigInfoBlk2(size, block id, out)
            std::vector<uint8_t> d(std::min(get(1), 0x10000u));
            const uint32_t id = get(2);
            if (id == 0x000A0000) {  // user name, UTF-16
                const char* name = "Player";
                for (size_t i = 0; name[i] && i * 2 + 1 < d.size(); ++i) d[i * 2] = uint8_t(name[i]);
            } else if (id == 0x000A0001 && d.size() >= 2) { d[0] = d[1] = 1; }  // birthday
            else if (id == 0x000A0002 && !d.empty()) d[0] = 1;                  // English
            else if ((id == 0x000B0000 || id == 0x000B0001) && d.size() >= 4) d[3] = region == 1 ? 49 : 110;
            else if (id == 0x000D0000 && d.size() >= 2) { d[0] = d[1] = 1; }    // EULA version
            else if (id == 0x00070001 && !d.empty()) d[0] = 1;                  // stereo
            else if (id == 0x00050005) {  // the stereo camera's parameters, eight floats
                const float v[8] = {62.0f, 289.0f, 76.8f, 46.08f, 10.0f, 5.0f, 55.58f, 21.57f};
                std::memcpy(d.data(), v, std::min(d.size(), sizeof v));
            } else if (id == 0x00090000) {
                const uint64_t console = 0x5052000000000001ull;
                std::memcpy(d.data(), &console, std::min<size_t>(d.size(), 8));
            }
            mem.Write(get(4), d.data(), uint32_t(d.size()));
            reply({});
            break;
        }
        case 0x0002: reply({region}); break;
        case 0x0003: reply({0x33415A55, 0x00005255}); break;  // GenHashConsoleUnique
        case 0x0004: reply({region == 1}); break;
        case 0x0005: reply({0}); break;                       // an Old 3DS
        case 0x0006: reply({1}); break;                       // not a 2DS
        default: handled = false;
        }
    } else if (service == "fs:USER" || service == "FSFile" || service == "FSDirectory") {
        handled = FsRequest(service, sub, cmd);  // fs.cpp
    } else if (service == "gsp::Gpu") {
        handled = GspRequest(cmd);  // gsp.cpp
    } else if (service == "hid:USER") {
        handled = HidRequest(cmd);  // hid.cpp
    } else if (service == "dsp::DSP") {
        handled = DspRequest();  // dsp.cpp
    } else if (service == "y2r:u") {
        handled = Y2rRequest(cmd);  // y2r.cpp
    } else {
        // am:app: no DLC is installed. ListDataTitleTicketInfos lists none; the rest say "title not found"
        if (service == "am:app" && cmd == 0x1007) reply({0});
        else if (service == "am:app" && ((cmd >= 0x1001 && cmd <= 0x1006) || cmd == 0x1009 || cmd == 0x100D)) error(0xD8A083FA);
        else handled = false;
    }
    if (!handled) {
        char b[96];
        std::snprintf(b, sizeof b, "%s command 0x%04X is not implemented", service.c_str(), cmd);
        Stop(b);
    }
}

// -- each frame ---------------------------------------------------------------------------------------------------

void Runtime::EndFrame() {
    ++frames;
    // the shared page's clock: the time at boot plus the ticks since, as PTM keeps it
    uint8_t* page = mem.HostOf(kAxiPaddr + 0x1000);
    const uint64_t now = boot_ms_ + (cycles / kCpuHz * 1000 + cycles % kCpuHz * 1000 / kCpuHz);
    for (uint32_t slot : {0x20u, 0x40u}) {
        const uint32_t rate = uint32_t(kCpuHz), zero[3] = {};
        std::memcpy(page + slot, &now, 8);
        std::memcpy(page + slot + 8, &cycles, 8);
        std::memcpy(page + slot + 0x10, &rate, 4);
        std::memcpy(page + slot + 0x14, zero, 12);
    }
    GspRefresh();  // gsp.cpp
}

} // namespace personarm::ctr
