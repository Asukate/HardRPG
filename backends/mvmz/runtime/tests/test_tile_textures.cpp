// c++ -std=c++17 -I src tests/test_tile_textures.cpp
#include "tile_textures.h"
#undef NDEBUG
#include <cassert>

int main() {
    using namespace canvas2d;
    const auto bytes = [](std::vector<uint8_t> v) { return SharedBytes(std::move(v)); };
    std::vector<uint8_t> v(1276314, 42);
    const SharedBytes a = bytes(v), b = bytes(v);
    assert(sameEncodedTiles(a, b));
    v.back() = 40;
    assert(!sameEncodedTiles(a, bytes(v)));
    v.back() = 42; v.pop_back();
    assert(!sameEncodedTiles(a, bytes(v)));
    assert(!sameEncodedTiles({}, {}));
    // Tiles without their blank parts count with what they hold.
    {
        TileTextures t, u;
        t.take({5, 0}, {{8, 2, 16, 10}, {}}, 320);
        assert(t.attributedBytes(4096) == 320 && t[1] == 0);
        assert(t.box(0, 64, 32).x == 8 && t.box(1, 64, 32).w == 0);
        u = t;
        assert(u.attributedBytes(4096) == 160);
        t.take({6});
        assert(t.box(0, 64, 32).w == 64 && t.attributedBytes(4096) == 4096);
    }
    for (int first=0; first<3; ++first) {
        TileTextures t[3];
        assert(t[0].empty() && t[0].attributedBytes(99)==0);
        t[0].take({1,2,3,4,5});
        assert(!t[0].shared() && t[0].size()==5);
        t[1]=t[0]; t[2]=t[1];
        assert(t[0].shared() && t[2].data()==t[0].data());
        assert(t[0].attributedBytes(120)==40);
        t[first].reset();
        auto &next=t[(first+1)%3], &last=t[(first+2)%3];
        assert(next.shared() && next.attributedBytes(120)==60);
        next.reset();
        assert(!last.shared() && last.attributedBytes(120)==120 && last[3]==4);
        t[first].take({7,8});
        assert(last[1]==2 && t[first][1]==8);
        last.reset();
        assert(last.empty() && !t[first].shared());
    }
}
