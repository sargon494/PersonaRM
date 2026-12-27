// fs:USER and its file and directory sessions (docs/CTR_IO.md): the title's RomFS read from the player's image, the
// system's bad word list built in memory, and the writable archives (save data, extra data, the SD card) as folders
// under Runtime::save_dir, laid out as Zakuro lays out its "user" folder so a save made there continues here.
// Commands and replies from 3dbrew.org ("Filesystem services"); what each answers follows Zakuro's services/fs.rs and
// host_archive.rs (Copyright (c) fearkov, MIT, see THIRD_PARTY_NOTICES.md). A command not here stops the run.

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>

#include "ctr/cartridge.h"
#include "ctr/runtime/runtime.h"

namespace personarm::ctr {

namespace fs = std::filesystem;

namespace {
// results (3dbrew.org, "Error codes")
constexpr uint32_t kFileNotFound = 0xC8804470, kPathNotFound = 0xC8804471;
constexpr uint32_t kExtDataMissing = 0xC8A04478, kNotFormatted = 0xC8A04554, kFileExists = 0xC82044B4;
constexpr uint32_t kDirExists = 0xC82044B9, kDirNotEmpty = 0xC92044F0, kWrongKind = 0xE0C04702;
constexpr uint32_t kInvalidPath = 0xE0E046BE, kNotMounted = 0xC8A0445A, kHostError = 0xD960442C;
// archives
constexpr uint32_t kSelfNcch = 3, kSaveData = 4, kExtData = 6, kSharedExtData = 7, kSdmc = 9, kNcchArchive = 0x2345678A;
constexpr uint32_t kOtherSaveData = 0x567890B4;  // another title's save data, read only (IV: Apocalypse reads IV's)
constexpr uint32_t kPlayCoins = 0xF000000B, kOpenCreate = 1 << 2, kDirEntrySize = 0x228;

std::string Hex16(uint64_t v) {
    char b[20];
    std::snprintf(b, sizeof b, "%016llX", static_cast<unsigned long long>(v));
    return b;
}

// a guest path inside an archive's folder; false for one that would step outside it
bool HostPath(const std::string& root, const std::string& path, fs::path* out) {
    fs::path p = fs::u8path(root);
    std::string part;
    for (size_t i = 0; i <= path.size(); ++i) {
        if (i < path.size() && path[i] != '/' && path[i] != '\\') {
            if (path[i] == ':') return false;  // a drive or a stream on Windows
            part += path[i];
            continue;
        }
        if (part == "..") return false;
        if (!part.empty() && part != ".") p /= fs::u8path(part);
        part.clear();
    }
    *out = p;
    return true;
}

fs::path FormatFile(const std::string& root) { return fs::u8path(root + ".format"); }

// empties the archive's folder and records how it was formatted (total size, directories, files, duplicate data),
// what GetFormatInfo answers later
uint32_t Format(const std::string& root, const uint32_t info[4]) {
    std::error_code ec;
    fs::remove_all(fs::u8path(root), ec);
    fs::create_directories(fs::u8path(root), ec);
    std::ofstream f(FormatFile(root), std::ios::binary);
    f.write(reinterpret_cast<const char*>(info), 16);
    return !ec && f ? 0 : kHostError;
}

bool Exists(const std::string& root) {
    std::error_code ec;
    return !root.empty() && fs::is_directory(fs::u8path(root), ec);
}
} // namespace

uint64_t Runtime::OpenFile::Size() const {
    if (in_image) return size;
    if (host.empty()) return data->size();
    std::error_code ec;
    const uint64_t n = fs::file_size(fs::u8path(host), ec);
    return ec ? 0 : n;
}

static std::string ArchiveFolder(const std::string& save_dir, uint64_t program_id, uint32_t id, const uint8_t* path, uint32_t size) {
    auto word = [&](uint32_t i) { uint32_t w = 0; if (i + 4 <= size) std::memcpy(&w, path + i, 4); return uint64_t(w); };
    if (id == kSaveData) return save_dir + "/savedata/" + Hex16(program_id);
    if (id == kExtData) return save_dir + "/extdata/" + Hex16(word(4) | word(8) << 32);  // media type, id low, high
    if (id == kSharedExtData) return save_dir + "/extdata/shared/" + Hex16(word(4) | word(8) << 32);
    if (id == kSdmc) return save_dir + "/sdmc";
    if (id == kOtherSaveData) {  // media type, the title's unique id, ...: here, else in another title's folder beside this one
        const std::string name = Hex16(0x0004000000000000ull | (word(4) & 0xFFFFF) << 8), own = save_dir + "/savedata/" + name;
        std::error_code ec;
        if (fs::is_directory(fs::u8path(own), ec)) return own;
        const fs::path titles = fs::u8path(save_dir).parent_path().parent_path().parent_path();  // <ctr>/<title>/data/user
        for (const auto& e : fs::directory_iterator(titles, ec)) {
            const fs::path p = e.path() / "data" / "user" / "savedata" / name;
            if (fs::is_directory(p, ec)) return p.u8string();
        }
        return own;  // missing: the title is told it has no save
    }
    return "";
}

bool Runtime::FsRequest(const std::string& service, uint32_t sub, uint32_t cmd) {
    const uint32_t buf = Current()->tls + kIpcOffset;
    auto get = [&](uint32_t i) { return mem.Read32(buf + i * 4); };
    auto get64 = [&](uint32_t i) { return get(i) | uint64_t(get(i + 1)) << 32; };
    auto set = [&](uint32_t i, uint32_t v) { mem.Write32(buf + i * 4, v); };
    auto reply = [&](std::initializer_list<uint32_t> values) {
        set(0, IpcHeader(cmd, uint32_t(values.size()) + 1, 0));
        set(1, 0);
        uint32_t i = 2;
        for (uint32_t v : values) set(i++, v);
    };
    auto result = [&](uint32_t code) { set(0, IpcHeader(cmd, 1, 0)); set(1, code); };
    auto session = [&](const char* name, uint32_t id) {
        const uint32_t o = NewObject(Kind::Session, name);
        objects[o].sub = id;
        set(0, IpcHeader(cmd, 1, 2)); set(1, 0); set(2, 0x10 /* move one handle */); set(3, NewHandle(o));
    };
    auto bytes = [&](uint32_t size, uint32_t ptr) {
        std::vector<uint8_t> b(std::min(size, 0x400u));
        mem.Read(ptr, b.data(), uint32_t(b.size()));
        return b;
    };
    // a path argument as text: ASCII (type 3) or UTF-16 (4, kept as UTF-8)
    auto text = [&](uint32_t type, uint32_t size, uint32_t ptr) {
        std::string s;
        const std::vector<uint8_t> b = bytes(size, ptr);
        for (size_t i = 0; type == 3 && i < b.size() && b[i]; ++i) s += char(b[i]);
        for (size_t i = 0; type == 4 && i + 1 < b.size(); i += 2) {
            const uint32_t u = b[i] | b[i + 1] << 8;
            if (!u) break;
            if (u < 0x80) s += char(u);
            else if (u < 0x800) { s += char(0xC0 | u >> 6); s += char(0x80 | (u & 0x3F)); }
            else { s += char(0xE0 | u >> 12); s += char(0x80 | (u >> 6 & 0x3F)); s += char(0x80 | (u & 0x3F)); }
        }
        return s;
    };
    const uint64_t program = cart_ ? cart_->program_id : 0;
    auto folder = [&](uint32_t id, const std::vector<uint8_t>& path) {
        return ArchiveFolder(save_dir, program, id, path.data(), uint32_t(path.size()));
    };
    // a writable archive opened: the play coins are there on every console, the SD card always; the rest says
    // which way it is missing, as titles tell "create it" from "it is broken" by the code
    auto open_folder = [&](uint32_t id, const std::vector<uint8_t>& path, std::string* root) -> uint32_t {
        *root = folder(id, path);
        std::error_code ec;
        if (id == kSdmc) { fs::create_directories(fs::u8path(*root), ec); return 0; }
        uint32_t w = 0;
        if (path.size() >= 8) std::memcpy(&w, path.data() + 4, 4);
        if (id == kSharedExtData && w == kPlayCoins && !Exists(*root)) {  // a magic, 42 coins, no steps, a date
            const uint32_t info[4] = {};
            if (uint32_t r = Format(*root, info)) return r;
            const uint8_t coins[20] = {0x00, 0x4F, 0, 0, 42, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xDE, 0x07, 12, 29};
            std::ofstream(fs::u8path(*root) / "gamecoin.dat", std::ios::binary).write(reinterpret_cast<const char*>(coins), 20);
        }
        if (Exists(*root)) return 0;
        return id == kExtData ? kExtDataMissing : kNotFormatted;
    };
    auto archive = [&](uint64_t handle, std::string* root) -> uint32_t {
        auto it = archives.find(handle);
        if (it == archives.end()) return kNotMounted;
        *root = it->second.second;
        return root->empty() ? kWrongKind : 0;  // read-only archives have nowhere to put anything
    };
    auto open_host_file = [&](const std::string& root, const std::string& path, uint32_t flags) {
        fs::path p;
        std::error_code ec;
        uint32_t r = HostPath(root, path, &p) ? 0 : kInvalidPath;
        if (!r && fs::is_directory(p, ec)) r = kWrongKind;
        if (!r && !fs::is_regular_file(p, ec)) {
            if (!fs::is_directory(p.parent_path(), ec)) r = kPathNotFound;
            else if (!(flags & kOpenCreate)) r = kFileNotFound;
            else if (!std::ofstream(p, std::ios::binary)) r = kHostError;
        }
        Trace("fs: open '%s' in %s (flags %X) -> 0x%08X", path.c_str(), root.c_str(), flags, r);
        if (r) return result(r);
        OpenFile f;
        f.path = path;
        f.host = p.u8string();
        const uint32_t id = next_file++;
        files[id] = std::move(f);
        session("FSFile", id);
    };
    auto halt = [&](const char* what, uint32_t value) {
        char b[96];
        std::snprintf(b, sizeof b, what, value);
        Stop(b);
        return true;
    };

    if (service == "FSFile") {
        auto it = files.find(sub);
        if (it == files.end()) { Stop("fs: a request to a closed file"); return true; }
        OpenFile& f = it->second;
        switch (cmd) {
        case 0x0802: {  // Read(offset, size, buffer)
            const uint64_t offset = get64(1), total = f.Size();
            const uint32_t size = get(3), dest = get(5);
            const uint32_t n = offset >= total ? 0 : uint32_t(std::min<uint64_t>(size, total - offset));
            std::vector<uint8_t> b(n);
            if (n && f.in_image && !cart_->Read(f.image_offset + offset, b.data(), n)) { Stop("fs: cannot read the image"); return true; }
            if (n && !f.in_image && f.host.empty()) std::memcpy(b.data(), f.data->data() + offset, n);
            if (n && !f.host.empty()) {
                std::ifstream in(fs::u8path(f.host), std::ios::binary);
                in.seekg(std::streamoff(offset));
                in.read(reinterpret_cast<char*>(b.data()), n);
                b.resize(size_t(in.gcount()));
            }
            if (!b.empty() && !mem.Write(dest, b.data(), uint32_t(b.size()))) { Stop("fs: a read into unmapped memory"); return true; }
            set(0, IpcHeader(cmd, 2, 2)); set(1, 0); set(2, uint32_t(b.size())); set(3, size << 4 | 0xC); set(4, dest);
            Trace("fs: read '%s' at 0x%llX, 0x%X bytes -> 0x%zX", f.path.c_str(), static_cast<unsigned long long>(offset), size, b.size());
            // the thread waits as long as the medium would take (Citra's measurements of an Old 3DS)
            uint64_t& busy = fs_busy_until[f.host.empty() ? 0 : 1];
            busy = std::max(busy, cycles) + NanosToTicks(std::max<uint64_t>(uint64_t(b.size()) * 94 + 582778, 663124));
            SleepCurrent(busy - cycles);
            return true;
        }
        case 0x0803: {  // Write(offset, size, flags, buffer)
            const uint64_t offset = get64(1);
            const uint32_t size = get(3), source = get(6);
            uint32_t written = 0;
            if (!f.host.empty()) {  // anything else is read-only
                std::vector<uint8_t> b(size);
                mem.Read(source, b.data(), size);
                std::fstream out(fs::u8path(f.host), std::ios::binary | std::ios::in | std::ios::out);
                out.seekp(std::streamoff(offset));
                if (out.write(reinterpret_cast<const char*>(b.data()), size)) written = size;
                // shortcut: written through at once, not on the archive's commit; a crash mid-save leaves it half
                // written, as on Zakuro; upgrade to writing on ControlArchive if a save ever breaks so
            }
            set(0, IpcHeader(cmd, 2, 2)); set(1, 0); set(2, written); set(3, size << 4 | 0xA); set(4, source);
            return true;
        }
        case 0x0804: reply({uint32_t(f.Size()), uint32_t(f.Size() >> 32)}); return true;  // GetSize
        case 0x0805: {  // SetSize(size)
            std::error_code ec;
            if (!f.host.empty()) fs::resize_file(fs::u8path(f.host), get64(1), ec);
            result(ec ? kHostError : 0);
            return true;
        }
        case 0x0806: reply({0}); return true;                                    // GetAttributes: a plain file
        case 0x0807: case 0x0809: case 0x080A: reply({}); return true;           // SetAttributes, Flush, SetPriority
        case 0x080B: reply({0}); return true;                                    // GetPriority
        case 0x0808: files.erase(it); reply({}); return true;                    // Close
        case 0x080C: {  // OpenLinkFile: another session onto the same file (a copy, so each closes on its own)
            const uint32_t id = next_file++;
            files[id] = f;
            session("FSFile", id);
            return true;
        }
        default: return false;
        }
    }

    if (service == "FSDirectory") {
        auto it = dirs.find(sub);
        if (it == dirs.end()) { Stop("fs: a request to a closed directory"); return true; }
        if (cmd == 0x0802) { dirs.erase(it); reply({}); return true; }  // Close
        if (cmd != 0x0801) return false;
        // Read(count, buffer) -> entries: the UTF-16 name, an 8.3 name and extension, flags, the size
        OpenDir& d = it->second;
        const uint32_t count = get(1), descriptor = get(2), dest = get(3);
        uint32_t n = 0;
        for (; n < count && d.cursor < d.entries.size(); ++n, ++d.cursor) {
            const DirEntry& e = d.entries[d.cursor];
            uint8_t raw[kDirEntrySize] = {};
            for (size_t i = 0; i < e.name.size() && i < 0x105; ++i) raw[i * 2] = uint8_t(e.name[i]);  // shortcut: ASCII names
            const size_t dot = e.directory ? std::string::npos : e.name.rfind('.');
            const std::string stem = e.name.substr(0, dot), ext = dot == std::string::npos ? "" : e.name.substr(dot + 1);
            for (size_t i = 0; i < stem.size() && i < 8; ++i) raw[0x20C + i] = uint8_t(std::toupper(uint8_t(stem[i])));
            for (size_t i = 0; i < ext.size() && i < 3; ++i) raw[0x216 + i] = uint8_t(std::toupper(uint8_t(ext[i])));
            raw[0x21A] = 1;
            raw[0x21C] = e.directory;
            raw[0x21E] = !e.directory;
            std::memcpy(raw + 0x220, &e.size, 8);
            mem.Write(dest + n * kDirEntrySize, raw, kDirEntrySize);
        }
        set(0, IpcHeader(cmd, 2, 2)); set(1, 0); set(2, n); set(3, descriptor); set(4, dest);
        return true;
    }

    std::error_code ec;
    if (cmd >= 0x0804 && cmd <= 0x080A) {  // delete, rename, create: never in another title's save
        auto it = archives.find(get64(2));
        if (it != archives.end() && it->second.first == kOtherSaveData) { result(kWrongKind); return true; }
    }
    switch (cmd) {
    case 0x0801: case 0x0861: reply({}); return true;  // Initialize(WithSdkVersion)
    case 0x0862: fs_priority = get(1); reply({}); return true;
    case 0x0863: reply({fs_priority}); return true;
    case 0x0802: {  // OpenFile(transaction, archive, path type, path size, flags, attributes, path)
        const uint64_t h = get64(2);
        const std::string path = text(get(4), get(5), get(9));
        std::string root;
        if (uint32_t r = archive(h, &root)) {
            Trace("fs: open '%s' in archive %llu -> 0x%08X", path.c_str(), static_cast<unsigned long long>(h), r);
            if (r == kWrongKind) return halt("fs: OpenFile in read-only archive 0x%08X is not implemented", archives[h].first);
            result(r);
            return true;
        }
        if (archives[h].first == kOtherSaveData && (get(6) & ~1u)) { result(kWrongKind); return true; }  // read only
        open_host_file(root, path, get(6));
        return true;
    }
    case 0x0803: {  // OpenFileDirectly(transaction, archive, path type/size, file path type/size, flags, ..., paths)
        const uint32_t id = get(2), apath_size = get(4), ftype = get(5), fsize = get(6), apath = get(10), fpath = get(12);
        auto open_bytes = [&](OpenFile f) {
            const uint32_t file = next_file++;
            files[file] = std::move(f);
            session("FSFile", file);
        };
        if (id == kSelfNcch) {  // the title's own NCCH; an empty path or kind 0 is its RomFS
            const uint32_t kind = ftype == 2 && fsize >= 4 ? mem.Read32(fpath) : 0;
            if (kind != 0 && kind != 5) return halt("fs: SelfNCCH part %u is not implemented", kind);
            if (!cart_ || !cart_->romfs_level3) { Stop("fs: the image has no RomFS"); return true; }
            OpenFile f;
            f.path = "romfs:/";
            f.in_image = true;
            f.image_offset = cart_->romfs_level3;
            f.size = cart_->romfs_level3_size;
            open_bytes(std::move(f));
        } else if (id == kNcchArchive && ftype == 2 && fsize >= 12 && apath_size >= 12 && mem.Read32(fpath) == 0 &&
                   mem.Read32(apath) == 0x00010302 && mem.Read32(apath + 4) == 0x000400DB) {
            // the system's bad word list (the layout of the open one Azahar ships): its version and a list per
            // language, each one word nobody types (an empty list could match anything; a missing version.dat
            // leaves the title's filter uninitialised, and SMT IV then reads address 0 when checking the hero's name)
            std::vector<std::pair<std::string, std::vector<uint8_t>>> list{{"version.dat", {0x12, 0, 0, 0}}};
            std::vector<uint8_t> words;
            for (char c : std::string("\xFF\xFE^\0q\0z\0x\0q\0z\0x\0q\0z\0x\0q\0z\0x\0$\0\n\0", 32)) words.push_back(uint8_t(c));
            for (int l = 0; l < 17; ++l) list.push_back({std::to_string(l) + ".txt", words});
            OpenFile f;
            f.path = "nand:/bad word list";
            f.data = std::make_shared<std::vector<uint8_t>>(BuildRomFs(list));
            open_bytes(std::move(f));
        } else if (!folder(id, bytes(apath_size, apath)).empty()) {
            std::string root;
            if (uint32_t r = open_folder(id, bytes(apath_size, apath), &root)) { result(r); return true; }
            open_host_file(root, text(ftype, fsize, fpath), get(7));
        } else {
            return halt("fs: OpenFileDirectly in archive 0x%08X is not implemented", id);
        }
        return true;
    }
    case 0x0804: case 0x0806: case 0x0807: {  // DeleteFile / DeleteDirectory(Recursively)(transaction, archive, path)
        const std::string path = text(get(4), get(5), get(7));
        std::string root;
        fs::path p;
        uint32_t r = archive(get64(2), &root);
        if (!r && !HostPath(root, path, &p)) r = kInvalidPath;
        if (!r && cmd == 0x0804) r = !fs::is_regular_file(p, ec) ? kFileNotFound : fs::remove(p, ec) ? 0 : kHostError;
        if (!r && cmd != 0x0804) {
            if (!fs::is_directory(p, ec) || p == fs::u8path(root)) r = kPathNotFound;
            else if (cmd == 0x0806 && !fs::is_empty(p, ec)) r = kDirNotEmpty;
            else r = fs::remove_all(p, ec) && !ec ? 0 : kHostError;
        }
        Trace("fs: delete '%s' -> 0x%08X", path.c_str(), r);
        result(r);
        return true;
    }
    case 0x0805: case 0x080A: {  // RenameFile / RenameDirectory(transaction, archive, path, archive, path)
        const std::string from = text(get(4), get(5), get(11)), to = text(get(8), get(9), get(13));
        std::string root;
        fs::path a, b;
        uint32_t r = archive(get64(2), &root);  // renames stay within one archive
        if (!r && (!HostPath(root, from, &a) || !HostPath(root, to, &b))) r = kInvalidPath;
        if (!r && !(cmd == 0x0805 ? fs::is_regular_file(a, ec) : fs::is_directory(a, ec))) r = cmd == 0x0805 ? kFileNotFound : kPathNotFound;
        if (!r && fs::exists(b, ec)) r = cmd == 0x0805 ? kFileExists : kDirExists;
        if (!r) { fs::rename(a, b, ec); r = ec ? kHostError : 0; }
        result(r);
        return true;
    }
    case 0x0808: case 0x0809: {  // CreateFile(transaction, archive, path, attributes, size) / CreateDirectory
        const std::string path = text(get(4), get(5), get(cmd == 0x0808 ? 10 : 8));
        std::string root;
        fs::path p;
        uint32_t r = archive(get64(2), &root);
        if (!r && !HostPath(root, path, &p)) r = kInvalidPath;
        if (!r && fs::exists(p, ec)) r = cmd == 0x0808 ? kFileExists : kDirExists;
        if (!r && !fs::is_directory(p.parent_path(), ec)) r = kPathNotFound;
        if (!r && cmd == 0x0808) {
            r = std::ofstream(p, std::ios::binary) ? 0 : kHostError;
            if (!r) { fs::resize_file(p, get64(7), ec); r = ec ? kHostError : 0; }
        }
        if (!r && cmd == 0x0809) r = fs::create_directory(p, ec) ? 0 : kHostError;
        Trace("fs: create %s '%s' -> 0x%08X", cmd == 0x0808 ? "file" : "directory", path.c_str(), r);
        result(r);
        return true;
    }
    case 0x080B: {  // OpenDirectory(archive, path type, path size, path)
        const std::string path = text(get(3), get(4), get(6));
        std::string root;
        fs::path p;
        uint32_t r = archive(get64(1), &root);
        if (!r && !HostPath(root, path, &p)) r = kInvalidPath;
        if (!r && !fs::is_directory(p, ec)) r = kPathNotFound;
        if (r) { result(r); return true; }
        OpenDir d;
        for (const fs::directory_entry& e : fs::directory_iterator(p, ec)) {
            const bool dir = e.is_directory(ec);
            d.entries.push_back({e.path().filename().u8string(), dir, dir ? 0 : e.file_size(ec)});
        }
        std::sort(d.entries.begin(), d.entries.end(), [](const DirEntry& x, const DirEntry& y) { return x.name < y.name; });
        const uint32_t id = next_file++;
        dirs[id] = std::move(d);
        session("FSDirectory", id);
        return true;
    }
    case 0x080C: {  // OpenArchive(id, path type, path size, path) -> handle
        const uint32_t id = get(1);
        const std::vector<uint8_t> path = bytes(get(3), get(5));
        std::string root;
        if (folder(id, path).empty()) return halt("fs: archive 0x%08X is not implemented", id);
        const uint32_t r = open_folder(id, path, &root);
        Trace("fs: OpenArchive 0x%08X %s -> 0x%08X", id, root.c_str(), r);
        if (r) { result(r); return true; }
        const uint64_t h = next_archive++;
        archives[h] = {id == kOtherSaveData && root == folder(kSaveData, {}) ? kSaveData : id, root};  // its own: writable
        set(0, IpcHeader(cmd, 3, 0)); set(1, 0); set(2, uint32_t(h)); set(3, uint32_t(h >> 32));
        return true;
    }
    case 0x080D: {  // ControlArchive(archive, action, sizes, buffers): the commit, already on disk
        uint32_t d[4];
        for (uint32_t i = 0; i < 4; ++i) d[i] = get(6 + i);
        set(0, IpcHeader(cmd, 1, 4)); set(1, 0);
        for (uint32_t i = 0; i < 4; ++i) set(2 + i, d[i]);
        return true;
    }
    case 0x080E: archives.erase(get64(1)); reply({}); return true;  // CloseArchive
    case 0x080F: case 0x084C: {  // FormatThisUserSaveData(blocks, dirs, files, ..., duplicate) / FormatSaveData(id, path, ...)
        const uint32_t at = cmd == 0x080F ? 1 : 4;
        if (cmd == 0x084C && get(1) != kSaveData) return halt("fs: FormatSaveData of archive 0x%08X is not implemented", get(1));
        const uint32_t info[4] = {get(at) * 512, get(at + 1), get(at + 2), get(at + 5) & 0xFF};
        const uint32_t r = Format(folder(kSaveData, {}), info);
        Trace("fs: format save data -> 0x%08X", r);
        result(r);
        return true;
    }
    case 0x0812: reply({512u << 20, 0}); return true;  // GetFreeBytes: plenty
    case 0x0817: case 0x0818: reply({1}); return true;  // IsSdmcDetected / IsSdmcWritable
    case 0x083D: reply({1}); return true;               // CheckAuthorityToAccessExtSaveData
    case 0x0845: {  // GetFormatInfo(archive, path type, path size, path)
        const std::string root = folder(get(1), bytes(get(3), get(5)));
        uint32_t info[4] = {};
        std::ifstream f(FormatFile(root), std::ios::binary);
        if (root.empty() || !Exists(root)) { result(kNotFormatted); return true; }
        f.read(reinterpret_cast<char*>(info), 16);
        reply({info[0], info[1], info[2], info[3] & 0xFF});
        return true;
    }
    case 0x0851: {  // CreateExtSaveData(media, id low, id high, ..., dirs, files, size limit, icon): kept if there
        const uint32_t w[3] = {get(1), get(2), get(3)};
        std::vector<uint8_t> path(12);
        std::memcpy(path.data(), w, 12);
        const std::string root = folder(kExtData, path);
        const uint32_t info[4] = {0, get(5), get(6), 0};
        const uint32_t r = Exists(root) ? 0 : Format(root, info), descriptor = get(10), icon = get(11);
        set(0, IpcHeader(cmd, 1, 2)); set(1, r); set(2, descriptor); set(3, icon);
        return true;
    }
    case 0x0852: {  // DeleteExtSaveData(media, id low, id high)
        const uint32_t w[3] = {get(1), get(2), get(3)};
        std::vector<uint8_t> path(12);
        std::memcpy(path.data(), w, 12);
        const std::string root = folder(kExtData, path);
        if (!Exists(root)) { result(kExtDataMissing); return true; }
        fs::remove_all(fs::u8path(root), ec);
        fs::remove(FormatFile(root), ec);
        result(0);
        return true;
    }
    case 0x086E: reply({}); return true;            // SetThisSaveDataSecureValue: nothing checks it
    case 0x086F: reply({0, 0, 0, 0}); return true;  // GetThisSaveDataSecureValue: none, the save is taken as it is
    default: return false;
    }
}

} // namespace personarm::ctr
