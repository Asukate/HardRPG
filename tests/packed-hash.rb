# Tests binding/packed-hash.h against plain Ruby Hash semantics on the PC.
require 'rbconfig'
require 'tmpdir'
$VERBOSE = nil

ROOT = File.expand_path('..', __dir__)
SOURCE = <<~CPP
  #include "packed-hash.h"
  static VALUE ph_eval(VALUE, VALUE src, VALUE fname, VALUE min_bytes) {
      StringValue(src);
      int state = 0;
      PackedHash::Stats stats;
      bool ok = PackedHash::evalScript(RSTRING_PTR(src), size_t(RSTRING_LEN(src)),
                                       fname, state, size_t(NUM2ULONG(min_bytes)), &stats);
      if (state)
          rb_jump_tag(state);
      if (!ok)
          return Qfalse;
      return rb_ary_new_from_args(4, SIZET2NUM(stats.packedHashes), SIZET2NUM(stats.packedEntries),
                                  SIZET2NUM(stats.rawBytes), SIZET2NUM(stats.compBytes));
  }
  static VALUE ph_stats(VALUE, VALUE obj) {
      PackedHash::PackedHashData *d = PackedHash::getData(obj);
      if (!d) return Qnil;
      return rb_ary_new_from_args(4, d->materialized ? Qtrue : Qfalse,
                                  UINT2NUM(d->baseCount),
                                  SIZET2NUM(d->overlay.size()),
                                  SIZET2NUM(d->blocks.size()));
  }
  static VALUE ph_reset(VALUE) {
      PackedHash::resetCache();
      return Qnil;
  }
  extern "C" void Init_ph() {
      rb_define_global_function("ph_eval", RUBY_METHOD_FUNC(ph_eval), 3);
      rb_define_global_function("ph_stats", RUBY_METHOD_FUNC(ph_stats), 1);
      rb_define_global_function("ph_reset", RUBY_METHOD_FUNC(ph_reset), 0);
  }
CPP

failures = 0
check = lambda do |label, ok, note = ''|
  failures += 1 unless ok
  puts "#{ok ? 'ok  ' : 'FAIL'} #{label} #{note}"
end

Dir.mktmpdir do |dir|
  File.write("#{dir}/ph.cpp", SOURCE)
  c = RbConfig::CONFIG
  system(*%W[g++ -std=c++14 -O2 -g -Wall -Wextra -Wno-unused-parameter -Wno-deprecated-declarations -shared -fPIC
             -I#{ROOT}/binding -I#{c['rubyhdrdir']} -I#{c['rubyarchhdrdir']}
             #{dir}/ph.cpp -o #{dir}/ph.so -lz]) or abort 'compile failed'
  require "#{dir}/ph.so"

  # 1. 1-level multi-block hash with diverse literal keys, duplicate keys, nil/false values, scoping
  entries = []
  300.times do |i|
    entries << %Q{  "key_#{i}" => ["val_#{i}_" + "x", #{i}, #{i.even? ? 'true' : 'false'}],}
  end
  # Duplicate key (must keep position 0, take new value!), int, sym, label, range, splat array, nil/false values
  script1 = <<~RUBY
    module TestMod
      SCOPED_VAL = 999
      FLAT = {
        "key_0" => ["initial", 0],
        "key_0" => ["overridden_dup", 0],
        #{entries[1..].join("\n")}
        42 => { :a => "hello\\nworld", b: nil, :c => false },
        :sym_k => SCOPED_VAL,
        label_k: [1, 2, 3],
        1..10 => "incl_range",
        1...10 => "excl_range",
        [1, *3..6, 9] => ["splat_arr", "face", 2],
        nil => "nil_key_val",
        false => "false_key_val",
        true => nil,
        "false_val" => false,
      }
    end
  RUBY

  # Reference plain evaluation under a different module name
  eval(script1.sub('module TestMod', 'module RefMod'))
  res = ph_eval(script1, 'test1.rb', 1024)
  check.('1-level script packed', res.is_a?(Array) && res[0] == 1 && res[3] < res[2], res.inspect)

  ph = TestMod::FLAT
  ref = RefMod::FLAT
  st = ph_stats(ph)
  check.('1-level is a Hash and not materialized', ph.is_a?(Hash) && Hash === ph && st[0] == false && st[3] >= 1, st.inspect)
  check.('size / length / empty? match (deduplicated dup key)', ph.size == ref.size && ph.length == ref.length && !ph.empty?)
  check.('duplicate key keeps first position and last value', ph.keys[0] == 'key_0' && ph['key_0'] == ['overridden_dup', 0])
  check.('exact key order matches', ph.keys == ref.keys)
  check.('lookup all key types (str, int, sym, label, range, splat-array, nil, bool)',
         ph[42] == ref[42] && ph[:sym_k] == 999 && ph[:label_k] == [1, 2, 3] &&
         ph[1..10] == 'incl_range' && ph[1...10] == 'excl_range' &&
         ph[[1, 3, 4, 5, 6, 9]] == ['splat_arr', 'face', 2] &&
         ph[nil] == 'nil_key_val' && ph[false] == 'false_key_val' &&
         ph[true].nil? && ph.key?(true) && ph['false_val'] == false && ph.key?('false_val'))
  check.('missing key returns nil and key? is false without touching overlay',
         ph['does_not_exist'].nil? && !ph.key?('does_not_exist') && !ph.has_key?(123456))
  check.('object identity preserved on repeat lookups and inner mutation',
         ph[42].equal?(ph[42]) && (ph[42][:added] = 77; ph[42][:added] == 77))
  ref[42][:added] = 77
  check.('string keys from literal are frozen', ph.keys[0].frozen?)
  check.('packed == plain AND plain == packed', ph == ref && ref == ph && ph.eql?(ref) && ref.eql?(ph))
  check.('hash code matches plain Hash', ph.hash == ref.hash)
  check.('plain.merge(packed) and plain.update(packed)', { :extra => 1 }.merge(ph)[:sym_k] == 999 && {}.update(ph) == ref)

  # Mutation order: update existing vs delete + reinsert
  ph['key_1'] = 'updated_in_place'
  ref['key_1'] = 'updated_in_place'
  check.('updating existing base key preserves position', ph.keys == ref.keys && ph['key_1'] == 'updated_in_place')

  old_del = ph.delete('key_2')
  ref_del = ref.delete('key_2')
  check.('delete returns old value and decrements size', old_del == ref_del && ph.size == ref.size && !ph.key?('key_2'))
  ph['key_2'] = 'reinserted_at_end'
  ref['key_2'] = 'reinserted_at_end'
  check.('delete + reinsert moves key to end', ph.keys == ref.keys && ph.keys.last == 'key_2')

  # Unfrozen string key duped+frozen on []=
  mut_k = +'mutable_key'
  ph[mut_k] = 123
  mut_k.replace('changed')
  check.('unfrozen string key duped and frozen on []=', ph['mutable_key'] == 123 && ph.keys.last.frozen?)
  ph.delete('mutable_key')

  # fetch, default, default_proc
  check.('fetch existing nil/false values do not use default', ph.fetch(true, :def).nil? && ph.fetch('false_val', :def) == false)
  check.('fetch missing with default / block / KeyError',
         ph.fetch(:missing, :fallback) == :fallback &&
         ph.fetch(:missing) { |k| "blk_#{k}" } == 'blk_missing' &&
         (begin; ph.fetch(:missing); false; rescue KeyError; true; end))
  ph.default = :def_val
  check.('default value works for missing keys, not nil values',
         ph[:no_such] == :def_val && ph[true].nil? && ph['false_val'] == false)
  ph.default_proc = proc { |h, k| h[k] = "made_#{k}" }
  check.('default_proc runs and mutates hash', ph[:auto_k] == 'made_auto_k' && ph.key?(:auto_k))
  ph.delete(:auto_k)
  ph.default = nil

  # Enumerators, each, values_at, assoc, dig
  check.('sized enumerators', ph.each.size == ph.size && ph.each_key.size == ph.size && ph.each_value.size == ph.size)
  check.('values_at / assoc / dig',
         ph.values_at(:sym_k, :nope) == [999, nil] &&
         ph.assoc(:sym_k) == [:sym_k, 999] &&
         ph.dig(42, :a) == "hello\nworld")

  # dup / clone / frozen
  d1 = ph.dup
  d1[:dup_only] = 1
  check.('dup is independent and stays packed', !ph.key?(:dup_only) && d1[:dup_only] == 1 && ph_stats(d1)[0] == false)
  f1 = ph.dup
  f1.freeze
  check.('frozen PackedHash rejects writes and allows reads + read-only fallbacks',
         f1.frozen? &&
         (begin; f1[:x] = 1; false; rescue FrozenError; true; end) &&
         (begin; f1.delete(:sym_k); false; rescue FrozenError; true; end) &&
         (begin; f1.shift; false; rescue FrozenError; true; end) &&
         f1[:sym_k] == 999 && f1.slice(:sym_k, 42) == { :sym_k => 999, 42 => ref[42] })
  f2 = f1.clone
  f3 = f1.dup
  check.('clone preserves frozen, dup does not', f2.frozen? && !f3.frozen?)

  # Marshal dump / load
  m_copy = Marshal.load(Marshal.dump(ph))
  check.('Marshal.dump / load roundtrip preserves entries and order', m_copy == ph && m_copy.keys == ph.keys)
  dp_h = ph.dup
  dp_h.default_proc = proc { 0 }
  check.('Marshal.dump with default_proc raises TypeError',
         (begin; Marshal.dump(dp_h); false; rescue TypeError; true; end))

  # Fallback methods (select, invert, shift, compare_by_identity)
  fb = ph.dup
  check.('fallback select/compact/shift materialize cleanly',
         fb.select { |k, _| k == :sym_k } == { :sym_k => 999 } &&
         ph_stats(fb)[0] == true && fb.shift == ['key_0', ['overridden_dup', 0]])
  cbi = ph.dup
  cbi.compare_by_identity
  s1 = +'id_k'
  s2 = +'id_k'
  cbi[s1] = 1
  check.('compare_by_identity works', cbi.compare_by_identity? && cbi[s1] == 1 && cbi[s2].nil?)

  # 2. 2-level nested table with aliasing + shared-defaults boot copy loop (like Paradox 227)
  actors = (0..19).map do |aid|
    inner = (1..40).map do |sid|
      if aid == 0
        "      [#{1000 + sid}] => { :word_1 => [\"common #{sid}\", \"fc\", 0] },"
      else
        "      [#{aid * 100 + sid}] => { :word_1 => [\"actor #{aid} skill #{sid} #{'x' * 90}\", \"fc#{aid}\", #{sid % 8}] },"
      end
    end.join("\n")
    "    #{aid} => {\n#{inner}\n    },"
  end.join("\n")
  script2 = <<~RUBY
    module TwoLvl
      TABLE = {
    #{actors}
      }
      TABLE[99] = TABLE[5]
    end
  RUBY
  eval(script2.sub('module TwoLvl', 'module TwoLvlRef'))
  res2 = ph_eval(script2, 'test2.rb', 1024)
  check.('2-level script packed inner hashes',
         res2.is_a?(Array) && res2[0] == 19 && TwoLvl::TABLE.class == Hash &&
         TwoLvl::TABLE[5].is_a?(HardRPGPackedHash), res2.inspect)
  check.('2-level aliasing preserves identity without unpacking',
         TwoLvl::TABLE[99].equal?(TwoLvl::TABLE[5]) && ph_stats(TwoLvl::TABLE[5])[0] == false &&
         ph_stats(TwoLvl::TABLE[5])[2] == 0)

  # Run shared-defaults copy loop on both!
  [TwoLvl::TABLE, TwoLvlRef::TABLE].each do |tbl|
    tbl[0].each do |sk, sv|
      tbl.each_key do |ak|
        next if ak == 0
        next if tbl[ak][sk]
        tbl[ak][sk] = sv
      end
    end
  end
  # Actor 1..19 should STILL be packed, with only the 40 shared entries in overlay (NOT their 40 own base entries!)
  st5 = ph_stats(TwoLvl::TABLE[5])
  check.('shared-defaults loop leaves inner hashes packed (overlay holds only shared entries)',
         st5[0] == false && st5[1] == 40 && st5[2] == 40, st5.inspect)
  check.('2-level table equals reference after shared-defaults loop (keys, order, values)',
         TwoLvl::TABLE == TwoLvlRef::TABLE &&
         (0..19).all? { |a| TwoLvl::TABLE[a].keys == TwoLvlRef::TABLE[a].keys } &&
         TwoLvl::TABLE[99].equal?(TwoLvl::TABLE[5]))

  # 3. Safety rejections: frozen_string_literal, interpolation, code keywords, chained .freeze
  bad_frozen = "# frozen_string_literal: true\nmodule Bad1; H = { 1 => 'a' }; end\n"
  bad_interp = "module Bad2; X = 1; H = { 1 => \"\#{X}\" }; end\n"
  bad_code = "module Bad3; H = { 1 => (if true then 1 end) }; end\n"
  bad_chain = "module Bad4; H = { 1 => 'a' }.freeze; end\n"
  check.('conservative scanner rejects unsafe scripts cleanly',
         ph_eval(bad_frozen, 'b1.rb', 1) == false &&
         ph_eval(bad_interp, 'b2.rb', 1) == false &&
         ph_eval(bad_code, 'b3.rb', 1) == false &&
         ph_eval(bad_chain, 'b4.rb', 1) == false)

  # 4. GC.stress torture test
  GC.stress = true
  gc_script = "module GcMod; T = { 1 => [1, 2], 'a' => { :x => 'hi' }, [3, *4..5] => 'ok' }; end\n"
  gc_res = ph_eval(gc_script, 'gc.rb', 1)
  gt = GcMod::T
  gt_ok = gc_res.is_a?(Array) && gt[1] == [1, 2] && gt['a'][:x] == 'hi' && gt[[3, 4, 5]] == 'ok'
  gt[:new_k] = +'fresh'
  gt_ok &&= gt[:new_k] == 'fresh' && gt.keys == [1, 'a', [3, 4, 5], :new_k] && gt.dup == gt
  GC.stress = false
  check.('GC.stress passes creation, lookup, mutation, keys, dup', gt_ok)

  ph_reset
end

abort "#{failures} failed" if failures > 0
puts 'all passed'
