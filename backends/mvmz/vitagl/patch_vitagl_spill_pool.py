#!/usr/bin/env python3
"""Put textures that no longer fit vitaGL's pools in kernel memory.

When VRAM and the RAM/PHYCONT/CDLG pools are full, vitaGL allocates textures
from the newlib heap. The MV/MZ runtime keeps that heap small and leaves the
rest of the memory to the kernel, so a game with many images ran out of heap
with over 100 MB still free (Once Ever After: 80 of 88 MB used, then an
abort in V8, which needs the same heap).

External memalign requests now come from 4 MB kernel memblocks, mapped for
the GPU and split with an mspace each. A block is returned when it is empty,
except for SPILL_KEEP_EMPTY of recently used ones. The newlib heap is still used when the kernel has
no more than SPILL_KEEP_FREE left, up to SPILL_NEWLIB_MAX; past that the
allocation fails and the runtime evicts textures instead of the game dying.
"""
from pathlib import Path
import sys

MARK = 'vgl_spill_memalign'

ANCHOR = 'void vgl_mem_term(void) {\n'
CODE = r'''// Kernel memblocks for allocations that do not fit the pools.
#define SPILL_CHUNK (4 * 1024 * 1024)
#define SPILL_MAX_CHUNKS 64
#define SPILL_KEEP_EMPTY (16 * 1024 * 1024) // empty blocks kept for reuse
#define SPILL_KEEP_FREE (32 * 1024 * 1024) // left to the application (image files, decoding, V8)
typedef struct {
	uint8_t *base;
	size_t size;
	void *mspace;
	SceUID uid;
	uint32_t live;
	uint32_t last_use;
} spill_chunk;
static spill_chunk vgl_spill[SPILL_MAX_CHUNKS];
static int vgl_spill_count = 0; // slots in use so far (never shrinks)
#define SPILL_NEWLIB_MAX (24 * 1024 * 1024)
static int vgl_newlib_used = 0; // bytes this library holds in the newlib heap (approximate)
static SceUID vgl_spill_mutex = -1;

// Which block owns each megabyte of the address space (slot + 1, 0 = none).
// Blocks are megabyte-aligned, so every free and address lookup is one read
// and takes no lock: a caller holding a live pointer keeps its block alive.
static uint8_t vgl_spill_of[4096];
static uint32_t vgl_spill_allocs = 0, vgl_spill_maps = 0; // totals, for the log
static uint32_t vgl_spill_last_map = 0; // bytes asked for by the last new block

static inline int vgl_spill_find(void *addr) {
	return (int)__atomic_load_n(&vgl_spill_of[(uintptr_t)addr >> 20], __ATOMIC_ACQUIRE) - 1;
}

static inline int vgl_spill_owns(void *addr) {
	return vgl_spill_find(addr) >= 0;
}

static void vgl_spill_mark(void *base, size_t size, uint8_t owner) {
	for (uintptr_t mb = (uintptr_t)base >> 20, end = ((uintptr_t)base + size) >> 20; mb < end; mb++)
		__atomic_store_n(&vgl_spill_of[mb], owner, __ATOMIC_RELEASE);
}

// Returns empty blocks, longest unused first, until at most keep bytes of
// them are left. Call with the mutex held.
static size_t vgl_spill_release_empty(size_t keep) {
	size_t released = 0;
	for (;;) {
		size_t empty = 0;
		int oldest = -1;
		for (int i = 0; i < vgl_spill_count; i++) {
			if (vgl_spill[i].base && !vgl_spill[i].live) {
				empty += vgl_spill[i].size;
				if (oldest < 0 || (int32_t)(vgl_spill[i].last_use - vgl_spill[oldest].last_use) < 0)
					oldest = i;
			}
		}
		if (oldest < 0 || empty <= keep)
			return released;
		vgl_spill_mark(vgl_spill[oldest].base, vgl_spill[oldest].size, 0);
		sceClibMspaceDestroy(vgl_spill[oldest].mspace);
		sceGxmUnmapMemory(vgl_spill[oldest].base);
		sceKernelFreeMemBlock(vgl_spill[oldest].uid);
		vgl_spill[oldest].base = NULL;
		released += vgl_spill[oldest].size;
	}
}

// Allocates from block i if it can.
static void *vgl_spill_take(int i, size_t alignment, size_t size) {
	void *res = sceClibMspaceMemalign(vgl_spill[i].mspace, alignment, size);
	if (res) {
		vgl_spill[i].live++;
		vgl_spill[i].last_use = vgl_spill_allocs;
	}
	return res;
}

static void *vgl_spill_memalign(size_t alignment, size_t size) {
	if (vgl_spill_mutex < 0 || size > 64 * 1024 * 1024)
		return NULL;
	void *res = NULL;
	sceKernelLockMutex(vgl_spill_mutex, 1, NULL);
	for (int i = 0; i < vgl_spill_count && !res; i++) {
		if (vgl_spill[i].base && vgl_spill[i].live && vgl_spill[i].size == SPILL_CHUNK)
			res = vgl_spill_take(i, alignment, size);
	}
	if (!res) {
		// Then the smallest empty block with room. A game that rebuilds a big
		// picture every frame gets the same block back instead of a new map
		// and unmap each time. Small ones never take a big picture's block.
		const size_t need = size + alignment + 64 * 1024;
		int best = -1;
		for (int i = 0; i < vgl_spill_count; i++) {
			if (vgl_spill[i].base && !vgl_spill[i].live && vgl_spill[i].size >= need
				&& (vgl_spill[i].size == SPILL_CHUNK || vgl_spill[i].size <= need * 2)
				&& (best < 0 || vgl_spill[i].size < vgl_spill[best].size))
				best = i;
		}
		if (best >= 0)
			res = vgl_spill_take(best, alignment, size);
	}
	if (!res) {
		int slot = 0;
		while (slot < vgl_spill_count && vgl_spill[slot].base)
			slot++;
		// Room for the mspace header and the alignment padding.
		size_t chunk = VGL_ALIGN(size + alignment + 64 * 1024, 1024 * 1024);
		if (chunk < SPILL_CHUNK)
			chunk = SPILL_CHUNK;
		SceKernelFreeMemorySizeInfo info;
		info.size = sizeof(SceKernelFreeMemorySizeInfo);
		if (sceKernelGetFreeMemorySize(&info) >= 0 && (size_t)info.size_user < chunk + SPILL_KEEP_FREE)
			vgl_spill_release_empty(0);
		if (slot < SPILL_MAX_CHUNKS && sceKernelGetFreeMemorySize(&info) >= 0 && (size_t)info.size_user >= chunk + SPILL_KEEP_FREE) {
			SceKernelAllocMemBlockOpt opt;
			memset(&opt, 0, sizeof(opt));
			opt.size = sizeof(opt);
			opt.attr = 4; // HAS_ALIGNMENT
			opt.alignment = 1024 * 1024;
			SceUID uid = sceKernelAllocMemBlock("vgl_spill", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW, chunk, &opt);
			void *base = NULL;
			if (uid >= 0) {
				if (sceKernelGetMemBlockBase(uid, &base) >= 0 && base && !((uintptr_t)base & 0xFFFFF) && sceGxmMapMemory(base, chunk, SCE_GXM_MEMORY_ATTRIB_RW) >= 0) {
					void *ms = sceClibMspaceCreate(base, chunk);
					res = ms ? sceClibMspaceMemalign(ms, alignment, size) : NULL;
					if (res) {
						vgl_spill[slot].base = base;
						vgl_spill[slot].size = chunk;
						vgl_spill[slot].mspace = ms;
						vgl_spill[slot].uid = uid;
						vgl_spill[slot].live = 1;
						vgl_spill[slot].last_use = vgl_spill_allocs;
						vgl_spill_maps++;
						vgl_spill_last_map = size;
						vgl_spill_mark(base, chunk, slot + 1);
						if (slot == vgl_spill_count)
							__atomic_store_n(&vgl_spill_count, slot + 1, __ATOMIC_RELEASE);
					} else {
						if (ms)
							sceClibMspaceDestroy(ms);
						sceGxmUnmapMemory(base);
						sceKernelFreeMemBlock(uid);
					}
				} else
					sceKernelFreeMemBlock(uid);
			}
		}
	}
	if (res)
		vgl_spill_allocs++;
	sceKernelUnlockMutex(vgl_spill_mutex, 1);
	return res;
}

// Frees ptr if it came from a spill block.
static int vgl_spill_free(void *ptr) {
	const int i = vgl_spill_find(ptr);
	if (i < 0)
		return 0;
	sceKernelLockMutex(vgl_spill_mutex, 1, NULL);
	{
		sceClibMspaceFree(vgl_spill[i].mspace, ptr);
		if (--vgl_spill[i].live == 0)
			vgl_spill_release_empty(SPILL_KEEP_EMPTY);
	}
	sceKernelUnlockMutex(vgl_spill_mutex, 1);
	return 1;
}

size_t vglSpillTrim(void) {
	if (vgl_spill_mutex < 0)
		return 0;
	sceKernelLockMutex(vgl_spill_mutex, 1, NULL);
	const size_t released = vgl_spill_release_empty(0);
	sceKernelUnlockMutex(vgl_spill_mutex, 1);
	return released;
}

void vglSpillCounts(unsigned *allocs, unsigned *maps, unsigned *last_map) {
	*last_map = vgl_spill_last_map;
	*allocs = vgl_spill_allocs;
	*maps = vgl_spill_maps;
}

size_t vglSpillBytes(void) {
	size_t total = 0;
	if (vgl_spill_mutex < 0)
		return 0;
	sceKernelLockMutex(vgl_spill_mutex, 1, NULL);
	for (int i = 0; i < vgl_spill_count; i++) {
		if (vgl_spill[i].base)
			total += vgl_spill[i].size;
	}
	sceKernelUnlockMutex(vgl_spill_mutex, 1);
	return total;
}

'''

EDITS = [
    (ANCHOR, CODE + ANCHOR),
    # Address lookup: VGL_MEM_EXTERNAL for spill blocks too.
    ('''		return VGL_MEM_EXTERNAL;
#endif
#ifdef PHYCONT_ON_DEMAND
	return VGL_MEM_SLOW;
#else
''', '''		return VGL_MEM_EXTERNAL;
	else if (vgl_spill_owns(addr))
		return VGL_MEM_EXTERNAL;
#endif
#ifdef PHYCONT_ON_DEMAND
	return VGL_MEM_SLOW;
#else
'''),
    ('''	if (type == VGL_MEM_EXTERNAL)
		return malloc_usable_size(ptr);
''', '''	if (type == VGL_MEM_EXTERNAL)
		return vgl_spill_owns(ptr) ? sceClibMspaceMallocUsableSize(ptr) : malloc_usable_size(ptr);
'''),
    ('''void vgl_free(void *ptr) {
''', '''void vgl_free(void *ptr) {
	if (vgl_spill_free(ptr))
		return;
	if (ptr && vgl_mem_get_type_by_addr(ptr) == VGL_MEM_EXTERNAL) {
		// malloc()ed blocks were never counted: do not go below zero.
		if (__atomic_sub_fetch(&vgl_newlib_used, (int)malloc_usable_size(ptr), __ATOMIC_RELAXED) < 0)
			__atomic_store_n(&vgl_newlib_used, 0, __ATOMIC_RELAXED);
	}
'''),
    ('''void *vgl_memalign(size_t alignment, size_t size, vglMemType type) {
''', '''void *vgl_memalign(size_t alignment, size_t size, vglMemType type) {
	if (type == VGL_MEM_EXTERNAL) {
		void *spilled = vgl_spill_memalign(alignment, size);
		if (spilled)
			return spilled;
		if (__atomic_load_n(&vgl_newlib_used, __ATOMIC_RELAXED) + (int)size > SPILL_NEWLIB_MAX)
			return NULL;
		void *res = memalign(alignment, size);
		if (res)
			__atomic_add_fetch(&vgl_newlib_used, (int)malloc_usable_size(res), __ATOMIC_RELAXED);
		return res;
	}
'''),
    ('''void *vgl_realloc(void *ptr, size_t size) {
''', '''void *vgl_realloc(void *ptr, size_t size) {
	if (ptr && vgl_spill_owns(ptr)) {
		const size_t old_size = sceClibMspaceMallocUsableSize(ptr);
		if (old_size >= size)
			return ptr;
		void *moved = vgl_memalign(MEM_ALIGNMENT, size, VGL_MEM_EXTERNAL);
		if (moved) {
			vgl_fast_memcpy(moved, ptr, old_size);
			vgl_free(ptr);
		}
		return moved;
	}
'''),
    ('''	mempool_initialized = 1;
}
''', '''	if (vgl_spill_mutex < 0)
		vgl_spill_mutex = sceKernelCreateMutex("vgl_spill", 0, 0, NULL);

	mempool_initialized = 1;
}
'''),
]


def main():
    source = Path(sys.argv[1])
    path = source / 'utils/mem_utils.c'
    text = path.read_text()
    if MARK in text:
        print('vitaGL spill pool: already applied')
        return
    for old, new in EDITS:
        if text.count(old) != 1:
            raise SystemExit(f'vitaGL spill pool: anchor found {text.count(old)} times:\n{old}')
        text = text.replace(old, new)
    path.write_text(text)
    header = source / 'vitaGL.h'
    h = header.read_text()
    old = 'size_t vglMemFree(vglMemType type);\n'
    if h.count(old) != 1:
        raise SystemExit('vitaGL spill pool: vglMemFree declaration not found')
    header.write_text(h.replace(old, old + 'size_t vglSpillBytes(void); // kernel memory taken by allocations the pools had no room for\nvoid vglSpillCounts(unsigned *allocs, unsigned *maps, unsigned *last_map); // totals since start\nsize_t vglSpillTrim(void); // returns the empty blocks\n'))
    print('vitaGL spill pool: patched')


main()
