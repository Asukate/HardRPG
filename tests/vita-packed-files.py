#!/usr/bin/env python3
"""src/vita_packed_files.cpp on the PC: a game folder in hardrpg.pak has to answer as the same folder
does with loose files: contents, seeks, sizes, listings, names in any case, missing files, and what the
game writes, renames and deletes, also after a restart. With FOLDER PACKED_COPY it compares a real game. Needs a C++17 compiler and libzstd."""
import os, random, shutil, struct, subprocess, sys, tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
STUBS = {
    'reent.h': '#pragma once\nstruct _reent { int _errno; };\n',
    'sys/dirent.h': '#pragma once\n#include <psp2/io/stat.h>\ntypedef struct DIR_ DIR;\n'
                    'struct dirent { SceIoStat d_stat; char d_name[256]; };\n'
                    'extern "C" { DIR *opendir(const char *); struct dirent *readdir(DIR *); int closedir(DIR *); }\n',
    'dirent.h': '#pragma once\n#include <sys/dirent.h>\n',
    'psp2/io/dirent.h': '#pragma once\n',
    'psp2/io/stat.h': '#pragma once\n#include <sys/stat.h>\n#undef st_mtime\n#undef st_ctime\ntypedef struct { unsigned short year, month, day, hour, minute, second; unsigned microsecond; } SceDateTime;\ntypedef struct { unsigned st_mode; long long st_size; SceDateTime st_mtime, st_ctime; } SceIoStat;\n'
                      '#define SCE_S_IFREG 0x2000\n#define SCE_S_IFDIR 0x1000\n'
                      '#ifdef __cplusplus\nextern "C"\n#endif\nint sceIoGetstat(const char *, SceIoStat *);\n',
}
# The card: the file system of this PC, without the container.
CARD = r'''
#include <dirent.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <stdio.h>
#undef st_mtime
#undef st_ctime
typedef struct { unsigned short year, month, day, hour, minute, second; unsigned microsecond; } SceDateTime;
typedef struct { unsigned st_mode; long long st_size; SceDateTime st_mtime, st_ctime; } SceIoStat;
struct vdirent { SceIoStat d_stat; char d_name[256]; };
DIR *__real_opendir(const char *); struct dirent *__real_readdir(DIR *); int __real_closedir(DIR *);
int sceIoGetstat(const char *p, SceIoStat *s) { struct stat t; if (stat(p, &t)) return -1;
  s->st_mode = (t.st_mode & 0777) | (S_ISDIR(t.st_mode) ? 0x1000 : 0x2000); s->st_size = t.st_size; s->st_mtime.year = s->st_ctime.year = 2026; s->st_mtime.day = 31; return 0; }
char *__realpath(const char *p) { static __thread char b[8192]; char *out = calloc(1, 8192), *save, *x; b[0] = 0;   /* as newlib: by the text alone */
  if (*p != '/') { getcwd(b, 4096); strcat(b, "/"); } strcat(b, p);
  for (x = strtok_r(b, "/", &save); x; x = strtok_r(0, "/", &save)) { if (!strcmp(x, ".")) continue; if (!strcmp(x, "..")) { *strrchr(out, '/') = 0; continue; } strcat(strcat(out, "/"), x); }
  return out; }
struct _reent { int e; }; int vitaPackedOpen(struct _reent *, const char *);
DIR *vitaStatCacheOpendir(const char *p) { struct _reent r; if (vitaPackedOpen(&r, p) == -2) return 0; return __real_opendir(p); }   /* newlib's opendir calls open */
int vitaStatCacheClosedir(DIR *d) { return __real_closedir(d); }
struct vdirent *vitaStatCacheReaddir(DIR *d) { static struct vdirent out; struct dirent *e = __real_readdir(d);
  if (!e) return 0; memset(&out, 0, sizeof out); strcpy(out.d_name, e->d_name); out.d_stat.st_mode = e->d_type == DT_DIR ? 0x1000 : 0x2000; struct stat t; if (!fstatat(dirfd(d), e->d_name, &t, 0)) out.d_stat.st_size = t.st_size; return &out; }
'''
# What the wrappers in vita_file_writes.c, vita_stat_cache.c and vita_boot_pack.c do, and a small shell around them.
MAIN = r'''
#include "vita_packed_files.h"
#include <reent.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/dirent.h>
#include <algorithm>
#include <atomic>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>
#include <cstdio>
#include <cstring>
using namespace std;
extern "C" { int __real_rename(const char *, const char *); int __real_mkdir(const char *, mode_t); FILE *__real_fopen(const char *, const char *); int __real_unlink(const char *); int __real_rmdir(const char *); int mkdir(const char *, mode_t);
ssize_t __wrap_pread(int, void *, size_t, off_t); void rewinddir(DIR *); int __real_dup(int);
int __wrap_dup(int fd) { int x = __real_dup(fd); if (x > 200) { close(x); x = -1; } if (x < 0) errno = EBADF; return x; }   // as newlib: its table is full
int __wrap_rename(const char *a, const char *b) { _reent r{}; if (vitaPackedBeforeRename(&r, a, b) < 0) { errno = r._errno; return -1; } int x = __real_rename(a, b); if (!x) vitaPackedRenamed(a, b); return x; }
int __wrap_mkdir(const char *p, mode_t m) { _reent r{}; if (vitaPackedBeforeMkdir(&r, p) < 0) { errno = r._errno; return -1; } return __real_mkdir(p, m); }
int __wrap_unlink(const char *p) { _reent r{}; int go = vitaPackedBeforeUnlink(&r, p); if (go <= 0) { errno = r._errno; return go; } int x = __real_unlink(p); if (!x) vitaPackedUnlinked(p); return x; }
int __wrap_rmdir(const char *p) { int go = vitaPackedBeforeRmdir(p); if (go <= 0) return go; int x = __real_rmdir(p); if (!x) vitaPackedRmdirDone(p); return x; }
FILE *__wrap_fopen(const char *p, const char *how) { if (*how == 'r' && !strchr(how, '+')) return __real_fopen(p, how); _reent r{};
  if (vitaPackedBeforeWrite(&r, p, *how == 'w' ? O_WRONLY | O_CREAT | O_TRUNC : *how == 'a' ? O_WRONLY | O_CREAT | O_APPEND : O_RDWR) < 0) { errno = r._errno; return nullptr; }
  FILE *f = __real_fopen(p, how); if (f) vitaPackedWrote(p); return f; }
}
static int openRead(const char *p) { _reent r{}; int fd = vitaPackedOpen(&r, p); if (fd == -1) return open(p, O_RDONLY); errno = r._errno; return fd < 0 ? -1 : fd; }
static ssize_t rd(int fd, void *to, size_t n) { _reent r{}; return vitaPackedHas(fd) ? vitaPackedRead(&r, fd, to, n) : read(fd, to, n); }
static off_t sk(int fd, off_t at, int how) { _reent r{}; return vitaPackedHas(fd) ? vitaPackedSeek(&r, fd, at, how) : lseek(fd, at, how); }
static void cl(int fd) { vitaPackedClosing(fd); close(fd); }
static string all(const string &p, size_t piece) { int fd = openRead(p.c_str()); if (fd < 0) return "!" + string(strerror(errno)); string s, b(piece, 0); ssize_t n; while ((n = rd(fd, &b[0], piece)) > 0) s.append(b, 0, n); if (n < 0) s = "!read"; cl(fd); return s; }
static bool removeTree(const string &p) { DIR *d = opendir(p.c_str()); if (!d) return false; vector<pair<string, bool>> n; while (dirent *e = readdir(d)) if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) n.push_back({p + "/" + e->d_name, (e->d_stat.st_mode & 0x1000) != 0}); closedir(d);
  for (auto &x : n) if (x.second ? !removeTree(x.first) : unlink(x.first.c_str()) != 0) return false;
  return rmdir(p.c_str()) == 0; }
static uint64_t sum(const string &s) { uint64_t h = 1469598103934665603ull; for (unsigned char c : s) h = (h ^ c) * 1099511628211ull; return h; }
int main(int, char **v) {
  if (chdir(v[1])) return 2;
  const char *problem = vitaPackedStart(v[1]);
  if (*problem) { cout << "problem: " << problem << "\n"; return 0; }
  string line;
  while (getline(cin, line)) {
    istringstream in(line); string op, a, b; getline(in, op, '\t'); getline(in, a, '\t'); getline(in, b, '\t');
    if (op == "read") { string s = all(a, atoi(b.c_str())); cout << (s[0] == '!' ? s : to_string(s.size()) + " " + to_string(sum(s))) << "\n"; }
    else if (op == "seek") { int fd = openRead(a.c_str()); string s; unsigned x = atoi(b.c_str()); off_t end = sk(fd, 0, SEEK_END);
      for (int i = 0; i < 200; ++i) { x = x * 1103515245u + 12345u; off_t at = sk(fd, (x >> 8) % (end + 1), i & 1 ? SEEK_SET : SEEK_SET); char t[3000]; ssize_t n = i % 3 ? rd(fd, t, 1 + x % 2999) : (vitaPackedHas(fd) ? __wrap_pread(fd, t, 1 + x % 2999, at) : pread(fd, t, 1 + x % 2999, at)); s += to_string(at) + ":" + to_string(n); s.append(t, max<ssize_t>(n, 0)); } s += to_string(sk(fd, 0, SEEK_CUR)); cl(fd); cout << sum(s) << "\n"; }
    else if (op == "stat") { SceIoStat st; int e = 0, r = vitaPackedStat(a.c_str(), &st, &e); if (r == 1 && !(r = sceIoGetstat(a.c_str(), &st))) st.st_size = vitaPackedLooseSize(a.c_str(), st.st_size); if (r < 0) cout << "none\n"; else if (st.st_mode & 0x1000) cout << "folder\n"; else cout << st.st_size << "\n"; }
    else if (op == "open size") { int fd = openRead(a.c_str()); SceIoStat st; if (vitaPackedHas(fd)) vitaPackedFileSize(fd, &st); else st.st_size = lseek(fd, 0, SEEK_END); cout << st.st_size << " " << sk(fd, 0, SEEK_END) << " "; cl(fd); cout << all(a, 4096).size() << "\n"; }
    else if (op == "sizes") { DIR *d = opendir(a.c_str()); vector<string> n; while (dirent *e = readdir(d)) if (e->d_name[0] != '.' && !(e->d_stat.st_mode & 0x1000)) n.push_back(string(e->d_name) + "=" + to_string(e->d_stat.st_size)); closedir(d); sort(n.begin(), n.end()); for (auto &x : n) cout << x << ","; cout << "\n"; }
    else if (op == "rmdir") cout << (rmdir(a.c_str()) ? "no" : "ok") << "\n";
    // What LonaRPG does in four of its maps: FileUtils.remove_dir on its pictures and data when two pictures do not have their size.
    else if (op == "check itself") { SceIoStat x, y; int e = 0; auto size = [&](const char *p, SceIoStat &s) { if (vitaPackedStat(p, &s, &e) == 1) { sceIoGetstat(p, &s); s.st_size = vitaPackedLooseSize(p, s.st_size); } return (long)s.st_size; };
      if (size("Graphics/Pictures/WarningENG.png", x) + size("Graphics/Pictures/WarningCHT.png", y) == 12558 + 11501) { cout << "plays\n"; continue; }
      cout << "deletes itself: " << (removeTree("Graphics") && removeTree("Data") ? "done" : "failed") << "\n"; }
    else if (op == "remove dir") cout << (removeTree(a) ? "ok" : "no") << "\n";
    else if (op == "year") { SceIoStat st, sf; int e = 0; if (vitaPackedStat(a.c_str(), &st, &e)) { cout << "card\n"; continue; } int fd = openRead(a.c_str()); vitaPackedFileSize(fd, &sf); cl(fd); cout << st.st_mtime.year << "-" << st.st_mtime.day << (sf.st_mtime.year == st.st_mtime.year ? "" : " but open ") << "\n"; }
    else if (op == "list") { DIR *d = opendir(a.c_str()); if (!d) { cout << "none\n"; continue; } vector<string> n; for (int k = 0; k < 2; ++k) { if (k) { rewinddir(d); n.push_back("|"); } vector<string> m; while (dirent *e = readdir(d)) if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..") && strncmp(e->d_name, "hardrpg", 7)) m.push_back(string(e->d_name) + (e->d_stat.st_mode & 0x1000 ? "/" : "")); sort(m.begin(), m.end()); n.insert(n.end(), m.begin(), m.end()); } closedir(d); for (auto &x : n) cout << x << ","; cout << "\n"; }
    else if (op == "write" || op == "append") { FILE *f = fopen(a.c_str(), op == "write" ? "wb" : "ab"); if (!f) { cout << "no\n"; continue; } fputs(b.c_str(), f); fclose(f); cout << "ok\n"; }
    else if (op == "edit") { FILE *f = fopen(a.c_str(), "r+b"); if (!f) { cout << "no\n"; continue; } fputs(b.c_str(), f); fclose(f); cout << "ok\n"; }
    else if (op == "rename") cout << (rename(a.c_str(), b.c_str()) ? "no" : "ok") << "\n";
    else if (op == "delete") cout << (unlink(a.c_str()) ? "no" : "ok") << "\n";
    else if (op == "mkdir") cout << (mkdir(a.c_str(), 0777) ? "no" : "ok") << "\n";
    else if (op == "full") { vector<int> f; int x; while ((x = openRead(a.c_str())) >= 0) f.push_back(x); const bool many = errno == EMFILE && f.size() > 100; for (int y : f) cl(y); cout << (many ? "too many, " : "other error, ") << all(a, 4096).size() << "\n"; }
    else if (op == "threads") { vector<thread> t; atomic<int> bad{0}; const uint64_t want = sum(all(a, 65536)), small = sum(all(b, 100)); for (int i = 0; i < 6; ++i) t.emplace_back([&, i] { for (int k = 0; k < 40; ++k) if (sum(i & 1 ? all(a, 65536) : all(b, 100 + k)) != (i & 1 ? want : small)) ++bad; }); for (auto &x : t) x.join(); cout << bad << "\n"; }
  }
}
'''


def fnv(path, lower=True):
    h = 1469598103934665603
    for c in path.encode():
        h = ((h ^ (c + 32 if lower and 65 <= c <= 90 else c)) * 1099511628211) & (1 << 64) - 1
    return h


def pack(game, names, sizes=None):
    """hardrpg.pak and .p00 with these files of the game, which are then removed. sizes: what files had before they were converted."""
    body, rows, dirs = b'', [], {'': set()}
    for n in names:
        data = (game / n).read_bytes()
        rows.append((fnv(n), len(body) // 16, len(data), len(data)))
        body += data + b'\0' * (-len(data) % 16)
        parts = n.split('/')
        for i in range(len(parts)):
            dirs.setdefault('/'.join(parts[:i]), set()).add(parts[i])
        (game / n).unlink()
    blob, table = b'', []
    for d in dirs:
        b = b''.join(x.encode() + b'\0' for x in sorted(dirs[d]))
        table.append((fnv(d), len(blob), len(b)))
        blob += b
    at = 0
    if sizes is not None:
        by, at = {fnv(n): v for n, v in sizes.items()}, len(body) // 16
        loose = sorted((fnv(n), (game / n).stat().st_size, v) for n, v in sizes.items() if n not in names)
        body += b'HPSZ0001' + struct.pack(f'<2I{len(rows)}I', len(rows), len(loose), *(by.get(r[0], r[3]) for r in sorted(rows))) + b''.join(struct.pack('<Q2I', *x) for x in loose)
    (game / 'hardrpg.pak').write_bytes(b'HPAK0001' + struct.pack('<4I', len(rows), len(table), len(blob), at) +
                                       b''.join(struct.pack('<Q3I', *r) for r in sorted(rows)) +
                                       b''.join(struct.pack('<Q2I', *t) for t in sorted(table)) + blob)
    (game / 'hardrpg.p00').write_bytes(body)
    for d in sorted((p for p in game.rglob('*') if p.is_dir()), reverse=True):
        if not any(d.iterdir()):
            d.rmdir()


work = Path(tempfile.mkdtemp(prefix='packed-files-'))
try:
    for n, t in STUBS.items():
        (work / 'inc' / n).parent.mkdir(parents=True, exist_ok=True)
        (work / 'inc' / n).write_text(t)
    (work / 'card.c').write_text(CARD)
    (work / 'main.cpp').write_text(MAIN)
    wraps = ['-Wl,--wrap=' + f for f in ('opendir', 'readdir', 'closedir', 'rewinddir', 'pread', 'rename', 'mkdir', 'unlink', 'rmdir', 'fopen', 'dup')]
    exe, san = work / 'packed', ['-g', '-O1', '-fsanitize=address,undefined']
    subprocess.run(['cc', '-w', *san, '-c', work / 'card.c', '-o', work / 'card.o'], check=True)
    # hpak.h reads its own container with pread: that is the PC's, as sceIoPread is on the Vita.
    subprocess.run(['c++', '-std=c++17', '-Wall', *san, '-I', work / 'inc', '-I', ROOT / 'src', '-DHPAK_PREAD=__real_pread', work / 'main.cpp',
                    ROOT / 'src/vita_packed_files.cpp', work / 'card.o', *wraps, '-lzstd', '-pthread', '-o', exe], check=True)

    def run(game, ops, **env):
        r = subprocess.run([exe, game], input=''.join('\t'.join(o) + '\n' for o in ops), capture_output=True, text=True, env={**os.environ, **env})
        assert r.returncode == 0, r.stderr[-3000:]
        return r.stdout.splitlines()

    if len(sys.argv) == 3:      # FOLDER PACKED: every file and folder of a real game, in both
        one, two = map(Path, sys.argv[1:])
        names = [p.relative_to(one).as_posix() for p in one.rglob('*') if not p.name.startswith('hardrpg')]
        dirs = [n for n in names if (one / n).is_dir()]
        ask = [(o, n, '65536') for n in names for o in (('list', 'stat') if (one / n).is_dir() else ('read', 'stat'))] + [('list', '.', '')]
        a, b = run(one, ask), run(two, ask)
        bad = [(q, x[:99], y[:99]) for q, x, y in zip(ask, a, b) if x != y]
        up = [n for n in names if n not in dirs and not (two / n).exists()]
        c = run(two, [('stat', ''.join(ch.upper() if ch.isascii() else ch for ch in n), '') for n in up])
        bad += [(n, x) for n, x in zip(up, c) if x != str((one / n).stat().st_size)]
        assert len(a) == len(b) == len(ask) and not bad, f'{len(bad)} answers differ: {bad[:5]}'
        print(f'{two.name}: {len(names) - len(dirs)} files read, {len(dirs) + 1} folders listed, {len(up)} names asked for in capitals: the same as loose files')
        sys.exit()

    rng = random.Random(5)
    loose, packed = work / 'loose', work / 'packed-game'
    files = {'Game.ini': 40, 'Data/System.rxdata': 900, 'Data/Map001.rxdata': 70000, 'Data/Scripts/001_A/One.rb': 5000, 'Data/Scripts/001_A/Two.rb': 0,
             'Graphics/Characters/Hero.png': 33000, 'Graphics/Characters/hero_2.png': 700, 'Graphics/Battlers/Front/001.png': 1234,
             'Graphics/Titles/Title.png': 5000, 'Audio/BGM/Long.ogg': 3 << 20, 'Audio/SE/Entrée é.wav': 9000,
             # Pokemon Desolation's list of scripts; Xenoverse asks for this picture as .png
             'Data/!script_order.csv': 300, 'Graphics/Pictures/overworldshadow.PNG': 148, 'PBS/types.txt': 60}
    for n, size in files.items():
        (loose / n).parent.mkdir(parents=True, exist_ok=True)
        (loose / n).write_bytes(rng.randbytes(size))
    shutil.copytree(loose, packed)
    pack(packed, [n for n in files if n not in ('Game.ini', 'Data/System.rxdata', 'Graphics/Titles/Title.png')])
    assert not (packed / 'Audio').exists() and not (packed / 'Data/Scripts').exists()

    names = [*files, *(n.upper() if n.isascii() else n for n in files), 'Nothing.png', 'Graphics/Characters/None.png', 'Graphics/None/x.png', 'Data/Map001', 'Audio/SE/Entrée']
    folders = ['.', 'Data', 'Data/Scripts', 'data/scripts/001_a', 'Graphics', 'Graphics/Characters', 'Graphics/Titles', 'Audio/SE/', 'Nowhere', 'Data/Nowhere', './Audio//BGM']
    ask = [(o, n, p) for n in names for o, p in (('read', '4096'), ('read', '65536'), ('read', '7'), ('stat', ''))]
    ask = [q for q in ask if not (q[0] == 'read' and q[2] == '7' and 'Long' in q[1])]
    ask += [(o, d, '') for d in folders for o in ('list', 'stat')] + [('seek', n, str(i)) for n in ('Audio/BGM/Long.ogg', 'Data/Map001.rxdata', 'Data/System.rxdata') for i in (1, 2)]
    ask += [('threads', 'Audio/BGM/Long.ogg', 'Data/Scripts/001_A/One.rb')]

    def same(ops, what):
        # The PC tells upper from lower case, the Vita's card does not: there the packed game is asked in the wrong case too.
        real = {n.lower(): n for n in files}
        a = run(loose, [(o, real.get(x.lower(), x if x != 'data/scripts/001_a' else 'Data/Scripts/001_A'), y) for o, x, y in ops])
        b = run(packed, [q if q[1] not in ('GAME.INI', 'DATA/SYSTEM.RXDATA', 'GRAPHICS/TITLES/TITLE.PNG') else (q[0], real[q[1].lower()], q[2]) for q in ops])
        assert len(a) == len(b) == len(ops)
        for q, x, y in zip(ops, a, b):
            assert x == y, f'{what}: {q}: loose {x[:200]}, packed {y[:200]}'
        return b

    out = same(ask, 'reading')
    assert out[-1] == '0', 'threads'
    assert run(packed, [('stat', 'Graphics/Pictures/overworldshadow.png', ''), ('stat', 'Game.rgssad', '')]) == ['148', 'none']
    assert run(packed, [('year', n, '') for n in ('PBS/types.txt', 'Data/Map001.rxdata', 'Data/Scripts/001_A/One.rb', 'Game.ini')]) == ['2025-28', '2026-31', '2025-28', 'card']
    # LonaRPG leaves files open until Ruby collects them, which it only does when told that there are too many.
    assert run(packed, [('full', 'Data/Scripts/001_A/One.rb', '')]) == ['too many, 5000']
    changes = [('write', 'Data/Save1.rxdata', 'saved'), ('list', 'Data', ''), ('write', 'Audio/SE/New.wav', 'new'), ('list', 'Audio/SE', ''), ('list', 'Audio', ''),
               ('append', 'Graphics/Characters/hero_2.png', 'more'), ('read', 'Graphics/Characters/hero_2.png', '64'), ('edit', 'Data/Map001.rxdata', 'start'),
               ('read', 'Data/Map001.rxdata', '4096'), ('edit', 'Data/None.rxdata', 'x'), ('write', 'Data/Scripts/001_A/One.rb', 'short'), ('stat', 'Data/Scripts/001_A/One.rb', ''),
               ('rename', 'Graphics/Battlers/Front/001.png', 'Graphics/Battlers/Front/002.png'), ('list', 'Graphics/Battlers/Front', ''), ('stat', 'Graphics/Battlers/Front/001.png', ''),
               ('rename', 'Graphics/None.png', 'x.png'), ('delete', 'Graphics/Characters/Hero.png', ''), ('read', 'Graphics/Characters/Hero.png', '64'), ('list', 'Graphics/Characters', ''),
               ('delete', 'Graphics/Characters/Hero.png', ''), ('mkdir', 'Data/Scripts', ''), ('mkdir', 'Data/Scripts/New', ''), ('list', 'Data/Scripts', ''), ('write', 'Nowhere/x', 'x'),
               ('write', 'Data/Two/x', 'x'), ('delete', 'Data/Save1.rxdata', ''), ('write', 'Graphics/Characters/Hero.png', 'again'), ('list', 'Graphics/Characters', '')]
    same(changes, 'changes')
    # In the right case only: changed files lie on this PC's own disk, which tells upper from lower case.
    after = [q for q in ask if q[0] in ('list', 'stat') and not q[1].isupper() and q[1] not in ('DATA/MAP001.RXDATA', 'data/scripts/001_a') and q[1] != q[1].upper()] + [('read', n, '512') for n in files]
    same(after, 'after a restart')
    same([('delete', 'Graphics/Characters/Hero.png', ''), ('list', 'Graphics/Characters', '')], 'deleted again')
    # A picture the game deleted is there again, as it was packed: nothing a game deletes is lost.
    same([q for q in after if 'Graphics/Characters' not in q[1]], 'after another restart')
    assert run(packed, [('stat', 'Graphics/Characters/Hero.png', '')]) == ['33000']
    # A save that lies on the card wins over one that came to be in the container, in every engine's place for saves.
    saves = ['Save1.rxdata', 'Save1.rvdata', 'Save01.rvdata2', 'Save/Slot1.rxdata', 'Data/Save2.rxdata']
    mine = work / 'saves'
    for n in ('Game.ini', *saves):
        (mine / n).parent.mkdir(parents=True, exist_ok=True)
        (mine / n).write_bytes(rng.randbytes(500))
    pack(mine, saves)
    for n in saves[:4]:                 # the last one only the container has
        (mine / n).parent.mkdir(parents=True, exist_ok=True)
        (mine / n).write_bytes(b'mine ' + n.encode())
    for new in (b'', b'later '):        # as copied to the card, and after the game saved again and was started again
        for n in saves[:4]:
            want = (mine / n).read_bytes()
            assert want == (new or b'mine ') + n.encode()
            assert run(mine, [('read', n, '64'), ('stat', n, '')]) == [f'{len(want)} {fnv(want.decode(), False)}', str(len(want))], n
        assert run(mine, [('list', '.', ''), ('list', 'Save', '')]) == ['Data/,Game.ini,Save/,Save01.rvdata2,Save1.rvdata,Save1.rxdata,|,Data/,Game.ini,Save/,Save01.rvdata2,Save1.rvdata,Save1.rxdata,', 'Slot1.rxdata,|,Slot1.rxdata,']
        assert run(mine, [('stat', 'Data/Save2.rxdata', '')]) == ['500']
        if not new:
            assert run(mine, [('write', n, 'later ' + n) for n in saves[:4]]) == ['ok'] * 4
    # A game that checks itself. The packer made its pictures smaller; a path still has the old size, an opened file the new one.
    lona = work / 'lona'
    small = {'Graphics/Pictures/WarningENG.png': 3000, 'Graphics/Pictures/WarningCHT.png': 2000, 'Graphics/Titles/Title.png': 700, 'Game.rgss3a': 5000,
             'Data/Map065.rvdata2': 900, 'Data/Sub/Map086.rvdata2': 90, 'patch/first-run.txt': 9, 'Game.ini': 40}
    before = {'Graphics/Pictures/WarningENG.png': 12558, 'Graphics/Pictures/WarningCHT.png': 11501, 'Graphics/Titles/Title.png': 1700, 'Game.rgss3a': 9000}
    inside = [n for n in small if n.count('/') and 'Titles' not in n]
    def fresh(sizes):
        shutil.rmtree(lona, ignore_errors=True)
        for n, size in small.items():
            (lona / n).parent.mkdir(parents=True, exist_ok=True)
            (lona / n).write_bytes(bytes([len(n)]) * size)
        pack(lona, inside, sizes)
        return {p.name: p.read_bytes() for p in lona.glob('hardrpg*')}
    whole = fresh(before)
    see = [('check itself', '', '')] + [(o, n, '4096') for n in small for o in ('stat', 'open size')] + [('sizes', 'Graphics/Pictures', ''), ('sizes', 'Graphics/Titles', ''), ('sizes', '.', '')]
    want = ['plays'] + [x for n, size in small.items() for x in (str(before.get(n, size)), f'{size} {size} {size}')] + \
        ['WarningCHT.png=11501,WarningENG.png=12558,', 'Title.png=1700,']
    got = run(lona, see)
    assert got[:-1] == want and got[-1] == 'Game.ini=40,Game.rgss3a=9000,', (want, got)
    # A file that replaces a converted one has its own size.
    (lona / 'Graphics/Titles/Title.png').write_bytes(b'x' * 50)
    (lona / 'Graphics/Pictures').mkdir()
    (lona / 'Graphics/Pictures/WarningENG.png').write_bytes(b'x' * 60)
    assert run(lona, [('stat', 'Graphics/Titles/Title.png', ''), ('stat', 'Graphics/Pictures/WarningENG.png', '')]) == ['50', '60']
    # An older container has no sizes: the check fails, the game deletes itself, and has everything when it starts again.
    whole = fresh(None)
    gone = [('stat', 'Graphics', ''), ('stat', 'Data/Map065.rvdata2', ''), ('stat', 'Data/Sub', ''), ('list', '.', '')]
    assert run(lona, [('check itself', '', ''), *gone, ('rmdir', 'Data', ''), ('mkdir', 'Data', ''), ('stat', 'Data', ''), ('list', 'Data', ''), ('write', 'Data/a', 'a'), ('list', 'Data', '')]) == \
        ['deletes itself: done', 'none', 'none', 'none', 'Game.ini,Game.rgss3a,patch/,|,Game.ini,Game.rgss3a,patch/,', 'no', 'ok', 'folder', '|,', 'ok', 'a,|,a,']
    assert run(lona, [('stat', n, '') for n in inside]) == [str(small[n]) for n in inside] and not (lona / 'hardrpg-removed.txt').exists()
    # Other files stay deleted, and folders are only removed when they are empty.
    assert run(lona, [('rmdir', 'patch', ''), ('delete', 'patch/first-run.txt', ''), ('rmdir', 'patch', ''), ('stat', 'patch', '')]) == ['no', 'ok', 'ok', 'none']
    assert run(lona, [('stat', 'patch/first-run.txt', '')]) == ['none']
    # The container takes no harm.
    for n in ('hardrpg.pak', './HardRPG.PAK', 'hardrpg.p00', 'Data/../hardrpg.p00', 'hardrpg-packed.json'):
        assert run(lona, [('write', n, 'x'), ('append', n, 'x'), ('edit', n, 'x'), ('rename', n, 'y'), ('rename', 'Game.ini', n), ('delete', n, '')]) == ['no'] * 5 + ['ok'], n
    assert run(lona, [('remove dir', '.', '')]) == ['no']       # everything the game can see is gone
    assert {n: (lona / n).read_bytes() for n in whole} == whole and run(lona, [('stat', 'Data/Map065.rvdata2', '')]) == ['900']
    assert 'switched off' in run(packed, [], HRPG_NO_PACKED='1')[0]
    (packed / 'hardrpg.p00').write_bytes((packed / 'hardrpg.p00').read_bytes()[:1000])
    assert 'incomplete' in run(packed, [])[0]
    (packed / 'hardrpg.pak').unlink()
    assert 'hardrpg.pak is missing' in run(packed, [])[0]
    print('PASS files of a packed game: contents, sizes, a game that deletes itself, seeks, listings, any case, writes, renames, deletes, restarts, saves on the card, damaged copies')
finally:
    shutil.rmtree(work)
