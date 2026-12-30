// The render thread presents canvases while the main thread paints the next
// frame. It must not touch a light mask whose repaint is under way: doing so
// crashed the Vita and painted the mask on both threads at once (#72).
//
// Build with -fsanitize=thread as well: it reports every shared access.
#include "canvas2d.h"
#include "dom_shim.h"
#include "vita_render_thread.h"
#include <atomic>
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>

static std::thread::id g_main, g_render;
namespace vita_render_thread {
bool active() { return true; }
bool isRenderThread() { return std::this_thread::get_id() == g_render; }
uint32_t drawsDoneFrame() { return ~0u; }
void waitDrawsDone(uint32_t) {}
}

struct Watch : canvas2d::Backend {
    std::atomic<int> offMain{0};
    void look() { if (std::this_thread::get_id() != g_main) offMain++; }
    bool fillRect(dom::Canvas *, int, int, int, int) override { look(); return false; }
    bool syncToCpu(dom::Canvas *) override { look(); return false; }
    void cpuModified(dom::Canvas *) override { look(); }
    uint32_t nativeTexture(dom::Canvas *) override { return 1; }
};

static void clear(dom::Canvas &c) {
    auto &s = c.state;
    s.hasGradientFill = false; s.gco = dom::Gco::SOURCE_OVER; s.fillR = s.fillG = s.fillB = 0; s.fillA = 255;
    canvas2d::fillRect(&c, 0, 0, c.width, c.height);
}
static void light(dom::Canvas &c, float x, uint8_t v) {
    auto &s = c.state;
    s.hasGradientFill = s.isRadial = true; s.gco = dom::Gco::LIGHTER;
    s.gx0 = s.gx1 = x; s.gy0 = s.gy1 = 30; s.gradRadius0 = 0; s.gradRadius1 = 50;
    s.gradientStops.clear();                       // as addColorStop does
    for (int i = 0; i < 2; i++) s.gradientStops.push_back({(float)i, {uint8_t(i ? 0 : v), 40, 30, 255}});
    canvas2d::fillRect(&c, (int)x - 50, -20, 100, 100);
}
static bool samePixels(const dom::Canvas &a, const dom::Canvas &b) {
    return a.pixels.size() == b.pixels.size() && std::memcmp(a.pixels.data(), b.pixels.data(), a.pixels.size() * 4) == 0;
}

int main() {
    g_main = std::this_thread::get_id();
    Watch watch;
    dom::Canvas screen, mask, want, half;
    canvas2d::createCanvas(&screen, 8, 8);
    for (dom::Canvas *c : {&mask, &want, &half}) canvas2d::createCanvas(c, 90, 60);
    clear(want); light(want, 20, 200); light(want, 60, 90);
    clear(half); light(half, 20, 200);
    canvas2d::setBackend(&watch);
    int bad = 0;
    auto check = [&](bool ok, const char *what) { if (!ok) { bad++; std::printf("FAIL: %s\n", what); } };

    // Present in the middle of a repaint, one step at a time.
    for (int frame = 0; frame < 3; frame++) {
        clear(mask); light(mask, 20, 200);
        std::thread([&] { g_render = std::this_thread::get_id(); canvas2d::nativeTexture(&screen); canvas2d::finishRepaints(); }).join();
        g_render = {};
        light(mask, 60, 90);
    }
    check(watch.offMain == 0, "the render thread painted the mask");
    check(samePixels(mask, want), "the mask is wrong after presents halfway");

    // The main thread settles before it hands a frame over: no light too many.
    clear(mask); light(mask, 20, 200);
    canvas2d::finishRepaints();
    check(samePixels(mask, half), "a mask with one light less still shows both");

    // Both threads at full speed.
    std::atomic<bool> stop{false}, ready{false};
    std::thread render([&] { while (!ready) {} while (!stop) canvas2d::nativeTexture(&screen); });
    g_render = render.get_id();
    ready = true;
    for (int frame = 0; frame < 3000; frame++) {
        clear(mask); light(mask, 20, 200);
        if (mask.state.gradientStops.size() != 2) { bad++; break; }
        light(mask, 60, 90);
        canvas2d::finishRepaints();
    }
    stop = true;
    render.join();
    check(watch.offMain == 0, "the render thread painted the mask during a repaint");
    check(samePixels(mask, want), "the mask is wrong after 3000 frames");
    canvas2d::setBackend(nullptr);
    std::printf("%s\n", bad ? "FAIL" : "ok");
    return bad ? 1 : 0;
}
