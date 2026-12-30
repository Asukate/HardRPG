#!/usr/bin/env python3
"""Bitmap::getMegaPage / releaseMegaPages (src/display/bitmap.cpp) under a memory shortage.

Making a page can run out of memory, which gives pages back while one is being made. Compiles the
production functions against small stand-ins with AddressSanitizer: no page is used after it is
freed, a page handed out on this frame stays, and every page holds the rows it is asked for."""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
source = Path(sys.argv[1] if len(sys.argv) > 1 else ROOT / 'src/display/bitmap.cpp').read_text()

def function(signature):
    start = source.index(signature)
    return source[start:source.index('\n}\n', start) + 3]

struct = source[source.index('    struct MegaPage\n'):source.index('    /* A cached version of the bitmap in client memory')]
program = r'''
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <list>
#include <memory>
#include <vector>
struct IntRect { int x = 0, y = 0, w = 0, h = 0; IntRect() {} IntRect(int a, int b, int c, int d) : x(a), y(b), w(c), h(d) {} };
struct SDL_Surface { int w, h; };
static unsigned cpuFrame = 1;
struct Bitmap; struct BitmapPrivate;
static std::list<BitmapPrivate *> allBitmapList;
static int shortages; static void releaseMegaPages();
struct Bitmap {
    BitmapPrivate *p; int w, h, row = -1; int *alive = new int(1);
    Bitmap(int w, int h, bool = false);
    ~Bitmap();
    bool isDisposed() const { return false; } bool hasHires() const { return false; }
    int width() const { return w; } int height() const { return h; } static int maxSize() { return 4096; }
    void modified();
    bool uploadMemoryRegion(const Bitmap &, const IntRect &r) { if (shortages > 0) { --shortages; releaseMegaPages(); } row = r.y; return true; }
    void blt(int, int, const Bitmap &, const IntRect &r) { row = r.y; }
    Bitmap *getMegaPage(const IntRect &selected, IntRect &pageRect);
};
struct BitmapPrivate {
    Bitmap *self; SDL_Surface *megaSurface = nullptr; bool selfLores = false;
''' + struct + r'''
    std::list<BitmapPrivate *>::iterator it;
    BitmapPrivate(Bitmap *b) : self(b) { it = allBitmapList.insert(allBitmapList.end(), this); }
    ~BitmapPrivate() { allBitmapList.erase(it); }
};
Bitmap::Bitmap(int a, int b, bool) : p(new BitmapPrivate(this)), w(a), h(b) { if (shortages > 0) { --shortages; releaseMegaPages(); } }
Bitmap::~Bitmap() { delete p; delete alive; }
void Bitmap::modified() { p->clearMegaPages(); }
''' + function('Bitmap *Bitmap::getMegaPage(') + function('static void releaseMegaPages()') + r'''
int main() {
    SDL_Surface sheet = {256, 40000};
    std::unique_ptr<Bitmap> mega(new Bitmap(256, 40000)); mega->p->megaSurface = &sheet;
    srand(7);
    for (int frame = 0; frame < 4000; ++frame, ++cpuFrame) {
        std::vector<std::pair<Bitmap *, IntRect>> drawn; IntRect rects[6];
        const int n = 1 + rand() % 6;
        for (int i = 0; i < n; ++i) {
            if (rand() % 4 == 0) shortages = 1 + rand() % 2;
            IntRect want(0, (rand() % 1200) * 32, 32, 32), page;
            if (Bitmap *b = mega->getMegaPage(want, page)) {
                if (b->row != page.y || want.y < page.y || want.y + want.h > page.y + page.h) { puts("FAIL wrong rows"); return 1; }
                drawn.push_back({b, page});
            }
            shortages = 0;
        }
        for (auto &d : drawn) /* drawing at the end of the frame */
            if (*d.first->alive != 1 || d.first->row != d.second.y) { puts("FAIL page changed before it was drawn"); return 1; }
        if (mega->p->megaPages.size() > 8) { puts("FAIL more than 8 pages"); return 1; }
    }
    ++cpuFrame; releaseMegaPages();
    for (auto &page : mega->p->megaPages) if (page.bitmap) { puts("FAIL a page was not given back"); return 1; }
    puts("PASS shared pages of tall sheets: memory shortages, eviction, pages in use, given back when idle");
}
'''
with tempfile.TemporaryDirectory(prefix='mega-pages-') as tmp:
    (Path(tmp) / 't.cpp').write_text(program)
    subprocess.run(['c++', '-std=c++14', '-w', '-g', '-O1', '-fsanitize=address,undefined', f'{tmp}/t.cpp', '-o', f'{tmp}/t'], check=True)
    r = subprocess.run([f'{tmp}/t'], capture_output=True, text=True)
    print(r.stdout, end='')
    if r.returncode:
        sys.exit('\n'.join(r.stderr.splitlines()[:6]) or 1)
