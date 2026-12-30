# Packed tilesets (launcher/essentials_natives.rb): every row a map uses is where the renderer looks for it,
# also after the packed bitmap grew to more columns or was repacked, and nothing is read again without need.
src = File.read(File.expand_path('../launcher/essentials_natives.rb', __dir__), encoding: 'UTF-8')
body = src[/^  PACKED_ROWS = 128.*?(?=^  module NoKeybindingCopy)/m] or abort 'packed tileset code not found'
SIZE = 256 * 32 * 4
module HardRPGEssentialsNative
  class << self; attr_accessor :reads; end
  def self.png_rows(_path, _band, rows) = (self.reads += 1; rows.map { |r| [r].pack('l<') * (SIZE / 4) }.join)
end
class Bitmap # one number per 256x32 cell
  Rect = Struct.new(:width, :height)
  attr_reader :cells, :width, :height
  def self.max_size = 4096
  def initialize(w, h) = (@width, @height, @cells = w, h, {}; abort "bitmap #{w}x#{h}" if h > 4096 || w > 1024)
  def raw_data=(d)
    abort 'size' unless d.bytesize == width * height * 4
    (d.bytesize / SIZE).times { |i| @cells[[0, i]] = d.byteslice(i * SIZE, 4).unpack1('l<') }
  end
  def rect = Rect.new(width, height)
  def clear_rect(x, y, w, h) = (h / 32).times { |i| (w / 256).times { |c| @cells.delete([x / 256 + c, y / 32 + i]) } }
  def blt(x, y, from, _r) = from.cells.each { |(c, i), v| @cells[[x / 256 + c, y / 32 + i]] = v }
  def dispose = nil
end
class Data1
  def initialize(rows) = @rows = rows
  def _dump(_) = ([3, 0, 0, 0, 0].pack('l<5') + ([0, 48] + @rows.map { |r| 384 + r * 8 + 5 }).pack('s<*'))
end
FakeMap = Struct.new(:map_id, :data, :tileset_name)
Factory = Struct.new(:maps)
Owner = Class.new(Hash)
M = Module.new
M.module_eval(body)
def check(pk, rows)
  rows.each do |r|
    slot = pk[:rows_arr][r]
    got = pk[:bitmap].cells[[slot >> 7, slot & 127]]
    abort "row #{r}: slot #{slot} holds #{got.inspect}" unless got == r && pk[:rows][r] == slot
  end
end
def fresh(height) = { path: 'x', rows: {}, columns: 1, height_rows: height, bitmap: Bitmap.new(256, 4096), owner: Owner.new }
def show(*maps) = $map_factory = Factory.new(maps.each_with_index.map { |(r, n), i| FakeMap.new(i + 1, Data1.new(r), n || 'a') })
N = HardRPGEssentialsNative
N.reads = 0
pk = fresh(299)
town = (0...299).to_a.shuffle(random: Random.new(1)).first(158)
show([town.first(100)]); M.pack_rows(pk, 'a', []); check(pk, town.first(100))
abort 'grew too early' unless pk[:columns] == 1
show([town], [[290], 'b']); M.pack_rows(pk, 'a', []); check(pk, town)
abort 'one more read expected' unless N.reads == 2 && pk[:columns] == 3 && pk[:owner]['a'].equal?(pk[:bitmap])
50.times { M.pack_rows(pk, 'a', []) }
abort 'read again without need' unless N.reads == 2
all = (0...299).to_a
show([all]); M.pack_rows(pk, 'a', []); check(pk, all)
abort 'grew twice' unless pk[:bitmap].width == 768
pk = fresh(1124) # taller than four columns
show([(0...300).to_a]); M.pack_rows(pk, 'a', []); check(pk, (0...300).to_a)
show([(400...800).to_a]); M.pack_rows(pk, 'a', []); check(pk, (400...800).to_a)
M.pack_rows(pk, 'a', [900]); check(pk, [900])
puts 'PASS: packed tileset rows, growth, repacking, no needless reads'
