// Text draws handed to the render thread without waiting for it. The letters
// come from a sheet ("atlas") that the game thread keeps adding to, so a queued
// draw must not read that sheet: it carries copies of the rows it adds, and only
// goes in the queue when the render thread has all the others. Game thread only.
#pragma once
#include "canvas2d.h"

#include <algorithm>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace text_queue {

enum class How { Wait, Queue, QueueWithRows };

class Sheets {
public:
    // Can this run be queued, after everything that was drawn before it?
    How plan(const canvas2d::TextRun &run) const {
        auto it = known_.find(run.atlasPixels);
        if (it == known_.end() || it->second.w != run.atlasWidth || it->second.h != run.atlasHeight)
            return How::Wait;
        if (it->second.version == run.atlasVersion) return How::Queue;
        // One step on, with its changed rows named: the letters this text adds.
        if (run.atlasVersion == it->second.version + 1 && rows(run) > 0) return How::QueueWithRows;
        return How::Wait;
    }
    // The run was drawn, or is in the queue: its sheet is known from here on.
    void drawn(const canvas2d::TextRun &run) {
        known_[run.atlasPixels] = {run.atlasWidth, run.atlasHeight, run.atlasVersion};
    }
    void forget() { known_.clear(); }

    static int firstRow(const canvas2d::TextRun &run) { return std::max(0, run.dirtyY0); }
    static int rows(const canvas2d::TextRun &run) {
        return std::min(run.atlasHeight, run.dirtyY1) - firstRow(run);
    }
    static void copyRows(const canvas2d::TextRun &run, std::vector<uint8_t> &out) {
        const uint8_t *from = run.atlasPixels + (size_t)firstRow(run) * run.atlasWidth;
        out.assign(from, from + (size_t)rows(run) * run.atlasWidth);
    }

private:
    struct Sheet { int w, h; uint32_t version; };
    std::unordered_map<const uint8_t *, Sheet> known_;
};

} // namespace text_queue
