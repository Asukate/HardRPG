/* HardRPG - the wall shadows RPG Maker VX draws by itself
 * Copyright (C) 2026 Asukate
 *
 * This file is part of HardRPG, free software under the GNU
 * General Public License v3. See LICENSES/GPL-3.0.txt at the repository root.
 *
 * VX Ace maps store their shadows in a fourth table layer. VX (RGSS2) maps
 * have three layers, and the player itself darkens the left half of a floor
 * tile that stands right of a wall. The rule was measured on Windows with
 * random maps on plain tilesets (5304 tiles, no exceptions). */
#pragma once

namespace vxshadow {

/* A3 (buildings) and A4 (walls) */
inline bool isWall(int tile) { return tile >= 0x1100 && tile < 0x2000; }

/* A2, except the table column of each row, and A5 below its first two rows */
inline bool isFloor(int tile)
{
	if (tile >= 0x0B00 && tile < 0x1100)
		return (tile - 0x0B00) % (8 * 0x30) < 7 * 0x30;
	return tile >= 0x0610 && tile < 0x0680;
}

/* tileAt(x, y): bottom layer tile, for coordinates inside the map.
 * flagsOf(tile): its passage flags; 0x10 is "drawn above characters".
 * The first column and row never get a shadow, not even on looping maps. */
template <typename TileAt, typename FlagsOf>
inline bool falls(int x, int y, TileAt tileAt, FlagsOf flagsOf)
{
	if (x < 1 || y < 1)
		return false;
	const int tile = tileAt(x, y);
	return isFloor(tile) && isWall(tileAt(x - 1, y)) && isWall(tileAt(x - 1, y - 1)) &&
	       !(flagsOf(tile) & 0x10);
}

}
