// Neighbouring additive draws put together by picture.
//
// Fires and sparks draw hundreds of small additive sprites whose pictures take
// turns. Each change of picture is a GPU draw of its own. Adding is the one
// blend whose result does not depend on the order: every draw adds its own
// rounded amount and the sum stops at white. So inside one unbroken run of
// additive draws, those with the same picture can follow each other. Draws
// with any other blend, without a picture, or reading the canvas they draw on
// end the run and keep their place.
#pragma once
#include "canvas2d.h"
#include <vector>

namespace canvas2d {

// Fills `out` with the same draws in their new order. False: nothing to gain.
inline bool groupAdditive(const dom::Canvas *dst, const DrawItem *items, size_t n, std::vector<DrawItem> &out) {
    constexpr size_t kPictures = 16;   // more different pictures than this: left as it is
    const auto adds = [&](const DrawItem &it) { return it.gco == dom::Gco::LIGHTER && it.src && it.src != dst; };
    static std::vector<unsigned char> which;
    bool any = false;
    for (size_t i = 0; i < n;) {
        if (!adds(items[i])) { ++i; continue; }
        const dom::Canvas *pic[kPictures];
        size_t count[kPictures], pics = 0, changes = 0, end = i, last = 0;
        which.clear();
        for (; end < n && adds(items[end]); ++end) {
            const dom::Canvas *src = items[end].src;
            if (!pics || pic[last] != src) {
                size_t k = 0;
                while (k < pics && pic[k] != src) ++k;
                if (k == pics) {
                    if (pics == kPictures) break;
                    pic[pics] = src;
                    count[pics++] = 0;
                }
                if (end != i) ++changes;
                last = k;
            }
            ++count[last];
            which.push_back((unsigned char)last);
        }
        if (changes >= pics) {   // some picture comes back
            if (!any) out.assign(items, items + n);
            any = true;
            size_t at[kPictures], sum = i;
            for (size_t k = 0; k < pics; ++k) { at[k] = sum; sum += count[k]; }
            for (size_t j = i; j < end; ++j) out[at[which[j - i]]++] = items[j];
        }
        i = end;
    }
    return any;
}

} // namespace canvas2d
