# Eval cache (deps/ruby-vita-a2d396e-clean.patch, vm_eval.c): the same program must print the
# same lines with the cache off and on. Run by scripts/test-eval-cache-host.sh against a host
# build of the patched Ruby (RUBY_EVAL_CACHE=0 / 1); prints stats to stderr.
$out = []
def chk(name, v) = $out << "#{name}: #{v.inspect}"

# 1. locals of the caller
def add1(x) = eval("x + 1")
chk 'locals', [add1(1), add1(41)]

# 2. same string, two call sites with different local layouts
def site_a; a = 1; x = 10; eval("x"); end
def site_b; x = 20; eval("x"); end
chk 'two sites', [site_a, site_b, site_a, site_b]

# 3. block scope and outer locals
def blk; o = 5; [1, 2].map { |i| eval("o * i") }; end
chk 'block', [blk, blk]

# 4. eval locals do not leak between evals
def leak; eval("y = 1"); eval("defined?(y)"); end
chk 'leak', [leak, leak]

# 5. instance_eval / class_eval self and constants
class Foo; K = :foo; def initialize; @v = 1; end; end
class Bar; K = :bar; def initialize; @v = 2; end; end
def ie(o) = o.instance_eval("@v")
chk 'instance_eval', [ie(Foo.new), ie(Bar.new), ie(Foo.new)]
def ce(c) = c.class_eval("K")
chk 'class_eval const', [ce(Foo), ce(Bar), ce(Foo), ce(Bar)]
def cdef(c, n) = c.class_eval("def m; #{n}; end")
cdef(Foo, 1); cdef(Bar, 2)
chk 'class_eval def', [Foo.new.m, Bar.new.m]
def cdef2(c) = c.class_eval("def m2; self.class.name; end")
cdef2(Foo); cdef2(Bar)
chk 'class_eval def same src', [Foo.new.m2, Bar.new.m2]

# 6. file / line
def fl(l) = eval("[__FILE__, __LINE__]", nil, "f.rb", l)
chk 'file line', [fl(1), fl(7), fl(1)]
def fl2 = eval("[__FILE__, __LINE__]")
chk 'default file', [fl2, fl2]

# 7. syntax errors every time
def bad; eval("1 +"); rescue SyntaxError => e; e.class; end
chk 'syntax error', [bad, bad]
def err = (eval("raise 'x'") rescue $!.backtrace.first.sub(/:in.*/, ''))
chk 'backtrace', [err, err]

# 8. mutated source string
def mut(s) = eval(s)
s = +"1"; r1 = mut(s); s.replace("2"); r2 = mut(s)
chk 'mutated', [r1, r2]

# 9. same bytes, different encoding
def enc(s) = eval(s).encoding
chk 'encoding', [enc("'\xE3\x81\x82'".dup.force_encoding('UTF-8')), enc("'\xE3\x81\x82'".dup.force_encoding('ASCII-8BIT')), enc("'\xE3\x81\x82'".dup.force_encoding('UTF-8'))]

# 10. binding evals keep their own behaviour
def bnd; b = binding; eval("z = 3", b); eval("z", b); end
chk 'binding', [bnd, bnd]

# 11. return / next inside eval
def ret; eval("return 5"); 6; end
chk 'return', [ret, ret]
def nxt = [1, 2, 3].map { |i| eval("i > 1 ? i * 2 : i") }
chk 'next', [nxt, nxt]

# 12. recursion through the same site
def rec(n) = eval("n <= 0 ? 0 : n + rec(n - 1)")
chk 'recursion', [rec(10), rec(5)]

# 13. nested eval
def nest; x = 7; eval("eval('x + 1')"); end
chk 'nested', [nest, nest]

# 14. procs made inside eval survive a cache clear
def mkproc(v) = eval("proc { v * 3 }")
pr = mkproc(4)
HardRPGEvalCache.clear if defined?(HardRPGEvalCache)
GC.start
chk 'proc after clear', [pr.call, mkproc(5).call]

# 15. cap: more distinct strings than entries
def many(i) = eval("#{i} + 1")
sum = 0; 5000.times { |i| sum += many(i) }; 3.times { |i| sum += many(i) }
chk 'cap', sum

# 16. GC stress
def g(a) = eval("[a, a.to_s, :sym, 'str' + a.to_s]")
GC.stress = true
r = 30.times.map { |i| g(i) }.last
GC.stress = false
chk 'gc stress', r

# 17. threads
def th(i) = eval("i * 2")
chk 'threads', 4.times.map { |i| Thread.new { 50.times.sum { th(i) } } }.map(&:value)

# 18. TracePoint script_compiled sees every compile
def tp_eval = eval("1 + 2")
seen = 0
tp = TracePoint.new(:script_compiled) { seen += 1 }
tp.enable { 3.times { tp_eval } }
chk 'script_compiled', seen

# 19. RPG Maker style interpreter: same condition, different events
class Interp
  def initialize(id) = @id = id
  def get_character(p) = p == 0 ? @id : nil
  def run(script) = eval(script)
end
chk 'interp', 3.times.flat_map { [1, 2, 3].map { |i| Interp.new(i).run("get_character(0) * 10") } }

# 20. local_variables inside eval
def lv; q = 1; eval("local_variables"); end
chk 'local_variables', [lv, lv]

# 21. __method__ / method context, defined?, super
class Base; def hi = :base; end
class Kid < Base; def hi = eval("[__method__, super]"); end
chk 'super', [Kid.new.hi, Kid.new.hi]

puts $out
stats = defined?(HardRPGEvalCache) ? HardRPGEvalCache.stats : {}
STDERR.puts "stats #{stats}"
# 22. class_exec block + eval: same block iseq, different constant scopes
def cx(c) = c.class_exec { (eval("K") rescue :nameerror) }
$out2 = [cx(Foo), cx(Bar), cx(Foo)]
puts "class_exec const: #{$out2.inspect}"
# 23. class variables through class_eval
class Foo; @@cv = :foo_cv; end
class Bar; @@cv = :bar_cv; end
def cv(c) = c.class_eval("@@cv")
puts "class_eval cvar: #{[cv(Foo), cv(Bar), cv(Foo)].inspect}"
# 24. /o regexp
def ro(x) = eval('/#{x}/o.source')
puts "regexp o: #{[ro('a'), ro('b')].inspect}"
# 25. module nesting
module M1; K = :m1; def self.k = eval("K"); end
module M2; K = :m2; def self.k = eval("K"); end
puts "nesting: #{[M1.k, M2.k, M1.k].inspect}"
# 26. every way to write the o flag, and END { }: these run once per compile
def once_a(x) = eval('"abc" =~ /#{x}/io')
def once_b(x) = eval('"abc" =~ %r{#{x}}mo')
def once_c(x) = eval('"abc"[%r!#{x}!o]')
puts "regexp io/mo/!o: #{[once_a('a'), once_a('z'), once_b('b'), once_b('z'), once_c('c'), once_c('z')].inspect}"
def endb = eval("END { print 'end ' }")
endb; endb
# 27. an object with methods of its own is not kept alive by the code evaluated in it
class Kept; def initialize; @v = 1; end; end
def kept(n) = n.times { o = Kept.new; def o.own = 2; o.instance_eval("@v + own"); o.instance_eval("def more; 3; end") }
kept(300)
3.times { GC.start(full_mark: true, immediate_sweep: true) }
puts "objects kept: #{ObjectSpace.each_object(Kept).count > 5}"
# 28. a class variable outside a class belongs to Object, as in the RGSS Rubies
module TopWin; end
eval("@@top_window = nil\ndef TopWin.find\n  return @@top_window if @@top_window\n  @@top_window = 7\nend", nil, '004_Win32API.rb')
found = [TopWin.find, TopWin.find, Object.class_variable_get(:@@top_window)]
raise "toplevel class variable: #{found.inspect}" unless found == [7, 7, 7]
puts "toplevel cvar: #{found.inspect}"
STDERR.puts "stats2 #{defined?(HardRPGEvalCache) ? HardRPGEvalCache.stats : {}}"
