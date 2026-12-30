# Tests HardRPGXPTileKeep in launcher/xp_scene_switch.rb for both vanilla XP
# Tilemap/RPG::Cache and Essentials TilemapLoader/refcounted BitmapCache.
ROOT = File.expand_path('..', __dir__)
failures = 0
check = lambda { |label, ok, note = ''| failures += 1 unless ok; puts "#{ok ? 'ok  ' : 'FAIL'} #{label} #{note}" }

module Graphics
  def self.update; end
end
module System; end
class Bitmap
  class << self; attr_accessor :live, :peak; end
  self.live = self.peak = 0
  attr_reader :name
  def initialize(name = 'bmp')
    @name = name; @disposed = false
    Bitmap.live += 1; Bitmap.peak = [Bitmap.peak, Bitmap.live].max
  end
  def dispose; Bitmap.live -= 1 unless @disposed; @disposed = true; end
  def disposed?; @disposed; end
end
class BitmapWrapper < Bitmap
  attr_reader :refcount
  def initialize(name); super; @refcount = 1; end
  def addRef; @refcount += 1; end
  def dispose
    @refcount -= 1
    super if @refcount <= 0
  end
end
class Tilemap
  attr_accessor :tileset, :autotiles
  def initialize; @autotiles = Array.new(7); @disposed = false; end
  def dispose; @disposed = true; end
  def disposed?; @disposed; end
end
class TilemapLoader
  attr_accessor :tileset, :autotiles
  def initialize; @autotiles = Array.new(7); @disposed = false; end
  def dispose; @disposed = true; end
  def disposed?; @disposed; end
end
module RPG
  module Cache
    @cache = {}
    @loads = Hash.new(0)
    def self.loads; @loads; end
    def self.reset; @cache.clear; @loads.clear; end
    def self.tileset(name)
      b = @cache[name]
      if b.nil? || b.disposed?
        @loads[name] += 1
        b = BitmapWrapper.new(name)
        @cache[name] = b
      else
        b.addRef
      end
      b
    end
  end
end

class Spriteset_Map
  attr_reader :tilemap
  def initialize(ts_name)
    @tilemap = TilemapLoader.new
    @tilemap.tileset = RPG::Cache.tileset(ts_name)
    @tilemap.autotiles[0] = RPG::Cache.tileset("auto_#{ts_name}")
  end
  def dispose
    @tilemap.tileset.dispose
    @tilemap.autotiles[0].dispose
    @tilemap.dispose
  end
end

class Scene_Map
  attr_reader :spritesets
  def initialize(names); @names = names; @spritesets = {}; createSpritesets; end
  def disposeSpritesets
    @spritesets.each_value(&:dispose)
    @spritesets.clear
  end
  def createSpritesets
    @spritesets = {}
    $MapFactory = Struct.new(:maps).new(@names.map { |n| Struct.new(:tileset_name, :autotile_names).new(n, ["auto_#{n}"] + [''] * 6) })
    @names.each_with_index { |n, i| @spritesets[i] = Spriteset_Map.new(n) }
  end
  attr_accessor :clears_cache
  def transfer_player(new_names)
    @names = new_names # Essentials sets the new maps up before the old ones are let go
    $MapFactory = Struct.new(:maps).new(@names.map { |n| Struct.new(:tileset_name, :autotile_names).new(n, ["auto_#{n}"] + [''] * 6) })
    disposeSpritesets
    RPG::Cache.instance_variable_set(:@cache, {}) if clears_cache
    createSpritesets
  end
end

load File.join(ROOT, 'launcher/xp_scene_switch.rb')
Graphics.update # triggers HardRPGXPTileKeep.install
check.('installs in multi-map mode for Essentials Scene_Map', HardRPGXPTileKeep.status == 'on (multi-map)', HardRPGXPTileKeep.status.inspect)

# 1. Two connected maps sharing ins_outside -> transfer to two other maps sharing ins_outside.
$scene = Scene_Map.new(%w[ins_outside ins_outside])
bm_out = $scene.spritesets[0].tilemap.tileset
check.('initial shared tileset loaded once with refcount 2',
       RPG::Cache.loads['ins_outside'] == 1 && bm_out.refcount == 2 && !bm_out.disposed?,
       "loads=#{RPG::Cache.loads['ins_outside']} ref=#{bm_out.refcount}")

$scene.transfer_player(%w[ins_outside ins_outside])
bm_out2 = $scene.spritesets[0].tilemap.tileset
check.('same-tileset transfer reuses bitmap with 0 reloads and exact refcount 2',
       bm_out2.equal?(bm_out) && RPG::Cache.loads['ins_outside'] == 1 && bm_out.refcount == 2 && !bm_out.disposed?,
       "same=#{bm_out2.equal?(bm_out)} loads=#{RPG::Cache.loads['ins_outside']} ref=#{bm_out.refcount}")

# 2. Transfer to interior_main -> old ins_outside must drop to refcount 0 and dispose cleanly.
$scene.transfer_player(%w[interior_main])
bm_in = $scene.spritesets[0].tilemap.tileset
check.('changed-tileset transfer frees old bitmap with zero leak',
       bm_out.disposed? && bm_out.refcount == 0 && !bm_in.disposed? && bm_in.refcount == 1,
       "old_disp=#{bm_out.disposed?} old_ref=#{bm_out.refcount} new_ref=#{bm_in.refcount}")

# 3. Battle standby (disposeSpritesets outside transfer_player) must NOT hold tileset during battle.
$scene.disposeSpritesets
check.('battle standby disposes tileset immediately to preserve VRAM/pixel pool',
       bm_in.disposed? && bm_in.refcount == 0 && HardRPGXPTileKeep.held.empty?,
       "disp=#{bm_in.disposed?} ref=#{bm_in.refcount} held=#{HardRPGXPTileKeep.held.size}")

# 4. Transfer abort (exception inside transfer_player) releases held bitmaps cleanly.
$scene.createSpritesets
bm_in2 = $scene.spritesets[0].tilemap.tileset
begin
  HardRPGXPTileKeep.enter_transfer do
    $scene.disposeSpritesets
    raise 'abort'
  end
rescue RuntimeError
end
check.('aborted transfer releases held bitmaps with zero leak',
       bm_in2.disposed? && bm_in2.refcount == 0 && HardRPGXPTileKeep.held.empty?)

# 5. Old and new tilesets are never in memory together, whether or not the game empties its cache
#    in between (Reborn, Rejuvenation, Desolation); what both maps use is loaded once.
$scene = Scene_Map.new(%w[a b])
Bitmap.peak = Bitmap.live
$scene.transfer_player(%w[c d])
check.('other maps: no more images at once than before', Bitmap.peak == 4 && Bitmap.live == 4, "peak=#{Bitmap.peak} live=#{Bitmap.live}")
RPG::Cache.loads.clear
$scene.transfer_player(%w[D e]) # a name written differently is loaded again, as the game does
$scene.transfer_player(%w[e f])
check.('a shared tileset stays', RPG::Cache.loads['e'] == 1 && RPG::Cache.loads['f'] == 1 && Bitmap.peak == 4, "loads=#{RPG::Cache.loads} peak=#{Bitmap.peak}")
$scene.clears_cache = true
old = $scene.spritesets[0].tilemap.tileset
Bitmap.peak = Bitmap.live
$scene.transfer_player(%w[e f])
check.('game that empties its cache: old images go first', old.disposed? && Bitmap.peak == 4 && Bitmap.live == 4, "peak=#{Bitmap.peak} live=#{Bitmap.live}")

# 6. A game without connected maps: a tilemap class of its own is left alone.
HardRPGXPTileKeep.instance_variable_set(:@multi_map, false)
check.('custom tilemap in a plain XP game is left alone', HardRPGXPTileKeep.images($scene.spritesets[0].tilemap).empty?)
HardRPGXPTileKeep.instance_variable_set(:@multi_map, true)

abort "#{failures} failed" if failures > 0
puts 'all passed'
