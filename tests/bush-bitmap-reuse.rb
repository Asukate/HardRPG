# FastBushBitmap (launcher/essentials_natives.rb): pictures are reused, and none a sprite still
# shows is disposed. Run with ruby tests/bush-bitmap-reuse.rb.
src = File.read(File.expand_path('../launcher/essentials_natives.rb', __dir__))
class Bitmap
  def initialize; @d = false; end
  def __hardrpg_version; 1; end
  def dispose; @d = true; end
  def disposed?; @d; end
end
eval src[/^  module FastBushBitmap\n.*?^  end\n/m]
$made = 0
class BushBitmap
  def initialize(b, tile, depth); @bitmaps = []; @bitmap = b; @isTile = tile; @isBitmap = true; @depth = depth; end
  def bitmap; $made += 1 unless @bitmaps[0]; @bitmaps[0] ||= Bitmap.new; end
  def dispose; @bitmaps.each { |b| b.dispose if b }; end
  prepend FastBushBitmap
end
def check(what, ok); abort "FAIL: #{what}" unless ok; end
sheet = Bitmap.new
a = BushBitmap.new(sheet, false, 12); pic = a.bitmap; a.dispose
b = BushBitmap.new(sheet, false, 12)
check 'reused after a step', b.bitmap.equal?(pic) && $made == 1 && !pic.disposed?
c = BushBitmap.new(sheet, false, 12); c.bitmap; b.dispose
check 'still shown by the other', !pic.disposed?
sheets = Array.new(20) { Bitmap.new }
many = sheets.map { |s| x = BushBitmap.new(s, false, 12); x.bitmap; x }
check 'twenty at once all stay', many.none? { |x| x.bitmap.disposed? } && !pic.disposed?
FastBushBitmap.clear
check 'a map change keeps what is shown', many.none? { |x| x.bitmap.disposed? } && !c.bitmap.disposed?
all = many.map(&:bitmap) << pic
many.each(&:dispose); c.dispose
check 'all freed at the end', all.all?(&:disposed?)
puts 'PASS: bush pictures'
