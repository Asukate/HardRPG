# Instance variables of objects that are not plain Ruby objects (sprites, windows, bitmaps; here
# strings, arrays and Time) go through the object -> table cache in the Vita Ruby patch. Every
# object is checked against a plain Hash model. Prints one digest: old and new Ruby must agree.
class IvStr < String; end
class IvArr < Array; end
class IvTime < Time; end
NAMES = (0...24).map { |i| :"@v#{i}" }
R = Random.new((ENV['SEED'] || 1).to_i)

def fresh
  case R.rand(4)
  when 0 then IvStr.new('x' * R.rand(40))
  when 1 then IvArr.new(R.rand(5))
  when 2 then IvTime.at(R.rand(1000))
  else String.new('plain')
  end
end

def check(o, m)
  got = o.instance_variables
  raise "names #{got} #{m.keys}" unless got.sort == m.keys.sort
  NAMES.each do |n|
    raise "#{n}: #{o.instance_variable_get(n).inspect} != #{m[n].inspect}" unless o.instance_variable_get(n).equal?(m[n])
    raise 'defined' unless o.instance_variable_defined?(n) == m.key?(n)
  end
end

sum = 0
pool = Array.new(600) { [fresh, {}] }
steps = (ENV['STEPS'] || 200_000).to_i
steps.times do |i|
  k = R.rand(pool.size)
  o, m = pool[k]
  case R.rand(100)
  when 0..54
    n = NAMES[R.rand(NAMES.size)]
    v = [i, "s#{i}", nil, false, [i]][R.rand(5)]
    begin
      o.instance_variable_set(n, v)
      raise 'wrote to a frozen object' if o.frozen?
      m[n] = v
    rescue FrozenError
      raise unless o.frozen?
    end
  when 55..79
    n = NAMES[R.rand(NAMES.size)]
    raise "get #{n}" unless o.instance_variable_get(n).equal?(m[n])
  when 80..84
    n = NAMES[R.rand(NAMES.size)]
    if m.key?(n) && !o.frozen?
      raise 'remove' unless o.remove_instance_variable(n).equal?(m[n])
      m.delete(n)
    end
  when 85..88 then pool[R.rand(pool.size)] = [o.dup, m.dup]
  when 89..90 then pool[R.rand(pool.size)] = [o.clone, m.dup]
  when 91 then o.freeze if R.rand(4) == 0
  when 92 then o.singleton_class unless o.frozen?
  when 93..97 then pool[k] = [fresh, {}] # its address is soon another object's
  when 98 then check(o, m)
  else
    m.each { |n, v| sum = (sum * 31 + n.hash * 0 + v.to_s.sum) & 0xffffffff }
  end
  GC.start(full_mark: R.rand(2) == 0) if i % 4001 == 0
  GC.compact if i % 20011 == 0 && GC.respond_to?(:compact) && ENV['COMPACT']
end
pool.each { |o, m| check(o, m) }

# Methods reading and writing through @names, the way game scripts do.
class IvStr
  def step(n); @a = (@a || 0) + n; @b = @a.to_s; @c ||= []; @c << n if @c.size < 3; @a; end
  attr_accessor :late
end
list = Array.new(700) { IvStr.new('s') }
3.times { list.each_with_index { |s, i| s.step(i); s.late = s if i.odd?; IvStr.new('t').step(1) } ; GC.start }
list.each_with_index do |s, i|
  raise 'step' unless s.instance_variable_get(:@a) == i * 3 && s.instance_variable_get(:@b) == (i * 3).to_s
  raise 'late' unless s.late.equal?(i.odd? ? s : nil)
  raise 'marshal' unless Marshal.load(Marshal.dump(s)).instance_variable_get(:@c) == [i, i, i]
end
if ENV['STRESS']
  GC.stress = true
  60.times { |i| s = IvStr.new('q'); NAMES.each { |n| s.instance_variable_set(n, "#{i}") }; t = s.dup; raise 'stress' unless NAMES.all? { |n| t.instance_variable_get(n) == i.to_s } }
  GC.stress = false
end
puts "ok #{sum}"
