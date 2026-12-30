#!/usr/bin/env python3
"""spriteParkBox (binding/native-events.cpp): a sprite placed outside its box never touches the screen,
and one far enough outside its own picture is always outside the box (no whole-screen margin)."""
import re, subprocess, sys, tempfile
from pathlib import Path

src = (Path(__file__).resolve().parent.parent / 'binding/native-events.cpp').read_text()
def cut(start, end):
    i = src.index(start)
    return src[i:src.index(end, i) + len(end)]
box = cut('struct ParkBox {', '\n};\n')
fn = cut('static bool spriteParkBox(', '\n}\n')
prog = r'''
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>
typedef unsigned long VALUE;
struct Rect { int x, y, width, height; };
struct Viewport { Rect r; int ox, oy; bool gone = false; bool isDisposed() { return gone; }
  const Rect &getRect() { return r; } int getOX() { return ox; } int getOY() { return oy; } };
struct Sprite { Rect src; float zx, zy, angle; int ox, oy, wave; Viewport *vp; bool gone = false;
  bool isDisposed() { return gone; } int getWaveAmp() { return wave; } float getAngle() { return angle; }
  Rect &getSrcRect() { return src; } float getZoomX() { return zx; } float getZoomY() { return zy; }
  int getOX() { return ox; } int getOY() { return oy; } Viewport *getViewport() { return vp; } };
template <class T> T *getPrivateDataNoRaise(VALUE v) { return reinterpret_cast<T *>(v); }
''' + box + fn + r'''
int main() {
  std::mt19937 g(7);
  auto n = [&](int a, int b) { return std::uniform_int_distribution<int>(a, b)(g); };
  long parked = 0, shown = 0, overlay = 0;
  for (long i = 0; i < 3000000; ++i) {
    const double w = 544, h = 416;
    Viewport vp{{n(-40, 40), n(-40, 40), 544, 416}, n(-300, 300), n(-300, 300)};
    bool big = n(0, 9) == 0;
    Sprite s{{0, 0, big ? n(500, 2600) : n(0, 200), big ? n(400, 2000) : n(0, 200)}, 1, 1, 0, 0, 0, 0, n(0, 3) ? &vp : nullptr};
    if (!n(0, 3)) { s.zx = n(-30, 30) / 10.f; s.zy = n(-30, 30) / 10.f; }
    s.ox = n(-50, s.src.width + 50); s.oy = n(-50, s.src.height + 50);
    ParkBox b;
    if (!spriteParkBox(reinterpret_cast<VALUE>(&s), w, h, b)) { puts("refused a plain sprite"); return 1; }
    double x = n(-3500, 3500), y = n(-3000, 3000);
    double vx = s.vp ? vp.r.x - vp.ox : 0, vy = s.vp ? vp.r.y - vp.oy : 0;
    double x0 = vx + x - s.ox * double(s.zx), x1 = x0 + s.src.width * double(s.zx), y0 = vy + y - s.oy * double(s.zy), y1 = y0 + s.src.height * double(s.zy);
    if (x0 > x1) std::swap(x0, x1);
    if (y0 > y1) std::swap(y0, y1);
    /* one tile of slack: the box must hold while the screen shakes or the character steps */
    bool near = x1 > -32 && x0 < w + 32 && y1 > -32 && y0 < h + 32, out = b.out(x, y);
    if (near && out) { printf("parked while on screen: %f %f %f %f\n", x0, y0, x1, y1); return 1; }
    bool far = x1 < -66 || x0 > w + 66 || y1 < -66 || y0 > h + 66;
    if (far && !out) { printf("not parked though %f %f %f %f is far off\n", x0, y0, x1, y1); return 1; }
    parked += out; shown += near; overlay += near && big && (x < -w || x > 2 * w || y < -h || y > 2 * h);
  }
  Sprite r{{0, 0, 32, 32}, 1, 1, 45, 0, 0, 0, nullptr}; ParkBox b;
  if (spriteParkBox(reinterpret_cast<VALUE>(&r), 544, 416, b)) { puts("took a rotated sprite"); return 1; }
  r.angle = 360; r.wave = 4;
  if (spriteParkBox(reinterpret_cast<VALUE>(&r), 544, 416, b)) { puts("took a waving sprite"); return 1; }
  if (!parked || !shown || !overlay) { puts("cases missing"); return 1; }
  printf("park box checks passed (%ld parked, %ld on screen, %ld big pictures anchored far away)\n", parked, shown, overlay);
}
'''
with tempfile.TemporaryDirectory() as d:
    p = Path(d) / 't.cpp'; p.write_text(prog)
    subprocess.run(['c++', '-std=c++14', '-O2', str(p), '-o', d + '/t'], check=True)
    sys.exit(subprocess.run([d + '/t']).returncode)
