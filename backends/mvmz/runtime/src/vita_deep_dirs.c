/* Deep game folders on the Vita (MV/MZ runtime).
 *
 * An application cannot open a file that sits ten or more folders below the
 * device root (ux0:/a/.../j/file: EINVAL from sceIoOpen/sceIoGetstat), while
 * listing and renaming such folders still works. Games live four folders deep
 * (ux0:/data/hardrpg/games/<game>), so a game whose own files go six folders
 * deep cannot read them: OMORI's www/js/libs/js-yaml-master/lib/js-yaml/...
 * (issue 65) loaded as an empty module and the game stopped on a black screen.
 *
 * Before the game starts, every folder at depth kDepthLimit-1 that has
 * folders inside it is renamed to a short path (kAliasRoot/<n>, ux0:/data/hrpgdeep/<n>) for the run
 * and renamed back when the runtime leaves. Every sceIo call that names a path
 * (--wrap at link time, so newlib, the fs shim, image and audio workers are
 * covered) has the original folder rewritten to its alias, so the game keeps
 * using its own paths. Only the deep branches move, so the game folder itself
 * stays where the launcher lists it even if the runtime dies mid-run; a
 * journal names every moved folder, and the next runtime start puts them back
 * first.
 *
 * The folders to move are found by walking the game's folders once and kept
 * in a per-game cache, rechecked when the game folder's entry count changes. */

#include "vita_deep_dirs.h"

#include <psp2/io/dirent.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/processmgr.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define DEEP_PATH_MAX 1024
#define DEEP_MAX_MOVES 64

/* Three folders deep: a moved folder keeps six levels of room below it. */
static const char kAliasRoot[] = "ux0:/data/hrpgdeep";
static const char kJournal[] = "ux0:/data/hardrpg/deep-dirs.txt";
static const char kCacheDir[] = "ux0:/data/hardrpg/cache/deep-dirs";
/* Files in a folder this many levels below the device root cannot be opened. */
static const int kDepthLimit = 10;
static const int kScanMax = 20000;

/* vita_main.cpp: one line into the runtime log. */
void hrpgDeepDirsLog(const char *line);
static void logf_(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
#include <stdarg.h>
static void logf_(const char *fmt, ...)
{
    char b[1200];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof(b), fmt, ap);
    va_end(ap);
    hrpgDeepDirsLog(b);
}

SceUID __real_sceIoOpen(const char *file, int flags, SceMode mode);
SceUID __real_sceIoDopen(const char *dirname);
int __real_sceIoGetstat(const char *file, SceIoStat *stat);
int __real_sceIoChstat(const char *file, SceIoStat *stat, int bits);
int __real_sceIoRename(const char *oldname, const char *newname);
int __real_sceIoMkdir(const char *dir, SceMode mode);
int __real_sceIoRmdir(const char *path);
int __real_sceIoRemove(const char *file);

struct Move {
    char orig[DEEP_PATH_MAX];
    size_t origLen;
    char alias[64];
    size_t aliasLen;
};
static struct Move g_moves[DEEP_MAX_MOVES];
static volatile int g_count = 0;

/* Folders below the device root: "ux0:/data/hardrpg/games/x" -> 4. */
static int pathDepth(const char *p)
{
    const char *c = strchr(p, ':');
    c = c ? c + 1 : p;
    int n = 0, in = 0;
    for (; *c; ++c) {
        if (*c == '/' || *c == '\\') {
            in = 0;
        } else if (!in) {
            in = 1;
            ++n;
        }
    }
    return n;
}

/* `in` with a moved folder rewritten to its alias (in `buf`), or `in`. */
static const char *mapPath(const char *in, char *buf)
{
    const int n = g_count;
    if (!n || !in)
        return in;
    /* "ux0:data/x" and "ux0:/data/x" name the same file. */
    const char *rel = in;
    int noSlash = 0;
    if (!strncasecmp(in, "ux0:", 4) && in[4] != '/' && in[4] != '\\')
        noSlash = 1;
    for (int i = 0; i < n; ++i) {
        const struct Move *m = &g_moves[i];
        const char *rest;
        if (noSlash) {
            if (strncasecmp(rel, "ux0:", 4) || strncasecmp(rel + 4, m->orig + 5, m->origLen - 5))
                continue;
            rest = rel + 4 + (m->origLen - 5);
        } else {
            if (strncasecmp(rel, m->orig, m->origLen))
                continue;
            rest = rel + m->origLen;
        }
        if (*rest != '\0' && *rest != '/' && *rest != '\\')
            continue;
        if (m->aliasLen + strlen(rest) + 1 > DEEP_PATH_MAX)
            return in;
        memcpy(buf, m->alias, m->aliasLen);
        strcpy(buf + m->aliasLen, rest);
        return buf;
    }
    return in;
}

/* Looking for a file that is not there reads the whole folder: about 150 ms in
 * ux0:/data, on whatever thread first asks for one of our switch files. The
 * folder's names were read at the start (vita_mem.cpp). */
int hrpgNoSuchFlag(const char *path);
static const int kNotThere = (int)0x80010002;   /* SCE_ERROR_ERRNO_ENOENT */

/* The game thread's wait for the card, from one of the calls below. */
void hrpgCardWait(const char *call, const char *path, SceUInt64 t0);

SceUID __wrap_sceIoOpen(const char *file, int flags, SceMode mode)
{
    char b[DEEP_PATH_MAX];
    if (!(flags & SCE_O_CREAT) && hrpgNoSuchFlag(file))
        return kNotThere;
    const SceUInt64 t0 = sceKernelGetProcessTimeWide();
    const SceUID fd = __real_sceIoOpen(mapPath(file, b), flags, mode);
    hrpgCardWait("open", file, t0);
    return fd;
}
int __real_sceIoRead(SceUID fd, void *buf, SceSize n);
int __real_sceIoPread(SceUID fd, void *buf, SceSize n, SceOff at);
int __real_sceIoWrite(SceUID fd, const void *buf, SceSize n);
int __real_sceIoClose(SceUID fd);
int __wrap_sceIoRead(SceUID fd, void *buf, SceSize n)
{
    const SceUInt64 t0 = sceKernelGetProcessTimeWide();
    const int rc = __real_sceIoRead(fd, buf, n);
    hrpgCardWait("read", NULL, t0);
    return rc;
}
int __wrap_sceIoPread(SceUID fd, void *buf, SceSize n, SceOff at)
{
    const SceUInt64 t0 = sceKernelGetProcessTimeWide();
    const int rc = __real_sceIoPread(fd, buf, n, at);
    hrpgCardWait("read", NULL, t0);
    return rc;
}
int __wrap_sceIoWrite(SceUID fd, const void *buf, SceSize n)
{
    const SceUInt64 t0 = sceKernelGetProcessTimeWide();
    const int rc = __real_sceIoWrite(fd, buf, n);
    hrpgCardWait("write", NULL, t0);
    return rc;
}
int __wrap_sceIoClose(SceUID fd)
{
    const SceUInt64 t0 = sceKernelGetProcessTimeWide();
    const int rc = __real_sceIoClose(fd);
    hrpgCardWait("close", NULL, t0);
    return rc;
}
SceUID __wrap_sceIoDopen(const char *dirname)
{
    char b[DEEP_PATH_MAX];
    return __real_sceIoDopen(mapPath(dirname, b));
}
int __wrap_sceIoGetstat(const char *file, SceIoStat *stat)
{
    char b[DEEP_PATH_MAX];
    if (hrpgNoSuchFlag(file))
        return kNotThere;
    const SceUInt64 t0 = sceKernelGetProcessTimeWide();
    const int rc = __real_sceIoGetstat(mapPath(file, b), stat);
    hrpgCardWait("look for", file, t0);
    return rc;
}
int __wrap_sceIoChstat(const char *file, SceIoStat *stat, int bits)
{
    char b[DEEP_PATH_MAX];
    return __real_sceIoChstat(mapPath(file, b), stat, bits);
}
int __wrap_sceIoRename(const char *oldname, const char *newname)
{
    char a[DEEP_PATH_MAX], b[DEEP_PATH_MAX];
    return __real_sceIoRename(mapPath(oldname, a), mapPath(newname, b));
}
int __wrap_sceIoMkdir(const char *dir, SceMode mode)
{
    char b[DEEP_PATH_MAX];
    return __real_sceIoMkdir(mapPath(dir, b), mode);
}
int __wrap_sceIoRmdir(const char *path)
{
    char b[DEEP_PATH_MAX];
    return __real_sceIoRmdir(mapPath(path, b));
}
int __wrap_sceIoRemove(const char *file)
{
    char b[DEEP_PATH_MAX];
    return __real_sceIoRemove(mapPath(file, b));
}

static int isDir(const char *p)
{
    SceIoStat st;
    return __real_sceIoGetstat(p, &st) >= 0 && SCE_S_ISDIR(st.st_mode);
}

static int writeFile(const char *path, const char *text)
{
    SceUID fd = __real_sceIoOpen(path, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0666);
    if (fd < 0)
        return -1;
    int len = (int)strlen(text);
    int w = sceIoWrite(fd, text, len);
    sceIoClose(fd);
    return w == len ? 0 : -1;
}

/* Whole small file, NUL-terminated, malloc'd; NULL when absent. */
static char *readFile(const char *path)
{
    SceUID fd = __real_sceIoOpen(path, SCE_O_RDONLY, 0);
    if (fd < 0)
        return NULL;
    int size = (int)sceIoLseek(fd, 0, SCE_SEEK_END);
    sceIoLseek(fd, 0, SCE_SEEK_SET);
    if (size < 0 || size > 256 * 1024) {
        sceIoClose(fd);
        return NULL;
    }
    char *buf = malloc((size_t)size + 1);
    int n = buf ? sceIoRead(fd, buf, size) : -1;
    sceIoClose(fd);
    if (n < 0) {
        free(buf);
        return NULL;
    }
    buf[n] = '\0';
    return buf;
}

/* Folders left at kAliasRoot by a run that did not finish go back first.
 * Journal lines: "<alias>\t<original>". */
void vitaDeepDirsRecover(void)
{
    char *j = readFile(kJournal);
    if (!j)
        return;
    int failed = 0;
    for (char *line = strtok(j, "\r\n"); line; line = strtok(NULL, "\r\n")) {
        char *tab = strchr(line, '\t');
        if (!tab)
            continue;
        *tab = '\0';
        const char *alias = line, *orig = tab + 1;
        if (isDir(alias) && !isDir(orig) && __real_sceIoRename(alias, orig) < 0)
            failed = 1;
    }
    free(j);
    if (!failed) {
        __real_sceIoRemove(kJournal);
        __real_sceIoRmdir(kAliasRoot);
    }
}

/* Entries in a folder: a cheap change signature for the cache. */
static int countEntries(const char *dir)
{
    SceUID d = __real_sceIoDopen(dir);
    if (d < 0)
        return -1;
    SceIoDirent e;
    int n = 0;
    while (sceIoDread(d, &e) > 0)
        ++n;
    sceIoDclose(d);
    return n;
}

/* Appends to `out` (newline-separated) every folder at depth kDepthLimit-1
 * below `root` that has a folder inside it. Returns the number found. */
static int scanDeep(const char *root, char *out, size_t outSize)
{
    enum { kStack = 1024, kItem = 512 };
    char (*stack)[kItem] = malloc((size_t)kStack * kItem);
    if (!stack)
        return 0;
    int top = 0, visited = 0, found = 0;
    snprintf(stack[top++], kItem, "%s", root);
    out[0] = '\0';
    while (top > 0 && visited < kScanMax) {
        char dir[kItem];
        memcpy(dir, stack[--top], kItem);
        ++visited;
        const int depth = pathDepth(dir);
        SceUID d = __real_sceIoDopen(dir);
        if (d < 0)
            continue;
        SceIoDirent e;
        while (sceIoDread(d, &e) > 0) {
            if (!SCE_S_ISDIR(e.d_stat.st_mode) || !strcmp(e.d_name, ".") || !strcmp(e.d_name, ".."))
                continue;
            if (depth + 1 >= kDepthLimit) {
                /* `dir` (depth kDepthLimit-1) holds a folder that is too deep. */
                if (found < DEEP_MAX_MOVES && strlen(out) + strlen(dir) + 2 < outSize) {
                    strcat(out, dir);
                    strcat(out, "\n");
                    ++found;
                }
                break;
            }
            if (top < kStack && strlen(dir) + strlen(e.d_name) + 2 < kItem)
                snprintf(stack[top++], kItem, "%s/%s", dir, e.d_name);
        }
        sceIoDclose(d);
    }
    free(stack);
    return found;
}

static void cachePath(const char *root, char *out, size_t size)
{
    unsigned long long h = 1469598103934665603ULL;
    for (const char *c = root; *c; ++c) {
        char ch = *c;
        if (ch >= 'A' && ch <= 'Z')
            ch = (char)(ch - 'A' + 'a');
        h = (h ^ (unsigned char)ch) * 1099511628211ULL;
    }
    snprintf(out, size, "%s/%016llx.txt", kCacheDir, h);
}

void vitaDeepDirsRestore(void);

/* Before the runtime reads the game: move its deep branches to kAliasRoot.
 * Cache file: "<entry count>\n<folder>\n<folder>...". */
void vitaDeepDirsPrepare(const char *gameFolder)
{
    if (!gameFolder || g_count || strncasecmp(gameFolder, "ux0:", 4) != 0)
        return;
    char root[DEEP_PATH_MAX];
    size_t len = strlen(gameFolder);
    while (len > 5 && (gameFolder[len - 1] == '/' || gameFolder[len - 1] == '\\'))
        --len;
    if (len + 1 > sizeof(root))
        return;
    memcpy(root, gameFolder, len);
    root[len] = '\0';
    if (pathDepth(root) >= kDepthLimit - 1)
        return;

    const SceUInt64 t0 = sceKernelGetProcessTimeWide();
    const int sig = countEntries(root);
    if (sig < 0)
        return;
    char cpath[256];
    cachePath(root, cpath, sizeof(cpath));
    static char list[DEEP_MAX_MOVES * 520];
    list[0] = '\0';
    int cached = 0;
    char *c = readFile(cpath);
    if (c) {
        char *nl = strchr(c, '\n');
        if (nl && atoi(c) == sig && strlen(nl + 1) < sizeof(list)) {
            strcpy(list, nl + 1);
            cached = 1;
        }
        free(c);
    }
    if (!cached) {
        scanDeep(root, list, sizeof(list));
        static char out[sizeof(list) + 32];
        snprintf(out, sizeof(out), "%d\n%s", sig, list);
        __real_sceIoMkdir("ux0:/data/hardrpg/cache", 0777);
        __real_sceIoMkdir(kCacheDir, 0777);
        writeFile(cpath, out);
    }
    logf_("[deep-dirs] check %.1f ms (%s)\n",
            (double)(sceKernelGetProcessTimeWide() - t0) / 1000.0, cached ? "cached" : "walked");
    if (!list[0])
        return;

    /* Journal first, so a crash between renames still finds every folder. */
    static char journal[DEEP_MAX_MOVES * 600];
    journal[0] = '\0';
    struct Move moves[DEEP_MAX_MOVES];
    int n = 0;
    for (char *line = strtok(list, "\n"); line && n < DEEP_MAX_MOVES; line = strtok(NULL, "\n")) {
        if (!line[0] || !isDir(line))
            continue;
        struct Move *m = &moves[n];
        snprintf(m->orig, sizeof(m->orig), "%s", line);
        m->origLen = strlen(m->orig);
        snprintf(m->alias, sizeof(m->alias), "%s/%d", kAliasRoot, n);
        m->aliasLen = strlen(m->alias);
        char row[DEEP_PATH_MAX + 80];
        snprintf(row, sizeof(row), "%s\t%s\n", m->alias, m->orig);
        if (strlen(journal) + strlen(row) + 1 >= sizeof(journal))
            break;
        strcat(journal, row);
        ++n;
    }
    if (!n)
        return;
    __real_sceIoMkdir(kAliasRoot, 0777);
    if (!isDir(kAliasRoot) || writeFile(kJournal, journal) < 0) {
        logf_("[deep-dirs] cannot prepare %s\n", kAliasRoot);
        return;
    }
    int moved = 0;
    for (int i = 0; i < n; ++i) {
        if (isDir(moves[i].alias) || __real_sceIoRename(moves[i].orig, moves[i].alias) < 0) {
            logf_("[deep-dirs] could not move %s\n", moves[i].orig);
            continue;
        }
        g_moves[moved++] = moves[i];
        logf_("[deep-dirs] %s runs from %s\n", moves[i].orig, moves[i].alias);
    }
    __sync_synchronize();
    g_count = moved;
    if (moved)
        atexit(vitaDeepDirsRestore);
    else {
        __real_sceIoRemove(kJournal);
        __real_sceIoRmdir(kAliasRoot);
    }
}

/* When the runtime leaves (exit, a return to the launcher, a fatal error). */
void vitaDeepDirsRestore(void)
{
    const int n = g_count;
    if (!n)
        return;
    g_count = 0;
    __sync_synchronize();
    int failed = 0;
    for (int i = 0; i < n; ++i)
        if (__real_sceIoRename(g_moves[i].alias, g_moves[i].orig) < 0)
            failed = 1;
    if (!failed) {
        __real_sceIoRemove(kJournal);
        __real_sceIoRmdir(kAliasRoot);
    }
}
