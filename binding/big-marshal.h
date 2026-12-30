#pragma once
/* Reads a very large RPG Maker data file (issue 134).
 *
 * Monster Girl Quest Paradox loads its whole database from one 69 MB file:
 * 2.8 million objects, about 150 MB in memory on top of the file itself and
 * Marshal's table of every object. This reader gives the same objects with
 * much less memory:
 * - the file is read in 64 KB pieces, never held whole;
 * - repeated text shares one buffer as it is read (see LoadTextShare);
 * - the command list of a common event stays packed until something asks for
 *   it. A game has thousands of common events and runs a few of them, and
 *   their commands are most of the objects: 1.76 of the 2.8 million here.
 *
 * It knows the types that RPG Maker data uses. For anything else, and for a
 * link that goes into or out of a packed list, read() returns Qundef and the
 * caller loads the file with Marshal as usual. Errors are raised as Ruby
 * exceptions; callers treat them the same way.
 *
 * Needs only Ruby and zlib, so tests/big-marshal.rb can compare it with
 * Marshal.load on a PC. */
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>
#include <ruby.h>
#include <ruby/encoding.h>
#include <ruby/util.h>
#include <zlib.h>

namespace BigMarshal {
typedef size_t (*ReadFunc)(void *arg, void *to, size_t length);
typedef void (*TextFunc)(void *arg, VALUE string);
typedef void *(*PageAlloc)(size_t bytes, intptr_t *handle);
typedef void (*PageFree)(void *page, intptr_t handle);

static const char PackedName[] = "__hrpg_packed_list";
static const char PackedOriginName[] = "__hrpg_packed_origin";
static const long DefaultMaxUnpacked = 16;
static const long DefaultMaxUnpackedAnims = 12;
static bool repackEnabled = true;
static long maxUnpackedEvents = DefaultMaxUnpacked;
static long maxUnpackedAnims = DefaultMaxUnpackedAnims;
static VALUE unpackedLru = Qnil; /* Ruby Array of unpacked packed-origin CommonEvents (LRU at front, MRU at back) */
static VALUE unpackedAnimLru = Qnil; /* Ruby Array of [animation, packed frames, print of the frames] (LRU at front) */
static unsigned long repackedCount = 0;
static unsigned long evictedAnimCount = 0;
/* An event whose list is needed again after it was packed, with frames drawn in between, runs all
 * the time (a parallel event): it keeps its list, or more such events than the cap would be packed
 * and unpacked on every frame. Scans over all events while a game loads draw no frames. Up to
 * MaxPinnedBytes of marshalled lists stay that way. */
static const size_t MaxPinnedBytes = 6 * 1024 * 1024;
static size_t pinnedBytes = 0;
static long (*frameNumber)() = nullptr;
static bool runsAllTheTime(VALUE origin, VALUE packed) {
    if (!FIXNUM_P(origin) || !frameNumber || RSTRING_LEN(packed) < 4)
        return false;
    const long passed = frameNumber() - FIX2LONG(origin);
    if (passed >= 0 && passed < 3)
        return false; /* the same scan; a frame counter that the game set back counts as passed */
    uint32_t raw;
    memcpy(&raw, RSTRING_PTR(packed), 4);
    if (pinnedBytes + raw > MaxPinnedBytes)
        return false;
    pinnedBytes += raw;
    return true;
}

static z_stream gUnpackInflate = {};
static bool gUnpackInflateReady = false;
static z_stream gRepackDeflate = {};
static bool gRepackDeflateReady = false;
static std::vector<unsigned char> gRepackBuf;

static void clearLru() {
    pinnedBytes = 0;
    if (!NIL_P(unpackedLru))
        rb_ary_clear(unpackedLru);
    if (!NIL_P(unpackedAnimLru))
        rb_ary_clear(unpackedAnimLru);
    if (gUnpackInflateReady) {
        inflateEnd(&gUnpackInflate);
        gUnpackInflateReady = false;
    }
    if (gRepackDeflateReady) {
        deflateEnd(&gRepackDeflate);
        gRepackDeflateReady = false;
    }
    std::vector<unsigned char>().swap(gRepackBuf);
}

struct Stats {
    unsigned objects = 0, packedLists = 0, packedObjects = 0;
    size_t packedRaw = 0, packedBytes = 0;
};

class Reader {
public:
    ReadFunc readFunc = nullptr;
    void *readArg = nullptr;
    TextFunc textFunc = nullptr;
    void *textArg = nullptr;
    PageAlloc pageAlloc = nullptr;
    PageFree pageFree = nullptr;
    bool packLists = false;
    bool packAnims = false;
    Stats stats;

    ~Reader() { release(); }

    /* May raise. The Reader must outlive the call (create it outside the
     * rb_protect), as a raise skips destructors in the frames it leaves. */
    VALUE read() {
        VALUE holder = rb_data_object_wrap(0, this, mark, 0);
        buffer.resize(BufferSize);
        VALUE result = Qundef;
        if (byte() == 4 && byte() == 8 && !failed)
            result = object(0);
        DATA_PTR(holder) = nullptr;
        RB_GC_GUARD(holder);
        return failed ? Qundef : result;
    }
    void release() {
        if (defReady) {
            deflateEnd(&defStream);
            defReady = false;
        }
        for (Page &p : pages)
            pageFree ? pageFree(p.at, p.handle) : free(p.at);
        pages.clear();
        floatRaw.clear();
        count = 0;
    }

private:
    static const size_t BufferSize = 65536;
    static const size_t PageEntries = 262144; /* 1 MB on the Vita */
    static const int MaxDepth = 100;
    static const long PackFrom = 8; /* commands; shorter lists are not worth it */
    struct Page { VALUE *at; intptr_t handle; };
    struct Name { ID id; VALUE klass; long local; std::string text; };

    std::vector<unsigned char> buffer;
    size_t cursor = 0, available = 0;
    bool failed = false;
    std::vector<Page> pages; /* every object so far, by link number; 0 inside a packed list */
    size_t count = 0;
    std::vector<Name> names;
    /* The list being packed. */
    std::string out;
    std::vector<unsigned char> squeezed;
    z_stream defStream = {};
    bool defReady = false;
    size_t base = 0;
    std::vector<size_t> added; /* objects written into the list that the file only links to */
    std::vector<long> localNames;
    std::unordered_map<size_t, std::string> floatRaw; /* cached Marshal float bytes by link index */

    static void mark(void *p) {
        Reader *r = static_cast<Reader *>(p);
        if (!r)
            return;
        for (size_t i = 0; i < r->count; ++i)
            if (VALUE v = r->pages[i / PageEntries].at[i % PageEntries])
                rb_gc_mark(v);
        for (Name &n : r->names)
            if (n.klass)
                rb_gc_mark(n.klass);
    }
    VALUE fail() {
        failed = true;
        return Qnil;
    }

    /* Input. After a short read everything reads as zero and `failed` is set. */
    bool fill() {
        cursor = 0;
        available = failed ? 0 : readFunc(readArg, buffer.data(), BufferSize);
        if (!available)
            failed = true;
        return available != 0;
    }
    int byte() {
        if (cursor == available && !fill())
            return 0;
        return buffer[cursor++];
    }
    void bytes(char *to, size_t length) {
        while (length) {
            if (cursor == available && !fill())
                return;
            const size_t n = std::min(length, available - cursor);
            memcpy(to, buffer.data() + cursor, n);
            cursor += n;
            to += n;
            length -= n;
        }
    }
    long integer() {
        const int c = (signed char)byte();
        if (c == 0)
            return 0;
        if (c > 4)
            return c - 5;
        if (c < -4)
            return c + 5;
        const int n = c > 0 ? c : -c;
        uint32_t x = c > 0 ? 0 : 0xffffffffu;
        for (int i = 0; i < n; ++i) {
            x &= ~(uint32_t(0xff) << (8 * i));
            x |= uint32_t(byte()) << (8 * i);
        }
        return long(int32_t(x));
    }
    long length() {
        const long n = integer();
        if (n < 0)
            failed = true;
        return failed ? 0 : n;
    }

    size_t enter(VALUE v) {
        if (count == pages.size() * PageEntries) {
            Page p = {nullptr, 0};
            const size_t size = PageEntries * sizeof(VALUE);
            p.at = static_cast<VALUE *>(pageAlloc ? pageAlloc(size, &p.handle) : malloc(size));
            if (!p.at) {
                failed = true;
                return 0;
            }
            pages.push_back(p);
        }
        pages[count / PageEntries].at[count % PageEntries] = v;
        ++stats.objects;
        return count++;
    }

    /* Symbols. The number of the name, or -1. */
    long name() { return name(byte()); }
    long name(int type) {
        if (type == ';') {
            const long n = integer();
            if (n >= 0 && size_t(n) < names.size())
                return n;
            failed = true;
            return -1;
        }
        const bool encoded = type == 'I';
        if (encoded)
            type = byte();
        const long n = type == ':' ? length() : 0;
        if (type != ':' || n > 4096) {
            failed = true;
            return -1;
        }
        const size_t index = names.size();
        names.push_back(Name{0, 0, -1, std::string(size_t(n), '\0')});
        bytes(&names[index].text[0], size_t(n));
        if (encoded) {
            /* Only the usual E => true (UTF-8). */
            for (long k = length(); k > 0 && !failed; --k) {
                const long key = name();
                if (failed || names[key].text != "E" || byte() != 'T')
                    failed = true;
            }
        } else {
            for (char c : names[index].text)
                if (c & 0x80)
                    failed = true;
        }
        if (failed)
            return -1;
        names[index].id = rb_intern3(names[index].text.data(), n, rb_utf8_encoding());
        return long(index);
    }
    VALUE classOf(long n) {
        if (failed)
            return Qnil;
        if (!names[n].klass) {
            VALUE k = rb_path_to_class(rb_utf8_str_new(names[n].text.data(), names[n].text.size()));
            names[n].klass = k;
        }
        return names[n].klass;
    }

    /* The variables that follow a string: its encoding. */
    void stringVariables(VALUE s, int depth) {
        for (long k = length(); k > 0 && !failed; --k) {
            const long key = name();
            if (failed)
                return;
            if (names[key].text == "E") {
                const int t = byte();
                if (t != 'T' && t != 'F')
                    failed = true;
                else
                    rb_enc_associate_index(s, t == 'T' ? rb_utf8_encindex() : rb_usascii_encindex());
            } else if (names[key].text == "encoding") {
                VALUE v = object(depth + 1);
                const int index = !failed && RB_TYPE_P(v, T_STRING) ? rb_enc_find_index(StringValueCStr(v)) : -1;
                if (index < 0)
                    failed = true;
                else
                    rb_enc_associate_index(s, index);
            } else {
                failed = true;
            }
        }
    }
    VALUE rawString() {
        const long n = length();
        if (failed || n > 256 * 1024 * 1024)
            return fail();
        VALUE s = rb_str_new(nullptr, n);
        bytes(RSTRING_PTR(s), size_t(n));
        return s;
    }
    VALUE string(bool variables, int depth) {
        VALUE s = rawString();
        if (failed)
            return Qnil;
        enter(s);
        if (variables)
            stringVariables(s, depth);
        /* As the engine's Marshal.load does. */
        if (rb_enc_get_index(s) == rb_ascii8bit_encindex())
            rb_enc_associate_index(s, rb_utf8_encindex());
        if (!failed && textFunc)
            textFunc(textArg, s);
        return s;
    }
    VALUE number() {
        const long n = length();
        char text[64];
        if (failed || n >= long(sizeof(text)))
            return fail();
        bytes(text, size_t(n));
        text[n] = 0;
        return number(text, n);
    }
    VALUE number(const char *text, long n) {
        double d;
        if (!strcmp(text, "nan"))
            d = nan("");
        else if (!strcmp(text, "inf"))
            d = HUGE_VAL;
        else if (!strcmp(text, "-inf"))
            d = -HUGE_VAL;
        else {
            char *end = nullptr;
            d = ruby_strtod(text, &end);
            d = mantissa(d, end, n - (end - text));
        }
        VALUE v = DBL2NUM(d);
        enter(v);
        return v;
    }

    /* The low bits that Ruby 1.9 (RGSS3) writes after a rounded float: "0.05", a zero byte,
     * then the bytes. As load_mantissa in Ruby's marshal.c. */
    static double mantissa(double d, const char *buf, long len) {
        const int decimalBits = DBL_MANT_DIG - 16;
        if (!len || --len <= 0 || *buf++)
            return d;
        int e, dig = 0;
        const bool negative = d < 0;
        modf(ldexp(frexp(fabs(d), &e), decimalBits), &d);
        do {
            const int n = len < 4 ? int(len) : 4;
            uint32_t m = 0;
            for (int i = 0; i < n; ++i)
                m = (m << 8) | (unsigned char)*buf++;
            dig -= 8 * n;
            d += ldexp(double(m), dig);
        } while ((len -= 4) > 0);
        d = ldexp(d, e - decimalBits);
        return negative ? -d : d;
    }

    VALUE object(int depth) {
        if (failed || depth > MaxDepth)
            return fail();
        int type = byte();
        const bool variables = type == 'I';
        if (variables) {
            type = peek();
            if (type == ':') { /* a symbol that is not plain ASCII */
                const long n = name('I');
                return failed ? Qnil : ID2SYM(names[n].id);
            }
            byte();
            if (type != '"' && type != 'u' && type != 'C')
                return fail();
        }
        switch (type) {
        case '0': return Qnil;
        case 'T': return Qtrue;
        case 'F': return Qfalse;
        case 'i': return LONG2NUM(integer());
        case ':': case ';': {
            const long n = name(type);
            return failed ? Qnil : ID2SYM(names[n].id);
        }
        case '@': {
            const long n = integer();
            if (failed || n < 0 || size_t(n) >= count)
                return fail();
            VALUE v = pages[n / PageEntries].at[n % PageEntries];
            return v ? v : fail(); /* into a packed list */
        }
        case '"': return string(variables, depth);
        case 'f': return number();
        case 'l': {
            const int sign = byte();
            if (failed || (sign != '+' && sign != '-'))
                return fail();
            const long shorts = length();
            if (failed || shorts < 0 || shorts > 1024 * 1024)
                return fail();
            std::vector<uint8_t> raw(size_t(shorts) * 2);
            if (!raw.empty())
                bytes(reinterpret_cast<char *>(raw.data()), raw.size());
            if (failed)
                return Qnil;
            const int flags = INTEGER_PACK_LITTLE_ENDIAN | (sign == '-' ? INTEGER_PACK_NEGATIVE : 0);
            VALUE v = rb_integer_unpack(raw.data(), size_t(shorts), 2, 0, flags);
            enter(v);
            return v;
        }
        case '[': {
            const long n = length();
            if (failed || n > 64 * 1024 * 1024)
                return fail();
            VALUE a = rb_ary_new_capa(n);
            enter(a);
            for (long i = 0; i < n && !failed; ++i)
                rb_ary_push(a, object(depth + 1));
            return a;
        }
        case '{': case '}': {
            const long n = length();
            VALUE h = rb_hash_new();
            enter(h);
            for (long i = 0; i < n && !failed; ++i) {
                VALUE k = object(depth + 1);
                VALUE v = object(depth + 1);
                if (!failed)
                    rb_hash_aset(h, k, v);
                RB_GC_GUARD(k);
            }
            if (type == '}' && !failed)
                rb_hash_set_ifnone(h, object(depth + 1));
            return h;
        }
        case 'u': {
            VALUE klass = classOf(name());
            VALUE data = rawString();
            if (failed)
                return Qnil;
            if (variables)
                stringVariables(data, depth);
            if (failed)
                return Qnil;
            VALUE v = rb_funcall(klass, rb_intern("_load"), 1, data);
            enter(v);
            RB_GC_GUARD(data);
            return v;
        }
        case 'C': {
            const long k = name();
            VALUE klass = classOf(k);
            if (failed)
                return Qnil;
            const int sub = byte();
            VALUE v = Qnil;
            if (sub == '[') {
                const long n = length();
                if (failed || n > 64 * 1024 * 1024)
                    return fail();
                v = rb_obj_alloc(klass);
                if (!RB_TYPE_P(v, T_ARRAY))
                    return fail();
                enter(v);
                for (long i = 0; i < n && !failed; ++i)
                    rb_ary_push(v, object(depth + 1));
            } else if (sub == '{' || sub == '}') {
                const long n = length();
                if (failed)
                    return fail();
                v = rb_obj_alloc(klass);
                if (!RB_TYPE_P(v, T_HASH))
                    return fail();
                enter(v);
                for (long i = 0; i < n && !failed; ++i) {
                    VALUE hk = object(depth + 1);
                    VALUE hv = object(depth + 1);
                    if (!failed)
                        rb_hash_aset(v, hk, hv);
                    RB_GC_GUARD(hk);
                }
                if (sub == '}' && !failed)
                    rb_hash_set_ifnone(v, object(depth + 1));
            } else if (sub == '"') {
                const long n = length();
                if (failed || n > 256 * 1024 * 1024)
                    return fail();
                v = rb_obj_alloc(klass);
                if (!RB_TYPE_P(v, T_STRING))
                    return fail();
                rb_str_resize(v, n);
                bytes(RSTRING_PTR(v), size_t(n));
                if (failed)
                    return Qnil;
                enter(v);
            } else {
                return fail();
            }
            if (variables && !failed) {
                const bool anim = packAnims && sub == '[' && names[k].text == "PBAnimation";
                for (long n = length(); n > 0 && !failed; --n) {
                    const long key = name();
                    if (failed)
                        break;
                    const ID id = names[key].id;
                    if (sub == '"' && names[key].text == "E") {
                        const int t = byte();
                        if (t != 'T' && t != 'F')
                            failed = true;
                        else
                            rb_enc_associate_index(v, t == 'T' ? rb_utf8_encindex() : rb_usascii_encindex());
                    } else if (sub == '"' && names[key].text == "encoding") {
                        VALUE encv = object(depth + 1);
                        const int idx = !failed && RB_TYPE_P(encv, T_STRING) ? rb_enc_find_index(StringValueCStr(encv)) : -1;
                        if (idx < 0)
                            failed = true;
                        else
                            rb_enc_associate_index(v, idx);
                    } else if (anim && names[key].text == "@array" && peek() == '[') {
                        packFrames(v, id, depth);
                    } else {
                        rb_ivar_set(v, id, object(depth + 1));
                    }
                }
            }
            if (sub == '"' && !failed) {
                if (rb_enc_get_index(v) == rb_ascii8bit_encindex())
                    rb_enc_associate_index(v, rb_utf8_encindex());
                if (textFunc)
                    textFunc(textArg, v);
            }
            return v;
        }
        case 'o': {
            const long k = name();
            VALUE klass = classOf(k);
            if (failed)
                return Qnil;
            VALUE v = rb_obj_alloc(klass);
            if (!RB_TYPE_P(v, T_OBJECT))
                return fail();
            enter(v);
            const bool event = packLists && names[k].text == "RPG::CommonEvent";
            for (long n = length(); n > 0 && !failed; --n) {
                const long key = name();
                if (failed)
                    break;
                const ID id = names[key].id;
                if (event && names[key].text == "@list" && peek() == '[') {
                    list(v, id, depth);
                } else if (event && names[key].text == PackedName) {
                    VALUE val = object(depth + 1);
                    if (!NIL_P(val))
                        rb_ivar_set(v, id, val);
                } else {
                    rb_ivar_set(v, id, object(depth + 1));
                }
            }
            return v;
        }
        default:
            return fail();
        }
    }
    int peek() {
        const int c = byte();
        if (!failed)
            --cursor;
        return c;
    }

    /* A common event's list: copied into a Marshal document of its own, with
     * symbols and links numbered from its start, and compressed. */
    void list(VALUE event, ID id, int depth) {
        /* The length decides, and it is inside the buffer unless the buffer ends here. */
        const size_t mark = cursor;
        if (available - cursor >= 6) {
            byte();
            const long n = integer();
            cursor = mark;
            if (n < PackFrom) {
                rb_ivar_set(event, id, object(depth + 1));
                return;
            }
        }
        VALUE packed = pack(depth, false);
        if (failed)
            return;
        rb_ivar_set(event, id, Qnil);
        rb_ivar_set(event, rb_intern(PackedName), packed);
    }
    /* A battle animation's frames, packed the same way, with their number in the last four bytes.
     * The text stands in @array itself, frozen, until the animation is read (see animFrames). */
    void packFrames(VALUE anim, ID id, int depth) {
        VALUE packed = pack(depth, true);
        if (!failed)
            rb_ivar_set(anim, id, rb_obj_freeze(packed));
    }
    VALUE pack(int depth, bool withLength) {
        out.assign("\4\10", 2);
        base = count;
        added.clear();
        for (long n : localNames)
            names[n].local = -1;
        localNames.clear();
        copy(depth + 1);
        if (failed)
            return Qnil;
        uint32_t length = 0;
        if (withLength) {
            /* "\4\10[" and the number as Marshal writes it */
            const signed char c = out.size() > 3 && out[2] == '[' ? (signed char)out[3] : -1;
            if (c < 0 || (c > 0 && c < 5 && out.size() < size_t(4 + c))) {
                failed = true;
                return Qnil;
            }
            if (c > 4)
                length = uint32_t(c - 5);
            else
                for (int i = 0; i < c; ++i)
                    length |= uint32_t((unsigned char)out[4 + i]) << (8 * i);
        }
        uLongf size = compressBound(out.size());
        if (squeezed.size() < size + 4)
            squeezed.resize(size + 4);
        const uint32_t raw = uint32_t(out.size());
        memcpy(squeezed.data(), &raw, 4);
        if (!defReady) {
            if (deflateInit(&defStream, 1) != Z_OK) {
                failed = true;
                return Qnil;
            }
            defReady = true;
        } else if (deflateReset(&defStream) != Z_OK) {
            failed = true;
            return Qnil;
        }
        defStream.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(out.data()));
        defStream.avail_in = uInt(out.size());
        defStream.next_out = squeezed.data() + 4;
        defStream.avail_out = uInt(size);
        if (deflate(&defStream, Z_FINISH) != Z_STREAM_END) {
            failed = true;
            return Qnil;
        }
        size = defStream.total_out;
        VALUE packed = rb_str_new(reinterpret_cast<const char *>(squeezed.data()), long(size + 4));
        if (withLength)
            rb_str_cat(packed, reinterpret_cast<const char *>(&length), 4);
        ++stats.packedLists;
        stats.packedObjects += unsigned(count - base);
        stats.packedRaw += raw;
        stats.packedBytes += size + 4;
        return packed;
    }
    void put(long x) {
        if (x == 0)
            out += '\0';
        else if (x > 0 && x < 123)
            out += char(x + 5);
        else if (x < 0 && x > -124)
            out += char((x - 5) & 0xff);
        else {
            char b[5];
            int i = 1;
            for (; i < 5; ++i) {
                b[i] = char(x & 0xff);
                x >>= 8;
                if (x == 0) { b[0] = char(i); break; }
                if (x == -1) { b[0] = char(-i); break; }
            }
            out.append(b, size_t(std::min(i, 4) + 1));
        }
    }
    void copyBytes() {
        const long n = length();
        if (failed || n > 64 * 1024 * 1024) {
            failed = true;
            return;
        }
        put(n);
        const size_t from = out.size();
        out.resize(from + size_t(n));
        bytes(&out[from], size_t(n));
    }
    void copyName() { copyName(byte()); }
    void copyName(int type) {
        const long n = name(type);
        if (failed)
            return;
        if (names[n].local >= 0) {
            out += ';';
            put(names[n].local);
            return;
        }
        for (char c : names[n].text)
            if (c & 0x80) /* would need its encoding written too */
                failed = true;
        names[n].local = long(localNames.size());
        localNames.push_back(n);
        out += ':';
        put(long(names[n].text.size()));
        out += names[n].text;
    }
    /* Runs of nil, true, false and Integers (tile and frame data) are taken over as they stand. */
    void copyArrayElements(long n, int depth) {
        for (long i = 0; i < n && !failed; ) {
            if (cursor + 6 <= available) {
                const size_t runStart = cursor;
                while (i < n && cursor + 6 <= available) {
                    const unsigned char t = buffer[cursor];
                    if (t == '0' || t == 'T' || t == 'F') {
                        ++cursor;
                        ++i;
                    } else if (t == 'i') {
                        const signed char c = (signed char)buffer[cursor + 1];
                        const size_t len = (c == 0 || c > 4 || c < -4) ? 2u : size_t(2 + (c > 0 ? c : -c));
                        cursor += len;
                        ++i;
                    } else {
                        break;
                    }
                }
                if (cursor > runStart) {
                    out.append(reinterpret_cast<const char *>(buffer.data() + runStart), cursor - runStart);
                    if (i >= n)
                        break;
                }
            }
            copy(depth + 1);
            ++i;
        }
    }
    void copy(int depth) {
        if (failed || depth > MaxDepth) {
            failed = true;
            return;
        }
        int type = byte();
        if (type == ':' || type == ';') {
            copyName(type);
            return;
        }
        const bool variables = type == 'I';
        if (variables) {
            out += 'I';
            type = byte();
            if (type != '"' && type != 'u') {
                failed = true;
                return;
            }
        }
        out += char(type);
        switch (type) {
        case '0': case 'T': case 'F':
            return;
        case 'i':
            put(integer());
            return;
        case '@': {
            const long n = integer();
            if (n < 0 || size_t(n) >= count) {
                failed = true;
                return;
            }
            /* Ruby on 64-bit PCs writes equal floats as links to the first one, wherever it is. */
            VALUE v = pages[n / PageEntries].at[n % PageEntries];
            if (v && RB_FLOAT_TYPE_P(v)) {
                auto it = floatRaw.find(size_t(n));
                if (it == floatRaw.end()) {
                    VALUE text = rb_marshal_dump(v, Qnil);
                    it = floatRaw.emplace(size_t(n),
                        std::string(RSTRING_PTR(text) + 2, size_t(RSTRING_LEN(text) - 2))).first;
                    RB_GC_GUARD(text);
                }
                out.erase(out.size() - 1);
                out.append(it->second);
                added.push_back(count);
            } else if (size_t(n) < base) {
                failed = true; /* out of the list */
            } else {
                /* Its number in the list: every float added before it moved it on by one. */
                const long local = (n - long(base)) +
                    long(std::upper_bound(added.begin(), added.end(), size_t(n)) - added.begin());
                put(local);
            }
            return;
        }
        case 'f': {
            const long n = length();
            char text[64];
            if (failed || n >= long(sizeof(text))) {
                failed = true;
                return;
            }
            bytes(text, size_t(n));
            text[n] = 0;
            put(n);
            out.append(text, size_t(n));
            number(text, n); /* kept: later lists may link to it */
            return;
        }
        case '"':
            enter(0);
            copyBytes();
            break;
        case 'l': {
            enter(0);
            const int sign = byte();
            if (failed || (sign != '+' && sign != '-')) {
                failed = true;
                return;
            }
            out += char(sign);
            const long shorts = length();
            if (failed || shorts < 0 || shorts > 1024 * 1024) {
                failed = true;
                return;
            }
            put(shorts);
            const size_t nbytes = size_t(shorts) * 2;
            const size_t from = out.size();
            out.resize(from + nbytes);
            if (nbytes)
                bytes(&out[from], nbytes);
            return;
        }
        case 'u':
            copyName();
            copyBytes();
            break;
        case '[': {
            enter(0);
            const long n = length();
            put(n);
            copyArrayElements(n, depth);
            return;
        }
        case '{': {
            enter(0);
            const long n = length();
            put(n);
            for (long i = 0; i < n * 2 && !failed; ++i)
                copy(depth + 1);
            return;
        }
        case 'C': {
            copyName();
            const int sub = byte();
            out += char(sub);
            if (sub == '[') {
                enter(0);
                const long n = length();
                put(n);
                copyArrayElements(n, depth);
            } else if (sub == '{' || sub == '}') {
                enter(0);
                const long n = length();
                put(n);
                for (long i = 0; i < n * 2 && !failed; ++i)
                    copy(depth + 1);
                if (sub == '}' && !failed)
                    copy(depth + 1);
            } else if (sub == '"') {
                enter(0);
                copyBytes();
            } else {
                failed = true;
                return;
            }
            break;
        }
        case 'o': {
            enter(0);
            copyName();
            const long n = length();
            put(n);
            for (long i = 0; i < n && !failed; ++i) {
                copyName();
                copy(depth + 1);
            }
            return;
        }
        default:
            failed = true;
            return;
        }
        if (variables) {
            const long n = length();
            put(n);
            for (long i = 0; i < n && !failed; ++i) {
                copyName();
                copy(depth + 1);
            }
        }
        if (type == 'u') /* numbered after its data, as Marshal does */
            enter(0);
    }
};

/* RPG::CommonEvent#list and #list= for events with a packed list. */
static VALUE unpackList(VALUE packed) {
    uint32_t raw = 0;
    if (RSTRING_LEN(packed) < 5)
        return Qnil;
    memcpy(&raw, RSTRING_PTR(packed), 4);
    VALUE data = rb_str_new(nullptr, long(raw));
    if (!gUnpackInflateReady) {
        if (inflateInit(&gUnpackInflate) != Z_OK)
            rb_raise(rb_eRuntimeError, "failed to initialize common event inflater");
        gUnpackInflateReady = true;
    } else if (inflateReset(&gUnpackInflate) != Z_OK) {
        rb_raise(rb_eRuntimeError, "failed to reset common event inflater");
    }
    gUnpackInflate.next_in = reinterpret_cast<Bytef *>(RSTRING_PTR(packed)) + 4;
    gUnpackInflate.avail_in = uInt(RSTRING_LEN(packed) - 4);
    gUnpackInflate.next_out = reinterpret_cast<Bytef *>(RSTRING_PTR(data));
    gUnpackInflate.avail_out = uInt(raw);
    const int zres = inflate(&gUnpackInflate, Z_FINISH);
    if (zres != Z_STREAM_END || gUnpackInflate.total_out != raw)
        rb_raise(rb_eRuntimeError, "a packed common event list is damaged");
    VALUE list = rb_funcall(rb_path2class("Marshal"), rb_intern("load"), 1, data);
    rb_str_resize(data, 0);
    return list;
}
static VALUE dumpListForRepack(VALUE list) {
    return rb_marshal_dump(list, Qnil);
}
static void touchLru(VALUE self) {
    if (NIL_P(unpackedLru))
        return;
    const long len = RARRAY_LEN(unpackedLru);
    if (len > 0 && rb_ary_entry(unpackedLru, len - 1) == self)
        return;
    for (long i = len - 2; i >= 0; --i) {
        if (rb_ary_entry(unpackedLru, i) == self) {
            rb_ary_delete_at(unpackedLru, i);
            rb_ary_push(unpackedLru, self);
            return;
        }
    }
}
static void removeFromLru(VALUE self) {
    if (NIL_P(unpackedLru))
        return;
    const long len = RARRAY_LEN(unpackedLru);
    for (long i = len - 1; i >= 0; --i) {
        if (rb_ary_entry(unpackedLru, i) == self) {
            rb_ary_delete_at(unpackedLru, i);
            return;
        }
    }
}
static void repackEvent(VALUE ev) {
    const ID idList = rb_intern("@list");
    const ID idPacked = rb_intern(PackedName);
    const ID idOrigin = rb_intern(PackedOriginName);
    VALUE list = rb_attr_get(ev, idList);
    if (!RB_TYPE_P(list, T_ARRAY) || RARRAY_LEN(list) < 8)
        return;
    if (RB_OBJ_FROZEN(ev))
        return;
    const VALUE savedErr = rb_errinfo();
    int state = 0;
    VALUE dumped = rb_protect(dumpListForRepack, list, &state);
    if (state || !RB_TYPE_P(dumped, T_STRING) || RSTRING_LEN(dumped) <= 0) {
        rb_set_errinfo(savedErr);
        rb_ivar_set(ev, idOrigin, Qnil);
        return;
    }
    const uint32_t raw = uint32_t(RSTRING_LEN(dumped));
    const uLongf bound = compressBound(raw);
    if (gRepackBuf.size() < size_t(bound) + 4)
        gRepackBuf.resize(size_t(bound) + 4);
    memcpy(gRepackBuf.data(), &raw, 4);
    int zres = Z_STREAM_ERROR;
    if (!gRepackDeflateReady) {
        if (deflateInit(&gRepackDeflate, 1) == Z_OK)
            gRepackDeflateReady = true;
    }
    if (gRepackDeflateReady && deflateReset(&gRepackDeflate) == Z_OK) {
        gRepackDeflate.next_in = reinterpret_cast<Bytef *>(RSTRING_PTR(dumped));
        gRepackDeflate.avail_in = uInt(raw);
        gRepackDeflate.next_out = gRepackBuf.data() + 4;
        gRepackDeflate.avail_out = uInt(bound);
        zres = deflate(&gRepackDeflate, Z_FINISH);
    }
    rb_str_resize(dumped, 0);
    if (zres != Z_STREAM_END)
        return;
    VALUE packed = rb_str_new(reinterpret_cast<const char *>(gRepackBuf.data()), long(gRepackDeflate.total_out + 4));
    rb_ivar_set(ev, idPacked, packed);
    rb_ivar_set(ev, idList, Qnil);
    if (frameNumber)
        rb_ivar_set(ev, idOrigin, LONG2FIX(frameNumber() & 0x3fffffff));
    ++repackedCount;
    if ((repackedCount & 255ul) == 0)
        rb_gc_start();
    RB_GC_GUARD(dumped);
    RB_GC_GUARD(packed);
    RB_GC_GUARD(ev);
    RB_GC_GUARD(list);
}
static VALUE eventList(VALUE self) {
    const ID list = rb_intern("@list"), packed = rb_intern(PackedName), origin = rb_intern(PackedOriginName);
    VALUE v = rb_attr_get(self, list);
    if (!NIL_P(v)) {
        if (repackEnabled && !NIL_P(rb_attr_get(self, origin)))
            touchLru(self);
        return v;
    }
    VALUE p = rb_attr_get(self, packed);
    if (NIL_P(p))
        return v;
    v = unpackList(p);
    if (!RB_OBJ_FROZEN(self)) {
        rb_ivar_set(self, list, v);
        rb_ivar_set(self, packed, Qnil);
        if (runsAllTheTime(rb_attr_get(self, origin), p)) {
            rb_ivar_set(self, origin, Qnil);
        } else if (repackEnabled && maxUnpackedEvents > 0) {
            if (NIL_P(unpackedLru)) {
                rb_gc_register_address(&unpackedLru);
                unpackedLru = rb_ary_new();
            }
            rb_ivar_set(self, origin, Qtrue);
            removeFromLru(self);
            rb_ary_push(unpackedLru, self);
            while (RARRAY_LEN(unpackedLru) > maxUnpackedEvents) {
                VALUE oldest = rb_ary_shift(unpackedLru);
                if (!NIL_P(oldest) && oldest != self)
                    repackEvent(oldest);
            }
        }
    }
    RB_GC_GUARD(v);
    RB_GC_GUARD(self);
    return v;
}
static VALUE eventSetList(VALUE self, VALUE v) {
    const ID packed = rb_intern(PackedName), origin = rb_intern(PackedOriginName);
    if (!NIL_P(rb_attr_get(self, packed)))
        rb_ivar_set(self, packed, Qnil);
    if (!NIL_P(rb_attr_get(self, origin))) {
        rb_ivar_set(self, origin, Qnil);
        removeFromLru(self);
    }
    return rb_ivar_set(self, rb_intern("@list"), v);
}
/* In front of a method that the game added to RPG::CommonEvent: it may read
 * @list directly (Jimmy's Scene Interpreter does), so @list is filled first. */
static VALUE eventGameMethod(int argc, VALUE *argv, VALUE self) {
    eventList(self);
    return rb_call_super_kw(argc, argv, rb_keyword_given_p());
}
static VALUE gameMethods = Qnil; /* module with those, prepended to the class */

/* A method written in Ruby, not made by attr_accessor. */
static bool isRubyCode(VALUE klass, const char *name) {
    VALUE sym = ID2SYM(rb_intern(name));
    if (!RTEST(rb_funcall(klass, rb_intern("method_defined?"), 1, sym)))
        return false;
    return !NIL_P(rb_funcall(rb_path2class("RubyVM::InstructionSequence"), rb_intern("of"), 1,
                             rb_funcall(klass, rb_intern("instance_method"), 1, sym)));
}

/* Installs the methods, or returns false when the game changed the class in a
 * way that they could break: its own `list`, or a module mixed in. May raise. */
static bool prepareEventClass() {
    if (!rb_const_defined(rb_cObject, rb_intern("RPG")))
        return false;
    VALUE rpg = rb_const_get(rb_cObject, rb_intern("RPG"));
    if (!RB_TYPE_P(rpg, T_MODULE) || !rb_const_defined(rpg, rb_intern("CommonEvent")))
        return false;
    VALUE klass = rb_const_get(rpg, rb_intern("CommonEvent"));
    if (!RB_TYPE_P(klass, T_CLASS) || RCLASS_SUPER(klass) == 0)
        return false;
    VALUE chain = rb_mod_ancestors(klass);
    const bool prepared = !NIL_P(gameMethods) && rb_ary_entry(chain, 0) == gameMethods;
    const long own = prepared ? 1 : 0;
    if (rb_ary_entry(chain, own) != klass)
        return false;
    for (long i = own + 1; rb_ary_entry(chain, i) != rb_cObject; ++i) {
        /* The engine's own modules (HardRPGNative::OBJ_HOOK) do not read events. */
        VALUE name = i < RARRAY_LEN(chain) ? rb_mod_name(rb_ary_entry(chain, i)) : Qnil;
        if (NIL_P(name) || strncmp(StringValueCStr(name), "HardRPG", 7))
            return false;
    }
    if (isRubyCode(klass, "list") || isRubyCode(klass, "list="))
        return false;
    static const char *const known[] = {"id", "id=", "name", "name=", "trigger", "trigger=", "switch_id",
                                        "switch_id=", "list", "list=", "autorun?", "parallel?", "initialize"};
    VALUE args[1] = {Qfalse};
    static const char *const kinds[] = {"public_instance_methods", "protected_instance_methods", "private_instance_methods"};
    static const char *const visibility[] = {"public", "protected", "private"};
    for (int kind = 0; kind < 3; ++kind) {
        VALUE methods = rb_funcallv(klass, rb_intern(kinds[kind]), 1, args);
        for (long i = 0; i < RARRAY_LEN(methods); ++i) {
            VALUE name = rb_ary_entry(methods, i);
            const char *m = rb_id2name(SYM2ID(name));
            bool ours = false;
            for (const char *k : known)
                ours = ours || !strcmp(k, m);
            if (ours)
                continue;
            if (NIL_P(gameMethods)) {
                rb_gc_register_address(&gameMethods);
                gameMethods = rb_module_new();
            }
            rb_define_method_id(gameMethods, SYM2ID(name), RUBY_METHOD_FUNC(eventGameMethod), -1);
            rb_funcall(gameMethods, rb_intern(visibility[kind]), 1, name);
        }
    }
    if (!NIL_P(gameMethods) && !prepared)
        rb_prepend_module(klass, gameMethods);
    rb_define_method(klass, "list", RUBY_METHOD_FUNC(eventList), 0);
    rb_define_method(klass, "list=", RUBY_METHOD_FUNC(eventSetList), 1);
    return true;
}

/* Battle animations of Pokemon Essentials (PkmnAnimations.rxdata, battleanims.dat): PBAnimation
 * keeps its frames in @array, which holds the packed text until something reads it. The last
 * maxUnpackedAnims animations read keep their packed text in unpackedAnimLru and get it back in
 * @array when they are the oldest, if their frames are still what the text says: a frame or cel
 * that the game took out of the animation and changed (the animation editor does) keeps it
 * unpacked for good, and so does every method that changes it. */
static bool isPackedFrames(VALUE v) {
    return RB_TYPE_P(v, T_STRING) && RB_OBJ_FROZEN(v) && RSTRING_LEN(v) > 8;
}
static long packedFramesLength(VALUE packed) {
    uint32_t n = 0;
    memcpy(&n, RSTRING_PTR(packed) + RSTRING_LEN(packed) - 4, 4);
    return long(n);
}
static uint64_t mixPrint(uint64_t h, uint64_t x) {
    h = (h ^ x) * 0x9E3779B97F4A7C15ull;
    return h ^ (h >> 29);
}
/* The arrays by identity and length, their elements by value (numbers, texts) or identity.
 * 0 = holds something that could change unseen. */
static uint64_t framesPrint(VALUE v, uint64_t h, int depth) {
    if (RB_SPECIAL_CONST_P(v))
        return mixPrint(h, uint64_t(v));
    switch (rb_type(v)) {
    case T_FLOAT: {
        const double d = RFLOAT_VALUE(v);
        uint64_t bits;
        memcpy(&bits, &d, sizeof(bits));
        return mixPrint(h, bits) | 1;
    }
    case T_BIGNUM:
    case T_SYMBOL:
        return mixPrint(h, uint64_t(v)) | 1;
    case T_STRING: {
        const char *p = RSTRING_PTR(v);
        h = mixPrint(mixPrint(h, uint64_t(v)), uint64_t(RSTRING_LEN(v)) << 8 | uint64_t(rb_enc_get_index(v)));
        for (long i = 0; i < RSTRING_LEN(v); ++i)
            h = mixPrint(h, (unsigned char)p[i]);
        return h | 1;
    }
    case T_ARRAY: {
        if (depth > 8 || rb_obj_class(v) != rb_cArray || rb_ivar_count(v) != 0)
            return 0;
        const long n = RARRAY_LEN(v);
        h = mixPrint(mixPrint(h, uint64_t(v)), uint64_t(n)) | 1;
        for (long i = 0; i < n; ++i) {
            const VALUE e = rb_ary_entry(v, i);
            h = framesPrint(e, h, depth + 1);
            if (!h)
                return 0;
        }
        return h | 1;
    }
    default:
        return 0;
    }
}
static VALUE printValue(VALUE frames) {
    const uint64_t h = framesPrint(frames, 1, 0);
    return h ? rb_str_new(reinterpret_cast<const char *>(&h), sizeof(h)) : Qnil;
}
static long findAnim(VALUE self) {
    if (!NIL_P(unpackedAnimLru))
        for (long i = RARRAY_LEN(unpackedAnimLru) - 1; i >= 0; --i)
            if (rb_ary_entry(rb_ary_entry(unpackedAnimLru, i), 0) == self)
                return i;
    return -1;
}
static void evictOldestAnim() {
    VALUE entry = rb_ary_shift(unpackedAnimLru);
    VALUE anim = rb_ary_entry(entry, 0);
    const ID idArray = rb_intern("@array");
    if (RB_OBJ_FROZEN(anim))
        return;
    VALUE print = printValue(rb_attr_get(anim, idArray));
    if (NIL_P(print) || !RTEST(rb_str_equal(print, rb_ary_entry(entry, 2))))
        return; /* changed: stays as it is */
    rb_ivar_set(anim, idArray, rb_ary_entry(entry, 1));
    ++evictedAnimCount;
    RB_GC_GUARD(entry);
}
/* Fills @array. keep: for good, because it may change or be shared from here on. */
static VALUE animFrames(VALUE self, bool keep) {
    const ID idArray = rb_intern("@array");
    VALUE frames = rb_attr_get(self, idArray);
    if (!isPackedFrames(frames)) {
        const long at = findAnim(self);
        if (at >= 0 && (keep || at != RARRAY_LEN(unpackedAnimLru) - 1)) {
            VALUE entry = rb_ary_delete_at(unpackedAnimLru, at);
            if (!keep)
                rb_ary_push(unpackedAnimLru, entry);
        }
        return frames;
    }
    VALUE packed = frames;
    frames = unpackList(packed);
    if (RB_OBJ_FROZEN(self))
        return frames;
    rb_ivar_set(self, idArray, frames);
    if (keep || maxUnpackedAnims <= 0)
        return frames;
    VALUE print = printValue(frames);
    if (NIL_P(print))
        return frames;
    if (NIL_P(unpackedAnimLru)) {
        rb_gc_register_address(&unpackedAnimLru);
        unpackedAnimLru = rb_ary_new();
    }
    rb_ary_push(unpackedAnimLru, rb_ary_new_from_args(3, self, packed, print));
    while (RARRAY_LEN(unpackedAnimLru) > maxUnpackedAnims)
        evictOldestAnim();
    RB_GC_GUARD(packed);
    RB_GC_GUARD(frames);
    return frames;
}
static VALUE animLength(int argc, VALUE *argv, VALUE self) {
    VALUE frames = rb_attr_get(self, rb_intern("@array"));
    if (argc == 0 && isPackedFrames(frames))
        return LONG2NUM(packedFramesLength(frames));
    return rb_call_super_kw(argc, argv, rb_keyword_given_p());
}
static VALUE animReadMethod(int argc, VALUE *argv, VALUE self) {
    animFrames(self, false);
    return rb_call_super_kw(argc, argv, rb_keyword_given_p());
}
static VALUE animMutateMethod(int argc, VALUE *argv, VALUE self) {
    animFrames(self, true);
    return rb_call_super_kw(argc, argv, rb_keyword_given_p());
}
/* Marshal asks each object for these two before it looks at the variables, so a file or save the
 * game writes holds the frames, as without packing. They stay unpacked: Marshal numbers objects by
 * address while it writes, so none may go away meanwhile. */
static VALUE animRespondToMissing(int argc, VALUE *argv, VALUE self) {
    if (argc > 0 && (argv[0] == ID2SYM(rb_intern("marshal_dump")) || argv[0] == ID2SYM(rb_intern("_dump"))))
        animFrames(self, true);
    return rb_call_super(argc, argv);
}
/* dup and clone: both share one list of frames, as without packing. */
static VALUE animInitializeCopy(VALUE self, VALUE from) {
    if (self != from && RB_TYPE_P(from, T_ARRAY) && rb_obj_class(from) == rb_obj_class(self))
        rb_ivar_set(self, rb_intern("@array"), animFrames(from, true));
    return rb_call_super(1, &from);
}
static VALUE animMethods = Qnil;

static bool prepareAnimClass() {
    if (!rb_const_defined(rb_cObject, rb_intern("PBAnimation")))
        return false;
    VALUE klass = rb_const_get(rb_cObject, rb_intern("PBAnimation"));
    if (!RB_TYPE_P(klass, T_CLASS) || !RTEST(rb_class_inherited_p(klass, rb_cArray)))
        return false;
    VALUE chain = rb_mod_ancestors(klass);
    const bool prepared = !NIL_P(animMethods) && rb_ary_entry(chain, 0) == animMethods;
    const long own = prepared ? 1 : 0;
    if (rb_ary_entry(chain, own) != klass)
        return false;
    if (NIL_P(animMethods)) {
        rb_gc_register_address(&animMethods);
        animMethods = rb_module_new();
    }
    static const char *const readNames[] = {"[]", "each", "playTiming", "isReversed", "pbSpriteSetAnimFrame"};
    static const char *const lenNames[] = {"length", "size"};
    /* "array" hands the list itself out. */
    static const char *const mutateNames[] = {"array", "[]=", "insert", "delete_at", "resize", "addFrame"};
    static const char *const metaOnly[] = {
        "id", "id=", "name", "name=", "graphic", "graphic=", "hue", "hue=",
        "position", "position=", "speed", "speed=", "timing", "targets", "targets=",
        "oppflip", "oppflip=", "foreflip", "foreflip=", "initialize"
    };
    for (const char *m : lenNames) {
        if (RTEST(rb_funcall(klass, rb_intern("method_defined?"), 1, ID2SYM(rb_intern(m)))))
            rb_define_method(animMethods, m, RUBY_METHOD_FUNC(animLength), -1);
    }
    for (const char *m : readNames) {
        if (RTEST(rb_funcall(klass, rb_intern("method_defined?"), 1, ID2SYM(rb_intern(m)))))
            rb_define_method(animMethods, m, RUBY_METHOD_FUNC(animReadMethod), -1);
    }
    for (const char *m : mutateNames) {
        if (RTEST(rb_funcall(klass, rb_intern("method_defined?"), 1, ID2SYM(rb_intern(m)))))
            rb_define_method(animMethods, m, RUBY_METHOD_FUNC(animMutateMethod), -1);
    }
    /* Any other method of the class may use @array directly. */
    VALUE args[1] = {Qfalse};
    static const char *const kinds[] = {"public_instance_methods", "protected_instance_methods", "private_instance_methods"};
    static const char *const visibility[] = {"public", "protected", "private"};
    for (int kind = 0; kind < 3; ++kind) {
        VALUE methods = rb_funcallv(klass, rb_intern(kinds[kind]), 1, args);
        for (long i = 0; i < RARRAY_LEN(methods); ++i) {
            VALUE sym = rb_ary_entry(methods, i);
            const char *m = rb_id2name(SYM2ID(sym));
            bool handled = !strcmp(m, "respond_to_missing?") || !strcmp(m, "initialize_copy") ||
                           !strcmp(m, "initialize_dup") || !strcmp(m, "initialize_clone");
            for (const char *k : lenNames) handled = handled || !strcmp(k, m);
            for (const char *k : readNames) handled = handled || !strcmp(k, m);
            for (const char *k : mutateNames) handled = handled || !strcmp(k, m);
            for (const char *k : metaOnly) handled = handled || !strcmp(k, m);
            if (handled)
                continue;
            rb_define_method_id(animMethods, SYM2ID(sym), RUBY_METHOD_FUNC(animMutateMethod), -1);
            rb_funcall(animMethods, rb_intern(visibility[kind]), 1, sym);
        }
    }
    rb_define_method(animMethods, "freeze", RUBY_METHOD_FUNC(animMutateMethod), -1);
    rb_define_private_method(animMethods, "respond_to_missing?", RUBY_METHOD_FUNC(animRespondToMissing), -1);
    rb_define_private_method(animMethods, "initialize_copy", RUBY_METHOD_FUNC(animInitializeCopy), 1);
    if (!prepared)
        rb_prepend_module(klass, animMethods);
    return true;
}

static bool dumpEnabled = true;
static const size_t DefaultMinDumpObjects = 16384;

/* Streaming low-memory Marshal.dump(obj, port) for large object graphs (#134).
 *
 * MRI's Marshal.dump puts every visited Ruby object into one st_table: for
 * ~1.9M objects that table needs ~50 MB of RAM (24 MB entries + 16 MB bins +
 * realloc spikes), which OOMs a 250 MB Vita during large saves or database
 * caches. Instead, this writer runs two passes:
 *   Pass 1: exact 2-bit-per-slot page bitmap (1 KB per 16 KB Ruby page on
 *           32-bit, ~2.4 MB for 38 MB of Ruby pages, zero false positives)
 *           marks every object seen once vs 2+ times and verifies every type
 *           is supported. Zero bytes are written during Pass 1; unsupported
 *           types or small graphs return false so MRI's Marshal.dump runs.
 *   Pass 2: allocates one exact-sized open-addressed table ONLY for objects
 *           seen 2+ times, and streams Marshal 4.8 directly to port in 64 KB
 *           chunks, preserving exact object identity, sharing, and cycles. */
class Writer {
public:
    PageAlloc pageAlloc = nullptr;
    PageFree pageFree = nullptr;
    size_t minObjects = DefaultMinDumpObjects;
    size_t totalLinkable = 0;
    size_t sharedCount = 0;
    size_t bytesWritten = 0;

    ~Writer() { release(); }

    void release() {
        for (Slab &s : bitSlabs)
            freeMem(s.ptr, s.handle);
        bitSlabs.clear();
        curSlab = nullptr;
        curSlabUsed = 0;
        if (pageMap) {
            freeMem(pageMap, pageMapHandle);
            pageMap = nullptr;
            pageMapHandle = 0;
            pageMapCap = 0;
            pageMapCount = 0;
        }
        if (sharedTab) {
            freeMem(sharedTab, sharedHandle);
            sharedTab = nullptr;
            sharedHandle = 0;
            sharedCap = 0;
        }
        symMap.clear();
        std::vector<char>().swap(outBuf);
    }

    /* Returns true if dumped directly to port, false if caller should fall back
     * to MRI Marshal.dump (nothing has been written to port when false).
     * May raise during Pass 2 (e.g. IO error or _dump error); keep Writer
     * alive outside rb_protect so release() always frees kernel blocks. */
    bool dump(VALUE root, VALUE port) {
        initIds();
        fallback = false;
        totalLinkable = 0;
        sharedCount = 0;
        bytesWritten = 0;
        nextLinkId = 0;
        nextSymId = 0;
        outPort = port;

        scan(root, 0);
        if (fallback || totalLinkable < minObjects) {
            release();
            return false;
        }

        if (sharedCount > 0 && !allocSharedTable(sharedCount)) {
            release();
            return false;
        }

        outBuf.reserve(BufferSize + 4096);
        outBuf.clear();
        VALUE chunkPin = (RB_TYPE_P(port, T_FILE) && rb_obj_class(port) == rb_cFile)
            ? rb_str_buf_new(long(BufferSize)) : Qnil;
        fileChunk = chunkPin;
        putByte(4);
        putByte(8);
        emit(root, 0);
        flush();
        fileChunk = Qnil;
        RB_GC_GUARD(chunkPin);
        RB_GC_GUARD(root);
        RB_GC_GUARD(port);
        return true;
    }

private:
    static const int MaxDepth = 128;
    static const size_t BufferSize = 65536;
    static const size_t PageShift = 14; /* 16 KB regions */
    static const size_t PtrShift = (sizeof(uintptr_t) == 4) ? 2 : 3;
    static const size_t SlotsPerPage = (size_t(1) << PageShift) >> PtrShift;
    static const size_t BytesPerPage = SlotsPerPage / 4; /* 2 bits/slot: 1024 B (32-bit), 512 B (64-bit) */
    static const size_t PagesPerSlab = 256;              /* 256 KB slab (32-bit), 128 KB (64-bit) */

    struct Slab { uint8_t *ptr; intptr_t handle; };
    struct PageSlot { uintptr_t keyPlus1; uint8_t *bits; };
    struct SharedSlot { VALUE key; uint32_t id; };

    std::vector<Slab> bitSlabs;
    uint8_t *curSlab = nullptr;
    size_t curSlabUsed = 0;

    PageSlot *pageMap = nullptr;
    intptr_t pageMapHandle = 0;
    size_t pageMapCap = 0;
    size_t pageMapCount = 0;

    SharedSlot *sharedTab = nullptr;
    intptr_t sharedHandle = 0;
    size_t sharedCap = 0;

    std::unordered_map<ID, uint32_t> symMap;
    std::vector<char> outBuf;
    VALUE outPort = Qnil;
    VALUE fileChunk = Qnil;
    uint32_t nextLinkId = 0;
    uint32_t nextSymId = 0;
    bool fallback = false;

    ID idWrite = 0, idDump = 0, idMarshalDump = 0, idDefault = 0, idDefaultProc = 0;
    ID idCompareByIdP = 0, idE = 0, idEncoding = 0;
    int encAscii8 = 0, encUtf8 = 0, encUsAscii = 0;

    void initIds() {
        idWrite = rb_intern("write");
        idDump = rb_intern("_dump");
        idMarshalDump = rb_intern("marshal_dump");
        idDefault = rb_intern("default");
        idDefaultProc = rb_intern("default_proc");
        idCompareByIdP = rb_intern("compare_by_identity?");
        idE = rb_intern("E");
        idEncoding = rb_intern("encoding");
        encAscii8 = rb_ascii8bit_encindex();
        encUtf8 = rb_utf8_encindex();
        encUsAscii = rb_usascii_encindex();
    }

    void *allocZero(size_t bytes, intptr_t *handle) {
        *handle = 0;
        void *p = pageAlloc ? pageAlloc(bytes, handle) : calloc(1, bytes);
        if (p && pageAlloc)
            memset(p, 0, bytes);
        return p;
    }
    void freeMem(void *p, intptr_t handle) {
        if (!p)
            return;
        pageFree ? pageFree(p, handle) : free(p);
    }
    static size_t hashPtr(uintptr_t x) {
        x ^= x >> 16;
        x *= 0x45d9f3bu;
        x ^= x >> 16;
        return size_t(x);
    }

    uint8_t *allocPageBlock() {
        if (!curSlab || curSlabUsed >= PagesPerSlab) {
            intptr_t h = 0;
            void *p = allocZero(BytesPerPage * PagesPerSlab, &h);
            if (!p) {
                fallback = true;
                return nullptr;
            }
            curSlab = static_cast<uint8_t *>(p);
            curSlabUsed = 0;
            bitSlabs.push_back(Slab{curSlab, h});
        }
        uint8_t *blk = curSlab + curSlabUsed * BytesPerPage;
        ++curSlabUsed;
        return blk;
    }
    bool growPageMap(size_t newCap) {
        intptr_t nh = 0;
        PageSlot *nt = static_cast<PageSlot *>(allocZero(newCap * sizeof(PageSlot), &nh));
        if (!nt) {
            fallback = true;
            return false;
        }
        const size_t mask = newCap - 1;
        for (size_t i = 0; i < pageMapCap; ++i) {
            if (!pageMap[i].keyPlus1)
                continue;
            size_t pos = hashPtr(pageMap[i].keyPlus1) & mask;
            while (nt[pos].keyPlus1)
                pos = (pos + 1) & mask;
            nt[pos] = pageMap[i];
        }
        if (pageMap)
            freeMem(pageMap, pageMapHandle);
        pageMap = nt;
        pageMapHandle = nh;
        pageMapCap = newCap;
        return true;
    }
    uint8_t *findPageBlock(uintptr_t pageKey, bool create) {
        const uintptr_t kp1 = pageKey + 1;
        if (!pageMap) {
            if (!create || !growPageMap(512))
                return nullptr;
        } else if (create && (pageMapCount + 1) * 10 >= pageMapCap * 7) {
            if (!growPageMap(pageMapCap * 2))
                return nullptr;
        }
        const size_t mask = pageMapCap - 1;
        size_t pos = hashPtr(kp1) & mask;
        while (pageMap[pos].keyPlus1) {
            if (pageMap[pos].keyPlus1 == kp1)
                return pageMap[pos].bits;
            pos = (pos + 1) & mask;
        }
        if (!create)
            return nullptr;
        uint8_t *blk = allocPageBlock();
        if (!blk)
            return nullptr;
        pageMap[pos].keyPlus1 = kp1;
        pageMap[pos].bits = blk;
        ++pageMapCount;
        return blk;
    }
    uint8_t markObj(VALUE v) {
        const uintptr_t addr = uintptr_t(v);
        uint8_t *blk = findPageBlock(addr >> PageShift, true);
        if (!blk)
            return 0;
        const size_t slot = (addr & ((size_t(1) << PageShift) - 1)) >> PtrShift;
        uint8_t &byteRef = blk[slot >> 2];
        const unsigned shift = unsigned((slot & 3) * 2);
        const uint8_t prev = (byteRef >> shift) & 3u;
        if (prev == 0) {
            byteRef |= uint8_t(1u << shift);
        } else if (prev == 1) {
            byteRef = uint8_t((byteRef & ~(3u << shift)) | (2u << shift));
            ++sharedCount;
        }
        return prev;
    }
    uint8_t getObjBits(VALUE v) {
        const uintptr_t addr = uintptr_t(v);
        uint8_t *blk = findPageBlock(addr >> PageShift, false);
        if (!blk)
            return 0;
        const size_t slot = (addr & ((size_t(1) << PageShift) - 1)) >> PtrShift;
        return (blk[slot >> 2] >> ((slot & 3) * 2)) & 3u;
    }

    bool allocSharedTable(size_t count) {
        size_t cap = 64;
        const size_t need = count * 10 / 7 + 16;
        while (cap < need)
            cap <<= 1;
        sharedTab = static_cast<SharedSlot *>(allocZero(cap * sizeof(SharedSlot), &sharedHandle));
        if (!sharedTab)
            return false;
        sharedCap = cap;
        return true;
    }
    bool sharedFindOrInsert(VALUE v, uint32_t newId, uint32_t &outId) {
        const size_t mask = sharedCap - 1;
        size_t pos = hashPtr(uintptr_t(v) >> PtrShift) & mask;
        while (sharedTab[pos].key) {
            if (sharedTab[pos].key == v) {
                outId = sharedTab[pos].id;
                return true;
            }
            pos = (pos + 1) & mask;
        }
        sharedTab[pos].key = v;
        sharedTab[pos].id = newId;
        outId = newId;
        return false;
    }

    bool checkSymStr(VALUE s) {
        if (!RB_TYPE_P(s, T_STRING))
            return false;
        const char *p = RSTRING_PTR(s);
        const long len = RSTRING_LEN(s);
        bool nonAscii = false;
        for (long i = 0; i < len; ++i) {
            if (static_cast<unsigned char>(p[i]) >= 0x80) {
                nonAscii = true;
                break;
            }
        }
        if (!nonAscii)
            return true;
        return rb_enc_get_index(s) == encUtf8;
    }
    bool checkSym(ID id) {
        VALUE s = rb_id2str(id);
        return !NIL_P(s) && checkSymStr(s);
    }
    bool checkClassName(VALUE klass) {
        VALUE cname = rb_class_name(klass);
        if (!RB_TYPE_P(cname, T_STRING) || RSTRING_LEN(cname) == 0 || RSTRING_PTR(cname)[0] == '#')
            return false;
        return checkSymStr(cname);
    }

    struct ScanCtx { Writer *w; int depth; };
    static int scanHashCb(VALUE key, VALUE val, VALUE arg) {
        ScanCtx *c = reinterpret_cast<ScanCtx *>(arg);
        c->w->scan(key, c->depth);
        if (c->w->fallback)
            return ST_STOP;
        c->w->scan(val, c->depth);
        return c->w->fallback ? ST_STOP : ST_CONTINUE;
    }
    static int scanIvarCb(ID id, VALUE val, st_data_t arg) {
        ScanCtx *c = reinterpret_cast<ScanCtx *>(arg);
        if (!c->w->checkSym(id)) {
            c->w->fallback = true;
            return ST_STOP;
        }
        c->w->scan(val, c->depth);
        return c->w->fallback ? ST_STOP : ST_CONTINUE;
    }

    void scan(VALUE v, int depth) {
        if (fallback)
            return;
        if (depth > MaxDepth) {
            fallback = true;
            return;
        }
        if (NIL_P(v) || v == Qtrue || v == Qfalse)
            return;
        if (SYMBOL_P(v)) {
            if (!checkSym(SYM2ID(v)))
                fallback = true;
            return;
        }
        if (FIXNUM_P(v)) {
            const long x = FIX2LONG(v);
            if (x < -0x40000000L || x > 0x3fffffffL)
                ++totalLinkable; /* serialized as Bignum 'l' */
            return;
        }
#ifdef RB_FLONUM_P
        if (RB_FLONUM_P(v)) {
            ++totalLinkable;
            return;
        }
#endif
        if (SPECIAL_CONST_P(v)) {
            fallback = true;
            return;
        }

        const uint8_t prev = markObj(v);
        if (fallback || prev > 0)
            return;
        ++totalLinkable;

        VALUE klass = rb_obj_class(v);
        if (CLASS_OF(v) != klass) {
            fallback = true;
            return;
        }

        switch (rb_type(v)) {
        case T_BIGNUM:
        case T_FLOAT:
            return;
        case T_STRING:
            if (klass != rb_cString || rb_ivar_count(v) != 0)
                fallback = true;
            return;
        case T_ARRAY: {
            if (klass != rb_cArray || rb_ivar_count(v) != 0) {
                fallback = true;
                return;
            }
            const long n = RARRAY_LEN(v);
            for (long i = 0; i < n && !fallback; ++i)
                scan(rb_ary_entry(v, i), depth + 1);
            return;
        }
        case T_HASH: {
            if (klass != rb_cHash || rb_ivar_count(v) != 0) {
                fallback = true;
                return;
            }
            if (!NIL_P(rb_funcall(v, idDefaultProc, 0)) || RTEST(rb_funcall(v, idCompareByIdP, 0))) {
                fallback = true;
                return;
            }
            ScanCtx ctx{this, depth + 1};
            rb_hash_foreach(v, scanHashCb, reinterpret_cast<VALUE>(&ctx));
            if (fallback)
                return;
            VALUE def = rb_funcall(v, idDefault, 0);
            if (!NIL_P(def))
                scan(def, depth + 1);
            return;
        }
        case T_OBJECT: {
            if (rb_respond_to(v, idMarshalDump) || !checkClassName(klass)) {
                fallback = true;
                return;
            }
            if (rb_respond_to(v, idDump))
                return;
            ScanCtx ctx{this, depth + 1};
            rb_ivar_foreach(v, scanIvarCb, reinterpret_cast<st_data_t>(&ctx));
            return;
        }
        case T_DATA:
            if (!rb_respond_to(v, idDump) || rb_respond_to(v, idMarshalDump) || !checkClassName(klass))
                fallback = true;
            return;
        default:
            fallback = true;
            return;
        }
    }

    void writeRaw(const char *p, size_t n) {
        if (!n)
            return;
        if (!NIL_P(fileChunk)) {
            while (n > 0) {
                const size_t step = n < BufferSize ? n : BufferSize;
                rb_str_modify(fileChunk);
                rb_str_set_len(fileChunk, 0);
                rb_str_cat(fileChunk, p, long(step));
                bytesWritten += step;
                rb_io_write(outPort, fileChunk);
                p += step;
                n -= step;
            }
            return;
        }
        VALUE chunk = rb_str_new(p, long(n));
        bytesWritten += n;
        rb_funcall(outPort, idWrite, 1, chunk);
        RB_GC_GUARD(chunk);
    }
    void flush() {
        if (outBuf.empty())
            return;
        const size_t n = outBuf.size();
        writeRaw(outBuf.data(), n);
        outBuf.clear();
    }
    void maybeFlush() {
        if (outBuf.size() >= BufferSize)
            flush();
    }
    void putByte(unsigned char c) {
        outBuf.push_back(char(c));
    }
    void putBytes(const char *p, size_t n) {
        if (n == 0)
            return;
        if (outBuf.size() + n >= BufferSize && !outBuf.empty())
            flush();
        if (n >= BufferSize) {
            writeRaw(p, n);
            return;
        }
        outBuf.insert(outBuf.end(), p, p + n);
    }
    void putInt(long x) {
        if (x == 0) {
            putByte(0);
        } else if (x > 0 && x < 123) {
            putByte(static_cast<unsigned char>(x + 5));
        } else if (x < 0 && x > -124) {
            putByte(static_cast<unsigned char>((x - 5) & 0xff));
        } else {
            char b[5];
            int i = 1;
            for (; i < 5; ++i) {
                b[i] = char(x & 0xff);
                x >>= 8;
                if (x == 0) { b[0] = char(i); break; }
                if (x == -1) { b[0] = char(-i); break; }
            }
            putBytes(b, size_t(std::min(i, 4) + 1));
        }
    }
    void writeSym(ID id) {
        auto it = symMap.find(id);
        if (it != symMap.end()) {
            putByte(';');
            putInt(long(it->second));
            return;
        }
        VALUE s = rb_id2str(id);
        const char *p = RSTRING_PTR(s);
        const long len = RSTRING_LEN(s);
        bool nonAscii = false;
        for (long i = 0; i < len; ++i) {
            if (static_cast<unsigned char>(p[i]) >= 0x80) {
                nonAscii = true;
                break;
            }
        }
        const uint32_t symId = nextSymId++;
        symMap.emplace(id, symId);
        if (nonAscii) {
            putByte('I');
            putByte(':');
            putInt(len);
            putBytes(p, size_t(len));
            putInt(1);
            writeSym(idE);
            putByte('T');
        } else {
            putByte(':');
            putInt(len);
            putBytes(p, size_t(len));
        }
    }
    void writeFloat(double d) {
        char buf[48];
        if (std::isnan(d)) {
            memcpy(buf, "nan", 4);
        } else if (std::isinf(d)) {
            if (d < 0) memcpy(buf, "-inf", 5);
            else memcpy(buf, "inf", 4);
        } else if (d == 0.0) {
            if (std::signbit(d)) memcpy(buf, "-0", 3);
            else memcpy(buf, "0", 2);
        } else {
            snprintf(buf, sizeof(buf), "%.17g", d);
        }
        const size_t n = strlen(buf);
        putByte('f');
        putInt(long(n));
        putBytes(buf, n);
    }
    void writeBignum(VALUE v) {
        const size_t words = rb_absint_numwords(v, 16, nullptr);
        std::vector<uint8_t> raw(words * 2);
        const int sign = rb_integer_pack(v, raw.data(), words, 2, 0, INTEGER_PACK_LITTLE_ENDIAN);
        putByte('l');
        putByte(sign < 0 ? '-' : '+');
        putInt(long(words));
        putBytes(reinterpret_cast<const char *>(raw.data()), raw.size());
    }

    struct EmitCtx { Writer *w; int depth; };
    static int emitHashCb(VALUE key, VALUE val, VALUE arg) {
        EmitCtx *c = reinterpret_cast<EmitCtx *>(arg);
        c->w->emit(key, c->depth);
        c->w->emit(val, c->depth);
        return ST_CONTINUE;
    }
    static int countIvarCb(ID, VALUE, st_data_t arg) {
        ++(*reinterpret_cast<long *>(arg));
        return ST_CONTINUE;
    }
    static int emitIvarCb(ID id, VALUE val, st_data_t arg) {
        EmitCtx *c = reinterpret_cast<EmitCtx *>(arg);
        c->w->writeSym(id);
        c->w->emit(val, c->depth);
        return ST_CONTINUE;
    }

    void emit(VALUE v, int depth) {
        maybeFlush();
        if (NIL_P(v)) { putByte('0'); return; }
        if (v == Qtrue) { putByte('T'); return; }
        if (v == Qfalse) { putByte('F'); return; }
        if (SYMBOL_P(v)) { writeSym(SYM2ID(v)); return; }
        if (FIXNUM_P(v)) {
            const long x = FIX2LONG(v);
            if (x >= -0x40000000L && x <= 0x3fffffffL) {
                putByte('i');
                putInt(x);
            } else {
                ++nextLinkId;
                writeBignum(v);
            }
            return;
        }
#ifdef RB_FLONUM_P
        if (RB_FLONUM_P(v)) {
            ++nextLinkId;
            writeFloat(NUM2DBL(v));
            return;
        }
#endif
        if (getObjBits(v) == 2) {
            uint32_t existing = 0;
            if (sharedFindOrInsert(v, nextLinkId, existing)) {
                putByte('@');
                putInt(long(existing));
                return;
            }
        }
        ++nextLinkId;

        switch (rb_type(v)) {
        case T_BIGNUM:
            writeBignum(v);
            return;
        case T_FLOAT:
            writeFloat(NUM2DBL(v));
            return;
        case T_STRING: {
            const int enc = rb_enc_get_index(v);
            const char *p = RSTRING_PTR(v);
            const long len = RSTRING_LEN(v);
            if (enc == encAscii8) {
                putByte('"');
                putInt(len);
                putBytes(p, size_t(len));
            } else if (enc == encUtf8 || enc == encUsAscii) {
                putByte('I');
                putByte('"');
                putInt(len);
                putBytes(p, size_t(len));
                putInt(1);
                writeSym(idE);
                putByte(enc == encUtf8 ? 'T' : 'F');
            } else {
                const char *ename = rb_enc_name(rb_enc_from_index(enc));
                const size_t elen = strlen(ename);
                putByte('I');
                putByte('"');
                putInt(len);
                putBytes(p, size_t(len));
                putInt(1);
                writeSym(idEncoding);
                putByte('"');
                putInt(long(elen));
                putBytes(ename, elen);
                ++nextLinkId; /* encoding name string gets a link slot in MRI Marshal */
            }
            return;
        }
        case T_ARRAY: {
            const long n = RARRAY_LEN(v);
            putByte('[');
            putInt(n);
            for (long i = 0; i < n; ++i)
                emit(rb_ary_entry(v, i), depth + 1);
            return;
        }
        case T_HASH: {
            VALUE def = rb_funcall(v, idDefault, 0);
            putByte(NIL_P(def) ? '{' : '}');
            putInt(long(RHASH_SIZE(v)));
            EmitCtx ctx{this, depth + 1};
            rb_hash_foreach(v, emitHashCb, reinterpret_cast<VALUE>(&ctx));
            if (!NIL_P(def))
                emit(def, depth + 1);
            return;
        }
        case T_OBJECT:
        case T_DATA: {
            VALUE klass = rb_obj_class(v);
            VALUE cname = rb_class_name(klass);
            const ID cid = rb_intern_str(cname);
            if (rb_respond_to(v, idDump)) {
                VALUE dumped = rb_funcall(v, idDump, 1, INT2FIX(-1));
                if (!RB_TYPE_P(dumped, T_STRING))
                    rb_raise(rb_eTypeError, "_dump() must return string");
                const int enc = rb_enc_get_index(dumped);
                const char *p = RSTRING_PTR(dumped);
                const long len = RSTRING_LEN(dumped);
                if (enc == encAscii8) {
                    putByte('u');
                    writeSym(cid);
                    putInt(len);
                    putBytes(p, size_t(len));
                } else if (enc == encUtf8 || enc == encUsAscii) {
                    putByte('I');
                    putByte('u');
                    writeSym(cid);
                    putInt(len);
                    putBytes(p, size_t(len));
                    putInt(1);
                    writeSym(idE);
                    putByte(enc == encUtf8 ? 'T' : 'F');
                } else {
                    const char *ename = rb_enc_name(rb_enc_from_index(enc));
                    const size_t elen = strlen(ename);
                    putByte('I');
                    putByte('u');
                    writeSym(cid);
                    putInt(len);
                    putBytes(p, size_t(len));
                    putInt(1);
                    writeSym(idEncoding);
                    putByte('"');
                    putInt(long(elen));
                    putBytes(ename, elen);
                    ++nextLinkId;
                }
                RB_GC_GUARD(dumped);
                return;
            }
            putByte('o');
            writeSym(cid);
            long nIvars = 0;
            rb_ivar_foreach(v, countIvarCb, reinterpret_cast<st_data_t>(&nIvars));
            putInt(nIvars);
            EmitCtx ctx{this, depth + 1};
            rb_ivar_foreach(v, emitIvarCb, reinterpret_cast<st_data_t>(&ctx));
            return;
        }
        default:
            rb_raise(rb_eTypeError, "BigMarshal::Writer: unexpected object type");
        }
    }
};
}
