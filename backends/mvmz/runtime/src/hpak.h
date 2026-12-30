// hardrpg.pak: the files of a game made by the HardRPG game packer.
//
// A Vita card gives every file whole clusters (32-128 KB), and the first open
// of a name scans its folder, so a game with 50,000 pictures wastes gigabytes
// and stalls. The packer puts such files into one container:
//
//   hardrpg.pak  "HPAK0001" | u32 files | u32 folders | u32 name bytes | u32 sizes
//                File[files]  sorted by hash
//                Dir[folders] sorted by hash
//                names: for each folder its entries, each ended by a 0 byte
//   hardrpg.p00, .p01, ...   the contents, 2 GB each at most (FAT32)
//
// Paths are relative to the game folder; the hash is FNV-1a 64 of the path
// with ASCII letters in lower case (Windows and the Vita ignore case; the
// packer refuses to build a container with two equal hashes). Files with the
// same contents share one copy. A file is zstd data when size != rawSize; above
// 128 KB it is one zstd frame per 128 KB, after a skippable frame with their
// sizes (u32 each), because the runtime reads event lists out of the middle.
// The frames carry zstd's checksum, so a flipped bit is an unreadable file.
// Names stay on the card: 20 bytes of memory per file.
//
// Some games compare the sizes of their files and stop, or delete themselves,
// when one is not what it was. The packer converts pictures, so it notes how
// large they were: "sizes" is where that table lies in the volumes (in blocks
// of 16 bytes; 0 in older containers, which have none):
//
//   "HPSZ0001" | u32 files | u32 loose
//   u32 original[files]                          in the order of File[]
//   { u64 hash, u32 now, u32 original }[loose]   converted files that lie next
//                                                to the container, sorted
//
// Whoever asks for the size of a path is told the original one; an opened file
// is as long as what is read from it. A loose file whose size is not "now" was
// replaced, and has its own size.
//
// Read by the MV/MZ runtime (host_fs.cpp) and by the RGSS engine
// (src/vita_packed_files.cpp).
//
// The files stay open while the game runs, and the console can take an open
// file away when it sleeps. A read that fails opens the file again, once, and
// only a second failure counts.
//
// Off switch, for tests: ux0:/data/runtime_no_packed.flag on the Vita,
// HRPG_NO_PACKED=1 on the PC. Only looked at when a container is there.
#pragma once
#if defined(VITA) || defined(__vita__)
#define HPAK_VITA
#endif
#include <zstd.h>
#include <zstd_errors.h>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <new>
#include <string>
#include <sys/stat.h>
#include <vector>
#ifdef HPAK_VITA
#include <psp2/io/fcntl.h>
#else
#include <fcntl.h>
#include <unistd.h>
#ifndef HPAK_PREAD
#define HPAK_PREAD ::pread
#else
extern "C" ssize_t HPAK_PREAD(int, void *, size_t, off_t);   // tests/vita-packed-files.py
#endif
#endif

namespace hpak {

#pragma pack(push, 4)
struct Entry { uint64_t hash; uint32_t block, size, rawSize; };   // block: 16 bytes each
struct Dir { uint64_t hash; uint32_t names, nameBytes; };
struct Loose { uint64_t hash; uint32_t now, original; };
#pragma pack(pop)
static_assert(sizeof(Entry) == 20 && sizeof(Dir) == 16 && sizeof(Loose) == 16, "file layout");
constexpr uint32_t kVolumeBlocks = 1u << 27;   // 2 GB
constexpr uint32_t kChunk = 128u << 10, kTableMagic = 0x184D2A5Eu;
constexpr uint32_t kStream = 1u << 20;         // larger files are read bit by bit while they play

// "./img//Pictures\\A.png" and "img/pictures/a.png" are the same file.
inline uint64_t hashPath(const std::string &path) {
    uint64_t h = 1469598103934665603ull;
    size_t i = 0;
    while (path.compare(i, 2, "./") == 0) i += 2;
    bool slash = true;   // also drops leading slashes
    size_t end = path.size();
    while (end > i && (path[end - 1] == '/' || path[end - 1] == '\\')) --end;
    for (; i < end; ++i) {
        unsigned char c = (unsigned char)path[i];
        if (c == '\\') c = '/';
        if (c == '/' && slash) continue;
        slash = c == '/';
        if (c >= 'A' && c <= 'Z') c += 32;
        h = (h ^ c) * 1099511628211ull;
    }
    return h;
}

// The container itself, by a path in the game folder: no game may change or delete it.
inline bool ownFile(const std::string &rel) {
    size_t i = 0;
    while (i < rel.size() && (rel[i] == '/' || rel[i] == '\\' || rel.compare(i, 2, "./") == 0)) i += rel[i] == '.' ? 2 : 1;
    std::string n = rel.substr(i);
    for (char &c : n) if (c >= 'A' && c <= 'Z') c += 32;
    return n == "hardrpg.pak" || n == "hardrpg-packed.json" ||
           (n.size() == 11 && n.compare(0, 9, "hardrpg.p") == 0 && n[9] >= '0' && n[9] <= '9' && n[10] >= '0' && n[10] <= '9');
}

class Pack {
public:
    ~Pack() { close(); }
    bool loaded() const { return !files_.empty(); }
    size_t count() const { return files_.size(); }

    // What is wrong with this game's container, for the error report. Empty: nothing.
    const char *problem() const { return problem_; }

    // Asked for the folder it already has, it does nothing: by the second call
    // of a start other threads are reading.
    // streams: large files get handles of their own, so that music does not hold up pictures.
    void open(const std::string &root, bool streams = false) {
        if (!root_.empty() && root == root_) return;
        close();
        root_ = root;
        const std::string base = root + "/hardrpg.";
        const int index = openFile(base + "pak");
        if (index < 0) {
            // hardrpg.p00 goes to the card first: a copy that was cut short has only that.
            const int part = openFile(base + "p00");
            if (part >= 0) {
                closeFile(part);
                damaged(base, "hardrpg.pak is missing");
            }
            return;
        }
        if (switchedOff()) {
            closeFile(index);
            damaged(base, "packed games are switched off");
            return;
        }
        struct { char magic[8]; uint32_t files, dirs, nameBytes, sizes; } head;
        opened_.push_back(std::make_shared<Opened>(base + "pak", index));
        bool ok = readAt(kIndex, &head, sizeof(head), 0) && !std::memcmp(head.magic, "HPAK0001", 8) &&
                  head.files > 0 && head.files < (1u << 24) && head.dirs > 0 && head.dirs < (1u << 20);
        ok = ok && opened_[kIndex]->size == sizeof(head) + (uint64_t)head.files * sizeof(Entry) +
                                    (uint64_t)head.dirs * sizeof(Dir) + head.nameBytes;
        const char *what = "hardrpg.pak is damaged or incomplete";
        if (ok) {
            files_.resize(head.files);
            dirs_.resize(head.dirs);
            const uint64_t dirsAt = sizeof(head) + (uint64_t)head.files * sizeof(Entry);
            namesAt_ = dirsAt + (uint64_t)head.dirs * sizeof(Dir);
            ok = readAt(kIndex, files_.data(), files_.size() * sizeof(Entry), sizeof(head)) &&
                 readAt(kIndex, dirs_.data(), dirs_.size() * sizeof(Dir), dirsAt);
        }
        // One look at the whole table: a copy that was cut short is noticed now,
        // not in the middle of the game.
        std::vector<uint64_t> ends;
        for (size_t i = 0; ok && i < files_.size(); ++i) {
            const Entry &e = files_[i];
            const uint32_t v = e.block / kVolumeBlocks;
            if (v >= ends.size()) ends.resize(v + 1, 0);
            ends[v] = std::max(ends[v], (uint64_t)(e.block % kVolumeBlocks) * 16u + e.size);
            ok = e.size <= e.rawSize && (!i || files_[i - 1].hash < e.hash);
        }
        if (ok && head.sizes && head.sizes / kVolumeBlocks >= ends.size()) ends.resize(head.sizes / kVolumeBlocks + 1, 0);
        for (size_t i = 0; ok && i < dirs_.size(); ++i)
            ok = (uint64_t)dirs_[i].names + dirs_[i].nameBytes <= head.nameBytes &&
                 (!i || dirs_[i - 1].hash < dirs_[i].hash);
        for (size_t v = 0; ok && v < ends.size(); ++v) {
            char name[8];
            snprintf(name, sizeof(name), "p%02u", (unsigned)v);
            const int fd = openFile(base + name);
            opened_.push_back(std::make_shared<Opened>(base + name, fd));
            ok = fd >= 0 && opened_.back()->size >= ends[v];
            if (!ok) what = fd < 0 ? "a hardrpg.p.. file is missing" : "a hardrpg.p.. file is incomplete";
        }
        if (ok && head.sizes) {
            struct { char magic[8]; uint32_t files, loose; } sizes;
            const size_t volume = kIndex + 1 + head.sizes / kVolumeBlocks;
            const uint64_t at = (uint64_t)(head.sizes % kVolumeBlocks) * 16u;
            ok = readAt(volume, &sizes, sizeof(sizes), at) && !std::memcmp(sizes.magic, "HPSZ0001", 8) &&
                 sizes.files == head.files && sizes.loose < (1u << 20);
            if (ok) {
                original_.resize(sizes.files);
                looseSizes_.resize(sizes.loose);
                ok = readAt(volume, original_.data(), original_.size() * 4, at + sizeof(sizes)) &&
                     (looseSizes_.empty() || readAt(volume, looseSizes_.data(), looseSizes_.size() * sizeof(Loose),
                                                    at + sizeof(sizes) + original_.size() * 4));
            }
            if (!ok) what = "a hardrpg.p.. file is incomplete";
        }
        if (!ok) {
            close();
            root_ = root;
            damaged(base, what);
            return;
        }
        volumes_ = ends.size();
        for (size_t v = 0; streams && v < volumes_; ++v) {
            const std::string &path = opened_[kIndex + 1 + v]->path;
            opened_.push_back(std::make_shared<Opened>(path, openFile(path)));
        }
        streams_ = streams;
        // Which packed folders also exist on the card (updates, mods, files
        // the game wrote): one look per folder now instead of one per file.
        loose_.assign(dirs_.size(), 0);
        std::vector<std::string> todo{""};
        while (!todo.empty()) {
            const std::string at = todo.back();
            todo.pop_back();
            struct stat st{};
            const Dir *d = dir(at);
            if (!d || (!at.empty() && stat((root + "/" + at).c_str(), &st) != 0)) continue;
            loose_[d - dirs_.data()] = 1;
            for (const std::string &n : list(at)) {
                const std::string sub = at.empty() ? n : at + "/" + n;
                if (dir(sub)) todo.push_back(sub);
            }
        }
        fprintf(stderr, "[fs] packed game: %u files, %u folders\n", (unsigned)files_.size(),
                (unsigned)dirs_.size());
    }

    const Entry *find(const std::string &rel) const {
        const uint64_t h = hashPath(rel);
        auto it = std::lower_bound(files_.begin(), files_.end(), h,
                                   [](const Entry &e, uint64_t v) { return e.hash < v; });
        return it != files_.end() && it->hash == h ? &*it : nullptr;
    }
    bool isDir(const std::string &rel) const { return dir(rel) != nullptr; }

    // How large a file was before the packer converted it.
    uint32_t originalSize(const Entry &e) const {
        return original_.empty() ? e.rawSize : original_[&e - files_.data()];
    }
    bool knowsLoose() const { return !looseSizes_.empty(); }
    // The same for a file that lies next to the container and has this size.
    uint64_t looseSize(const std::string &rel, uint64_t now) const {
        if (looseSizes_.empty()) return now;
        const uint64_t h = hashPath(rel);
        auto it = std::lower_bound(looseSizes_.begin(), looseSizes_.end(), h,
                                   [](const Loose &l, uint64_t v) { return l.hash < v; });
        return it != looseSizes_.end() && it->hash == h && it->now == now ? it->original : now;
    }

    std::vector<std::string> list(const std::string &rel) const {
        std::vector<std::string> out;
        const Dir *d = dir(rel);
        if (!d) return out;
        std::string names(d->nameBytes, '\0');
        if (!readAt(kIndex, &names[0], names.size(), namesAt_ + d->names)) return out;
        for (size_t at = 0; at < names.size();) {
            out.emplace_back(names.c_str() + at);
            at += out.back().size() + 1;
        }
        return out;
    }

    // Whether a folder of the container (full path) also exists on the card.
    // Folders the container does not know are the card's business: false.
    bool looseDir(const std::string &fullDir) const {
        if (fullDir.size() <= root_.size()) return true;
        return looseFolder(fullDir.substr(root_.size() + 1));
    }
    bool looseFolder(const std::string &rel) const {
        const Dir *d = dir(rel);
        return d && loose_[d - dirs_.data()];
    }
    const std::string &root() const { return root_; }

    // Where the bytes of a file lie, for a reader with a handle of its own (long music).
    // False when they are not stored as they are.
    bool place(const Entry &e, std::string *path, uint64_t *at) const {
        if (e.size != e.rawSize) return false;
        std::lock_guard<std::mutex> hold(openedLock_);
        *path = opened_[kIndex + 1 + e.block / kVolumeBlocks]->path;
        *at = (uint64_t)(e.block % kVolumeBlocks) * 16u;
        return true;
    }
    // The runtime wrote this file: from now on its folder exists on the card.
    void wrote(const std::string &full) {
        if (!loaded() || full.compare(0, root_.size(), root_) != 0) return;
        for (size_t slash = full.find_last_of('/'); slash != std::string::npos && slash > root_.size();
             slash = full.find_last_of('/', slash - 1)) {
            const Dir *d = dir(full.substr(root_.size() + 1, slash - root_.size() - 1));
            if (d) loose_[d - dirs_.data()] = 1;
        }
    }

    // The contents (new[]), or null.
    uint8_t *read(const Entry &e, size_t *size) const {
        const size_t volume = kIndex + 1 + e.block / kVolumeBlocks;
        const uint64_t at = (uint64_t)(e.block % kVolumeBlocks) * 16u;
        uint8_t *stored = new (std::nothrow) uint8_t[e.size ? e.size : 1];
        if (!stored) return nullptr;
        if (!readAt(volume, stored, e.size, at)) { delete[] stored; return nullptr; }
        *size = e.rawSize;
        if (e.size == e.rawSize) return stored;
        uint8_t *raw = new (std::nothrow) uint8_t[e.rawSize ? e.rawSize : 1];
        const size_t got = raw ? unpack(raw, e.rawSize, stored, e.size) : 0;
        delete[] stored;
        if (raw && got == e.rawSize) return raw;
        delete[] raw;
        return nullptr;
    }

    // n bytes from offset off of a file.
    bool readPart(const Entry &e, uint64_t off, size_t n, uint8_t *to) {
        if (off > e.rawSize || n > e.rawSize - off) return false;
        const size_t volume = kIndex + 1 + e.block / kVolumeBlocks + (streams_ && e.rawSize > kStream ? volumes_ : 0);
        const uint64_t at = (uint64_t)(e.block % kVolumeBlocks) * 16u;
        if (e.size == e.rawSize) return readAt(volume, to, n, at + off);
        std::lock_guard<std::mutex> hold(partLock_);
        if (!partSize_ || partBlock_ != e.block) {
            partSize_ = 0;
            partChunk_ = ~0u;
            const uint32_t chunks = (e.rawSize + kChunk - 1) / kChunk;
            uint32_t head[2] = {};
            uint64_t pos = 0;
            partAt_.assign(1, 0);
            if (chunks > 1) {
                if (e.size < 8 + 4 * chunks) return unreadable();
                if (!readAt(volume, head, 8, at)) return false;
                if (head[0] != kTableMagic || head[1] != 4 * chunks) return unreadable();
                partAt_.resize(chunks);
                if (!readAt(volume, partAt_.data(), 4 * chunks, at + 8)) return false;
                pos = 8 + 4 * chunks;
                for (uint32_t &v : partAt_) { const uint32_t size = v; v = (uint32_t)pos; pos += size; }
                if (pos != e.size) return unreadable();
            }
            partAt_.push_back(e.size);
            partBlock_ = e.block;
            partSize_ = e.rawSize;
        }
        while (n) {
            const uint32_t c = (uint32_t)(off / kChunk);
            const size_t raw = std::min<size_t>(kChunk, e.rawSize - (size_t)c * kChunk), in = (size_t)(off % kChunk);
            if (partChunk_ != c) {
                partChunk_ = ~0u;
                const size_t size = partAt_[c + 1] - partAt_[c];
                std::vector<uint8_t> stored(size);
                part_.resize(raw);
                if (!readAt(volume, stored.data(), size, at + partAt_[c])) return false;
                if (unpack(part_.data(), raw, stored.data(), size) != raw) return false;
                partChunk_ = c;
            }
            const size_t some = std::min(n, raw - in);
            std::memcpy(to, part_.data() + in, some);
            to += some; off += some; n -= some;
        }
        return true;
    }

private:
    mutable std::atomic<const char *> problem_{""};
    // Found while the game runs. Memory that ran out is not the copy's fault.
    bool unreadable() const { problem_ = "a file in hardrpg.p.. is damaged"; return false; }
    size_t unpack(void *to, size_t room, const void *from, size_t size) const {
        const size_t got = ZSTD_decompress(to, room, from, size);
        if (got != room && ZSTD_getErrorCode(got) != ZSTD_error_memory_allocation) unreadable();
        return got;
    }
    static bool switchedOff() {
#ifdef HPAK_VITA
        const int f = openFile("ux0:/data/runtime_no_packed.flag");
        if (f >= 0) closeFile(f);
        return f >= 0;
#else
        return getenv("HRPG_NO_PACKED") != nullptr;
#endif
    }
    void damaged(const std::string &base, const char *what) {
        problem_ = what;
        fprintf(stderr, "[fs] %s*: %s\n", base.c_str(), what);
    }
    // The piece readPart used last: event lists are read one after another.
    std::mutex partLock_;
    std::vector<uint32_t> partAt_;
    std::vector<uint8_t> part_;
    uint32_t partBlock_ = 0, partSize_ = 0, partChunk_ = ~0u;
    std::vector<Entry> files_;
    std::vector<Dir> dirs_;
    std::vector<uint8_t> loose_;
    std::vector<uint32_t> original_;
    std::vector<Loose> looseSizes_;
    // hardrpg.pak, then the volumes. A reader holds the one it reads from, so
    // that another thread can put a fresh one in its place.
    struct Opened {
        const std::string path;
        const int fd;
        const uint64_t size;
        bool lost = false;   // the system closed it already: not ours to close
        Opened(const std::string &p, int f) : path(p), fd(f), size(f < 0 ? 0 : sizeOf(f)) {}
        ~Opened() { if (fd >= 0 && !lost) closeFile(fd); }
    };
    static constexpr size_t kIndex = 0;
    static constexpr const char *kNotRead = "a hardrpg file could not be read";
    mutable std::vector<std::shared_ptr<Opened>> opened_;
    mutable std::mutex openedLock_;
    std::string root_;
    uint64_t namesAt_ = 0;
    size_t volumes_ = 0;
    bool streams_ = false;

    const Dir *dir(const std::string &rel) const {
        const uint64_t h = hashPath(rel);
        auto it = std::lower_bound(dirs_.begin(), dirs_.end(), h,
                                   [](const Dir &d, uint64_t v) { return d.hash < v; });
        return it != dirs_.end() && it->hash == h ? &*it : nullptr;
    }
    void close() {
        opened_.clear(); files_.clear(); dirs_.clear(); loose_.clear();
        original_.clear(); looseSizes_.clear();
        root_.clear();
        volumes_ = 0;
        streams_ = false;
        partSize_ = 0;
        problem_ = "";
    }
#ifdef HPAK_VITA
    static int openFile(const std::string &p) { return sceIoOpen(p.c_str(), SCE_O_RDONLY, 0); }
    static void closeFile(int fd) { sceIoClose(fd); }
    static uint64_t sizeOf(int fd) { const SceOff n = sceIoLseek(fd, 0, SCE_SEEK_END); return n < 0 ? 0 : (uint64_t)n; }
    static int readSome(int fd, void *to, size_t n, uint64_t at) {
        return sceIoPread(fd, to, (SceSize)std::min<size_t>(n, 4u << 20), (SceOff)at);
    }
#else
    static int openFile(const std::string &p) { return ::open(p.c_str(), O_RDONLY | O_CLOEXEC); }
    static void closeFile(int fd) { ::close(fd); }
    static uint64_t sizeOf(int fd) { const off_t n = ::lseek(fd, 0, SEEK_END); return n < 0 ? 0 : (uint64_t)n; }
    static int readSome(int fd, void *to, size_t n, uint64_t at) {
        return (int)HPAK_PREAD(fd, to, std::min<size_t>(n, 1u << 30), (off_t)at);
    }
#endif
    static bool works(int fd) {
        char one;
        return readSome(fd, &one, 1, 0) == 1;
    }
    static bool readAll(int fd, void *to, size_t n, uint64_t at) {
        for (size_t got = 0; got < n;) {
            const int rc = readSome(fd, (uint8_t *)to + got, n - got, at + got);
            if (rc <= 0) return false;
            got += (size_t)rc;
        }
        return true;
    }
    bool readAt(size_t which, void *to, size_t n, uint64_t at) const {
        std::shared_ptr<Opened> file;
        {
            std::lock_guard<std::mutex> hold(openedLock_);
            if (which >= opened_.size()) return false;
            file = opened_[which];
        }
        if (readAll(file->fd, to, n, at)) return true;
        {
            std::lock_guard<std::mutex> hold(openedLock_);
            // One lost file means a sleep, so all are opened again, unless a thread already
            // did: the number of a lost one can be given to the next file that is opened,
            // and would then read the wrong one. For the same reason, look before opening.
            if (opened_[which] == file) {
                for (auto &o : opened_) o->lost = !works(o->fd);
                for (auto &o : opened_) {
                    auto fresh = std::make_shared<Opened>(o->path, openFile(o->path));
                    if (fresh->fd < 0 || fresh->size != o->size) continue;
                    o = fresh;
                    fprintf(stderr, "[fs] %s opened again\n", o->path.c_str());
                }
            }
            file = opened_[which];
        }
        const bool ok = readAll(file->fd, to, n, at);
        // Not for good: the card may answer again later.
        const char *was = ok ? kNotRead : "";
        problem_.compare_exchange_strong(was, ok ? "" : kNotRead);
        return ok;
    }
};

} // namespace hpak
