/* The files of a packed XP, VX or VX Ace game, read in place.
 *
 * The game packer puts the many files of a game into hardrpg.pak and
 * hardrpg.p.. (backends/mvmz/runtime/src/hpak.h): copying 24,000 small files
 * to a memory card takes hours, and every one of them costs a whole cluster.
 *
 * Ruby, PhysFS, SDL and the decoders all reach files through the same few
 * newlib calls, which other files here wrap already (vita_file_writes.c,
 * vita_stat_cache.c, vita_boot_pack.c). Those wrappers ask this one first, so
 * there is one path for all of them and none of them knows about containers:
 *
 * - open for reading gives a dup() of hardrpg.pak's descriptor, a real one to
 *   every other call; reads, seeks and fstat on it are answered from the
 *   container. Nothing is ever unpacked to the card.
 * - stat, listings and "is there such a file" answer as for loose files, with
 *   names compared without ASCII case as the card does. A folder listing is
 *   the container's names together with what lies in that folder on the card.
 * - A loose file wins over the packed one, so patches and saves work.
 * - A game may write, rename or delete anything: a packed file that is opened
 *   for writing or renamed is first copied out, folders that exist only in
 *   the container are made on the card when something is written there, and
 *   deleted names are kept in hardrpg-removed.txt.
 * - A game cannot harm its container: hardrpg.pak and hardrpg.p.. take no
 *   writes and only seem to be deleted, and what a game deletes of its
 *   pictures, sounds and data is there again at the next start. Some games
 *   delete themselves when a file does not have the size it had (LonaRPG).
 * - For that reason a path has the size the file had before it was packed;
 *   an opened file is as long as what is read from it.
 *
 * A game without hardrpg.pak costs one failed open at its start; after that
 * each hook is one test of a flag. ux0:/data/runtime_no_packed.flag turns
 * packed games off, as in the MV/MZ runtime. */
#include "../backends/mvmz/runtime/src/hpak.h"
#include "vita_packed_files.h"

#include <errno.h>
#include <fcntl.h>
#include <reent.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include <psp2/io/dirent.h>
#include <psp2/io/stat.h>

#include <atomic>
#include <unordered_map>
#include <unordered_set>

extern "C" {
extern char *__realpath(const char *path);
DIR *__real_opendir(const char *);
void __real_rewinddir(DIR *);
ssize_t __real_pread(int, void *, size_t, off_t);
/* vita_stat_cache.c: the wrappers below this one. */
DIR *vitaStatCacheOpendir(const char *);
struct dirent *vitaStatCacheReaddir(DIR *);
int vitaStatCacheClosedir(DIR *);
}

namespace {

constexpr int kFds = 256;
constexpr size_t kSmall = 32u << 10, kWindow = 128u << 10;
const char kRemoved[] = "hardrpg-removed.txt";

struct OpenFile { const hpak::Entry *entry; int64_t pos; bool source; };
struct Listing {
    std::string folder;
    std::vector<std::string> names;     // of the container
    std::unordered_set<uint64_t> seen;  // their paths, to name each once
    size_t at = 0;
    bool loose = false;                 // the folder is on the card too
    struct dirent out {};
};

std::atomic<bool> on{false};
hpak::Pack pack;
std::string root;             // absolute, as given
SceIoStat pakStat;            // the times every packed file and folder shows
int pakFd = -1;

std::mutex nameLock;
std::unordered_set<uint64_t> replaced;   // packed files that are on the card too
std::unordered_set<uint64_t> removed;    // packed files the game deleted
std::unordered_set<uint64_t> goneFolders;   // and folders, until it closes
std::atomic<const hpak::Entry *> opened[kFds];
OpenFile files[kFds];
std::mutex listLock;
std::unordered_map<DIR *, Listing> lists;

/* The last piece read for small reads: a script or a picture header is read in
 * bits, and files that belong together lie together. */
std::mutex windowLock;
std::vector<uint8_t> window;
uint32_t windowBlock = 0;                // of the file it belongs to
uint64_t windowAt = 0;
size_t windowSize = 0;

/* The path inside the game folder, or false. */
bool inside(const char *path, std::string *rel)
{
    if (!path || !*path) return false;
    char *abs = __realpath(path);
    if (!abs) return false;
    size_t n = strlen(abs);
    while (n > root.size() && abs[n - 1] == '/') --n;
    const bool ours = n >= root.size() && strncasecmp(abs, root.c_str(), root.size()) == 0 &&
                      (n == root.size() || abs[root.size()] == '/');
    if (ours) rel->assign(abs + std::min(n, root.size() + 1), n - std::min(n, root.size() + 1));
    free(abs);
    return ours;
}

std::string parentOf(const std::string &rel)
{
    const size_t slash = rel.rfind('/');
    return slash == std::string::npos ? std::string() : rel.substr(0, slash);
}

/* A folder of the container that the game has not deleted. */
bool packedFolder(const std::string &rel)
{
    if (!pack.isDir(rel)) return false;
    std::lock_guard<std::mutex> hold(nameLock);
    return goneFolders.empty() || !goneFolders.count(hpak::hashPath(rel));
}

enum class What { Card, File, Folder, Missing };   // Card: only the card knows

What look(const std::string &rel, const hpak::Entry **entry)
{
    if (const hpak::Entry *e = pack.find(rel)) {
        std::lock_guard<std::mutex> hold(nameLock);
        if (replaced.count(e->hash) || removed.count(e->hash)) return What::Card;
        *entry = e;
        return What::File;
    }
    if (rel.empty()) return What::Card;
    if (packedFolder(rel)) return What::Folder;
    const std::string parent = parentOf(rel);
    return pack.isDir(parent) && !pack.looseFolder(parent) ? What::Missing : What::Card;
}

int fail(struct _reent *r, int error) { r->_errno = error; return -1; }

/* Folders that so far exist only in the container. */
void makeFolders(const std::string &rel)
{
    const std::string parent = parentOf(rel);
    if (parent.empty() || !packedFolder(parent) || pack.looseFolder(parent)) return;
    pack.wrote(root + "/" + rel);         // first, or mkdir would be told that it exists
    for (size_t slash = parent.find('/');; slash = parent.find('/', slash + 1)) {
        mkdir((root + "/" + parent.substr(0, slash)).c_str(), 0777);
        if (slash == std::string::npos) break;
    }
}

void saveRemoved(const std::string &rel)
{
    if (FILE *f = fopen((root + "/" + kRemoved).c_str(), "ab")) {
        fprintf(f, "%s\n", rel.c_str());
        fclose(f);
    }
}

/* What the game is made of. A game deletes this to destroy itself, or to make it
 * anew (Pokemon Essentials' data): neither needs the packed file gone for good. */
bool isContent(const std::string &rel)
{
    for (const char *top : {"graphics/", "audio/", "data/", "fonts/", "movies/", "system/"})
        if (strncasecmp(rel.c_str(), top, strlen(top)) == 0) return true;
    return false;
}

void hide(const std::string &rel, const hpak::Entry &e, bool forGood)
{
    {
        std::lock_guard<std::mutex> hold(nameLock);
        replaced.erase(e.hash);
        if (!removed.insert(e.hash).second) return;
    }
    if (forGood) saveRemoved(rel);
}

/* The packed file becomes a loose one with the same contents. */
bool copyOut(const std::string &rel, const hpak::Entry &e)
{
    makeFolders(rel);
    const std::string to = root + "/" + rel, temp = to + ".hrtmp";
    FILE *f = fopen(temp.c_str(), "wb");
    if (!f) return false;
    std::vector<uint8_t> piece(std::min<size_t>(e.rawSize, 256u << 10));
    bool ok = true;
    for (uint32_t at = 0; ok && at < e.rawSize;) {
        const size_t n = std::min<size_t>(piece.size(), e.rawSize - at);
        ok = pack.readPart(e, at, n, piece.data()) && fwrite(piece.data(), 1, n, f) == n;
        at += (uint32_t)n;
    }
    ok = fclose(f) == 0 && ok;
    ok = ok && rename(temp.c_str(), to.c_str()) == 0;
    if (!ok) unlink(temp.c_str());
    return ok;
}

bool readSome(const hpak::Entry &e, uint64_t at, uint8_t *to, size_t n)
{
    if (n >= kSmall || e.size != e.rawSize) return pack.readPart(e, at, n, to);
    std::unique_lock<std::mutex> hold(windowLock, std::try_to_lock);
    if (!hold.owns_lock()) return pack.readPart(e, at, n, to);   // never wait for another's read
    if (windowBlock != e.block || at < windowAt || at + n > windowAt + windowSize) {
        /* As far as the reader has come, so that a look at one header reads little. */
        const bool goesOn = windowSize && windowBlock == e.block && at == windowAt + windowSize;
        const size_t want = std::min<uint64_t>(goesOn ? kWindow : kSmall, e.rawSize - at);
        windowSize = 0;
        if (window.size() < want) window.resize(want);
        if (!pack.readPart(e, at, want, window.data())) return false;
        windowBlock = e.block;
        windowAt = at;
        windowSize = want;
    }
    memcpy(to, window.data() + (at - windowAt), n);
    return true;
}

/* Pokemon Essentials makes its data anew, and deletes the old, when a text is as
 * new as the data made from it: a container has one time for all its files. */
bool isSource(const std::string &rel)
{
    const size_t dot = rel.rfind('.');
    if (dot == std::string::npos) return false;
    for (const char *ext : {".txt", ".rb", ".csv"})
        if (strcasecmp(rel.c_str() + dot, ext) == 0) return true;
    return false;
}

void fill(SceIoStat *st, const hpak::Entry *e, bool source, bool opened = false)
{
    *st = pakStat;
    if (source) {
        for (SceDateTime *t : {&st->st_mtime, &st->st_ctime}) {
            t->year -= 1;
            if (t->day > 28) t->day = 28;
        }
    }
    st->st_mode = (pakStat.st_mode & 0777) | (e ? SCE_S_IFREG : SCE_S_IFDIR | 0111);
    st->st_size = !e ? 0 : opened ? e->rawSize : pack.originalSize(*e);
}

/* What is on the card in folders the container has too. */
void findReplaced()
{
    std::vector<std::string> todo{""};
    while (!todo.empty()) {
        const std::string at = todo.back();
        todo.pop_back();
        DIR *d = opendir((root + "/" + at).c_str());
        if (!d) continue;
        while (struct dirent *x = readdir(d)) {
            const std::string sub = at.empty() ? x->d_name : at + "/" + x->d_name;
            if (const hpak::Entry *e = pack.find(sub)) replaced.insert(e->hash);
            else if (strcmp(x->d_name, ".") && strcmp(x->d_name, "..") && pack.isDir(sub)) todo.push_back(sub);
        }
        closedir(d);
    }
    if (FILE *f = fopen((root + "/" + kRemoved).c_str(), "rb")) {
        char line[1024];
        while (fgets(line, sizeof(line), f)) {
            line[strcspn(line, "\r\n")] = 0;
            if (const hpak::Entry *e = pack.find(line)) removed.insert(e->hash);
        }
        fclose(f);
    }
}

} // namespace

extern "C" {

const char *vitaPackedStart(const char *folder)
{
    if (on || !folder || !*folder) return "";
    char *abs = __realpath(folder);
    if (!abs) return "";
    root = abs;
    free(abs);
    while (root.size() > 1 && root.back() == '/') root.pop_back();
    pack.open(root, true);
    if (!pack.loaded()) return pack.problem();
    const std::string index = root + "/hardrpg.pak";
    memset(&pakStat, 0, sizeof(pakStat));
    pakFd = open(index.c_str(), O_RDONLY);
    if (pakFd < 0 || sceIoGetstat(index.c_str(), &pakStat) < 0) return "hardrpg.pak cannot be opened";
    findReplaced();
    on = true;
    return "";
}

/* A descriptor, -1 when only the card knows, -2 when it failed (errno is set). */
int vitaPackedOpen(struct _reent *r, const char *path)
{
    std::string rel;
    if (!on || !inside(path, &rel)) return -1;
    const hpak::Entry *e = nullptr;
    switch (look(rel, &e)) {
    case What::Card: return -1;
    case What::Folder:
        if (pack.looseFolder(rel)) return -1;   // newlib's opendir opens it
        fail(r, EISDIR);
        return -2;
    case What::Missing: fail(r, ENOENT); return -2;
    case What::File: break;
    }
    const int fd = dup(pakFd);
    if (fd < 0 || fd >= kFds) {
        /* No free descriptor. dup() says EBADF then, but Ruby only collects the
         * files a game left open, and tries again, when it hears EMFILE. */
        if (fd >= 0) close(fd);
        fail(r, EMFILE);
        return -2;
    }
    files[fd] = {e, 0, isSource(rel)};
    opened[fd].store(e, std::memory_order_release);
    r->_errno = 0;
    return fd;
}

int vitaPackedHas(int fd)
{
    return on && fd >= 0 && fd < kFds && opened[fd].load(std::memory_order_acquire) != nullptr;
}

int vitaPackedRead(struct _reent *r, int fd, void *to, size_t n)
{
    OpenFile &f = files[fd];
    const int64_t left = (int64_t)f.entry->rawSize - f.pos;
    n = left <= 0 ? 0 : (size_t)std::min<uint64_t>(n, (uint64_t)left);
    if (n && !readSome(*f.entry, (uint64_t)f.pos, (uint8_t *)to, n)) return fail(r, EIO);
    f.pos += n;
    return (int)n;
}

int64_t vitaPackedSeek(struct _reent *r, int fd, int64_t offset, int whence)
{
    OpenFile &f = files[fd];
    const int64_t base = whence == SEEK_SET ? 0 : whence == SEEK_CUR ? f.pos : (int64_t)f.entry->rawSize;
    if ((whence != SEEK_SET && whence != SEEK_CUR && whence != SEEK_END) || base + offset < 0) return fail(r, EINVAL);
    return f.pos = base + offset;
}

ssize_t __wrap_pread(int fd, void *to, size_t n, off_t at)
{
    if (!vitaPackedHas(fd)) return __real_pread(fd, to, n, at);
    const hpak::Entry &e = *files[fd].entry;
    if (at < 0) { errno = EINVAL; return -1; }
    n = (uint64_t)at >= e.rawSize ? 0 : (size_t)std::min<uint64_t>(n, e.rawSize - (uint64_t)at);
    if (n && !pack.readPart(e, (uint64_t)at, n, (uint8_t *)to)) { errno = EIO; return -1; }
    return (ssize_t)n;
}

void vitaPackedClosing(int fd)
{
    if (vitaPackedHas(fd)) opened[fd].store(nullptr, std::memory_order_release);
}

/* 0 or -1 (errno is set) when answered here, 1 when only the card knows. */
int vitaPackedStat(const char *path, SceIoStat *st, int *error)
{
    std::string rel;
    if (!on || !inside(path, &rel)) return 1;
    const hpak::Entry *e = nullptr;
    const What what = look(rel, &e);
    if (what == What::Card) return 1;
    if (what == What::Missing) { *error = ENOENT; return -1; }
    fill(st, e, e && isSource(rel));
    return 0;
}

int vitaPackedFileSize(int fd, SceIoStat *st) { fill(st, files[fd].entry, files[fd].source, true); return 0; }

/* The size a file on the card had before it was converted: pictures the launcher shows, a game's archive. */
uint32_t vitaPackedLooseSize(const char *path, uint32_t now)
{
    std::string rel;
    return on && pack.knowsLoose() && inside(path, &rel) ? (uint32_t)pack.looseSize(rel, now) : now;
}

/* Before an open for writing, a rename, mkdir, unlink or rmdir: 1 to go on,
 * 0 when it is done, -1 when it cannot be (errno is set). */
int vitaPackedBeforeWrite(struct _reent *r, const char *path, int flags)
{
    std::string rel;
    if (!on || !inside(path, &rel) || rel.empty()) return 1;
    if (hpak::ownFile(rel)) return fail(r, EACCES);
    const hpak::Entry *e = nullptr;
    const What what = look(rel, &e);
    if (what == What::Folder) return fail(r, EISDIR);
    if (what == What::File) {
        if ((flags & O_CREAT) && (flags & O_EXCL)) return fail(r, EEXIST);
        if (!(flags & O_TRUNC) && !copyOut(rel, *e)) return fail(r, EIO);
    }
    if (what == What::Card || (flags & O_CREAT)) makeFolders(rel);
    /* Without O_CREAT the file has to be there before it can be emptied. */
    if (what == What::File && (flags & O_TRUNC) && !(flags & O_CREAT) && !copyOut(rel, *e)) return fail(r, EIO);
    return 1;
}

/* A file was opened for writing, or a name came to be by a rename. */
void vitaPackedWrote(const char *path)
{
    std::string rel;
    if (!on || !inside(path, &rel)) return;
    pack.wrote(root + "/" + rel);
    if (const hpak::Entry *e = pack.find(rel)) {
        std::lock_guard<std::mutex> hold(nameLock);
        replaced.insert(e->hash);
    }
}

int vitaPackedBeforeRename(struct _reent *r, const char *from, const char *to)
{
    std::string a, b;
    if (!on) return 1;
    if (inside(from, &a)) {
        if (a.empty() || hpak::ownFile(a)) return fail(r, EACCES);
        const hpak::Entry *e = nullptr;
        const What what = look(a, &e);
        if (what == What::Folder) return fail(r, EACCES);
        if (what == What::Missing) return fail(r, ENOENT);
        if (what == What::File && !copyOut(a, *e)) return fail(r, EIO);
    }
    if (inside(to, &b)) {
        if (hpak::ownFile(b)) return fail(r, EACCES);
        if (packedFolder(b)) return fail(r, EEXIST);
        makeFolders(b);
    }
    return 1;
}

void vitaPackedRenamed(const char *from, const char *to)
{
    std::string rel;
    if (!on) return;
    if (inside(from, &rel))
        if (const hpak::Entry *e = pack.find(rel)) hide(rel, *e, true);
    vitaPackedWrote(to);
}

int vitaPackedBeforeMkdir(struct _reent *r, const char *path)
{
    std::string rel;
    if (!on || !inside(path, &rel) || rel.empty()) return 1;
    if (packedFolder(rel) && !pack.looseFolder(rel)) return fail(r, EEXIST);
    makeFolders(rel);
    if (pack.isDir(rel)) {      // deleted before, and now made again, empty
        pack.wrote(root + "/" + rel + "/.");
        std::lock_guard<std::mutex> hold(nameLock);
        goneFolders.erase(hpak::hashPath(rel));
    }
    return 1;
}

int vitaPackedBeforeUnlink(struct _reent *r, const char *path)
{
    std::string rel;
    if (!on || !inside(path, &rel)) return 1;
    if (hpak::ownFile(rel)) return 0;      // as if it worked
    const hpak::Entry *e = nullptr;
    switch (look(rel, &e)) {
    case What::Card: return 1;
    case What::Folder: return fail(r, EISDIR);
    case What::Missing: return fail(r, ENOENT);
    case What::File: break;
    }
    hide(rel, *e, !isContent(rel));
    return 0;
}

void vitaPackedUnlinked(const char *path)
{
    std::string rel;
    if (!on || !inside(path, &rel)) return;
    if (const hpak::Entry *e = pack.find(rel)) hide(rel, *e, !isContent(rel));
}

/* 1 when the card has the folder too, or only the card: vitaPackedRmdirDone after it is gone there. */
int vitaPackedBeforeRmdir(const char *path)
{
    std::string rel;
    if (!on || !inside(path, &rel) || !packedFolder(rel)) return 1;
    bool empty = !rel.empty();
    for (const std::string &name : empty ? pack.list(rel) : std::vector<std::string>()) {
        const std::string sub = rel + "/" + name;
        if (pack.isDir(sub)) empty = !packedFolder(sub);
        else {
            std::lock_guard<std::mutex> hold(nameLock);
            empty = removed.count(hpak::hashPath(sub)) != 0;
        }
        if (!empty) break;
    }
    if (!empty) { errno = ENOTEMPTY; return -1; }
    if (pack.looseFolder(rel)) return 1;
    vitaPackedRmdirDone(path);
    return 0;
}

void vitaPackedRmdirDone(const char *path)
{
    std::string rel;
    if (!on || !inside(path, &rel) || !pack.isDir(rel)) return;
    std::lock_guard<std::mutex> hold(nameLock);
    goneFolders.insert(hpak::hashPath(rel));
}

DIR *__wrap_opendir(const char *path)
{
    std::string rel;
    if (!on || !inside(path, &rel) || !(packedFolder(rel) || pack.knowsLoose())) return vitaStatCacheOpendir(path);
    Listing l;
    l.folder = rel;
    l.loose = rel.empty() || !packedFolder(rel) || pack.looseFolder(rel);
    for (std::string &name : pack.list(rel)) {
        const std::string sub = rel.empty() ? name : rel + "/" + name;
        const uint64_t hash = hpak::hashPath(sub);
        if (pack.isDir(sub)) {
            if (!packedFolder(sub)) continue;
        } else {
            std::lock_guard<std::mutex> hold(nameLock);
            if (replaced.count(hash) || removed.count(hash)) continue;
        }
        l.seen.insert(hash);
        l.names.push_back(std::move(name));
    }
    /* The handle of a folder that is only in the container is one of the game folder. */
    DIR *d = l.loose ? vitaStatCacheOpendir(path) : __real_opendir(root.c_str());
    if (!d) return nullptr;
    std::lock_guard<std::mutex> hold(listLock);
    lists[d] = std::move(l);
    return d;
}

struct dirent *__wrap_readdir(DIR *d)
{
    Listing *l = nullptr;
    if (on) {
        std::lock_guard<std::mutex> hold(listLock);
        auto it = lists.find(d);
        if (it != lists.end()) l = &it->second;     // stays where it is until closedir
    }
    if (!l) return vitaStatCacheReaddir(d);
    const std::string prefix = l->folder.empty() ? "" : l->folder + "/";
    if (l->at < l->names.size()) {
        const std::string &name = l->names[l->at++];
        memset(&l->out, 0, sizeof(l->out));
        fill(&l->out.d_stat, pack.isDir(prefix + name) ? nullptr : pack.find(prefix + name), isSource(name));
        strncpy(l->out.d_name, name.c_str(), sizeof(l->out.d_name) - 1);
        return &l->out;
    }
    while (l->loose) {
        struct dirent *x = vitaStatCacheReaddir(d);
        if (!x) return x;
        if (l->folder.empty() && hpak::ownFile(x->d_name)) continue;
        if (l->seen.count(hpak::hashPath(prefix + x->d_name))) continue;
        if (pack.knowsLoose()) x->d_stat.st_size = pack.looseSize(prefix + x->d_name, x->d_stat.st_size);
        return x;
    }
    return nullptr;
}

int __wrap_closedir(DIR *d)
{
    if (on) {
        std::lock_guard<std::mutex> hold(listLock);
        lists.erase(d);
    }
    return vitaStatCacheClosedir(d);
}

void __wrap_rewinddir(DIR *d)
{
    if (on) {
        std::lock_guard<std::mutex> hold(listLock);
        auto it = lists.find(d);
        if (it != lists.end()) it->second.at = 0;
    }
    __real_rewinddir(d);
}

} // extern "C"
