/* Counts the times this process may have added a file or folder: an open
 * for writing, a rename, a mkdir. Ruby, SDL and PhysFS all reach these
 * through newlib, linked with --wrap. FileSystem uses the count to know
 * when a directory listing it holds can still be trusted. */
#include <fcntl.h>
#include <reent.h>
#include <stdatomic.h>
#include <strings.h>
#include <sys/types.h>

static atomic_uint writeGeneration;

unsigned vitaFileWriteGeneration(void)
{
    return atomic_load_explicit(&writeGeneration, memory_order_acquire);
}

/* HardRPG's own files (logs, reports, crash copies, the image-load history)
 * are written all the time and never hold game assets; games and RTPs under
 * ux0:/data/hardrpg/games and /rtp still count, as does anything elsewhere. */
int vitaEngineOwnPath(const char *path)
{
    static const char *const roots[] = {"ux0:/data/hardrpg/", "ux0:data/hardrpg/"};
    for (unsigned i = 0; path && i < sizeof(roots) / sizeof(roots[0]); ++i)
    {
        const size_t n = __builtin_strlen(roots[i]);
        if (strncasecmp(path, roots[i], n) != 0)
            continue;
        const char *rest = path + n;
        return strncasecmp(rest, "games/", 6) != 0 && strncasecmp(rest, "rtp/", 4) != 0 &&
               strcasecmp(rest, "games") != 0 && strcasecmp(rest, "rtp") != 0;
    }
    return 0;
}

/* The folders of the last writes, so a listing is only taken again when a
 * write went into that folder: a save in the game folder must not make the
 * next missing-sprite lookup list Graphics/Battlers again (Pokemon
 * Insurgence: 5643 files, 3.7 s on the card). Only the end of each folder
 * path is kept, lower case: listings are named relative to the mounts. */
#define RECENT_WRITES 128
#define RECENT_DIR_MAX 96
/* No lock: a writer clears gen, fills dir, then publishes gen; a reader that
 * sees gen change under it, or a slot not published yet, assumes a change.
 * (A spin lock could hang on the Vita, whose scheduler never runs a
 * preempted lower-priority holder while a higher one spins on its core.) */
static struct { atomic_uint gen; char dir[RECENT_DIR_MAX]; } recent[RECENT_WRITES];
static atomic_uint recentNext;

void vitaFileNoteWrite(const char *path)
{
    if (!path || vitaEngineOwnPath(path))
        return;
    size_t len = __builtin_strlen(path);
    while (len > 0 && path[len - 1] == '/')
        --len;
    size_t end = len;
    while (end > 0 && path[end - 1] != '/' && path[end - 1] != ':')
        --end;
    if (end > 0)
        --end; /* the folder holding the written name */
    const size_t start = end > RECENT_DIR_MAX - 1 ? end - (RECENT_DIR_MAX - 1) : 0;
    const unsigned slot = atomic_fetch_add_explicit(&recentNext, 1, memory_order_relaxed) % RECENT_WRITES;
    atomic_store_explicit(&recent[slot].gen, 0, memory_order_release);
    atomic_thread_fence(memory_order_seq_cst);
    size_t n = 0;
    for (size_t i = start; i < end; ++i)
    {
        const char c = path[i];
        recent[slot].dir[n++] = (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : (c == '\\' ? '/' : c);
    }
    recent[slot].dir[n] = '\0';
    const unsigned gen = atomic_fetch_add_explicit(&writeGeneration, 1, memory_order_acq_rel) + 1;
    atomic_store_explicit(&recent[slot].gen, gen, memory_order_release);
}

/* True when a write since generation `since` may have changed the listing of
 * dir (a mount-relative folder, "" for the root): one went into a folder whose
 * path ends with dir (or into an unknown folder), or the record of the writes
 * since then is incomplete. */
int vitaFolderWrittenSince(const char *dir, unsigned since)
{
    const unsigned now = vitaFileWriteGeneration();
    if (now == since)
        return 0;
    if (!dir || !*dir)
        return 1;
    size_t dlen = __builtin_strlen(dir);
    while (dlen > 0 && dir[dlen - 1] == '/')
        --dlen;
    if (dlen == 0 || dlen >= RECENT_DIR_MAX - 1)
        return 1;
    unsigned seen = 0;
    for (unsigned i = 0; i < RECENT_WRITES; ++i)
    {
        const unsigned g1 = atomic_load_explicit(&recent[i].gen, memory_order_acquire);
        if (g1 == 0 || (int)(g1 - since) <= 0 || (int)(g1 - now) > 0)
            continue;
        char w[RECENT_DIR_MAX];
        __builtin_memcpy(w, recent[i].dir, RECENT_DIR_MAX);
        w[RECENT_DIR_MAX - 1] = '\0';
        atomic_thread_fence(memory_order_seq_cst);
        if (atomic_load_explicit(&recent[i].gen, memory_order_acquire) != g1)
            return 1; /* rewritten while read */
        ++seen;
        const size_t wlen = __builtin_strlen(w);
        if (wlen == 0)
            return 1; /* relative name: folder unknown */
        if (wlen < dlen || strncasecmp(w + wlen - dlen, dir, dlen) != 0)
            continue;
        if (wlen == dlen || w[wlen - dlen - 1] == '/' || w[wlen - dlen - 1] == ':')
            return 1;
        if (wlen == RECENT_DIR_MAX - 1)
            return 1; /* cut short: cannot tell */
    }
    return seen != now - since; /* older writes already overwritten, or one not published yet */
}

extern int __real__open_r(struct _reent *, const char *, int, int);
extern int __real__rename_r(struct _reent *, const char *, const char *);
extern int __real__mkdir_r(struct _reent *, const char *, int);

/* vita_stat_cache.c: drops cached folder contents that a change touches. */
void *vitaStatCacheBeginWrite(const char *path);
void vitaStatCacheOpened(void *dir, int fd);
void vitaStatCacheChanged(const char *path, int subtree);

/* vita_boot_pack.c: small game files answered from one pack file. */
int vitaBootPackOpen(struct _reent *r, const char *path, int flags);
void vitaBootPackOpened(const char *path, int flags, int fd);

#include "vita_packed_files.h"

int __wrap__open_r(struct _reent *r, const char *path, int flags, int mode)
{
    const int writes = (flags & (O_WRONLY | O_RDWR | O_CREAT | O_TRUNC)) != 0;
    if (!writes)
    {
        const int inGame = vitaPackedOpen(r, path);
        if (inGame != -1)
            return inGame < 0 ? -1 : inGame;
        const int packed = vitaBootPackOpen(r, path, flags);
        if (packed >= 0)
            return packed;
    }
    else if (vitaPackedBeforeWrite(r, path, flags) < 0)
        return -1;
    void *dir = writes ? vitaStatCacheBeginWrite(path) : NULL;
    const int result = __real__open_r(r, path, flags, mode);
    if (!writes)
        vitaBootPackOpened(path, flags, result);
    /* Counted after the call, so a listing made after the count was read
     * already shows the file. */
    if (writes)
    {
        vitaStatCacheOpened(dir, result);
        if (result >= 0)
            vitaPackedWrote(path);
        vitaFileNoteWrite(path);
    }
    return result;
}

/* newlib's truncate goes past open. */
extern int __real_truncate(const char *, off_t);
int __wrap_truncate(const char *path, off_t size)
{
    if (vitaPackedBeforeWrite(_REENT, path, O_WRONLY) < 0)
        return -1;
    const int result = __real_truncate(path, size);
    if (result == 0)
        vitaPackedWrote(path);
    vitaStatCacheChanged(path, 0);
    vitaFileNoteWrite(path);
    return result;
}

int __wrap__rename_r(struct _reent *r, const char *from, const char *to)
{
    if (vitaPackedBeforeRename(r, from, to) < 0)
        return -1;
    const int result = __real__rename_r(r, from, to);
    if (result == 0)
        vitaPackedRenamed(from, to);
    vitaStatCacheChanged(from, 1);
    vitaStatCacheChanged(to, 1);
    vitaFileNoteWrite(to);
    return result;
}

int __wrap__mkdir_r(struct _reent *r, const char *path, int mode)
{
    if (vitaPackedBeforeMkdir(r, path) < 0)
        return -1;
    const int result = __real__mkdir_r(r, path, mode);
    vitaStatCacheChanged(path, 1);
    vitaFileNoteWrite(path);
    return result;
}
