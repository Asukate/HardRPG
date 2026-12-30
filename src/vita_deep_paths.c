/* Deep game folders on the Vita.
 *
 * An application cannot open a file that sits ten or more folders below the
 * device root (ux0:/a/.../j/file.txt: EINVAL from sceIoOpen/sceIoGetstat).
 * Listing such a folder still works and renaming a folder at that depth works.
 * The launcher keeps games four folders deep (ux0:/data/hardrpg/games/<game>),
 * so a game whose own files go six folders deep (Pokemon Infinite Fusion's
 * Data/Scripts/052_InfiniteFusion/Gameplay/Battles/CustomTrainers/...) cannot
 * be read.
 *
 * Such a game folder is renamed to a short path (kAlias) for the run and
 * renamed back when the engine leaves. Every sceIo call that names a path
 * (--wrap at link time, so newlib, SDL and the codecs are covered) has the
 * original folder rewritten to the short one, so the rest of the engine and
 * the game keep using the original path (saves, crash rescue, keys, Dir.pwd).
 * A journal names the original folder while it is moved; the next start puts
 * a folder left behind by a crash back first.
 *
 * Whether a game is deep is found by walking its folders once and kept in
 * kCache (rechecked when the number of folders in its top folder changes; files
 * there come and go with every save). */

#include <psp2/io/dirent.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/processmgr.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "vita_packed_files.h"

#define DEEP_PATH_MAX 1024

static const char kAlias[] = "ux0:/data/hrpg-run";
static const char kJournal[] = "ux0:/data/hardrpg/deep-run.txt";
static const char kCache[] = "ux0:/data/hardrpg/cache/deep-folders-v2.txt";
/* Files in a folder this many levels below the device root cannot be opened. */
static const int kDepthLimit = 10;
static const int kScanMax = 20000;

SceUID __real_sceIoOpen(const char *file, int flags, SceMode mode);
SceUID __real_sceIoDopen(const char *dirname);
int __real_sceIoGetstat(const char *file, SceIoStat *stat);
int __real_sceIoChstat(const char *file, SceIoStat *stat, int bits);
int __real_sceIoRename(const char *oldname, const char *newname);
int __real_sceIoMkdir(const char *dir, SceMode mode);
int __real_sceIoRmdir(const char *path);
int __real_sceIoRemove(const char *file);

static char g_orig[DEEP_PATH_MAX];
static size_t g_origLen = 0;
static volatile int g_active = 0;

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

/* Copies `in` into `buf` with the moved folder rewritten; returns the path to use. */
static const char *mapPath(const char *in, char *buf)
{
    if (!g_active || !in)
        return in;
    if (strncasecmp(in, g_orig, g_origLen) != 0)
        return in;
    const char *rest = in + g_origLen;
    if (*rest != '\0' && *rest != '/')
        return in;
    if (sizeof(kAlias) - 1 + strlen(rest) + 1 > DEEP_PATH_MAX)
        return in;
    memcpy(buf, kAlias, sizeof(kAlias) - 1);
    strcpy(buf + sizeof(kAlias) - 1, rest);
    return buf;
}

SceUID __wrap_sceIoOpen(const char *file, int flags, SceMode mode)
{
    char b[DEEP_PATH_MAX];
    return __real_sceIoOpen(mapPath(file, b), flags, mode);
}
SceUID __wrap_sceIoDopen(const char *dirname)
{
    char b[DEEP_PATH_MAX];
    return __real_sceIoDopen(mapPath(dirname, b));
}
int __wrap_sceIoGetstat(const char *file, SceIoStat *stat)
{
    char b[DEEP_PATH_MAX];
    const int result = __real_sceIoGetstat(mapPath(file, b), stat);
    /* chdir and realpath ask here, also for folders of a packed game. */
    int error;
    return result < 0 && file && vitaPackedStat(file, stat, &error) == 0 ? 0 : result;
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

/* Returns 1 when all of the text is in the file. */
static int writeFile(const char *path, const char *text)
{
    SceUID fd = __real_sceIoOpen(path, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0666);
    if (fd < 0)
        return 0;
    const int len = (int)strlen(text);
    const int wrote = sceIoWrite(fd, text, len);
    return sceIoClose(fd) >= 0 && wrote == len;
}

static int readFile(const char *path, char *buf, int size)
{
    SceUID fd = __real_sceIoOpen(path, SCE_O_RDONLY, 0);
    if (fd < 0)
        return -1;
    int n = sceIoRead(fd, buf, size - 1);
    sceIoClose(fd);
    if (n < 0)
        return -1;
    buf[n] = '\0';
    return n;
}

/* A folder left at kAlias by a run that did not finish goes back first. */
void vitaDeepPathsRecover(void)
{
    char orig[DEEP_PATH_MAX];
    if (readFile(kJournal, orig, sizeof(orig)) <= 0)
        return;
    char *nl = strpbrk(orig, "\r\n");
    if (nl)
        *nl = '\0';
    if (orig[0] && isDir(kAlias) && !isDir(orig)) {
        if (__real_sceIoRename(kAlias, orig) < 0)
            return; /* keep the journal: try again next start */
    }
    __real_sceIoRemove(kJournal);
}

/* Folders in a folder (a cheap change signature for the cache). */
static int countFolders(const char *dir)
{
    SceUID d = __real_sceIoDopen(dir);
    if (d < 0)
        return -1;
    SceIoDirent e;
    int n = 0;
    memset(&e, 0, sizeof(e));
    while (sceIoDread(d, &e) > 0)
        if (SCE_S_ISDIR(e.d_stat.st_mode))
            ++n;
    sceIoDclose(d);
    return n;
}

/* Is there a folder kDepthLimit or more levels below the device root? */
static int scanDeep(const char *root)
{
    enum { kStack = 512, kItem = 512 };
    struct Item { char path[kItem]; } *stack = malloc(sizeof(struct Item) * kStack);
    if (!stack)
        return 0;
    int top = 0, visited = 0, deep = 0;
    snprintf(stack[top++].path, kItem, "%s", root);
    while (top > 0 && !deep && visited < kScanMax) {
        char dir[kItem];
        memcpy(dir, stack[--top].path, kItem);
        ++visited;
        SceUID d = __real_sceIoDopen(dir);
        if (d < 0)
            continue;
        const int childDepth = pathDepth(dir) + 1;
        SceIoDirent e;
        while (sceIoDread(d, &e) > 0) {
            if (!SCE_S_ISDIR(e.d_stat.st_mode) || !strcmp(e.d_name, ".") || !strcmp(e.d_name, ".."))
                continue;
            if (childDepth >= kDepthLimit) {
                deep = 1;
                break;
            }
            if (top < kStack && strlen(dir) + strlen(e.d_name) + 2 < kItem)
                snprintf(stack[top++].path, kItem, "%s/%s", dir, e.d_name);
            else
                deep = 1; /* cannot look further: treat as deep (moving is harmless) */
        }
        sceIoDclose(d);
    }
    free(stack);
    return deep;
}

/* Cache lines: "<folder count>\t<0|1>\t<folder>". */
static int cachedDeep(const char *folder, int sig)
{
    static char buf[16384];
    if (readFile(kCache, buf, sizeof(buf)) <= 0)
        return -1;
    for (char *line = strtok(buf, "\n"); line; line = strtok(NULL, "\n")) {
        char *t1 = strchr(line, '\t');
        char *t2 = t1 ? strchr(t1 + 1, '\t') : NULL;
        if (!t2)
            continue;
        if (!strcasecmp(t2 + 1, folder) && atoi(line) == sig)
            return atoi(t1 + 1) ? 1 : 0;
    }
    return -1;
}

static void storeDeep(const char *folder, int sig, int deep)
{
    static char buf[16384], out[16384];
    out[0] = '\0';
    if (readFile(kCache, buf, sizeof(buf)) > 0) {
        for (char *line = strtok(buf, "\n"); line; line = strtok(NULL, "\n")) {
            char *t2 = strchr(line, '\t');
            t2 = t2 ? strchr(t2 + 1, '\t') : NULL;
            if (!t2 || !strcasecmp(t2 + 1, folder))
                continue;
            if (strlen(out) + strlen(line) + 2 >= sizeof(out) - DEEP_PATH_MAX)
                break;
            strcat(out, line);
            strcat(out, "\n");
        }
    }
    char line[DEEP_PATH_MAX + 32];
    snprintf(line, sizeof(line), "%d\t%d\t%s\n", sig, deep, folder);
    strcat(out, line);
    __real_sceIoMkdir("ux0:/data/hardrpg/cache", 0777);
    writeFile(kCache, out);
}

void vitaDeepPathsRestore(void);

/* Before the engine enters the game folder: move a deep game to kAlias. */
void vitaDeepPathsPrepare(const char *gameFolder)
{
    if (!gameFolder || g_active || strncasecmp(gameFolder, "ux0:", 4) != 0)
        return;
    size_t len = strlen(gameFolder);
    while (len > 5 && gameFolder[len - 1] == '/')
        --len;
    if (len + 1 > DEEP_PATH_MAX)
        return;
    char folder[DEEP_PATH_MAX];
    memcpy(folder, gameFolder, len);
    folder[len] = '\0';
    if (pathDepth(folder) <= pathDepth(kAlias) || !strcasecmp(folder, kAlias))
        return;
    const SceUInt64 t0 = sceKernelGetProcessTimeWide();
    const int sig = countFolders(folder);
    if (sig < 0)
        return;
    int deep = cachedDeep(folder, sig);
    const int scanned = deep < 0;
    if (scanned) {
        deep = scanDeep(folder);
        storeDeep(folder, sig, deep);
    }
    fprintf(stderr, "Deep folder check: %.1f ms (%s), %s\n",
            (double)(sceKernelGetProcessTimeWide() - t0) / 1000.0, scanned ? "walked" : "cached",
            deep ? "deep" : "not deep");
    if (!deep || isDir(kAlias))
        return;
    /* Without the journal a crash would leave the game at kAlias, gone from the library. */
    if (!writeFile(kJournal, folder)) {
        __real_sceIoRemove(kJournal);
        fprintf(stderr, "Deep game folder: cannot write %s, the game stays where it is\n", kJournal);
        return;
    }
    if (__real_sceIoRename(folder, kAlias) < 0) {
        __real_sceIoRemove(kJournal);
        return;
    }
    memcpy(g_orig, folder, len + 1);
    g_origLen = len;
    __sync_synchronize();
    g_active = 1;
    atexit(vitaDeepPathsRestore);
    fprintf(stderr, "Deep game folder: %s runs from %s\n", folder, kAlias);
}

/* When the engine leaves (exit or a return to the launcher). */
void vitaDeepPathsRestore(void)
{
    if (!g_active)
        return;
    g_active = 0;
    __sync_synchronize();
    if (__real_sceIoRename(kAlias, g_orig) >= 0)
        __real_sceIoRemove(kJournal);
}

int vitaDeepPathsActive(void) { return g_active; }
