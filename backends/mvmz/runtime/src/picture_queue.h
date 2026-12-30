#pragma once
// How many encrypted pictures are read ahead, and how long a frame may spend
// handing finished ones to the game.
//
// Karryn's Prison on the Vita: pictures average 48 KB and half of the small
// ones are read in 4 ms, yet they waited 0.5-3 s for their turn. Four were
// read at a time, and each frame passed on 6 ms worth, however long the frame
// itself took. The limits are there for big pictures and for smooth frames, so
// they now follow the size of the pictures and the length of the frame.
#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace picture_queue {

constexpr size_t kReadAhead = 4, kReadAheadSmall = 12;
constexpr size_t kReadAheadBytes = 2u << 20;

// A size to expect: the biggest lately, forgotten bit by bit.
inline size_t expected(size_t before, size_t bytes) {
    return std::max(bytes, before - before / 8);
}
// Pictures being read or waiting for the game. Before the first one is known: 4.
inline size_t readAhead(size_t expectedBytes) {
    if (expectedBytes == 0) return kReadAhead;
    return std::min(kReadAheadSmall, std::max(kReadAhead, kReadAheadBytes / expectedBytes));
}
// Those plus the ones handed over and not decoded yet.
inline size_t inPipeline(size_t ahead) { return ahead * 2; }

struct Turn { size_t pictures; uint64_t us; };
// A smooth game keeps 6 ms and 4 pictures. In a long frame (loading, or a heavy
// fight) an eighth more is not noticed, and the pictures come sooner.
inline Turn turn(uint64_t lastFrameUs) {
    if (lastFrameUs <= 48000u) return {4, 6000u};
    return {kReadAheadSmall, std::min<uint64_t>(lastFrameUs / 8, 24000u)};
}

} // namespace picture_queue
