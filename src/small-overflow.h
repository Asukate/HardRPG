#pragma once
/* Small allocations (under 16 KB) once the C heap is full.
 * The C heap is one fixed 112 MB area. Big allocations and Ruby heap pages can
 * already go to kernel blocks when it runs out; small ones could not, so a game
 * whose scripts and database are millions of short strings and arrays closed with
 * tens of MB of kernel memory still free (Monster Girl Quest Paradox, issue 134).
 *
 * 1 MB kernel chunks are cut into 16 KB runs, aligned to 16 KB, each holding slots
 * of one size. A run whose slots are all free can serve another size. Chunks stay
 * with the pool. The caller holds the lock and supplies the chunks. */
#include <cstddef>
#include <cstdint>

class SmallOverflow
{
public:
    static const size_t Run = 16384, Chunk = 1024 * 1024, Header = 32;
    static const size_t Largest = Run - Header;

    /* Returns NULL when no run has room; add() a chunk and try again. */
    void *alloc(size_t n)
    {
        if (!n || n > Largest) return NULL;
        const int c = classOf(n);
        RunHead *r = partial[c];
        if (!r) {
            if (!(r = empty)) return NULL;
            empty = r->next;
            r->magicClass = c;
            r->used = 0;
            r->fresh = 0;
            r->free = NULL;
            r->prev = r->next = NULL;
            partial[c] = r;
        }
        void *p = r->free;
        if (p) r->free = *(void **)p;
        else p = (char *)r + Header + (size_t)r->fresh++ * sizeOf(c);
        if (++r->used == capacity(c)) unlink(r, c);
        return p;
    }

    /* memory: Chunk bytes, any alignment. */
    bool add(void *memory)
    {
        if (chunks == MaxChunks) return false;
        const uintptr_t lo = (uintptr_t)memory, hi = lo + Chunk;
        chunkLo[chunks++] = lo;
        if (lo < low) low = lo;
        if (hi > high) high = hi;
        for (uintptr_t p = (lo + Run - 1) & ~(uintptr_t)(Run - 1); p + Run <= hi; p += Run) {
            RunHead *r = (RunHead *)p;
            r->next = empty;
            empty = r;
        }
        return true;
    }

    bool owns(const void *ptr) const
    {
        const uintptr_t p = (uintptr_t)ptr;
        if (p < low || p >= high) return false;
        for (int i = 0; i < chunks; ++i)
            if (p - chunkLo[i] < Chunk) return true;
        return false;
    }

    /* Usable bytes of an allocation this pool owns. */
    static size_t size(const void *ptr) { return sizeOf(head(ptr)->magicClass); }

    void release(void *ptr)
    {
        RunHead *r = head(ptr);
        const int c = r->magicClass;
        *(void **)ptr = r->free;
        r->free = ptr;
        if (r->used-- == capacity(c)) { /* was full, so in no list */
            r->prev = NULL;
            r->next = partial[c];
            if (r->next) r->next->prev = r;
            partial[c] = r;
        }
        if (!r->used) {
            unlink(r, c);
            r->next = empty;
            empty = r;
        }
    }

    int chunkCount() const { return chunks; }
    static const int MaxChunks = 96;

private:
    struct RunHead { RunHead *prev, *next; void *free; uint16_t used, fresh; int32_t magicClass; };
    static_assert(sizeof(RunHead) <= Header || sizeof(void *) > 4, "run header");

    /* 16-byte steps to 256, then four sizes per doubling, then 8 KB halves and whole runs. */
    static const int Classes = 16 + 20 + 1;
    static size_t sizeOf(int c)
    {
        if (c < 16) return (size_t)(c + 1) * 16;
        if (c == Classes - 1) return Largest;
        const int step = c - 16;
        const size_t base = (size_t)256 << (step / 4);
        const size_t n = base + base / 4 * (step % 4 + 1);
        return n > Largest / 2 ? (Largest / 2) & ~(size_t)15 : n;
    }
    static int classOf(size_t n)
    {
        if (n <= 256) return (int)((n + 15) / 16) - 1;
        for (int c = 16; c < Classes - 1; ++c)
            if (n <= sizeOf(c)) return c;
        return Classes - 1;
    }
    static unsigned capacity(int c) { return (unsigned)(Largest / sizeOf(c)); }
    static RunHead *head(const void *p) { return (RunHead *)((uintptr_t)p & ~(uintptr_t)(Run - 1)); }
    void unlink(RunHead *r, int c)
    {
        if (r->prev) r->prev->next = r->next;
        else partial[c] = r->next;
        if (r->next) r->next->prev = r->prev;
        r->prev = r->next = NULL;
    }

    RunHead *partial[Classes] = {}, *empty = NULL;
    uintptr_t chunkLo[MaxChunks] = {}, low = UINTPTR_MAX, high = 0;
    int chunks = 0;
};
