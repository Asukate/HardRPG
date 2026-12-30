#!/usr/bin/env python3
"""Host test for src/vita_stat_cache.c: negative ENOENT caching, write
invalidation, unlocked directory listing, and several threads at once."""
import os
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

STUBS = {
    "fcntl.h": """
#pragma once
""",
    "reent.h": """
#pragma once
struct _reent { int _errno; };
""",
    "sys/stat.h": """
#pragma once
#include <stdint.h>
#include <time.h>
#define S_IFMT 0170000
#define S_IFREG 0100000
#define S_IFDIR 0040000
struct stat {
    uint32_t st_mode;
    uint32_t st_size;
    time_t st_atime, st_mtime, st_ctime;
};
""",
    "sys/dirent.h": """
#pragma once
#include <stdint.h>
typedef struct { int dummy; } DIR;
typedef struct SceDateTime { uint16_t year, month, day, hour, minute, second; uint32_t microsecond; } SceDateTime;
typedef struct SceIoStat { uint32_t st_mode; uint32_t st_attr; int64_t st_size; SceDateTime st_ctime, st_atime, st_mtime; uint32_t st_private[6]; } SceIoStat;
struct dirent { SceIoStat d_stat; char d_name[256]; };
""",
    "psp2/io/stat.h": """
#pragma once
#include <sys/dirent.h>
#define SCE_S_IFREG 0x2000
#define SCE_S_IFDIR 0x1000
typedef uint32_t SceMode;
int sceIoGetstat(const char *file, SceIoStat *stat);
""",
    "psp2/io/dirent.h": """
#pragma once
#include <psp2/io/stat.h>
typedef int SceUID;
typedef struct SceIoDirent { SceIoStat d_stat; char d_name[256]; void *d_private; int dummy; } SceIoDirent;
SceUID sceIoDopen(const char *dirname);
int sceIoDread(SceUID dir, SceIoDirent *dirp);
int sceIoDclose(SceUID dir);
""",
    "psp2/kernel/processmgr.h": """
#pragma once
#include <stdint.h>
uint64_t sceKernelGetProcessTimeWide(void);
""",
    "psp2/kernel/threadmgr.h": """
#pragma once
#include <stdint.h>
int sceKernelDelayThread(uint32_t delay);
""",
    "psp2/rtc.h": """
#pragma once
#include <time.h>
#include <psp2/io/stat.h>
int sceRtcGetTime_t(const SceDateTime *time, time_t *t);
""",
}

HARNESS = r"""
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>

#include "vita_stat_cache.c"

static uint64_t g_now = 1000000;
static int g_stat_calls = 0;
static int g_dopen_calls = 0;
static int g_exists_icon = 0;
static int g_return_eio = 0;
static int g_reenter_in_dread = 0;
static int g_invalidate_in_dread = 0;
static int g_dread_idx = 0;
static int g_reentered_ok = 0;

uint64_t sceKernelGetProcessTimeWide(void) { return g_now; }
int sceKernelDelayThread(uint32_t delay) { (void)delay; return 0; }
int sceRtcGetTime_t(const SceDateTime *time, time_t *t) { (void)time; *t = 1700000000; return 0; }

char *__realpath(const char *path) { return strdup(path); }
int __vita_sce_errno_to_errno(int sce, int def) {
    if (sce == (int)0x80010002) return ENOENT;
    if (sce == (int)0x80010005) return EIO;
    return def ? def : EIO;
}
void vitaFileNoteWrite(const char *path) { (void)path; }
int vitaEngineOwnPath(const char *path) { return strncmp(path, "ux0:/data/hardrpg/logs/", 23) == 0; }
void vitaBootPackClosed(int fd) { (void)fd; }
/* The game here is not a packed one. */
int vitaPackedStat(const char *p, SceIoStat *st, int *e) { (void)p; (void)st; (void)e; return 1; }
int vitaPackedBeforeUnlink(struct _reent *r, const char *p) { (void)r; (void)p; return 1; }
void vitaPackedUnlinked(const char *p) { (void)p; }
int vitaPackedFolder(const char *p) { (void)p; return 0; }
void vitaPackedClosing(int fd) { (void)fd; }
uint32_t vitaPackedLooseSize(const char *p, uint32_t now) { (void)p; return now; }
int vitaPackedBeforeRmdir(const char *p) { (void)p; return 1; }
void vitaPackedRmdirDone(const char *p) { (void)p; }

int __real__stat_r(struct _reent *r, const char *p, struct stat *st) { (void)r; (void)p; (void)st; return -1; }
int __real__close_r(struct _reent *r, int fd) { (void)r; (void)fd; return 0; }
int __real__unlink_r(struct _reent *r, const char *p) { (void)r; (void)p; return 0; }
int __real_rmdir(const char *p) { (void)p; return 0; }
int __real_utimes(const char *p, const struct timeval *tv) { (void)p; (void)tv; return 0; }
DIR *__real_opendir(const char *p) { (void)p; return NULL; }
struct dirent *__real_readdir(DIR *d) { (void)d; return NULL; }
int __real_closedir(DIR *d) { (void)d; return 0; }

int sceIoGetstat(const char *file, SceIoStat *st) {
    if (strcmp(file, "ux0:/data/hardrpg/statcache_off.flag") == 0)
        return (int)0x80010002;
    g_stat_calls++;
    g_now += 50000; /* simulate 50 ms SD card stat */
    if (g_return_eio)
        return (int)0x80010005;
    if (strcmp(file, "ux0:/data/game/Graphics/Icons") == 0) {
        memset(st, 0, sizeof(*st));
        st->st_mode = SCE_S_IFDIR;
        st->st_size = 96 * 3374; /* large folder */
        return 0;
    }
    if (strcmp(file, "ux0:/data/game/Graphics/Small") == 0) {
        memset(st, 0, sizeof(*st));
        st->st_mode = SCE_S_IFDIR;
        st->st_size = 96 * 4; /* tiny folder -> worthListing quickly */
        return 0;
    }
    if (strcmp(file, "ux0:/data/game/Graphics/Icons/icon10b.txt") == 0) {
        if (!g_exists_icon)
            return (int)0x80010002;
        memset(st, 0, sizeof(*st));
        st->st_mode = SCE_S_IFREG;
        st->st_size = 123;
        return 0;
    }
    if (strcmp(file, "ux0:/data/game/Graphics/Other/present.png") == 0) {
        memset(st, 0, sizeof(*st));
        st->st_mode = SCE_S_IFREG;
        st->st_size = 456;
        return 0;
    }
    return (int)0x80010002;
}

SceUID sceIoDopen(const char *dirname) {
    (void)dirname;
    g_dopen_calls++;
    g_dread_idx = 0;
    return 42;
}

int sceIoDread(SceUID dir, SceIoDirent *dirp) {
    (void)dir;
    if (g_dread_idx == 0) {
        if (g_reenter_in_dread) {
            /* If listDir held the global lock, this stat would spin forever! */
            struct _reent re = {0};
            struct stat st;
            int r = __wrap__stat_r(&re, "ux0:/data/game/Graphics/Other/present.png", &st);
            assert(r == 0 && st.st_size == 456);
            g_reentered_ok = 1;
        }
        if (g_invalidate_in_dread) {
            vitaStatCacheChanged("ux0:/data/game/Graphics/Small/newfile.png", 0);
        }
        memset(dirp, 0, sizeof(*dirp));
        strcpy(dirp->d_name, "listed.png");
        dirp->d_stat.st_mode = SCE_S_IFREG;
        dirp->d_stat.st_size = 789;
        g_dread_idx++;
        return 1;
    }
    return 0;
}

int sceIoDclose(SceUID dir) { (void)dir; return 0; }

int main(void) {
    struct _reent re = {0};
    struct stat st;

    /* 1. Repeated ENOENT on missing file in large dir hits sceIoGetstat ONCE, never lists dir. */
    g_stat_calls = 0;
    g_dopen_calls = 0;
    for (int i = 0; i < 100; ++i) {
        int r = __wrap__stat_r(&re, "ux0:/data/game/Graphics/Icons/icon10b.txt", &st);
        assert(r == -1 && re._errno == ENOENT);
    }
    /* 1 call for dir size estimate + 1 call for actual file stat = 2 total! */
    assert(g_stat_calls == 2);
    assert(g_dopen_calls == 0);
    assert(stats.negHits == 99);
    printf("ok   repeated ENOENT cached after 1 miss (stat_calls=%d negHits=%u dopen=%d)\n",
           g_stat_calls, stats.negHits, g_dopen_calls);

    /* 2. Non-ENOENT error (EIO) is NOT negatively cached. */
    g_return_eio = 1;
    g_stat_calls = 0;
    assert(__wrap__stat_r(&re, "ux0:/data/game/Graphics/Icons/eio.txt", &st) == -1 && re._errno == EIO);
    assert(__wrap__stat_r(&re, "ux0:/data/game/Graphics/Icons/eio.txt", &st) == -1 && re._errno == EIO);
    assert(g_stat_calls == 2);
    g_return_eio = 0;
    printf("ok   transient EIO not negatively cached\n");

    /* 3. Write invalidates the cached ENOENT so newly created file is found immediately. */
    g_exists_icon = 1;
    void *wdir = vitaStatCacheBeginWrite("ux0:/data/game/Graphics/Icons/icon10b.txt");
    vitaStatCacheOpened(wdir, 10);
    __wrap__close_r(&re, 10);
    assert(__wrap__stat_r(&re, "ux0:/data/game/Graphics/Icons/icon10b.txt", &st) == 0);
    assert(st.st_size == 123);
    printf("ok   write invalidates cached ENOENT and sees new file\n");

    /* 4. Unlocked listDir: re-entering __wrap__stat_r inside sceIoDread succeeds without deadlock. */
    g_reenter_in_dread = 1;
    g_reentered_ok = 0;
    g_dopen_calls = 0;
    assert(__wrap__stat_r(&re, "ux0:/data/game/Graphics/Small/m1.png", &st) == -1);
    assert(__wrap__stat_r(&re, "ux0:/data/game/Graphics/Small/m2.png", &st) == -1);
    assert(g_dopen_calls == 1 && g_reentered_ok == 1);
    /* Listed file is now served from cache with 0 card stats. */
    g_stat_calls = 0;
    assert(__wrap__stat_r(&re, "ux0:/data/game/Graphics/Small/listed.png", &st) == 0 && st.st_size == 789);
    assert(g_stat_calls == 0);
    g_reenter_in_dread = 0;
    printf("ok   listDir runs unlocked and commits entries cleanly\n");

    /* 5. Invalidation during unlocked listDir discards stale listing safely. */
    vitaStatCacheChanged("ux0:/data/game/Graphics/Small/reset", 0);
    g_invalidate_in_dread = 1;
    g_dopen_calls = 0;
    assert(__wrap__stat_r(&re, "ux0:/data/game/Graphics/Small/a.png", &st) == -1);
    assert(g_dopen_calls == 1);
    g_invalidate_in_dread = 0;
    /* Because it was invalidated mid-list, dir must NOT be marked complete. */
    Dir *sd = findDir("ux0:/data/game/graphics/small", strlen("ux0:/data/game/graphics/small"),
                      hashBytes("ux0:/data/game/graphics/small", strlen("ux0:/data/game/graphics/small")));
    assert(sd != NULL && sd->complete == 0 && sd->listing == 0);
    printf("ok   invalidation during unlocked listDir discards stale snapshot\n");

    printf("all passed\n");
    return 0;
}
"""

# Several threads make, remove, look up and list files in shared folders of a pretend card. Each
# thread has its own names, so it knows what must be there; answers must be right at every step.
STRESS = r"""
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>

#include "vita_stat_cache.c"

#define DIRS 4
#define THREADS 6
#define NAMES 24
static pthread_mutex_t card = PTHREAD_MUTEX_INITIALIZER;
static int there[DIRS][THREADS * NAMES];
static __thread unsigned seed;
static unsigned rnd(unsigned n) { seed = seed * 1103515245u + 12345u; return (seed >> 8) % n; }
static void breathe(void) { if (rnd(3) == 0) { struct timespec t = {0, 1000 * (1 + rnd(40))}; nanosleep(&t, NULL); } }

uint64_t sceKernelGetProcessTimeWide(void)
{ struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return ((uint64_t)t.tv_sec * 1000000u + t.tv_nsec / 1000) * 400; }
int sceKernelDelayThread(uint32_t delay) { (void)delay; sched_yield(); return 0; }
int sceRtcGetTime_t(const SceDateTime *time, time_t *t) { (void)time; *t = 1; return 0; }
char *__realpath(const char *path) { return strdup(path); }
int __vita_sce_errno_to_errno(int sce, int def) { (void)def; return sce == (int)0x80010002 ? ENOENT : EIO; }
void vitaFileNoteWrite(const char *path) { (void)path; }
int vitaEngineOwnPath(const char *path) { (void)path; return 0; }
void vitaBootPackClosed(int fd) { (void)fd; }
/* The game here is not a packed one. */
int vitaPackedStat(const char *p, SceIoStat *st, int *e) { (void)p; (void)st; (void)e; return 1; }
int vitaPackedBeforeUnlink(struct _reent *r, const char *p) { (void)r; (void)p; return 1; }
void vitaPackedUnlinked(const char *p) { (void)p; }
int vitaPackedFolder(const char *p) { (void)p; return 0; }
void vitaPackedClosing(int fd) { (void)fd; }
uint32_t vitaPackedLooseSize(const char *p, uint32_t now) { (void)p; return now; }
int vitaPackedBeforeRmdir(const char *p) { (void)p; return 1; }
void vitaPackedRmdirDone(const char *p) { (void)p; }
int __real__stat_r(struct _reent *r, const char *p, struct stat *st) { (void)r; (void)p; (void)st; abort(); }
int __real__close_r(struct _reent *r, int fd) { (void)r; (void)fd; return 0; }
static int find(const char *path, int *d, int *n)
{
    int t, k;
    if (sscanf(path, "ux0:/data/game/%*[Dd]%d/%*[Ff]%d_%d", d, &t, &k) != 3) return 0;
    *n = t * NAMES + k;
    return 1;
}
int __real__unlink_r(struct _reent *r, const char *p)
{
    int d, n;
    (void)r;
    if (find(p, &d, &n)) { pthread_mutex_lock(&card); there[d][n] = 0; pthread_mutex_unlock(&card); }
    breathe();
    return 0;
}
int __real_rmdir(const char *p) { (void)p; return 0; }
int __real_utimes(const char *p, const struct timeval *tv) { (void)p; (void)tv; return 0; }
DIR *__real_opendir(const char *p) { (void)p; return NULL; }
struct dirent *__real_readdir(DIR *d) { (void)d; return NULL; }
int __real_closedir(DIR *d) { (void)d; return 0; }
int sceIoGetstat(const char *file, SceIoStat *st)
{
    int d, n, is = 0;
    memset(st, 0, sizeof(*st));
    if (find(file, &d, &n))
    {
        breathe();
        pthread_mutex_lock(&card); is = there[d][n]; pthread_mutex_unlock(&card);
        breathe();
        st->st_mode = SCE_S_IFREG;
        st->st_size = is;
        return is ? 0 : (int)0x80010002;
    }
    if (strstr(file, ".flag")) return (int)0x80010002;
    st->st_mode = SCE_S_IFDIR;
    st->st_size = 96 * 40;
    return 0;
}
static struct { int used, dir, at; } open_[64];
SceUID sceIoDopen(const char *name)
{
    int d;
    if (sscanf(name, "ux0:/data/game/d%d", &d) != 1) return (int)0x80010002;
    pthread_mutex_lock(&card);
    int i = 0;
    while (open_[i].used) ++i;
    open_[i].used = 1; open_[i].dir = d; open_[i].at = 0;
    pthread_mutex_unlock(&card);
    return i;
}
int sceIoDread(SceUID fd, SceIoDirent *e)
{
    if (rnd(10) == 0) breathe();
    pthread_mutex_lock(&card);
    int n = open_[fd].at, d = open_[fd].dir;
    while (n < THREADS * NAMES && !there[d][n]) ++n;
    int got = n < THREADS * NAMES;
    if (got) { sprintf(e->d_name, "F%d_%d", n / NAMES, n % NAMES); e->d_stat.st_mode = SCE_S_IFREG; e->d_stat.st_size = there[d][n]; }
    open_[fd].at = n + 1;
    pthread_mutex_unlock(&card);
    return got;
}
int sceIoDclose(SceUID fd) { pthread_mutex_lock(&card); open_[fd].used = 0; pthread_mutex_unlock(&card); return 0; }

static int wrong;
static void *run(void *arg)
{
    const int me = (int)(intptr_t)arg;
    int mine[DIRS][NAMES] = {{0}};
    struct _reent re = {0};
    char path[128];
    seed = 77u * (me + 1);
    for (int i = 0; i < ROUNDS; ++i)
    {
        int d = rnd(DIRS), n = rnd(NAMES);
        snprintf(path, sizeof(path), "ux0:/data/game/%c%d/%c%d_%d", rnd(2) ? 'd' : 'D', d, rnd(2) ? 'f' : 'F', me, n);
        unsigned what = rnd(40);
        if (what == 0)
        {
            void *w = vitaStatCacheBeginWrite(path);
            breathe();
            pthread_mutex_lock(&card); there[d][me * NAMES + n] = mine[d][n] = i + 1; pthread_mutex_unlock(&card);
            vitaStatCacheOpened(w, me + 100);
            breathe();
            __wrap__close_r(&re, me + 100);
        }
        else if (what == 1)
        {
            __wrap__unlink_r(&re, path);
            mine[d][n] = 0;
        }
        else
        {
            struct stat st;
            int r = __wrap__stat_r(&re, path, &st);
            if ((r == 0) != (mine[d][n] != 0) || (r == 0 && (int)st.st_size != mine[d][n]))
                __atomic_fetch_add(&wrong, 1, __ATOMIC_RELAXED);
            /* names of another thread, as a game that looks for a file being made */
            snprintf(path, sizeof(path), "ux0:/data/game/d%d/f%d_%d", d, (int)rnd(THREADS), (int)rnd(NAMES));
            __wrap__stat_r(&re, path, &st);
        }
    }
    return NULL;
}
int main(void)
{
    enabled(); /* decided once, before any thread */
    pthread_t t[THREADS];
    for (int i = 0; i < THREADS; ++i) pthread_create(&t[i], NULL, run, (void *)(intptr_t)i);
    for (int i = 0; i < THREADS; ++i) pthread_join(t[i], NULL);
    /* everything at rest: every name, cached or not, as on the card; the count of names adds up */
    struct _reent re = {0};
    char path[128];
    for (int d = 0; d < DIRS; ++d)
        for (int n = 0; n < THREADS * NAMES; ++n)
        {
            struct stat st;
            snprintf(path, sizeof(path), "ux0:/data/game/d%d/f%d_%d", d, n / NAMES, n % NAMES);
            int r = __wrap__stat_r(&re, path, &st);
            if ((r == 0) != (there[d][n] != 0)) ++wrong;
        }
    uint32_t sum = 0;
    for (unsigned b = 0; b < DIR_BUCKETS; ++b)
        for (Dir *d = dirTable[b]; d; d = d->next) { sum += d->count; if (d->writers || d->listing) ++wrong; }
    if (sum != totalEntries) ++wrong;
    printf("%s threads: %d wrong answers (hits=%u missing=%u real=%u listed=%u)\n", wrong ? "FAIL" : "ok  ", wrong,
           stats.hits, stats.negHits, stats.real, stats.listed);
    return wrong != 0;
}
"""

with tempfile.TemporaryDirectory() as tmp:
    inc = os.path.join(tmp, "inc")
    for rel, body in STUBS.items():
        fp = os.path.join(inc, rel)
        os.makedirs(os.path.dirname(fp), exist_ok=True)
        with open(fp, "w") as f:
            f.write(body)
    src = os.path.join(tmp, "test.c")
    exe = os.path.join(tmp, "test")
    with open(src, "w") as f:
        f.write(HARNESS)
    subprocess.check_call(["cc", "-std=c11", "-D_DEFAULT_SOURCE", "-Wall", "-Wextra", "-O2", f"-I{inc}", f"-I{ROOT}/src", src, "-o", exe])
    subprocess.check_call([exe])

    with open(src, "w") as f:
        f.write(STRESS)
    for san, rounds in (("address,undefined", 60000), ("thread", 20000)):
        subprocess.check_call(["cc", "-std=gnu11", "-Wall", "-O1", "-g", f"-fsanitize={san}", f"-DROUNDS={rounds}",
                               f"-I{inc}", f"-I{ROOT}/src", src, "-o", exe, "-lpthread"])
        subprocess.check_call([exe], env=dict(os.environ, ASAN_OPTIONS="detect_leaks=0"))
