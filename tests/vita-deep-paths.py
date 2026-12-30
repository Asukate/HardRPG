#!/usr/bin/env python3
"""src/vita_deep_paths.c against a folder standing in for the memory card (sceIo mapped to POSIX):
a deep game is moved for the run and put back, also after a crash; a game is never moved when the
note that brings it back cannot be written; a new save does not make the folders be walked again."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
STUB = r'''
#pragma once
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#undef st_atime
#undef st_mtime
#undef st_ctime
typedef int SceUID; typedef int SceMode; typedef unsigned long long SceUInt64;
typedef struct { unsigned st_mode; } SceIoStat;
typedef struct { SceIoStat d_stat; char d_name[256]; } SceIoDirent;
#define SCE_O_RDONLY O_RDONLY
#define SCE_O_WRONLY O_WRONLY
#define SCE_O_CREAT O_CREAT
#define SCE_O_TRUNC O_TRUNC
#define SCE_S_ISDIR(m) S_ISDIR(m)
int sceIoWrite(int, const void *, unsigned); int sceIoRead(int, void *, unsigned); int sceIoClose(int);
int sceIoDread(int, SceIoDirent *); int sceIoDclose(int); SceUInt64 sceKernelGetProcessTimeWide(void);
'''
MAIN = r'''
#include "psp2/io/stat.h"
#include <stdlib.h>
static DIR *dirs[64]; static char dirName[64][1024]; int walked;
int __real_sceIoOpen(const char *f, int fl, int m) { int r = open(f, fl, m); return r < 0 ? -errno : r; }
int __real_sceIoDopen(const char *f) { for (int i = 1; i < 64; ++i) if (!dirs[i]) { if (!(dirs[i] = opendir(f))) return -1; strcpy(dirName[i], f); ++walked; return i; } return -1; }
int __real_sceIoGetstat(const char *f, SceIoStat *s) { struct stat t; if (stat(f, &t)) return -1; s->st_mode = t.st_mode; return 0; }
int __real_sceIoChstat(const char *f, SceIoStat *s, int b) { return 0; }
int __real_sceIoRename(const char *a, const char *b) { return rename(a, b) ? -1 : 0; }
int __real_sceIoMkdir(const char *d, int m) { return mkdir(d, m) ? -1 : 0; }
int __real_sceIoRmdir(const char *d) { return rmdir(d) ? -1 : 0; }
int __real_sceIoRemove(const char *d) { return unlink(d) ? -1 : 0; }
int sceIoWrite(int f, const void *b, unsigned n) { return getenv("CARD_FULL") ? -1 : write(f, b, n); }
int sceIoRead(int f, void *b, unsigned n) { return read(f, b, n); }
int sceIoClose(int f) { return close(f); }
int sceIoDread(int i, SceIoDirent *e) { struct dirent *d; do d = readdir(dirs[i]); while (d && d->d_name[0] == '.'); if (!d) return 0;
 char p[2048]; snprintf(p, sizeof p, "%s/%s", dirName[i], d->d_name); struct stat t; stat(p, &t); e->d_stat.st_mode = t.st_mode; strcpy(e->d_name, d->d_name); return 1; }
int sceIoDclose(int i) { closedir(dirs[i]); dirs[i] = 0; return 0; }
SceUInt64 sceKernelGetProcessTimeWide(void) { return 0; }
int vitaPackedStat(const char *p, SceIoStat *s, int *e) { return 1; } /* not a packed game */
void vitaDeepPathsRecover(void); void vitaDeepPathsPrepare(const char *); int vitaDeepPathsActive(void);
int __wrap_sceIoOpen(const char *, int, int);
int main(int c, char **v) {
 vitaDeepPathsRecover();
 walked = 0;
 vitaDeepPathsPrepare(v[1]);
 char p[1024]; snprintf(p, sizeof p, "%s/Game.ini", v[1]);
 int f = __wrap_sceIoOpen(p, O_RDONLY, 0);
 printf("%d %d %d\n", vitaDeepPathsActive(), f >= 0, walked); fflush(stdout);
 if (c > 2) _exit(1); /* a crash: nothing is put back */
 return 0;
}
'''

work = Path(tempfile.mkdtemp(prefix='deep-paths-'))
try:
    for name in ['io/dirent.h', 'io/fcntl.h', 'io/stat.h', 'kernel/processmgr.h']:
        (work / 'psp2' / name).parent.mkdir(parents=True, exist_ok=True)
        (work / 'psp2' / name).write_text(STUB)
    (work / 'main.c').write_text(MAIN)
    exe = work / 'deep'
    subprocess.run(['cc', '-w', '-O1', '-fsanitize=address,undefined', '-I', str(work), str(work / 'main.c'),
                    str(ROOT / 'src/vita_deep_paths.c'), '-o', str(exe)], check=True)
    card = work / 'card'
    games = card / 'ux0:/data/hardrpg/games'
    deep, flat = 'ux0:/data/hardrpg/games/Deep', 'ux0:/data/hardrpg/games/Flat'
    (games / 'Deep/a/b/c/d/e/f').mkdir(parents=True)
    (games / 'Flat/Data').mkdir(parents=True)
    for g in ['Deep', 'Flat']:
        (games / g / 'Game.ini').write_text('x')
    alias = card / 'ux0:/data/hrpg-run'

    def run(game, *more, **env):
        r = subprocess.run([exe, game, *more], cwd=card, env={**os.environ, **env}, capture_output=True, text=True)
        assert 'Sanitizer' not in r.stderr, r.stderr
        return [int(x) for x in r.stdout.split()]

    def home():
        return (games / 'Deep/Game.ini').exists() and not alias.exists()

    moved, readable, _ = run(deep)
    assert moved and readable and home(), 'moved for the run, put back at the end'
    assert run(flat)[:2] == [0, 1]
    first = run(flat)[2]
    (games / 'Flat/Save01.rxdata').write_text('s')
    assert run(flat)[2] == first == 1, 'a new save must not walk the folders again'
    (games / 'Flat/New/a/b/c/d/e/f').mkdir(parents=True)
    assert run(flat)[0] == 1, 'a new folder is looked at'
    run(deep, 'crash')
    assert not home(), 'the crash left it moved'
    assert run(flat)[1] == 1 and home(), 'the next start puts it back'
    moved, readable, _ = run(deep, CARD_FULL='1')
    assert not moved and readable and home(), 'no journal, no move'
    print('PASS deep game folders: move, restore, crash, full card, new saves')
finally:
    shutil.rmtree(work)
