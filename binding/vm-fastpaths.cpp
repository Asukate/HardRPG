/*
** vm-fastpaths.cpp
**
** Faster versions of a few core Ruby methods that every RPG Maker game leans on, with exactly
** the same results.
**
** Array#eql?: a Hash lookup with an Array key ends in Array#eql? on a hit. Stock Ruby runs the
** element loop under rb_exec_recursive_paired, a guard against arrays that contain themselves,
** which costs a thread-local hash lookup, insert and delete on every call. Self switches are
** keyed by [map_id, event_id, "A"]: each page check of every event refresh pays it (Pokemon
** Insurgence's Erebus Gym refreshes ~300 events a frame). When every element of both arrays is a
** leaf (an immediate, String, Float, Bignum or Symbol), no element can lead back into an array, so
** the guard can never fire and the same loop runs without it. Anything else goes to the original.
*/

#include <ruby.h>

#ifndef RARRAY_CONST_PTR_TRANSIENT /* newer Ruby (host tests) */
#define RARRAY_CONST_PTR_TRANSIENT RARRAY_CONST_PTR
#endif

namespace {

ID id_orig_eql;

inline bool leaf(VALUE v) {
    if (SPECIAL_CONST_P(v))
        return true;
    switch (BUILTIN_TYPE(v)) {
    case T_STRING:
    case T_FLOAT:
    case T_BIGNUM:
    case T_SYMBOL:
        return true;
    default:
        return false;
    }
}

VALUE fastAryEql(VALUE ary1, VALUE ary2) {
    if (ary1 == ary2)
        return Qtrue;
    if (!RB_TYPE_P(ary2, T_ARRAY))
        return Qfalse;
    const long n = RARRAY_LEN(ary1);
    if (n != RARRAY_LEN(ary2))
        return Qfalse;
    if (RARRAY_CONST_PTR_TRANSIENT(ary1) == RARRAY_CONST_PTR_TRANSIENT(ary2))
        return Qtrue;
    for (long i = 0; i < n; ++i)
        if (!leaf(RARRAY_AREF(ary1, i)) || !leaf(RARRAY_AREF(ary2, i)))
            return rb_funcallv(ary1, id_orig_eql, 1, &ary2);
    /* recursive_eql's loop; rb_eql may run user code (a redefined String#eql?), so the length
       and elements are read again each step, as rb_ary_elt does. */
    for (long i = 0; i < RARRAY_LEN(ary1); ++i) {
        VALUE a = i < RARRAY_LEN(ary1) ? RARRAY_AREF(ary1, i) : Qnil;
        VALUE b = i < RARRAY_LEN(ary2) ? RARRAY_AREF(ary2, i) : Qnil;
        if (!rb_eql(a, b))
            return Qfalse;
    }
    return Qtrue;
}

} // namespace

void vmFastpathsInit() {
    id_orig_eql = rb_intern("__hardrpg_orig_eql?");
    rb_define_alias(rb_cArray, "__hardrpg_orig_eql?", "eql?");
    rb_define_method(rb_cArray, "eql?", RUBY_METHOD_FUNC(fastAryEql), 1);
}
