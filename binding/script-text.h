#pragma once
/* Lets go of the scripts' source text once it has run.
 *
 * $RGSS_SCRIPTS holds every section packed ([2]) and decoded ([3]). The decoded
 * text is 1 to 6 MB in most games and nothing needs it after the sections have
 * run, except error reports, a reset, and a few of the engine's speed-ups that
 * compare a game's methods with known ones. So it is dropped before the game
 * starts, and decoded again when something reads $RGSS_SCRIPTS or on a reset.
 *
 * Only text that is still exactly what [2] decodes to is dropped: a section
 * that a repair, a preload or the game changed keeps its text.
 *
 * Needs only Ruby and zlib, so tests/script-text.rb can run it on a PC. */
#include <cstdint>
#include <cstring>
#include <vector>
#include <ruby.h>
#include <ruby/encoding.h>
#include <zlib.h>

namespace ScriptText {
struct Section {
    uint32_t length = 0, crc = 0;
    bool known = false, dropped = false;
};
/* Reads after which the text stays: something keeps asking for it. */
static const int MaxRestores = 4;
static const int QuietFrames = 120;

static VALUE variable = Qnil; /* $RGSS_SCRIPTS */
static VALUE scripts = Qnil;  /* the array the engine loaded */
static std::vector<Section> sections;
static long finished = 0; /* sections before this one have run */
static bool anyDropped = false;
static int restores = 0, quiet = 0;

static uint32_t crcOf(VALUE text) {
    return uint32_t(crc32(0, reinterpret_cast<const Bytef *>(RSTRING_PTR(text)), uInt(RSTRING_LEN(text))));
}

/* The text the engine just decoded into [3] of section i. */
static void remember(long i, VALUE text) {
    if (i < 0 || size_t(i) >= sections.size())
        return;
    Section &s = sections[size_t(i)];
    s.length = uint32_t(RSTRING_LEN(text));
    s.crc = crcOf(text);
    s.known = s.length > 0;
    s.dropped = false;
}

static VALUE inflateSection(long i) {
    if (i < 0 || size_t(i) >= sections.size())
        return Qnil;
    const Section &s = sections[size_t(i)];
    VALUE entry = rb_ary_entry(scripts, i);
    if (!RB_TYPE_P(entry, T_ARRAY))
        return Qnil;
    VALUE packed = rb_ary_entry(entry, 2), now = rb_ary_entry(entry, 3);
    /* Something else was put there meanwhile, or the packed text was removed. */
    if (!RB_TYPE_P(packed, T_STRING) || !RB_TYPE_P(now, T_STRING) || RSTRING_LEN(now))
        return Qnil;
    VALUE text = rb_utf8_str_new(nullptr, long(s.length));
    z_stream z = {};
    z.next_in = reinterpret_cast<Bytef *>(RSTRING_PTR(packed));
    z.avail_in = uInt(RSTRING_LEN(packed));
    z.next_out = reinterpret_cast<Bytef *>(RSTRING_PTR(text));
    z.avail_out = s.length; /* the text ends at a zero byte, which may come before the end of the data */
    if (inflateInit(&z) != Z_OK)
        return Qnil;
    const int result = inflate(&z, Z_SYNC_FLUSH);
    inflateEnd(&z);
    if ((result != Z_OK && result != Z_STREAM_END && result != Z_BUF_ERROR) || z.avail_out || crcOf(text) != s.crc)
        return Qnil;
    RB_GC_GUARD(packed);
    return text;
}

static VALUE decodeSection(VALUE index) {
    const long i = NUM2LONG(index);
    VALUE text = inflateSection(i);
    if (NIL_P(text))
        return Qfalse;
    VALUE entry = rb_ary_entry(scripts, i);
    rb_ary_store(entry, 3, text);
    return Qtrue;
}

/* Read one section's decoded text without restoring every other dropped section. */
static VALUE readSection(long i) {
    if (NIL_P(variable) || !RB_TYPE_P(variable, T_ARRAY) || i < 0 || i >= RARRAY_LEN(variable))
        return Qnil;
    VALUE entry = rb_ary_entry(variable, i);
    if (!RB_TYPE_P(entry, T_ARRAY))
        return Qnil;
    VALUE now = rb_ary_entry(entry, 3);
    if (!RB_TYPE_P(now, T_STRING))
        return Qnil;
    if (variable == scripts && size_t(i) < sections.size() && sections[size_t(i)].dropped && RSTRING_LEN(now) == 0) {
        VALUE text = inflateSection(i);
        return NIL_P(text) ? now : text;
    }
    return now;
}

static VALUE rbSection(VALUE, VALUE index) {
    return readSection(NUM2LONG(index));
}

/* Rolling CRC32 and total byte count across every section's decoded text, matching Zlib.crc32 over
 * section[3] without decompressing dropped sections. */
static VALUE signatureOf = Qnil, signature = Qnil;

/* Worked out once per script list: the speedups ask some twenty times while the first map loads, and
 * joining the checksums of every section is slow on the Vita. */
static VALUE rbSignature(VALUE) {
    if (!NIL_P(signature) && signatureOf == variable)
        return signature;
    uLong crc = 0;
    size_t bytes = 0;
    if (NIL_P(variable) || !RB_TYPE_P(variable, T_ARRAY))
        return rb_ary_new_from_args(2, ULONG2NUM(0), SIZET2NUM(0));
    const bool own = (variable == scripts);
    const long count = RARRAY_LEN(variable);
    for (long i = 0; i < count; ++i) {
        VALUE entry = rb_ary_entry(variable, i);
        if (!RB_TYPE_P(entry, T_ARRAY))
            continue;
        VALUE text = rb_ary_entry(entry, 3);
        if (!RB_TYPE_P(text, T_STRING))
            continue;
        if (own && size_t(i) < sections.size() && sections[size_t(i)].dropped && RSTRING_LEN(text) == 0) {
            VALUE packed = rb_ary_entry(entry, 2);
            if (RB_TYPE_P(packed, T_STRING) && RSTRING_LEN(packed) > 0) {
                const Section &s = sections[size_t(i)];
                crc = crc32_combine(crc, s.crc, z_off_t(s.length));
                bytes += s.length;
            }
            continue;
        }
        const long len = RSTRING_LEN(text);
        if (len > 0) {
            crc = crc32(crc, reinterpret_cast<const Bytef *>(RSTRING_PTR(text)), uInt(len));
            bytes += size_t(len);
        }
    }
    signature = rb_ary_freeze(rb_ary_new_from_args(2, ULONG2NUM(uint32_t(crc)), SIZET2NUM(bytes)));
    signatureOf = variable;
    return signature;
}

/* Never raises: without memory for a section, that one reads as empty. */
static void restore() {
    if (!anyDropped)
        return;
    anyDropped = false;
    quiet = 0;
    ++restores;
    const VALUE error = rb_errinfo();
    for (size_t i = 0; i < sections.size(); ++i) {
        if (!sections[i].dropped)
            continue;
        int state = 0;
        rb_protect(decodeSection, LONG2NUM(long(i)), &state);
        if (state) {
            rb_set_errinfo(error);
            anyDropped = true; /* keep it for a later read */
            continue;
        }
        sections[i].dropped = false;
    }
}

/* Drops the text of the sections that have run. Returns the bytes dropped. */
static size_t drop() {
    if (NIL_P(scripts) || variable != scripts || restores >= MaxRestores)
        return 0;
    size_t bytes = 0;
    for (size_t i = 0; i < sections.size() && long(i) < finished; ++i) {
        Section &s = sections[i];
        VALUE entry = rb_ary_entry(scripts, long(i));
        if (!s.known || s.dropped || !RB_TYPE_P(entry, T_ARRAY) || RB_OBJ_FROZEN(entry))
            continue;
        VALUE text = rb_ary_entry(entry, 3);
        if (!RB_TYPE_P(text, T_STRING) || RSTRING_LEN(text) != long(s.length) || crcOf(text) != s.crc)
            continue;
        rb_ary_store(entry, 3, rb_utf8_str_new("", 0));
        s.dropped = anyDropped = true;
        bytes += s.length;
    }
    return bytes;
}

/* Every frame: after a read, the text goes again once nothing has asked for a while. */
static void tick() {
    if (NIL_P(scripts) || anyDropped || restores >= MaxRestores || quiet > QuietFrames)
        return;
    if (++quiet > QuietFrames)
        drop();
}

static VALUE getter(ID, VALUE *data) {
    if (anyDropped && *data == scripts)
        restore();
    quiet = 0;
    return *data;
}

static void begin(VALUE array) {
    static bool defined = false;
    if (!defined) {
        rb_gc_register_address(&scripts);
        rb_gc_register_address(&signature);
        rb_gc_register_address(&signatureOf);
        rb_define_hooked_variable("$RGSS_SCRIPTS", &variable, getter, nullptr);
        VALUE mod = rb_define_module("HardRPGScriptText");
        rb_define_singleton_method(mod, "section", RUBY_METHOD_FUNC(rbSection), 1);
        rb_define_singleton_method(mod, "signature", RUBY_METHOD_FUNC(rbSignature), 0);
        defined = true;
    }
    signature = signatureOf = Qnil;
    variable = scripts = array;
    sections.assign(size_t(RARRAY_LEN(array)), Section());
    finished = 0;
    anyDropped = false;
    restores = quiet = 0;
}

/* The last section with code in it: normally Main, which runs the whole game. */
static long lastWithCode() {
    for (long i = long(sections.size()) - 1; i >= 0; --i) {
        VALUE entry = rb_ary_entry(scripts, i);
        VALUE text = RB_TYPE_P(entry, T_ARRAY) ? rb_ary_entry(entry, 3) : Qnil;
        if (!RB_TYPE_P(text, T_STRING))
            continue;
        const char *p = RSTRING_PTR(text), *end = p + RSTRING_LEN(text);
        while (p < end) {
            if (*p == '#')
                while (p < end && *p != '\n')
                    ++p;
            else if (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
                ++p;
            else
                return i;
        }
    }
    return -1;
}
}
