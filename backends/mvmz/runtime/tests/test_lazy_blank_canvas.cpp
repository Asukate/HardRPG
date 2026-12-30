#include "canvas2d.h"
#include "dom_shim.h"
#include <cstdio>
#include <cstring>
#include <vector>

static int check(bool cond, const char *msg) {
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", msg);
        return 1;
    }
    return 0;
}

int main() {
    int bad = 0;
    canvas2d::init();
    canvas2d::setLazyBlankAll(true);

    // 1. Small and large blank canvases allocate zero CPU pixels on create & resize.
    dom::Canvas smallC, largeC;
    canvas2d::createCanvas(&smallC, 202, 50);
    bad += check(smallC.blank && smallC.pixels.empty(), "small createCanvas stays lazy blank");
    canvas2d::resizeCanvas(&smallC, 402, 65);
    bad += check(smallC.blank && smallC.pixels.empty(), "small resizeCanvas stays lazy blank");

    canvas2d::createCanvas(&largeC, 1400, 770);
    bad += check(largeC.blank && largeC.pixels.empty(), "large createCanvas stays lazy blank");

    // 2. clearRect on an already-blank canvas stays zero-byte.
    canvas2d::clearRect(&largeC, 0, 0, 1400, 770);
    bad += check(largeC.blank && largeC.pixels.empty(), "clearRect on blank stays lazy");

    // 3. getImageData on a blank canvas returns zeros without allocating pixels.
    std::vector<uint8_t> buf(16 * 16 * 4, 0xAB);
    canvas2d::getImageData(&smallC, 0, 0, 16, 16, buf.data());
    bool allZero = true;
    for (uint8_t b : buf) if (b != 0) { allZero = false; break; }
    bad += check(allZero, "getImageData on blank returns zeros");
    bad += check(smallC.blank && smallC.pixels.empty(), "getImageData does not allocate blank pixels");

    // 4. drawImage from blank source under SOURCE_OVER is a no-op (neither allocates).
    dom::Canvas dstC;
    canvas2d::createCanvas(&dstC, 64, 64);
    canvas2d::drawImage(&dstC, &smallC, 0, 0, 32, 32, 0, 0, 32, 32);
    bad += check(dstC.blank && dstC.pixels.empty(), "drawImage from blank under SOURCE_OVER does not allocate dst");
    bad += check(smallC.blank && smallC.pixels.empty(), "drawImage from blank under SOURCE_OVER does not allocate src");

    // 5. fillRect materializes pixels, clears blank, and matches eager mode.
    dstC.state.fillR = 255; dstC.state.fillG = 128; dstC.state.fillB = 64; dstC.state.fillA = 255;
    canvas2d::fillRect(&dstC, 4, 4, 10, 10);
    bad += check(!dstC.blank && dstC.pixels.size() == 64u * 64u, "fillRect materializes pixels");
    uint8_t px[4] = {};
    canvas2d::getImageData(&dstC, 5, 5, 1, 1, px);
    bad += check(px[0] == 255 && px[1] == 128 && px[2] == 64 && px[3] == 255, "fillRect pixel matches");

    // 6. drawImage from blank source under COPY clears dst pixels properly.
    dstC.state.gco = dom::Gco::COPY;
    canvas2d::drawImage(&dstC, &smallC, 0, 0, 16, 16, 0, 0, 16, 16);
    dstC.state.gco = dom::Gco::SOURCE_OVER;
    canvas2d::getImageData(&dstC, 5, 5, 1, 1, px);
    bad += check(px[0] == 0 && px[1] == 0 && px[2] == 0 && px[3] == 0, "COPY from blank source clears dst");

    // 7. Full unclipped clearRect on drawn canvas zeroes pixels in place without churning buffer/GPU.
    canvas2d::fillRect(&dstC, 0, 0, 8, 8);
    bad += check(!dstC.blank && !dstC.pixels.empty(), "drawn before full clear");
    canvas2d::clearRect(&dstC, 0, 0, 64, 64);
    bad += check(!dstC.pixels.empty(), "full clearRect reuses existing buffer in place");
    canvas2d::getImageData(&dstC, 2, 2, 1, 1, px);
    bad += check(px[3] == 0, "pixel is transparent after full clear");

    // 8. plainPattern 1x1 blank pattern fillRect stays lazy no-op (no dst alloc).
    {
        dom::Canvas bigDst, pat;
        canvas2d::createCanvas(&bigDst, 816, 624);
        canvas2d::createCanvas(&pat, 1, 1);
        bigDst.state.hasPatternFill = true;
        bigDst.state.patternCanvas = &pat;
        bigDst.state.patternRepeatX = true;
        bigDst.state.patternRepeatY = true;
        canvas2d::fillRect(&bigDst, 0, 0, 816, 624);
        bad += check(bigDst.blank && bigDst.pixels.empty() && pat.blank && pat.pixels.empty(),
                     "1x1 blank plainPattern fillRect stays lazy no-op");
    }

    // 9. adjustTone on blank canvas stays lazy blank.
    {
        dom::Canvas tc;
        canvas2d::createCanvas(&tc, 200, 200);
        canvas2d::adjustTone(&tc, 50, -20, 10);
        bad += check(tc.blank && tc.pixels.empty(), "adjustTone on blank stays lazy");
    }

    // 10. All GCOs drawing blank src onto drawn dst match eager mode exactly.
    {
        const dom::Gco ops[] = {
            dom::Gco::SOURCE_OVER, dom::Gco::COPY, dom::Gco::SOURCE_IN, dom::Gco::SOURCE_ATOP,
            dom::Gco::DESTINATION_IN, dom::Gco::DESTINATION_OUT, dom::Gco::DESTINATION_OVER,
            dom::Gco::DESTINATION_ATOP, dom::Gco::LIGHTER, dom::Gco::MULTIPLY, dom::Gco::SCREEN,
            dom::Gco::DIFFERENCE, dom::Gco::DARKEN, dom::Gco::SUBTRACT, dom::Gco::SATURATION
        };
        for (dom::Gco op : ops) {
            dom::Canvas dE, sE, dL, sL;
            canvas2d::setLazyBlankAll(false);
            canvas2d::createCanvas(&dE, 8, 8); canvas2d::createCanvas(&sE, 8, 8);
            dE.state.fillR = 200; dE.state.fillG = 100; dE.state.fillB = 50; dE.state.fillA = 200;
            canvas2d::fillRect(&dE, 0, 0, 8, 8);
            dE.state.gco = op;
            canvas2d::drawImage(&dE, &sE, 0, 0, 8, 8, 0, 0, 8, 8);
            canvas2d::setLazyBlankAll(true);
            canvas2d::createCanvas(&dL, 8, 8); canvas2d::createCanvas(&sL, 8, 8);
            dL.state.fillR = 200; dL.state.fillG = 100; dL.state.fillB = 50; dL.state.fillA = 200;
            canvas2d::fillRect(&dL, 0, 0, 8, 8);
            dL.state.gco = op;
            canvas2d::drawImage(&dL, &sL, 0, 0, 8, 8, 0, 0, 8, 8);
            uint8_t pe[8 * 8 * 4], pl[8 * 8 * 4];
            canvas2d::getImageData(&dE, 0, 0, 8, 8, pe);
            canvas2d::getImageData(&dL, 0, 0, 8, 8, pl);
            bad += check(std::memcmp(pe, pl, sizeof(pe)) == 0, "blank src GCO matches eager");
        }
    }

    // 11. OOM at late allocation is handled cleanly (no throw/crash, getImageData zeroes out).
    {
        dom::Canvas huge;
        canvas2d::createCanvas(&huge, 32768, 32768); // 4 GB > 1 GB cap -> late alloc fails
        bad += check(huge.blank && huge.pixels.empty(), "huge canvas starts lazy blank");
        huge.state.fillR = 255; huge.state.fillA = 255;
        canvas2d::fillRect(&huge, 0, 0, 10, 10);
        uint8_t p4[4] = {1, 2, 3, 4};
        canvas2d::putImageData(&huge, p4, 0, 0, 1, 1);
        canvas2d::drawImage(&huge, &smallC, 0, 0, 4, 4, 0, 0, 4, 4);
        uint8_t out4[4] = {9, 9, 9, 9};
        canvas2d::getImageData(&huge, 0, 0, 1, 1, out4);
        bad += check(huge.pixels.empty() && out4[0] == 0 && out4[3] == 0,
                     "OOM late allocation handled cleanly without crash");
    }

    // 12. Off-switch restores eager allocation.
    canvas2d::setLazyBlankAll(false);
    dom::Canvas eagerC;
    canvas2d::createCanvas(&eagerC, 32, 32);
    bad += check(!eagerC.blank && eagerC.pixels.size() == 32u * 32u, "off-switch allocates eagerly");

    std::printf("lazy blank canvas: %s\n", bad == 0 ? "pass" : "FAIL");
    return bad ? 1 : 0;
}
