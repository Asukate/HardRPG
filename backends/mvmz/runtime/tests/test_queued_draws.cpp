// Draws queued for the Vita's render thread must read a source canvas as it
// was when drawImage was called, whatever the CPU does to it afterwards.
// The queue here never runs by itself: only a wait from canvas2d drains it,
// the slowest render thread possible.
#include "canvas2d.h"
#include "dom_shim.h"
#include "vita_render_thread.h"
#include <cstdio>
#include <functional>
#include <vector>

namespace {
std::vector<std::function<void()>> queue;
uint32_t done = 0;
int failures = 0;

void drain() {
    auto q = std::move(queue);
    queue.clear();
    for (auto &fn : q) fn();
}
void check(bool ok, const char *what) {
    if (ok) return;
    std::fprintf(stderr, "FAIL: %s\n", what);
    failures++;
}

// Records the source's first pixel when the queued copy runs.
struct Queued : canvas2d::Backend {
    dom::Canvas *window = nullptr;
    std::vector<dom::RGBA> seen;
    bool drawImage(dom::Canvas *dst, const dom::Canvas *src, int, int, int, int,
                   int, int, int, int) override {
        if (dst != window) return false;
        const_cast<dom::Canvas *>(src)->queuedFrame = 1;
        queue.push_back([this, src] {
            seen.push_back(src->pixels.empty() ? dom::RGBA{0, 0, 0, 0} : src->pixels[0]);
        });
        return true;
    }
} gpu;

void paint(dom::Canvas &c, uint8_t r) {
    c.state.fillR = r;
    c.state.fillA = 255;
    canvas2d::fillRect(&c, 0, 0, c.width, c.height);
}
} // namespace

namespace vita_render_thread {
bool isRenderThread() { return false; }
uint32_t drawsDoneFrame() { return done; }
void waitDrawsDone(uint32_t) { drain(); }
} // namespace vita_render_thread

int main() {
    canvas2d::setBackend(&gpu);
    dom::Canvas window, scratch;
    canvas2d::createCanvas(&window, 64, 64);
    canvas2d::createCanvas(&scratch, 16, 16);
    gpu.window = &window;

    // Three strings through one scratch bitmap: draw, copy, clear.
    for (uint8_t r : {10, 20, 30}) {
        paint(scratch, r);
        canvas2d::drawImage(&window, &scratch, 0, 0, 16, 16, 0, 0, 16, 16);
        canvas2d::clearRect(&scratch, 0, 0, 16, 16);
    }
    drain();
    check(gpu.seen.size() == 3, "every copy ran");
    for (size_t i = 0; i < gpu.seen.size(); i++)
        check(gpu.seen[i].r == 10 * (i + 1) && gpu.seen[i].a == 255,
              "clearRect waits for queued copies of the canvas");
    check(scratch.pixels[0].a == 0, "the clear itself still happens");

    // The same for a small light map that is redrawn every frame.
    gpu.seen.clear();
    paint(scratch, 40);
    canvas2d::drawImage(&window, &scratch, 0, 0, 16, 16, 0, 0, 16, 16);
    canvas2d::RadialLightItem light{};
    canvas2d::drawRadialLightBatch(&scratch, 1.f, 1.f, 1.f, &light, 1);
    drain();
    check(gpu.seen.size() == 1 && gpu.seen[0].r == 40,
          "drawRadialLightBatch waits for queued copies of the canvas");

    canvas2d::freeCanvas(&scratch);
    canvas2d::freeCanvas(&window);
    canvas2d::setBackend(nullptr);
    if (!failures) std::puts("queued draws: ok");
    return failures != 0;
}
