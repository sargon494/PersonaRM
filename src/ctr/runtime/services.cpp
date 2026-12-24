// The services the title screen asks for (docs/CTR_RUNTIME.md, "What SMT IV asks for"): srv:, APT:U, fs:USER and
// its file sessions, gsp::Gpu (commands accepted, interrupts raised, nothing drawn yet), hid:USER, dsp::DSP
// (silent), cfg:u, ptm:u, ndm:u, ac:u, am:app and nim:aoc. Commands and replies from 3dbrew.org; what each answers
// follows Zakuro's services (crates/zakuro-core/src/services; Copyright (c) fearkov, MIT, see
// THIRD_PARTY_NOTICES.md). A command not here stops the run with its service and number.

#include <algorithm>
#include <cstring>

#include "ctr/cartridge.h"
#include "ctr/runtime/runtime.h"

namespace personarm::ctr {

namespace {
constexpr uint32_t kNoParameter = 0xC8A0CFFC, kNotConnected = 0xC8809C0C, kFsAlreadyExists = 0xC82044B4;
constexpr uint32_t kFsNotFormatted = 0xC8A04554, kSaveData = 4, kSharedExtData = 7, kNcchArchive = 0x2345678A, kPlayCoins = 0xF000000B;
constexpr uint32_t kGspBlockSize = 0x1000, kHidBlockSize = 0x2B0;
enum Interrupt : uint8_t { kPsc0, kPsc1, kPdc0, kPdc1, kPpf, kP3d, kDma };

uint32_t Handles(uint32_t n) { return (n - 1) << 26; }
uint32_t MoveHandles(uint32_t n) { return (n - 1) << 26 | 0x10; }
uint32_t StaticBuffer(uint32_t size, uint32_t id) { return size << 14 | id << 10 | 2; }

} // namespace

std::vector<uint8_t> BuildRomFs(const std::vector<std::pair<std::string, std::vector<uint8_t>>>& files) {
    // shortcut: flat files under one nameless directory only, what the system archives need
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
    // directories: the root (offset 0) and the nameless one under it (offset 0x18)
    const uint32_t dir_buckets = buckets(2), file_buckets = buckets(files.size());
    std::vector<uint32_t> dir_hash(dir_buckets, kNone), file_hash(file_buckets, kNone);
    std::vector<uint32_t> file_offsets;
    uint32_t meta = 0;
    for (auto& f : files) { file_offsets.push_back(meta); meta += 0x20 + uint32_t((f.first.size() * 2 + 3) & ~3u); }
    std::vector<uint8_t> dirs, fmeta, data;
    for (uint32_t d = 0; d < 2; ++d) {
        const uint32_t self = d * 0x18, bucket = hash(0, "") % dir_buckets;
        put(dirs, 0);                                   // parent: the root for both
        put(dirs, kNone);                               // next sibling
        put(dirs, d == 0 ? 0x18 : kNone);               // first child
        put(dirs, d == 1 && !files.empty() ? 0 : kNone);  // first file
        put(dirs, dir_hash[bucket]);
        dir_hash[bucket] = self;
        put(dirs, 0);                                   // name length
    }
    for (size_t i = 0; i < files.size(); ++i) {
        while (data.size() % 16) data.push_back(0);
        const uint32_t bucket = hash(0x18, files[i].first) % file_buckets;
        put(fmeta, 0x18);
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
    // an fs path: ASCII (type 3) or UTF-16 (4), as text
    auto read_path = [&](uint32_t type, uint32_t size, uint32_t ptr) {
        std::string path;
        const uint32_t step = type == 4 ? 2 : 1;
        for (uint32_t i = 0; i + step <= std::min(size, 0x200u); i += step) {
            uint8_t c = 0;
            mem.Read(ptr + i, &c, 1);
            if (c) path += char(c);
        }
        return path;
    };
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
            static const char* const known[] = {"APT:U", "fs:USER", "gsp::Gpu", "hid:USER", "dsp::DSP", "cfg:u",
                                                "ptm:u", "ndm:u", "ac:u", "am:app", "nim:aoc"};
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
    } else if (service == "APT:U") {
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
    } else if (service == "fs:USER") {
        auto open_file = [&](OpenFile f) {
            const uint32_t id = next_file++;
            files[id] = std::move(f);
            const uint32_t o = NewObject(Kind::Session, "FSFile");
            objects[o].sub = id;
            reply_handle(NewHandle(o));
        };
        switch (cmd) {
        case 0x0801: case 0x0861: reply({}); break;  // Initialize(WithSdkVersion)
        case 0x0862: fs_priority = get(1); reply({}); break;
        case 0x0863: reply({fs_priority}); break;
        case 0x0803: {  // OpenFileDirectly(transaction, archive, archive path type/size, file path type/size, ...)
            const uint32_t archive = get(2), apath_size = get(4), ftype = get(5), fsize = get(6), apath = get(10), fpath = get(12);
            if (archive == 3) {  // the title's own NCCH; an empty path or kind 0 is its RomFS
                const uint32_t kind = ftype == 2 && fsize >= 4 ? mem.Read32(fpath) : 0;
                if (kind != 0 && kind != 5) { Stop("fs: SelfNCCH part " + std::to_string(kind) + " is not implemented"); return; }
                if (!cart_ || !cart_->romfs_level3) { Stop("fs: the image has no RomFS"); return; }
                OpenFile f;
                f.path = "romfs:/";
                f.in_image = true;
                f.image_offset = cart_->romfs_level3;
                f.size = cart_->romfs_level3_size;
                open_file(std::move(f));
            } else if (archive == kNcchArchive && ftype == 2 && fsize >= 12 && apath_size >= 12 && mem.Read32(fpath) == 0 &&
                       mem.Read32(apath) == 0x00010302 && mem.Read32(apath + 4) == 0x000400DB) {
                // the system's bad word list, one word nobody types per language (an empty list could match anything)
                std::vector<std::pair<std::string, std::vector<uint8_t>>> list{{"badwordlist_ver.txt", std::vector<uint8_t>(8)}};
                std::vector<uint8_t> words;
                for (char c : std::string("\xFF\xFEq\0z\0x\0q\0z\0x\0q\0z\0x\0q\0z\0x\0\n\0", 28)) words.push_back(uint8_t(c));
                for (int l = 0; l < 16; ++l) list.push_back({std::to_string(l) + ".txt", words});
                OpenFile f;
                f.path = "nand:/bad word list";
                f.data = std::make_shared<std::vector<uint8_t>>(BuildRomFs(list));
                open_file(std::move(f));
            } else {
                char b[96];
                std::snprintf(b, sizeof b, "fs: OpenFileDirectly in archive 0x%08X is not implemented", archive);
                Stop(b);
                return;
            }
            break;
        }
        case 0x080C: {  // OpenArchive(id, path type, path size, path)
            const uint32_t id = get(1), path = get(5);
            if (id == kSaveData) { error(kFsNotFormatted); break; }  // shortcut: never saved yet; saves are milestone 5
            // shortcut: only the play coins' shared extra data, kept in memory; save data comes with milestone 5
            if (id != kSharedExtData || get(3) < 12 || mem.Read32(path + 4) != kPlayCoins) {
                char b[80];
                std::snprintf(b, sizeof b, "fs: archive 0x%08X is not implemented", id);
                Stop(b);
                return;
            }
            const uint64_t h = next_archive++;
            archives[h] = id;
            set(0, IpcHeader(cmd, 3, 0)); set(1, 0); set(2, uint32_t(h)); set(3, uint32_t(h >> 32));
            break;
        }
        case 0x0802: case 0x0808: {  // OpenFile / CreateFile(transaction, archive, path type, path size, ..., path)
            const uint64_t h = get(2) | uint64_t(get(3)) << 32;
            const std::string path = read_path(get(4), get(5), get(cmd == 0x0802 ? 9 : 10));
            if (!archives.count(h) || path != "/gamecoin.dat") {
                Stop(std::string("fs: ") + (cmd == 0x0802 ? "OpenFile" : "CreateFile") + " '" + path + "' is not implemented");
                return;
            }
            if (cmd == 0x0808) { error(kFsAlreadyExists); break; }  // every console has its play coins
            if (!play_coins) {  // as on a console that never walked anywhere: a magic, 42 coins, no steps
                play_coins = std::make_shared<std::vector<uint8_t>>(20);
                const uint8_t coins[20] = {0x00, 0x4F, 0, 0, 42, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xDE, 0x07, 12, 29};
                std::memcpy(play_coins->data(), coins, 20);
            }
            OpenFile f;
            f.path = path;
            f.data = play_coins;
            open_file(std::move(f));
            break;
        }
        case 0x080E: archives.erase(get(1) | uint64_t(get(2)) << 32); reply({}); break;  // CloseArchive
        default: handled = false;
        }
    } else if (service == "FSFile") {
        auto it = files.find(sub);
        if (it == files.end()) { Stop("fs: a request to a closed file"); return; }
        OpenFile& f = it->second;
        switch (cmd) {
        case 0x0802: {  // Read(offset, size, buffer)
            const uint64_t offset = get(1) | uint64_t(get(2)) << 32;
            const uint32_t size = get(3), dest = get(5);
            const uint64_t total = f.Size();
            const uint32_t n = offset >= total ? 0 : uint32_t(std::min<uint64_t>(size, total - offset));
            std::vector<uint8_t> bytes(n);
            if (n && f.in_image && !cart_->Read(f.image_offset + offset, bytes.data(), n)) { Stop("fs: cannot read the image"); return; }
            if (n && !f.in_image) std::memcpy(bytes.data(), f.data->data() + offset, n);
            if (n && !mem.Write(dest, bytes.data(), n)) { Stop("fs: a read into unmapped memory"); return; }
            set(0, IpcHeader(cmd, 2, 2)); set(1, 0); set(2, n); set(3, size << 4 | 0xC); set(4, dest);
            // the thread waits as long as the card would take (Citra's measurements of an Old 3DS)
            uint64_t& busy = fs_busy_until[f.data && f.data == play_coins ? 1 : 0];
            busy = std::max(busy, cycles) + NanosToTicks(std::max<uint64_t>(uint64_t(n) * 94 + 582778, 663124));
            SleepCurrent(busy - cycles);
            break;
        }
        case 0x0803: {  // Write(offset, size, flags, buffer)
            const uint64_t offset = get(1) | uint64_t(get(2)) << 32;
            const uint32_t size = get(3), source = get(6);
            uint32_t written = 0;
            if (f.data && f.data == play_coins && offset + size <= 0x10000) {
                // shortcut: the play coins live in memory for the run; save data comes with milestone 5
                if (f.data->size() < offset + size) f.data->resize(size_t(offset + size));
                mem.Read(source, f.data->data() + offset, size);
                written = size;
            }
            set(0, IpcHeader(cmd, 2, 2)); set(1, 0); set(2, written); set(3, size << 4 | 0xA); set(4, source);
            break;
        }
        case 0x0804: reply({uint32_t(f.Size()), uint32_t(f.Size() >> 32)}); break;  // GetSize
        case 0x0808: files.erase(it); reply({}); break;                         // Close
        default: handled = false;
        }
    } else if (service == "gsp::Gpu") {
        switch (cmd) {
        case 0x0001: case 0x0002: case 0x0003: case 0x0008: case 0x0009: case 0x000A: case 0x000B: case 0x0010:
        case 0x0011: case 0x0016: case 0x0015: case 0x0017: case 0x001C: case 0x001E: case 0x001F:
            // register writes, cache maintenance, rights, LCD and LED switches: no GPU to tell yet
            reply({});
            break;
        case 0x0005: ++swaps; reply({}); break;  // SetBufferSwap
        case 0x000C:  // TriggerCmdReqQueue
            if (!GspOutdrawn()) GspRunQueue();
            reply({});
            break;
        case 0x0013: {  // RegisterInterruptRelayQueue(flags, event) -> index, shared memory
            const int e = Resolve(get(3));
            if (e >= 0) objects[e].refs++;  // kept while registered
            gsp_event = e;
            if (gsp_block < 0) { gsp_block = int(block("GSP", kGspBlockSize)); gsp_handle = NewHandle(uint32_t(gsp_block)); }
            // 0x2A07: the GPU was already initialized, so the caller skips its own setup
            set(0, IpcHeader(cmd, 2, 2)); set(1, 0x2A07); set(2, 0); set(3, Handles(1)); set(4, gsp_handle);
            break;
        }
        default: handled = false;
        }
    } else if (service == "hid:USER") {
        switch (cmd) {
        case 0x000A: {  // GetIPCHandles -> shared memory and five events
            if (hid_block < 0) {
                hid_block = int(block("HID", kHidBlockSize));
                hid_paddr = objects[hid_block].paddr;
                hid_handle = NewHandle(uint32_t(hid_block));
                for (const char* n : {"HID:PadOrTouch1", "HID:PadOrTouch2", "HID:Accelerometer", "HID:Gyroscope", "HID:DebugPad"}) {
                    const uint32_t o = event(Reset::OneShot, n);
                    objects[o].refs++;  // signalled every frame, kept whatever the title does with its handle
                    hid_event_handles.push_back(NewHandle(o));
                    hid_events.push_back(o);
                }
            }
            set(0, IpcHeader(cmd, 1, 7)); set(1, 0); set(2, Handles(6)); set(3, hid_handle);
            for (uint32_t i = 0; i < 5; ++i) set(4 + i, hid_event_handles[i]);
            break;
        }
        case 0x0011: ++hid_accelerometer; reply({}); break;
        case 0x0012: hid_accelerometer -= hid_accelerometer > 0; reply({}); break;
        case 0x0013: case 0x0014: reply({}); break;  // the gyroscope: never on yet
        case 0x0015: { const float k = 14.375f; uint32_t b; std::memcpy(&b, &k, 4); reply({b}); break; }
        case 0x0016: reply({0, 0, 0, 0, 0}); break;
        case 0x0017: reply({0x3F}); break;  // GetSoundVolume
        default: handled = false;
        }
    } else if (service == "dsp::DSP") {
        auto signal_semaphore = [&] {
            dsp_value = dsp_mask;  // the firmware reports the mask it was given as satisfied
            if (dsp_semaphore >= 0) SignalEvent(uint32_t(dsp_semaphore));
            for (uint32_t o : dsp_interrupts) SignalEvent(o);
        };
        switch (cmd) {
        case 0x0001: reply({dsp_running ? 0u : 1u}); break;  // RecvData
        case 0x0002: case 0x0004: case 0x000B: reply({1}); break;
        case 0x0003: case 0x0005: case 0x0007: case 0x0009: case 0x000A: case 0x0012: case 0x0013: case 0x0014: case 0x0020:
            if (cmd == 0x0012) dsp_running = false;
            reply({});
            break;
        case 0x0006: case 0x001F: case 0x0021: reply({0}); break;
        case 0x0008: reply({dsp_value}); break;
        case 0x000C: reply({kDspVaddr + (get(1) << 1) + 0x40000}); break;  // ConvertProcessAddressFromDspDram
        case 0x000D: {  // WriteProcessPipe(channel, size, buffer)
            const uint32_t channel = get(1);
            std::vector<uint8_t> d(std::min(get(2), 0x1000u));
            mem.Read(get(4), d.data(), uint32_t(d.size()));
            if (channel == 3 && !d.empty()) { Stop("dsp: the AAC decoder is not implemented"); return; }
            if (channel == 2 && !d.empty()) {
                if (d[0] == 0) {  // initialize: the firmware answers with where its structures are
                    for (auto& p : dsp_pipe) p.clear();
                    static const uint16_t kAddresses[15] = {0xBFFF, 0x9E92, 0x8680, 0xA792, 0x9430, 0x8400, 0x8540, 0x9492,
                                                            0x8710, 0x8410, 0xA912, 0xAA12, 0xAAD2, 0xAC52, 0xAC5C};
                    dsp_pipe[2] = {15, 0};
                    for (uint16_t a : kAddresses) { dsp_pipe[2].push_back(uint8_t(a)); dsp_pipe[2].push_back(uint8_t(a >> 8)); }
                    dsp_running = true;
                } else if (d[0] == 1) {
                    for (auto& p : dsp_pipe) p.clear();
                    dsp_running = false;
                } else if (d[0] == 2 || d[0] == 3) {
                    dsp_running = d[0] == 2;
                }
                signal_semaphore();
            }
            reply({});
            break;
        }
        case 0x000E: case 0x0010: {  // ReadPipe / ReadPipeIfPossible(channel, peer, size)
            std::vector<uint8_t>& p = dsp_pipe[get(1) & 7];
            const uint32_t size = get(3) & 0xFFFF, dest = receive_buffer().first;
            const uint32_t n = std::min<uint32_t>(size, uint32_t(p.size()));
            if (n && dest) mem.Write(dest, p.data(), n);
            p.erase(p.begin(), p.begin() + n);
            set(0, IpcHeader(cmd, 2, 2)); set(1, 0); set(2, n); set(3, StaticBuffer(n, 0)); set(4, dest);
            break;
        }
        case 0x000F: reply({uint32_t(dsp_pipe[get(1) & 7].size())}); break;
        case 0x0011:  // LoadComponent: accepted; the audio is high level (silent for now)
            set(0, IpcHeader(cmd, 2, 2)); set(1, 0); set(2, 1); set(3, 0x100000 << 4 | 0xA); set(4, 0);
            break;
        case 0x0015: {  // RegisterInterruptEvents(interrupt, channel, event)
            const int o = Resolve(get(4));
            if (o >= 0 && !std::count(dsp_interrupts.begin(), dsp_interrupts.end(), uint32_t(o))) {
                objects[o].refs++;
                dsp_interrupts.push_back(uint32_t(o));
            }
            reply({});
            break;
        }
        case 0x0016: {  // GetSemaphoreEventHandle: a handle of the caller's own each time
            if (dsp_semaphore < 0) { dsp_semaphore = int(event(Reset::OneShot, "DSP:semaphore")); objects[dsp_semaphore].refs++; }
            const uint32_t h = NewHandle(uint32_t(dsp_semaphore));
            set(0, IpcHeader(cmd, 1, 2)); set(1, 0); set(2, Handles(1)); set(3, h);
            break;
        }
        case 0x0017: dsp_mask = get(1); reply({}); break;
        default: handled = false;
        }
    } else {
        handled = false;  // am:app: no command yet
    }
    if (!handled) {
        char b[96];
        std::snprintf(b, sizeof b, "%s command 0x%04X is not implemented", service.c_str(), cmd);
        Stop(b);
    }
}

// -- GSP: the command queue in its shared memory, the interrupts it relays ---------------------------------------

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
            mem.Read(d[0], bytes.data(), uint32_t(bytes.size()));
            mem.Write(d[1], bytes.data(), uint32_t(bytes.size()), true);
            GspInterrupt(kDma);
        } else if (id == 0x01) {
            GspInterrupt(kP3d);  // command list: drawn from milestone 1's GPU part on
        } else if (id == 0x02) {  // memory fill, per bank that has one
            if (d[0] && d[2] > d[0]) GspInterrupt(kPsc0);
            if (d[3] && d[5] > d[3]) GspInterrupt(kPsc1);
        } else if (id == 0x03 || id == 0x04) {
            GspInterrupt(kPpf);  // display transfer / texture copy
        } else if (id != 0x05) {
            char b[48];
            std::snprintf(b, sizeof b, "gx command 0x%02X is not implemented", id);
            Stop(b);
        }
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
    // the screens take the pictures queued in GSP's shared memory, then a queue held for them runs
    if (gsp_address) {
        for (uint32_t s = 0; s < 2; ++s) {
            const uint32_t record = gsp_address + 0x200 + s * 0x40, head = mem.Read32(record);
            if ((head >> 8) & 0xFF) { mem.Write32(record, head & 0xFF); ++swaps; }
        }
    }
    gsp_waiting_set[0] = gsp_waiting_set[1] = false;
    if (gsp_held) { gsp_held = false; GspRunQueue(); }
    GspInterrupt(kPdc0);
    GspInterrupt(kPdc1);
}

void Runtime::AudioFrame() {
    if (!dsp_running) return;
    // shortcut: silent; the voices' statuses are not written yet (the audio part of milestone 1)
    dsp_value = dsp_mask;
    if (dsp_semaphore >= 0) SignalEvent(uint32_t(dsp_semaphore));
    for (uint32_t o : dsp_interrupts) SignalEvent(o);
}

void Runtime::HidUpdate() {
    if (!hid_paddr) return;
    // shortcut: nothing pressed, nothing touched; input comes with src/input
    uint8_t* base = mem.HostOf(hid_paddr);
    hid_index = (hid_index + 1) % 8;
    for (uint32_t section : {0x00u, 0xA8u}) {  // pad, touch screen
        uint64_t* ticks = section ? hid_touch_ticks : hid_pad_ticks;
        if (hid_index == 0) { ticks[1] = ticks[0]; ticks[0] = cycles & 0x7FFFFFFFFFFFFFFFull; }
        std::memcpy(base + section, ticks, 16);
        std::memcpy(base + section + 0x10, &hid_index, 4);
    }
    std::memset(base + 0x1C, 0, 4);                        // buttons held
    std::memset(base + 0x28 + hid_index * 0x10, 0, 0x10);  // pad entry
    std::memset(base + 0xA8 + 0x20 + hid_index * 8, 0, 8); // touch entry
    SignalEvent(hid_events[0]);
    SignalEvent(hid_events[1]);
    if (hid_accelerometer) SignalEvent(hid_events[2]);
}

} // namespace personarm::ctr
