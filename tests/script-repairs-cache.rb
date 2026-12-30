# The kept script repairs (HardRPGScriptRepairs, launcher/legacy_ruby_compat.rb) must give a second
# start exactly the text the repairs give, for other scripts look again, and survive a damaged file.
# Extra arguments: Scripts files of real games to check the same way.
require 'tmpdir'
require 'zlib'
ace = ENV['RGSS'] == '3'
Kernel.singleton_class.send(:define_method, :rgss_main) {} if ace
Graphics = Module.new unless defined?(Graphics)
$RGSS_SCRIPTS = nil
require_relative '../launcher/legacy_ruby_compat'

def check(name, ok)
  raise "FAILED: #{name}" unless ok
  puts "ok #{name}"
end

# Every text the repairs' result depends on, in the order they are written.
source = File.read(File.join(__dir__, '../launcher/legacy_ruby_compat.rb'))
repairs = %w[LegacyErrinfo ToplevelClassVars SpacedCall LoneSplat FixnumNames].map do |name|
  source[/^module HardRPG#{name}\n.*?^end\n/m] or raise name
end
repairs << source[/^    def repair\(scripts\)\n.*?^    end\n/m]
digest = Zlib.crc32(repairs.join)
KNOWN = { 1 => 88048182 }.freeze
check("the repairs' text is version #{HardRPGScriptRepairs::VERSION}'s (now #{digest}: raise VERSION when a result can change)",
      KNOWN[HardRPGScriptRepairs::VERSION] == digest)

def fresh(texts) = texts.each_with_index.map { |t, i| [i, "s#{i}", '', t.dup] }
def same?(a, b) = a.map { |s| [s[3].b, s[3].encoding] } == b.map { |s| [s[3].b, s[3].encoding] }

def cycle(name, texts)
  Dir.mktmpdir do |dir|
    $hardrpg_script_repairs_cache = File.join(dir, 'cache', 'repairs')
    plain = fresh(texts)
    HardRPGScriptRepairs.repair(plain)
    first = fresh(texts)
    HardRPGScriptRepairs.apply(first)
    check("#{name}: first start as before", same?(first, plain) && HardRPGScriptRepairs.status.start_with?('looked'))
    second = fresh(texts)
    kept = second.map { |s| s[3] }
    HardRPGScriptRepairs.apply(second)
    check("#{name}: second start the same, #{HardRPGScriptRepairs.status}",
          same?(second, plain) && HardRPGScriptRepairs.status.start_with?('kept'))
    # The engine lets go of text it still knows: an unchanged section keeps its own String.
    check("#{name}: unchanged sections untouched",
          second.each_index.all? { |i| second[i][3].equal?(kept[i]) == (plain[i][3].b == texts[i].b) })
    yield dir if block_given?
  end
end

texts = ["begin; x; rescue; end\n$! = nil\n", "class << Graphics\n  @@a = 1\nend\n",
         "w = text_size (sub).width\n", "def f(*args)\n  str = *args[4]\n  str\nend\n",
         "def go_Fixnum\nend\nsend(\"go_\#{value.class}\")\n", "# caf\u00e9\nputs 1\n", "# \xE9\xFF bytes\n$! = nil\n", ''].map { |t| t.dup.force_encoding('UTF-8') }
cycle('sample', texts) do |dir|
  file = Dir[File.join(dir, 'cache/repairs/*.dat')]
  check('one file for one game', file.size == 1)
  other = texts.dup
  other[7] = "$! = nil\n".dup
  done = fresh(other)
  HardRPGScriptRepairs.apply(done)
  plain = fresh(other)
  HardRPGScriptRepairs.repair(plain)
  check('changed scripts are looked at again', same?(done, plain) && HardRPGScriptRepairs.status.start_with?('looked'))
  # The same bytes cut into sections differently are other scripts.
  moved = fresh([texts[0] + texts[1]] + texts[2..] + [''])
  HardRPGScriptRepairs.apply(moved)
  check('other section borders are other scripts', HardRPGScriptRepairs.status.start_with?('looked'))
  bytes = File.binread(file[0])
  [bytes[0, 3], bytes[0..-5], bytes.sub(/.\z/mn) { |c| (c.ord ^ 1).chr }, ''].each_with_index do |bad, i|
    File.binwrite(file[0], bad)
    again = fresh(texts)
    HardRPGScriptRepairs.apply(again)
    ref = fresh(texts)
    HardRPGScriptRepairs.repair(ref)
    check("damaged file #{i} is not used", same?(again, ref) && HardRPGScriptRepairs.status.start_with?('looked'))
  end
end
$hardrpg_script_repairs_cache = '/proc/no/such'
done = fresh(texts)
HardRPGScriptRepairs.apply(done)
ref = fresh(texts)
HardRPGScriptRepairs.repair(ref)
check('a card that cannot be written changes nothing', same?(done, ref))
HardRPGScriptRepairs.apply(nil)
$hardrpg_off = ['repairs-cache']
off = fresh(texts)
HardRPGScriptRepairs.apply(off)
check('switched off: the same repairs, nothing kept', same?(off, ref) && HardRPGScriptRepairs.status.include?('switched off'))
$hardrpg_off = nil

ARGV.each do |file|
  raw = Marshal.load(File.binread(file))
  cycle(file[-60..] || file, raw.map { |s| (Zlib::Inflate.new.inflate(s[2]) rescue '').force_encoding('UTF-8') })
end
puts "PASS script-repairs-cache (#{ace ? 'VX Ace' : 'XP and VX'})"
