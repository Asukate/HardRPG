#!/usr/bin/env python3
"""Keep a reserve for per-draw vertex copies when every GPU pool is full.

vitaGL copies the vertices of each draw into a temporary block of the frame.
When the frame's block (circular pool size / display buffers) is used up it
asks the shared pools instead, and when those are full too it returned NULL
and the draw copied its vertices to address 0: the app crashed on the render
thread. Now the block comes from a small reserve taken at startup. The reserve
wraps around, so the worst case is a few wrong triangles in one frame.

vgl_temp_pool_over / _reserve / _peak count these cases for the runtime's log.
"""
from pathlib import Path
import sys

MARK = 'vgl_temp_reserve'

REPLACEMENTS = [
    ("""uint8_t *vgl_reserve_data_pool(uint32_t size) {
#ifndef CIRCULAR_POOL_SPEEDHACK
	uint8_t *res = circular_data_pool_ptr[vgl_circular_idx];
	circular_data_pool_ptr[vgl_circular_idx] += size;
""",
     """// Last resort for per-draw data when the frame's pool and all GPU pools are full.
#define VGL_TEMP_RESERVE_SIZE (512 * 1024)
static uint8_t *vgl_temp_reserve = NULL;
static uint32_t vgl_temp_reserve_pos = 0;
uint32_t vgl_temp_pool_over = 0; // draws that did not fit the frame's pool
uint32_t vgl_temp_pool_reserve = 0; // draws served from the reserve
uint32_t vgl_temp_pool_peak = 0; // most bytes one frame asked for
static uint8_t *vgl_temp_from_reserve(uint32_t size) {
	size = (size + 15) & ~15;
	if (!vgl_temp_reserve || size > VGL_TEMP_RESERVE_SIZE)
		return NULL;
	if (vgl_temp_reserve_pos + size > VGL_TEMP_RESERVE_SIZE)
		vgl_temp_reserve_pos = 0;
	uint8_t *res = vgl_temp_reserve + vgl_temp_reserve_pos;
	vgl_temp_reserve_pos += size;
	vgl_temp_pool_reserve++;
	return res;
}
uint8_t *vgl_reserve_data_pool(uint32_t size) {
#ifndef CIRCULAR_POOL_SPEEDHACK
	uint8_t *res = circular_data_pool_ptr[vgl_circular_idx];
	circular_data_pool_ptr[vgl_circular_idx] += size;
	const uint32_t frame_used = circular_data_pool_ptr[vgl_circular_idx] - circular_data_pool[vgl_circular_idx];
	if (frame_used > vgl_temp_pool_peak)
		vgl_temp_pool_peak = frame_used;
"""),
    ("""#endif
		mark_as_dirty(res);
	}
#else
	uint8_t *res = circular_data_pool_ptr;
""",
     """#endif
		vgl_temp_pool_over++;
		if (res)
			mark_as_dirty(res);
		else
			res = vgl_temp_from_reserve(size);
	}
#else
	uint8_t *res = circular_data_pool_ptr;
"""),
    ("""#ifndef DISABLE_CIRCULAR_POOL
#ifndef CIRCULAR_POOL_SPEEDHACK
	for (int i = 0; i < gxm_display_buffer_count; i++) {
""",
     """#ifndef DISABLE_CIRCULAR_POOL
	vgl_temp_reserve = gpu_alloc_mapped_for_cpu(VGL_TEMP_RESERVE_SIZE);
#ifndef CIRCULAR_POOL_SPEEDHACK
	for (int i = 0; i < gxm_display_buffer_count; i++) {
"""),
]


def main() -> None:
    path = Path(sys.argv[1]) / 'vgl.c'
    source = path.read_text()
    if MARK in source:
        print(f'{path.name}: temporary pool reserve already applied')
        return
    for old, new in REPLACEMENTS:
        if source.count(old) != 1:
            raise SystemExit(f'{path}: expected one anchor: {old.strip()[:70]}')
        source = source.replace(old, new, 1)
    path.write_text(source)


if __name__ == '__main__':
    main()
