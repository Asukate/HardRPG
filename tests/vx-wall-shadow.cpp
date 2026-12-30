// Wall shadows of RPG Maker VX maps (src/util/vx-wall-shadow.h), against what Windows drew.
#include "util/vx-wall-shadow.h"
#include <cstdio>
#include <initializer_list>

static int failures = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); ++failures; } } while (0)

static bool shaded(int upLeft, int left, int tile, int flags = 0, int x = 1, int y = 1)
{
	return vxshadow::falls(x, y,
		[&](int tx, int ty) { return tx == x ? tile : ty == y ? left : upLeft; },
		[&](int) { return flags; });
}

int main()
{
	const int none = 0, a1 = 2048, a2 = 2816, table = 2816 + 7 * 48, a5 = 1536 + 16, a3 = 4352, top = 5888, side = 6272;
	for (int up : {a3, top, side})
		for (int left : {a3, top, side}) {
			CHECK(shaded(up, left, a2));
			CHECK(shaded(up, left, a2 + 30 * 48 + 47));
			CHECK(shaded(up, left, a5));
			CHECK(shaded(up, left, a2, 0x0F));
			CHECK(!shaded(up, left, a2, 0x10));    // drawn above characters
			CHECK(!shaded(up, left, table));
			CHECK(!shaded(up, left, a5 - 1));      // the first two A5 rows
			for (int other : {none, a1, a3, top, side})
				CHECK(!shaded(up, left, other));
			CHECK(!shaded(up, left, a2, 0, 0, 1)); // map edges
			CHECK(!shaded(up, left, a2, 0, 1, 0));
		}
	CHECK(!shaded(a2, side, a2));                      // the wall must reach one tile further up
	CHECK(!shaded(side, a2, a2));
	std::printf(failures ? "%d failures\n" : "vx-wall-shadow: ok\n", failures);
	return failures != 0;
}
