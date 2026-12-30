# Runs binding/script-text.h on the PC's Ruby: ruby tests/script-text.rb
require 'rbconfig'
require 'tmpdir'
require 'zlib'
$VERBOSE = nil

ROOT = File.expand_path('..', __dir__)
SOURCE = <<~CPP
  #include "script-text.h"
  static VALUE begin(VALUE, VALUE a) {
      ScriptText::begin(a);
      for (long i = 0; i < RARRAY_LEN(a); ++i) /* as the engine does, only for real entries */
          if (RB_TYPE_P(rb_ary_entry(a, i), T_ARRAY)) ScriptText::remember(i, rb_ary_entry(rb_ary_entry(a, i), 3));
      return Qnil;
  }
  static VALUE drop(VALUE, VALUE n) { ScriptText::finished = NUM2LONG(n); return SIZET2NUM(ScriptText::drop()); }
  static VALUE tick(VALUE) { ScriptText::tick(); return Qnil; }
  static VALUE last(VALUE) { return LONG2NUM(ScriptText::lastWithCode()); }
  static VALUE restore(VALUE) { ScriptText::restore(); return Qnil; }
  extern "C" void Init_st() {
      rb_define_global_function("st_begin", RUBY_METHOD_FUNC(begin), 1);
      rb_define_global_function("st_drop", RUBY_METHOD_FUNC(drop), 1);
      rb_define_global_function("st_tick", RUBY_METHOD_FUNC(tick), 0);
      rb_define_global_function("st_last", RUBY_METHOD_FUNC(last), 0);
      rb_define_global_function("st_restore", RUBY_METHOD_FUNC(restore), 0);
  }
CPP
TEXTS = ["class A\n  def x; 1; end\nend\r\n" * 50, "# 日本語のコメント\nB = 1\n" * 90, '', "C = 3\0left out", "rgss_main { }\n", "# end\n \r\n"]
def pack(texts = TEXTS)
  texts.each_with_index.map { |t, i| [i, "s#{i}", Zlib::Deflate.deflate(t), t.b[/\A[^\0]*/n].force_encoding('UTF-8')] }
end
failures = 0
check = lambda { |label, ok| failures += 1 unless ok; puts "#{ok ? 'ok  ' : 'FAIL'} #{label}" }
Dir.mktmpdir do |dir|
  File.write("#{dir}/st.cpp", SOURCE)
  c = RbConfig::CONFIG
  system(*%W[g++ -std=c++14 -O1 -g -w -shared -fPIC -I#{ROOT}/binding -I#{c['rubyhdrdir']} -I#{c['rubyarchhdrdir']} #{dir}/st.cpp -o #{dir}/st.so -lz]) or abort 'compile failed'
  require "#{dir}/st.so"
  want = pack.map { |s| s[3] }
  a = pack
  st_begin(a)
  check.('$RGSS_SCRIPTS is the array', $RGSS_SCRIPTS.equal?(a))
  check.('the last section with code', st_last == 4)
  bytes = st_drop(4)
  check.('text before Main is dropped, Main stays', a.map { |s| s[3] } == ['', '', '', '', want[4], want[5]] && bytes == want[0, 4].sum(&:bytesize))
  check.('names and packed text stay', a.map { |s| s[0, 3] } == pack.map { |s| s[0, 3] })
  want_crc = want.reduce(0) { |c, s| Zlib.crc32(s, c) }
  want_bytes = want.sum(&:bytesize)
  check.('signature matches restored CRC and byte count without restoring',
         HardRPGScriptText.signature == [want_crc, want_bytes] && a[0][3] == '' && a[1][3] == '')
  check.('signature worked out once per script list', HardRPGScriptText.signature.equal?(HardRPGScriptText.signature))
  s1 = HardRPGScriptText.section(1)
  check.('single-section read inflates only that section without restoring others',
         s1 == want[1] && s1.encoding == Encoding::UTF_8 && a[0][3] == '' && a[1][3] == '' && a[3][3] == '')
  check.('single-section read returns undropped section directly', HardRPGScriptText.section(4) == want[4])
  check.('single-section read handles out-of-range index', HardRPGScriptText.section(-1).nil? && HardRPGScriptText.section(99).nil?)
  GC.stress = true
  read = $RGSS_SCRIPTS
  GC.stress = false
  check.('a read brings every text back', read.equal?(a) && a.map { |s| s[3] } == want)
  check.('as UTF-8, not frozen', a.all? { |s| s[3].encoding == Encoding::UTF_8 && !s[3].frozen? })
  119.times { st_tick }
  check.('it stays for a while after a read', a[0][3] == want[0])
  3.times { st_tick }
  check.('then goes again', a[0][3] == '')
  $RGSS_SCRIPTS
  a[1][3] += "D = 4\n"
  a[0][3] << '#'
  st_drop(4)
  check.('changed text is kept', a[1][3] == want[1] + "D = 4\n" && a[0][3] == want[0] + '#')
  st_restore
  200.times { $RGSS_SCRIPTS; 130.times { st_tick } }
  $RGSS_SCRIPTS
  400.times { st_tick }
  check.('text that something keeps asking for stays', a[3][3] == want[3])

  st_begin(a = pack)
  st_drop(4)
  a[0][2] = ''
  a[1][3] = 'mine'
  $RGSS_SCRIPTS
  check.('removed packed text gives an empty text', a[0][3] == '')
  check.('text the game put there is not replaced', a[1][3] == 'mine')
  st_begin(a = pack)
  st_drop(2)
  check.('sections that have not run keep their text', a[3][3] == want[3] && a[1][3] == '')
  $RGSS_SCRIPTS = other = [1]
  check.('a game may assign the variable', $RGSS_SCRIPTS.equal?(other) && a[0][3] == '' && st_drop(4).zero?)
  $RGSS_SCRIPTS = a
  check.('and put it back', $RGSS_SCRIPTS[0][3] == want[0])
  st_begin([[0, 'x', '', ''], nil])
  check.('empty sections', st_last == -1 && st_drop(2).zero?)
end
abort "#{failures} failed" if failures > 0
puts 'all passed'
