// Standalone host check: c++ -std=c++17 tests/test_pending_tiles.cpp
#include "../src/pending_tiles.h"
#include <cassert>
#include <limits>

int main() {
    using namespace canvas2d;
    const auto bytes = [](std::vector<uint8_t> v) { return SharedBytes(std::move(v)); };
    using Tiles = std::vector<PrepackedTile>;
    PendingTiles queue;
    const size_t room = 30u << 20;
    const SharedBytes ref = bytes({9, 7, 6}), other = bytes({9, 7, 5});
    // Same contents in another buffer, and copies that share one buffer.
    const SharedBytes a = bytes({9, 7, 6}), b = other, d = ref;
    assert(d.data() == ref.data() && a.data() != ref.data());
    Tiles first(15), second(15), spare(15);
    first[0].packed16 = {1, 2, 3};
    const auto ptr = first[0].packed16.data();
    assert(queue.hold(2074, 1382, first, a, 7, room));
    assert(first.empty() && !a.empty());
    assert(!queue.hold(2074, 1382, spare, d, 8, room));
    assert(!spare.empty());
    assert(queue.take(2074, 1382, other, 8).empty());
    assert(queue.take(2074, 1381, ref, 8).empty());
    assert(queue.hold(2074, 1382, second, b, 8, room));
    auto hit = queue.take(2074, 1382, ref, 18);
    assert(hit.size() == 15 && hit[0].packed16.data() == ptr);
    assert(queue.take(2074, 1382, ref, 18).empty());
    assert(queue.take(2074, 1382, other, 68).empty());
    assert(queue.hold(2074, 1382, hit, d, UINT32_MAX - 5, room));
    assert(!queue.take(2074, 1382, ref, 1).empty());
    assert(!queue.hold(2074, 1382, spare, d, 22, (24u << 20) - 1));
    spare[0].packed16.reserve(13u << 20);
    assert(!queue.hold(2074, 1382, spare, d, 23, room));
    assert(!spare.empty());

    // Adopted bytes are released once, with the last owner.
    int released = 0;
    static const uint8_t raw[3] = {1, 2, 3};
    {
        SharedBytes first = SharedBytes::adopt(raw, 3, [&released] { ++released; });
        SharedBytes copy = first;
        first.clear();
        assert(first.empty() && copy.data() == raw && copy.size() == 3 && released == 0);
        SharedBytes moved;
        moved.swap(copy);
        assert(copy.empty() && moved.size() == 3 && released == 0);
    }
    assert(released == 1);
}
