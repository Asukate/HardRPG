# Compares binding/big-marshal.h with Marshal.load on the PC's Ruby.
#   ruby tests/big-marshal.rb [data files...]
# Builds the reader as a small extension. Without arguments it uses data made here.
require 'rbconfig'
require 'tmpdir'
require 'zlib'
$VERBOSE = nil

ROOT = File.expand_path('..', __dir__)
SOURCE = <<~CPP
  #include <algorithm>
  #include <cmath>
  #include "big-marshal.h"
  struct In { FILE *f; };
  static size_t in(void *a, void *to, size_t n) { return fread(to, 1, n, static_cast<In *>(a)->f); }
  static VALUE run(VALUE a) { return reinterpret_cast<BigMarshal::Reader *>(a)->read(); }
  static VALUE load(VALUE, VALUE path, VALUE pack) {
      In i = {fopen(StringValueCStr(path), "rb")};
      BigMarshal::Reader *r = new BigMarshal::Reader;
      r->readFunc = in; r->readArg = &i;
      r->packLists = RTEST(pack) && BigMarshal::prepareEventClass();
      r->packAnims = RTEST(pack) && BigMarshal::prepareAnimClass();
      int state = 0;
      VALUE v = rb_protect(run, reinterpret_cast<VALUE>(r), &state);
      fclose(i.f);
      VALUE lists = UINT2NUM(r->stats.packedLists), objects = UINT2NUM(r->stats.packedObjects);
      delete r;
      if (state) { rb_set_errinfo(Qnil); return ID2SYM(rb_intern("raised")); }
      if (v == Qundef) return ID2SYM(rb_intern("unsupported"));
      return rb_ary_new_from_args(3, v, lists, objects);
  }
  static VALUE set_lru(VALUE, VALUE enabled, VALUE limit) {
      BigMarshal::repackEnabled = RTEST(enabled);
      BigMarshal::maxUnpackedEvents = NUM2LONG(limit);
      BigMarshal::maxUnpackedAnims = NUM2LONG(limit);
      BigMarshal::repackedCount = 0;
      BigMarshal::evictedAnimCount = 0;
      BigMarshal::clearLru();
      return Qnil;
  }
  static VALUE evicted_anim_count(VALUE) { return ULONG2NUM(BigMarshal::evictedAnimCount); }
  static long testFrame = 0;
  static VALUE set_frame(VALUE, VALUE n) {
      BigMarshal::frameNumber = NIL_P(n) ? nullptr : +[] { return testFrame; };
      if (!NIL_P(n)) testFrame = NUM2LONG(n);
      return n;
  }
  static VALUE repacked_count(VALUE) { return ULONG2NUM(BigMarshal::repackedCount); }
  struct DumpArg { BigMarshal::Writer *w; VALUE obj; VALUE port; bool ok; };
  static VALUE dump_run(VALUE a) {
      DumpArg *d = reinterpret_cast<DumpArg *>(a);
      d->ok = d->w->dump(d->obj, d->port);
      return Qnil;
  }
  static VALUE bm_dump(VALUE, VALUE obj, VALUE port, VALUE min_obj) {
      BigMarshal::Writer *w = new BigMarshal::Writer;
      w->minObjects = NUM2SIZET(min_obj);
      DumpArg arg{w, obj, port, false};
      int state = 0;
      rb_protect(dump_run, reinterpret_cast<VALUE>(&arg), &state);
      VALUE res = rb_ary_new_from_args(4, arg.ok ? Qtrue : Qfalse,
                                       SIZET2NUM(w->totalLinkable),
                                       SIZET2NUM(w->sharedCount),
                                       SIZET2NUM(w->bytesWritten));
      delete w;
      if (state)
          rb_jump_tag(state);
      return res;
  }
  extern "C" void Init_bm() {
      rb_define_global_function("bm_load", RUBY_METHOD_FUNC(load), 2);
      rb_define_global_function("bm_set_lru", RUBY_METHOD_FUNC(set_lru), 2);
      rb_define_global_function("bm_repacked_count", RUBY_METHOD_FUNC(repacked_count), 0);
      rb_define_global_function("bm_evicted_anim_count", RUBY_METHOD_FUNC(evicted_anim_count), 0);
      rb_define_global_function("bm_frame", RUBY_METHOD_FUNC(set_frame), 1);
      rb_define_global_function("bm_dump", RUBY_METHOD_FUNC(bm_dump), 3);
  }
CPP

module RPG
  class EventCommand; attr_accessor :code, :indent, :parameters
    def initialize(c, i, p) @code, @indent, @parameters = c, i, p end end
  class CommonEvent
    def initialize; @id = 0; @list = []; end
    def autorun?; @trigger == 1; end
    def parallel?; @trigger == 2; end
    attr_accessor :id, :name, :trigger, :switch_id, :list
  end
end
class Table; attr_reader :s
  def self._load(s) t = allocate; t.instance_variable_set(:@s, s); t end
  def _dump(_) @s end end
Color = Class.new(Table); Tone = Class.new(Table)
class PBAnimation < Array
  attr_accessor :id, :name, :graphic, :hue, :position, :speed
  attr_reader :array, :timing
  def initialize(frames = 0)
    @array = Array.new(frames) { |f| Array.new(4) { |c| [f, c, 1.5, nil] } }
    @timing = []
    @name = ''
    @graphic = 'Test.png'
    @id = 0
    @hue = 0
    @position = 2
  end
  def length; @array.length; end
  def size; @array.size; end
  def each(&b); @array.each(&b); end
  def [](i); @array[i]; end
  def []=(i, v); @array[i] = v; end
  def resize(n); @array.fill(nil, @array.size...n); @array.slice!(n..-1) if @array.size > n; end
  def addFrame; @array << []; end
end
class PBAnimations < Array
  attr_reader :array
  attr_accessor :selected
  def initialize(list = [])
    @array = list
    @selected = 0
  end
  def [](i); @array[i]; end
  def length; @array.length; end
end

# The engine's Marshal.load makes binary strings UTF-8.
class << Marshal
  alias plain_load load
  UTF8 = ->(o) { o.is_a?(String) && !o.frozen? && o.encoding == Encoding::BINARY ? o.force_encoding('UTF-8') : o }
  def load(s) plain_load(s, UTF8) end
end

def reference(bytes)
  Marshal.load(bytes)
rescue ArgumentError => e
  raise unless e.message =~ /undefined class\/module (\S+)/
  m = Object
  $1.sub(/::$/, '').split('::').each { |p| m = m.const_defined?(p, false) ? m.const_get(p) : m.const_set(p, Class.new) }
  retry
end

# Same classes, values, encodings, order and sharing between objects.
def same(a, b)
  pairs = {}.compare_by_identity
  todo = [[a, b, 'root']]
  until todo.empty?
    a, b, at = todo.pop
    return "#{at}: #{a.class} / #{b.class}" unless a.class == b.class
    case a
    when Integer, Symbol, nil, true, false then return "#{at}: #{a} / #{b}" unless a == b
    when Float then return "#{at}: #{a} / #{b}" unless [a].pack('G') == [b].pack('G')
    else
      if pairs.key?(a)
        return "#{at}: shared differently" unless pairs[a].equal?(b)
        next
      end
      pairs[a] = b
      case a
      when String then return "#{at}: #{a.inspect[0, 60]} / #{b.inspect[0, 60]}" unless a == b && a.encoding == b.encoding && a.frozen? == b.frozen?
      when Array
        if a.class == Array
          return "#{at}: size" unless a.size == b.size
          a.each_index { |i| todo << [a[i], b[i], at] }
        else
          return "#{at}: size" unless a.length == b.length
          if b.is_a?(PBAnimation)
            a_arr = a.instance_variable_get(:@array)
            b_arr = b.array
            todo << [a_arr, b_arr, "#{a.class}@array"]
            iv = a.instance_variables.reject { |i| i == :@array }
            biv = b.instance_variables.reject { |i| i == :@array }
            return "#{at}: #{a.class} variables #{iv} / #{biv}" unless iv.sort == biv.sort
            iv.each { |i| todo << [a.instance_variable_get(i), b.instance_variable_get(i), "#{a.class}#{i}"] }
          else
            iv = a.instance_variables
            biv = b.instance_variables.reject { |i| i.to_s.start_with?('__hrpg_') }
            return "#{at}: #{a.class} variables #{iv} / #{biv}" unless iv.sort == biv.sort
            iv.each { |i| todo << [a.instance_variable_get(i), b.instance_variable_get(i), "#{a.class}#{i}"] }
          end
        end
      when Hash
        return "#{at}: keys" unless a.size == b.size
        a.to_a.zip(b.to_a) { |(k, v), (l, w)| todo << [k, l, at] << [v, w, at] }
        todo << [a.default, b.default, at]
      else
        b.list if b.is_a?(RPG::CommonEvent)
        iv = a.instance_variables
        return "#{at}: #{a.class} variables #{iv} / #{b.instance_variables}" unless iv.sort == b.instance_variables.sort
        iv.each { |i| todo << [a.instance_variable_get(i), b.instance_variable_get(i), "#{a.class}#{i}"] }
      end
    end
  end
  nil
end

def event(id, commands)
  e = RPG::CommonEvent.new
  e.id = id; e.name = "イベント#{id}"; e.trigger = id % 3; e.switch_id = 1
  route = +'shared inside one list'
  e.list = Array.new(commands) { |i|
    RPG::EventCommand.new(i, 0, ["text #{i % 7} 長いテキストの行です", i * 40_000, -i * 300, 0.5 * i, nil, true, :sym, route, { 1 => +'x' }, Color._load([i].pack('E')), 0.1, 'b'.b]) }
  e
end
twice = +'one string used twice in the file'
sample = { common_events: [nil] + (1..40).map { |i| event(i, i) }, a: [twice, twice, 'x' * 70_000, 1.0 / 3, -1.0 / 0, 0.0 / 0, -0.0],
           b: Hash.new(5).merge!('key' => twice, 2 => [[], {}]), ints: [0, 1, 122, 123, 255, 256, 65_535, 65_536, -1, -123, -124, -256, -257, 2**30 - 1, -2**30],
           enc: ['日本'.encode('Shift_JIS'), 'ascii'.dup.force_encoding('US-ASCII'), "\xff\x00".b], t: Table._load('abc' * 9), last: event(99, 12) }
crossing = [event(1, 20), nil]
crossing[1] = crossing[0].list[3]
outward = [+'outer', event(1, 20)]
outward[1].list[4].parameters << outward[0]

failures = 0
check = lambda { |label, ok, note = ''| failures += 1 unless ok; puts "#{ok ? 'ok  ' : 'FAIL'} #{label} #{note}" }
Dir.mktmpdir do |dir|
  File.write("#{dir}/bm.cpp", SOURCE)
  c = RbConfig::CONFIG
  system(*%W[g++ -std=c++14 -O1 -g -w -shared -fPIC -I#{ROOT}/binding -I#{c['rubyhdrdir']} -I#{c['rubyarchhdrdir']} #{dir}/bm.cpp -o #{dir}/bm.so -lz]) or abort 'compile failed'
  require "#{dir}/bm.so"
  files = ARGV.dup
  { 'sample' => sample }.each { |n, d| File.binwrite("#{dir}/#{n}", Marshal.dump(d)); files.unshift("#{dir}/#{n}") }
  # RGSS3's Ruby 1.9 writes the low bits of a float after the rounded text.
  floats = ["0.050000000000000003\0\x99\x9a", "-0.10000000000000001\0\x99\x9a", '1.5', "0.29999999999999999\0\x33\x33", "2.2000000000000002\0\x01"].map(&:b)
  File.binwrite("#{dir}/floats", "\4\b[".b + (floats.size + 5).chr + floats.map { |t| 'f'.b + (t.bytesize + 5).chr + t }.join)
  g, = bm_load("#{dir}/floats", false)
  check.('floats with mantissa bytes', g.is_a?(Array) && g.map { |x| [x].pack('G') } == Marshal.load(File.binread("#{dir}/floats")).map { |x| [x].pack('G') }, g.inspect)
  files.each do |f|
    bytes = File.binread(f)
    want = reference(bytes)
    [false, true].each do |pack|
      got, lists, objects = bm_load(f, pack)
      next check.("#{File.basename(f)} pack=#{pack}", false, got) unless lists
      difference = same(want, got)
      check.("#{File.basename(f)} pack=#{pack}", difference.nil? && (pack ? lists > 0 : lists.zero?), difference || "#{lists} lists, #{objects} objects packed")
      got = nil
    end
  end
  GC.stress = true
  small = "#{dir}/small"
  File.binwrite(small, Marshal.dump([event(1, 9), twice, twice]))
  got, = bm_load(small, true)
  GC.stress = false
  check.('collector running at every allocation', got && same(Marshal.load(File.binread(small)), got).nil?)
  { 'link into a list' => crossing, 'link out of a list' => outward, 'range' => [1..2], 'regexp' => [/abc/] }.each do |n, d|
    File.binwrite(small, Marshal.dump(d))
    check.("#{n} is left to Marshal", bm_load(small, true) == :unsupported)
  end
  # Big integers (31-bit boundary + huge positive/negative + shared) load identically in BigMarshal::Reader.
  big_i = 1 << 80
  bigs = [2**30, -2**30 - 1, big_i, big_i, -(1 << 95) + 12345, 1 << 128]
  File.binwrite(small, Marshal.dump(bigs))
  got_big, = bm_load(small, true)
  check.('big integers load identically', got_big == bigs && same(bigs, got_big).nil?)
  # BigMarshal::Writer: streaming dump matches MRI Marshal semantics (values, encodings, sharing, cycles, bignums, floats, _dump).
  require 'stringio'
  dump_sample = Marshal.load(Marshal.dump(sample))
  dump_sample[:bigs] = [0x3fffffff, 0x40000000, -0x40000000, -0x40000001, big_i, big_i, -(1 << 95) + 7]
  dump_sample[:utf8_sym] = { :"日本語" => :"日本語", :"αβ" => 1.5, :floats => [1.5, 1.5, 1e300, 1e300, -0.0, 0.0 / 0, 1.0 / 0, -1.0 / 0] }
  cyc = []
  cyc << cyc << dump_sample[:a][0]
  dump_sample[:cycle] = cyc
  sio = StringIO.new(''.b)
  ok_d, n_obj, n_sh, n_bytes = bm_dump(dump_sample, sio, 1)
  round = Marshal.load(sio.string)
  diff_d = same(dump_sample, round)
  check.('BigMarshal::Writer round-trips sample + bignums + cycles + encodings',
         ok_d && diff_d.nil? && n_bytes == sio.string.bytesize && round[:cycle][0].equal?(round[:cycle]) && round[:cycle][1].equal?(round[:a][0]),
         diff_d || "objs=#{n_obj} shared=#{n_sh} bytes=#{n_bytes}")
  # Streaming dump -> BigMarshal::Reader round-trip (DataEx boot #1 -> boot #2 path with packed CommonEvents!).
  dumped_path = "#{dir}/streamed_ex.bin"
  packed_sample = bm_load("#{dir}/sample", true)[0]
  packed_sample[:bigs] = bigs
  File.open(dumped_path, 'wb') { |f| ok_d2, = bm_dump(packed_sample, f, 1); check.('Writer dumps packed CommonEvents', ok_d2) }
  reloaded, = bm_load(dumped_path, true)
  still_packed = reloaded[:common_events].compact.count { |ev| ev.instance_variable_get(:@list).nil? }
  ref_sample = Marshal.load(Marshal.dump(sample))
  check.('Reader reloads Writer output with CommonEvents still packed', still_packed > 0 && same(ref_sample, reloaded.reject { |k, _| k == :bigs }).nil? && reloaded[:bigs] == bigs, "still_packed=#{still_packed} #{same(ref_sample, reloaded.reject { |k, _| k == :bigs })}")
  # Unsupported types and small graphs fall back cleanly with zero bytes written.
  [ [1..2], [/rx/], [Hash.new { |h, k| k }], [{ a: 1 }.compare_by_identity], [Struct.new(:x).new(1)] ].each_with_index do |bad, idx|
    sink = StringIO.new(''.b)
    ok_bad, = bm_dump(bad, sink, 1)
    check.("Writer fallback case #{idx} writes zero bytes", !ok_bad && sink.string.empty?)
  end
  sink_small = StringIO.new(''.b)
  ok_small, = bm_dump([1, 'a', 'b'], sink_small, 100)
  check.('Writer skips graphs below minObjects', !ok_small && sink_small.string.empty?)
  # GC.stress during BigMarshal::Writer (including _dump callbacks).
  gc_in = [event(1, 10), Table._load('xyz' * 5), twice, twice, 1 << 70]
  GC.stress = true
  sio_gc = StringIO.new(''.b)
  ok_gc, = bm_dump(gc_in, sio_gc, 1)
  GC.stress = false
  diff_gc = same(Marshal.load(Marshal.dump(gc_in)), Marshal.load(sio_gc.string))
  check.('Writer under GC.stress', ok_gc && diff_gc.nil?, diff_gc.to_s)
  whole = Marshal.dump(sample)
  File.binwrite(small, whole[0, whole.size / 2])
  check.('truncated file is left to Marshal', %i[unsupported raised].include?(bm_load(small, true)))
  File.binwrite(small, Marshal.dump([event(1, 20)]))
  e = bm_load(small, true)[0][0]
  copy = Marshal.load(Marshal.dump(e))
  check.('a packed event survives dump and load', copy.list.size == 20)
  e.list = []
  check.('list= replaces a packed list', e.list == [])
  # Regression (#134): an event unpacked via LRU has @list=[...] followed by __hrpg_packed_list=nil.
  # Dumping and reloading through BigMarshal::Reader must NOT let the trailing nil ivar clobber the freshly packed list!
  bm_set_lru(true, 4)
  ev_unp = bm_load(small, true)[0][0]
  ev_unp.list # unpacks: @list=[...], __hrpg_packed_list=nil
  re_path = "#{dir}/unpacked_reloaded.bin"
  File.open(re_path, 'wb') { |f| bm_dump([ev_unp], f, 1) }
  re_ev = bm_load(re_path, true)[0][0]
  check.('reloading an unpacked packed-origin event preserves its list',
         re_ev.list.is_a?(Array) && re_ev.list.size == 20 && re_ev.list[0].code == 0,
         "got=#{re_ev.list.class}")
  File.binwrite(re_path, Marshal.dump([ev_unp]))
  re_ev2 = bm_load(re_path, true)[0][0]
  check.('reloading MRI-dumped unpacked packed-origin event preserves its list',
         re_ev2.list.is_a?(Array) && re_ev2.list.size == 20 && re_ev2.list[0].code == 0,
         "got=#{re_ev2.list.class}")
  # LRU re-packing: mutating many events keeps only maxUnpacked unpacked and preserves every mutation.
  bm_set_lru(true, 4)
  many = (1..20).map { |i| event(i, 12) }
  lru_file = "#{dir}/lru20"
  File.binwrite(lru_file, Marshal.dump(many))
  ev20 = bm_load(lru_file, true)[0]
  ev20.each do |ev|
    ev.list.unshift(RPG::EventCommand.new(999, 0, [ev.id]))
  end
  live_after = ev20.count { |ev| !ev.instance_variable_get(:@list).nil? }
  check.('LRU caps unpacked events during full scan', live_after == 4 && bm_repacked_count == 16, "live=#{live_after} repacked=#{bm_repacked_count}")
  # Re-read every event and verify the unshifted marker and original commands survived repack!
  ok_mut = ev20.all? { |ev| ev.list.size == 13 && ev.list[0].code == 999 && ev.list[0].parameters == [ev.id] && ev.list[1].code == 0 }
  check.('mutations survive LRU repack and unpack', ok_mut)
  # MRU touch keeps a frequently-read event unpacked across other reads.
  hot = ev20[0]
  hot_list = hot.list
  (1..10).each { |i| hot.list; ev20[i].list }
  check.('MRU touch keeps hot event unpacked with same identity', hot.list.equal?(hot_list))
  # Parallel events: more of them than the cap run on every frame. They are packed once more, then stay.
  bm_set_lru(true, 4)
  run = bm_load(lru_file, true)[0]
  bm_frame(100)
  3.times { run.each(&:list) } # a loader's scans: no frame passes
  scans = bm_repacked_count
  check.('scans while loading keep packing', scans == 56, scans.to_s)
  60.times { |f| bm_frame(200 + f * 3); run.each(&:list) }
  after = bm_repacked_count
  check.('events that run on every frame stay unpacked', after - scans <= 20 && run.all? { |ev| ev.list.equal?(ev.list) }, "#{after - scans} packed again")
  120.times { |f| bm_frame(400 + f); run.each(&:list) }
  check.('and nothing is packed from then on', bm_repacked_count == after)
  check.('their lists are whole', run.each_with_index.all? { |ev, i| ev.list.size == 12 && ev.id == i + 1 && ev.list[11].code == 11 })
  bm_frame(nil)
  # Un-marshalable object inside a list: leaves that event unpacked instead of raising.
  ev20[0].list << proc {}
  (1..10).each { |i| ev20[i].list }
  check.('un-marshalable element leaves event unpacked without raising', !ev20[0].instance_variable_get(:@list).nil? && ev20[0].list.last.is_a?(Proc))
  # Off switch disables re-packing.
  bm_set_lru(false, 4)
  ev20b = bm_load(lru_file, true)[0]
  ev20b.each { |ev| ev.list }
  check.('repack off switch keeps all events unpacked', bm_repacked_count == 0 && ev20b.all? { |ev| !ev.instance_variable_get(:@list).nil? })
  # GC.stress during LRU eviction and re-packing.
  bm_set_lru(true, 2)
  ev_gc = bm_load(lru_file, true)[0]
  GC.stress = true
  ev_gc[0, 6].each { |ev| ev.list.unshift(RPG::EventCommand.new(999, 0, [ev.id])) }
  GC.stress = false
  check.('GC.stress during LRU repack', bm_repacked_count >= 4 && ev_gc[0].list[0].code == 999 && ev_gc[0].list[0].parameters == [1])
  bm_set_lru(true, 48)
  HardRPGNative = Module.new
  HardRPGNative::OBJ_HOOK = Module.new
  RPG::CommonEvent.include(HardRPGNative::OBJ_HOOK) # as binding/native-events.cpp does
  check.('events stay packed with the engine\'s own module', bm_load(small, true)[1] == 1)
  # What a game's own scripts add to the class. They may read @list directly.
  RPG::CommonEvent.class_eval do
    def comment; @list.first; end
    def scene(a, k: 1) @scene ||= [@list.size, a, k, yield] end
    alias old_list list
    attr_reader :extra
    def secret; @list.size; end
    def guarded; @list.size; end
    private :secret
    protected :guarded
    def indirect; secret; end
  end
  packed = -> { bm_load(small, true) }
  plain = Marshal.load(File.binread(small))[0]
  check.('events stay packed when a game adds methods', packed.()[1] == 1 && packed.()[0][0].instance_variable_get(:@list).nil?)
  check.('a game method that reads @list gets it', packed.()[0][0].comment.code == plain.comment.code)
  check.('arguments, keywords and block reach it', packed.()[0][0].scene(5, k: 7) { 9 } == [20, 5, 7, 9])
  check.('an alias of list made before', packed.()[0][0].old_list.size == 20)
  check.('a private method called by another', packed.()[0][0].indirect == 20)
  hidden = %i[secret guarded].map { |m| begin; packed.()[0][0].public_send(m); rescue NoMethodError; :hidden end }
  check.('private and protected stay so', hidden == %i[hidden hidden])
  e = packed.()[0][0]
  check.('list keeps its identity and changes', e.list.equal?(e.list) && (e.list << 1; e.list.size == 21) && e.comment.equal?(e.list[0]))
  check.('prepared once, however many files', packed.() && RPG::CommonEvent.ancestors.count { |m| m.name.nil? } == 1)
  RPG::CommonEvent.class_eval { def later; @list.size; end }
  check.('a method added between two files', packed.()[0][0].later == 20)
  Marshal.load(Marshal.dump(packed.()[0][0])).comment.code == plain.comment.code or check.('dump with game methods', false)
  copy = RPG::CommonEvent
  RPG.send(:remove_const, :CommonEvent)
  class RPG::CommonEvent; attr_accessor :id, :name, :trigger, :switch_id, :list; include Module.new { def first; @list[0]; end }; end
  check.("a game's module mixed in: nothing is packed", bm_load(small, true)[1].zero?)
  RPG.send(:remove_const, :CommonEvent)
  RPG::CommonEvent = copy
  RPG::CommonEvent.class_eval { def list; @list.reverse; end }
  check.("a game's own list is left alone", bm_load(small, true)[1].zero? && plain.list[0].code == 19)

  # PBAnimations / PBAnimation lazy packing & LRU eviction
  bm_set_lru(true, 4)
  anims_src = ::PBAnimations.new((0...15).map { |i| a = ::PBAnimation.new(6 + (i % 5)); a.id = i; a.name = "Move:#{i}"; a })
  anims_path = "#{dir}/pkmn_anims.rxdata"
  File.binwrite(anims_path, Marshal.dump(anims_src))
  loaded_anims, packed_n, packed_objs = bm_load(anims_path, true)
  check.('PBAnimations packs all PBAnimation#@array',
         loaded_anims.is_a?(::PBAnimations) && packed_n == 15 && packed_objs > 100,
         "packed=#{packed_n} objs=#{packed_objs}")
  check.('PBAnimation metadata and length work without unpacking',
         loaded_anims.array.all? { |a| !a.instance_variable_get(:@array).is_a?(Array) && a.length == 6 + (a.id % 5) && a.name == "Move:#{a.id}" })
  # Read all 15 animations -> LRU cap of 4 evicts 11 at zero cost while keeping exact frame data.
  all_match = (0...15).all? do |i|
    a = loaded_anims[i]
    a[0][0] == [0, 0, 1.5, nil] && a[a.length - 1][0] == [a.length - 1, 0, 1.5, nil]
  end
  live_anims = loaded_anims.array.count { |a| a.instance_variable_get(:@array).is_a?(Array) }
  check.('PBAnimation LRU caps live unpacked animations and preserves frames',
         all_match && live_anims == 4 && bm_evicted_anim_count == 11,
         "match=#{all_match} live=#{live_anims} evicted=#{bm_evicted_anim_count}")
  # Re-accessing an evicted animation unpacks it cleanly again.
  check.('evicted PBAnimation unpacks cleanly on second read', loaded_anims[0][2][0] == [2, 0, 1.5, nil])
  # Mutator detaches from packed copy so edits are never lost across LRU eviction.
  loaded_anims[1][0] = [:edited]
  (2...15).each { |i| loaded_anims[i][0] }
  check.('mutated PBAnimation stays live and retains edit',
         loaded_anims[1].instance_variable_get(:@array).is_a?(Array) && loaded_anims[1][0] == [:edited])

  # Everything a game can see is as with plain Marshal, whatever is packed at that moment.
  fresh = -> { bm_set_lru(true, 4); bm_load(anims_path, true)[0] }
  bytes = File.binread(anims_path)
  read_some = lambda { |list, n| n.times { |i| list[i * 7 % 15][0] }; list }
  [0, 1, 3, 9, 15].each { |n| check.("written back after #{n} reads: the same bytes", Marshal.dump(read_some.(fresh.(), n)) == bytes) }
  check.('one animation written alone, or inside a save', begin
    list = fresh.()
    plain = Marshal.plain_load(bytes)
    Marshal.dump(list[3]) == Marshal.dump(plain[3]) && Marshal.dump({ save: [1, [list[4]]] }) == Marshal.dump({ save: [1, [plain[4]]] })
  end)
  check.('no extra variables', fresh.()[2].instance_variables.sort == anims_src[2].instance_variables.sort)
  check.('a cel taken out and changed is kept', begin
    list = fresh.()
    cel = list[0][2][1]
    cel[0] = 77
    list[1][0][0] << 'more'
    list[2][1].pop
    (3...15).each { |i| list[i][0] }
    list[0][2][1].equal?(cel) && cel[0] == 77 && list[1][0][0].last == 'more' && list[2][1].size == 3
  end)
  check.('a text inside a cel changed in place is kept', begin
    src = ::PBAnimations.new((0...15).map { |i| a = ::PBAnimation.new(2); a[0][0] = [+'file', i]; a })
    File.binwrite("#{dir}/texts", Marshal.dump(src))
    bm_set_lru(true, 4)
    list = bm_load("#{dir}/texts", true)[0]
    list[0][0][0][0] << '!'
    (1...15).each { |i| list[i][0] }
    list[0][0][0][0] == 'file!'
  end)
  check.('array, addFrame, resize and delete_at change the animation for good', begin
    list = fresh.()
    n = list[0].length
    list[0].array.pop
    list[1].addFrame
    list[2].resize(2)
    (3...15).each { |i| list[i][0] }
    [list[0].length, list[1].length, list[2].length] == [n - 1, 8, 2]
  end)
  check.('dup and clone share the frames, packed or not', begin
    list = fresh.()
    list[1][0]
    copies = [list[0].dup, list[1].clone]
    (2...15).each { |i| list[i][0] }
    copies[0][0][0][0] = :a
    copies[1][0][0][0] = :b
    list[0][0][0][0] == :a && list[1][0][0][0] == :b && copies[0].array.equal?(list[0].array)
  end)
  check.('each goes on while others push it out', begin
    list = fresh.()
    seen = []
    list[0].each { |f| seen << f[0]; (1...15).each { |i| list[i][0] } }
    seen == anims_src[0].array.map { |f| f[0] }
  end)
  check.('a frozen animation can be read', begin
    a = fresh.()[5].freeze
    a[0] == anims_src[5][0] && a.length == anims_src[5].length
  end)
  check.('GC.stress while reading and writing back', begin
    list = fresh.()
    GC.stress = true
    6.times { |i| list[i][0] }
    d = Marshal.dump(list[7])
    GC.stress = false
    d == Marshal.dump(anims_src[7]) && (0...6).all? { |i| list[i].array == anims_src[i].array }
  end)
end
abort "#{failures} failed" if failures > 0
puts 'all passed'
