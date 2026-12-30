// Text queued for the render thread (text_queue.h): the letter sheet is played
// back from what the queued draws carry, long after the game thread went on
// adding letters, and must hold exactly the letters each text was made with.
#include "canvas2d.h"
#include "dom_shim.h"
#include "text_queue.h"
#include <cmath>
#include <cstdio>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace {
int failures = 0, queued = 0, withRows = 0, waited = 0;
void check(bool ok, const char *what) {
    if (ok) return;
    std::fprintf(stderr, "FAIL: %s\n", what);
    failures++;
}
struct Texture { int w = 0, h = 0; uint32_t version = 0; std::vector<uint8_t> px; };

struct Backend : canvas2d::Backend {
    text_queue::Sheets sheets;
    std::map<const uint8_t *, Texture> textures;       // the render thread's
    std::vector<std::function<void()>> queue;
    void drain() { auto q = std::move(queue); queue.clear(); for (auto &f : q) f(); }

    static std::vector<uint8_t> letters(const canvas2d::TextRun &r, const uint8_t *px) {
        std::vector<uint8_t> out;
        for (const auto &g : r.glyphs)
            for (int y = (int)std::floor(g.v0 * r.atlasHeight); y < std::ceil(g.v1 * r.atlasHeight); ++y)
                for (int x = (int)std::floor(g.u0 * r.atlasWidth); x < std::ceil(g.u1 * r.atlasWidth); ++x)
                    out.push_back(px[(size_t)y * r.atlasWidth + x]);
        return out;
    }
    bool drawText(dom::Canvas *, const canvas2d::TextRun &run) override {
        const auto want = letters(run, run.atlasPixels);
        const text_queue::How how = sheets.plan(run);
        sheets.drawn(run);
        if (how == text_queue::How::Wait) {
            ++waited;
            drain();
            textures[run.atlasPixels] = {run.atlasWidth, run.atlasHeight, run.atlasVersion,
                std::vector<uint8_t>(run.atlasPixels, run.atlasPixels + (size_t)run.atlasWidth * run.atlasHeight)};
            return true;
        }
        std::vector<uint8_t> rows;
        if (how == text_queue::How::QueueWithRows) { text_queue::Sheets::copyRows(run, rows); ++withRows; }
        ++queued;
        queue.push_back([this, run, rows, want] {
            Texture &t = textures[run.atlasPixels];
            check(t.w == run.atlasWidth && t.h == run.atlasHeight, "sheet size");
            if (!rows.empty()) {
                check(run.atlasVersion == t.version + 1, "sheet one step behind");
                std::copy(rows.begin(), rows.end(),
                          t.px.begin() + (size_t)text_queue::Sheets::firstRow(run) * t.w);
                t.version = run.atlasVersion;
            }
            check(t.version == run.atlasVersion, "sheet version");
            check(letters(run, t.px.data()) == want, "letters of a queued text");
        });
        return true;
    }
};
} // namespace

int main(int, char **argv) {
    Backend gpu;
    canvas2d::loadFont("GameFont", argv[1]);
    canvas2d::setBackend(&gpu);
    dom::Canvas c;
    canvas2d::createCanvas(&c, 800, 600);
    // Every size and outline makes its own sheet; new letters keep coming,
    // enough of them to start sheets again.
    for (int n = 0; n < 3000; ++n) {
        c.state.font = std::to_string(20 + n % 3 * 4) + "px GameFont";
        c.state.lineWidth = 4;
        std::string text = "HP ";
        for (int k = 0; k < 3; ++k) {
            const unsigned cp = 0xA1 + (n * 7 + k * 131) % 0x500;
            text += (char)(0xC0 | cp >> 6);
            text += (char)(0x80 | (cp & 63));
        }
        text += (char)('A' + n % 50);
        canvas2d::strokeText(&c, text, 10, 40, 400);
        canvas2d::fillText(&c, text, 10, 40, 400);
        if (n % 97 == 0) gpu.drain();
    }
    gpu.drain();
    std::printf("queued=%d (with new letters %d) waited=%d\n", queued, withRows, waited);
    check(queued > waited * 5, "most texts are queued");
    check(withRows > 100, "texts with new letters are queued");
    canvas2d::setBackend(nullptr);
    if (!failures) std::puts("ok");
    return failures ? 1 : 0;
}
