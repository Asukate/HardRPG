# launcher/essentials_natives.rb on v19+ Essentials: which of a game's methods the engine takes
# over, and that the wrappers answer what the game's own methods answer. The engine side
# (HardRPGEssentialsNative) is a stand-in here that records what it was asked to replace.
$checks = 0
def check(name, ok)
  $checks += 1
  abort "FAIL #{name}" unless ok
end

class Sprite
  attr_accessor :x, :y, :z
  def initialize; @x = @y = @z = 0; end
  def disposed?; false; end
  def update; end
end
class Plane; end
class Tilemap; end
class Tone; end
class Bitmap; end
module Graphics
  class << self
    attr_accessor :frame_count
    def update; end
    def width; 512; end
    def height; 384; end
  end
  self.frame_count = 0
end
module HardRPGEssentialsNative
  REPLACED = {}
  class << self
    def replace(klass, key, variant) = (REPLACED[key] = variant; true)
    def modern_event_update_skip(_) = false
    def event_page_same?(_) = false
    def readers = []
  end
end
$RGSS_SCRIPTS = [[0, 'x', '', 'class TilemapRenderer; end']]
require_relative '../launcher/native_events'
require_relative '../launcher/essentials_natives'
M = HardRPGModernEssentials
check 'found as a v19+ game', HardRPGEssentialsGame.modern?

# --- texts -------------------------------------------------------------------------------
v19 = Class.new do
  def moving?
    # spacing, comments and the way a line is broken do not matter
    return @real_x != @x*Game_Map::REAL_RES_X || @real_y != @y*Game_Map::REAL_RES_Y
  end
  def jumping?; return (@jump_distance_left || 0) > 0 || @jump_count > 0; end
end
v21 = Class.new do
  def moving?; return !@move_timer.nil?; end
  def jumping?; return !@jump_timer.nil?; end
end
other = Class.new do
  def moving?; return @real_x != @x * Game_Map::REAL_RES_X; end
  def jumping?; return @jump_count > 1; end
end
{ v19 => 'modern', v21 => 'timer', other => nil }.each do |k, want|
  check "moving? #{want.inspect}", M.variant_of(k, 'Game_Character#moving?') == want
  check "jumping? #{want.inspect}", M.variant_of(k, 'Game_Character#jumping?') == want
end
check 'an inherited method is not taken', M.variant_of(Class.new(v21), 'Game_Character#moving?').nil?
M::TEXTS.each do |key, variants|
  variants.each do |variant, texts|
    texts.each { |t| k = Class.new; k.class_eval(t); check "own text of #{key}/#{variant}", M.variant_of(k, key) == variant }
  end
end

# --- a v21 game: timers, x_offset, reflections ------------------------------------------------
class Game_Map
  REAL_RES_X = REAL_RES_Y = 128
  X_SUBPIXELS = Y_SUBPIXELS = 4
  TILE_WIDTH = TILE_HEIGHT = 32
  attr_accessor :display_x, :display_y
  def initialize; @display_x = @display_y = 0; end
end
class Game_Character
  def moving?; return !@move_timer.nil?; end
  def jumping?; return !@jump_timer.nil?; end
end
class Game_Event < Game_Character
  attr_accessor :map, :real_x, :real_y, :tone, :advancedAnim
  def initialize(m) = (@map = m; @real_x = @real_y = 128)
  def id = 1
  def animation_id = 0
  def tile_id = 0
  def character_name = 'npc'
  def character_hue = 0
  def direction = 2
  def pattern = 0
  def opacity = 255
  def blend_type = 0
  def transparent = false
  eval(M::TEXTS['Game_Event#should_update?']['timer'][0])
  def update; super rescue nil; end
  def refresh; end
  def switchIsOn?(id)
    switch_name = names.switches[id]
    return eval($~.post_match) if switch_name && switch_name[/^s\:/]
    return $game_switches[id]
  end
  def names = $data_system || $cache.RXsystem
end
class Sprite_Character < Sprite
  attr_accessor :reflection, :shadow, :off
  def initialize(c) = (super(); @character = c)
  def update
    @updates = (@updates || 0) + 1
    m = @character.map
    self.x = (@character.real_x - m.display_x) / 4 + 16 + (off || 0)
    self.y = (@character.real_y - m.display_y) / 4 + 32
  end
  def snapshot = @__hr_st
end
$scene = nil
M.apply_late_hooks!
r = HardRPGEssentialsNative::REPLACED
check 'timer versions put in place', r.values_at('Game_Character#moving?', 'Game_Character#jumping?', 'Game_Event#should_update?') == %w[timer timer timer]
check 'whole-update skip is v19 only', !(Game_Event < M::FastModernEventUpdate)

map = Game_Map.new
fresh = lambda do |&set|
  e = Game_Event.new(map)
  s = Sprite_Character.new(e)
  set&.call(e, s)
  s.update
  s.snapshot
end
check 'plain event may be skipped', fresh.call.is_a?(Array)
check '... and moved with the map', fresh.call[25] == true
check 'with x_offset it is not moved by the engine', fresh.call { |_, s| s.off = 5 }[25] == false
check 'a shadow somewhere else is not moved', fresh.call { |_, s| s.shadow = Sprite.new }[25] == false
check 'a reflection keeps the sprite updating', fresh.call { |_, s| s.reflection = Object.new }.nil?
check 'a tone keeps the sprite updating', fresh.call { |e, _| e.tone = Tone.new }.nil?
check 'own animations keep the sprite updating', fresh.call { |e, _| e.advancedAnim = Object.new }.nil?
check 'a jump keeps the sprite updating', fresh.call { |e, _| e.instance_variable_set(:@jump_timer, 0.0) }.nil?

# --- switchIsOn? -----------------------------------------------------------------------------
Sys = Struct.new(:switches)
names = [nil, 'Door', 's:1 + 1 == 2', nil]
$game_switches = [nil, true, false, true, true]
e = Game_Event.new(map)
answers = -> { (1..4).map { |i| e.switchIsOn?(i) } }
$data_system = Sys.new(names)
check 'switches, $data_system', answers.call == [true, true, true, true] && answers.call == [true, true, true, true]
# Reborn, Rejuvenation, Desolation: no $data_system at all
$data_system = nil
$cache = Struct.new(:RXsystem).new(Sys.new(names.dup))
check 'switches, $cache.RXsystem', answers.call == [true, true, true, true]
$cache.RXsystem.switches[2] = 'renamed'

# --- HardRPGInfiniteFusion.sprite_credits ----------------------------------------------------
require 'tmpdir'
Dir.mktmpdir do |dir|
  csv = File.join(dir, 'Sprite_Credits.csv')
  File.binwrite(csv, "10,ten_artist,main,\r\n1,one_artist,main,\r\n6.25,char_pika,alt,note\r\n99,only_two\r\n")
  Object.const_set(:Settings, Module.new) unless defined?(Settings)
  Settings.const_set(:CREDITS_FILE_PATH, csv) unless Settings.const_defined?(:CREDITS_FILE_PATH)
  check 'sprite_credits exact match without prefix collision', HardRPGInfiniteFusion.sprite_credits('1') == 'one_artist'
  check 'sprite_credits multi-digit', HardRPGInfiniteFusion.sprite_credits('10') == 'ten_artist'
  check 'sprite_credits fusion key', HardRPGInfiniteFusion.sprite_credits('6.25') == 'char_pika'
  check 'sprite_credits two-column row matches split', HardRPGInfiniteFusion.sprite_credits('99') == "only_two\r\n"
  check 'sprite_credits missing returns nil', HardRPGInfiniteFusion.sprite_credits('404').nil?
  check 'sprite_credits comma rejected', HardRPGInfiniteFusion.sprite_credits('1,one_artist').nil?
  check 'sprite_credits non-string returns nil', HardRPGInfiniteFusion.sprite_credits(nil).nil?
end

# --- HardRPGInfiniteFusion.custom_species ----------------------------------------------------
Dir.mktmpdir do |dir|
  list = File.join(dir, 'CUSTOM_SPRITES')
  File.write(list, "1.2.png\n")
  Settings.send(:remove_const, :CUSTOM_SPRITES_FILE_PATH) if Settings.const_defined?(:CUSTOM_SPRITES_FILE_PATH)
  Settings.const_set(:CUSTOM_SPRITES_FILE_PATH, list)
  NB_POKEMON = 501 unless defined?(NB_POKEMON)
  check 'species list: the game\'s method without the native', HardRPGInfiniteFusion.custom_species.nil?
  reads = 0
  Object.const_set(:HardRPGCustomSpritesIndex, Class.new) unless defined?(HardRPGCustomSpritesIndex)
  HardRPGCustomSpritesIndex.define_singleton_method(:species_list) { |path, nb| reads += 1; [path, nb, reads] }
  one = HardRPGInfiniteFusion.custom_species
  check 'species list: what the native read', one == [list, NB_POKEMON, 1]
  one << 5
  check 'species list: each caller has its own', HardRPGInfiniteFusion.custom_species == [list, NB_POKEMON, 1]
  File.write(list, "1.2.png\n3.4.png\n")
  check 'species list: read again when the file changed', HardRPGInfiniteFusion.custom_species.last == 2
end

# --- HardRPGModernEssentials::TallTileEx -----------------------------------------------------
Dir.mktmpdir do |dir|
  mk_png = lambda do |path, w, h|
    File.binwrite(path, "\x89PNG\r\n\x1a\n".b + [13].pack('N') + 'IHDR'.b + [w, h].pack('NN') + "\x08\x06\x00\x00\x00".b)
  end
  tall_path = File.join(dir, 'Outdoor.png')
  short_path = File.join(dir, 'Small.png')
  mk_png.call(tall_path, 256, 43808)
  mk_png.call(short_path, 256, 2048)

  Bitmap.define_singleton_method(:max_size) { 4096 }
  class BitmapWrapper < Bitmap
    attr_accessor :raw_data, :w, :h, :hue_applied, :refs
    def initialize(w, h)
      @w = w; @h = h; @refs = 1; @hue_applied = 0
    end
    def addRef; @refs += 1; end
    def disposed?; false; end
    def hue_change(h); @hue_applied = h; end
  end

  png_calls = []
  HardRPGEssentialsNative.define_singleton_method(:png_region) do |path, x, y, w, h|
    png_calls << [path, x, y, w, h]
    "\xAA".b * (w * h * 4)
  end
  Object.define_method(:pbResolveBitmap) do |p|
    return tall_path if p.end_with?('Outdoor')
    return short_path if p.end_with?('Small')
    nil
  end

  yield_calls = 0
  module RPG
    module Cache
      @cache = {}
      def self.fromCache(k); @cache[k]; end
      def self.setKey(k, v); @cache[k] = v; end
      def self.tileEx(filename, tile_id, hue, width = 1, height = 1)
        yield(filename)
      end
    end
  end
  RPG::Cache.singleton_class.prepend(M::TallTileEx)

  # Tall PNG uses png_region, never yields, caches & bumps refcount on second call
  b1 = RPG::Cache.tileEx('Outdoor', 384 + 8 * 10 + 3, 45, 1, 1) { yield_calls += 1; :full }
  check 'TallTileEx 5-arg skipped yield', yield_calls == 0
  check 'TallTileEx 5-arg called png_region with right rect', png_calls == [[tall_path, 96, 320, 32, 32]]
  check 'TallTileEx 5-arg applied hue', b1.hue_applied == 45 && b1.refs == 1
  b2 = RPG::Cache.tileEx('Outdoor', 384 + 8 * 10 + 3, 45, 1, 1) { yield_calls += 1; :full }
  check 'TallTileEx 5-arg cache hit reused bitmap and addRef', b2.equal?(b1) && b1.refs == 2 && png_calls.size == 1

  # Normal PNG (<= 4096px) falls through to yield
  r_short = RPG::Cache.tileEx('Small', 384, 0, 1, 1) { yield_calls += 1; :yielded_short }
  check 'TallTileEx short PNG falls through to yield', r_short == :yielded_short && yield_calls == 1

  # 3-arg Xenoverse signature preserves 3-arg key and fallback arity
  module BitmapCache
    @cache = {}
    def self.fromCache(k); @cache[k]; end
    def self.tileEx(filename, tile_id, hue)
      yield(filename)
    end
  end
  BitmapCache.singleton_class.prepend(M::TallTileEx)
  bx = BitmapCache.tileEx('Outdoor', 384 + 1, 0) { yield_calls += 1; :full3 }
  check 'TallTileEx 3-arg uses png_region', bx.is_a?(BitmapWrapper) && png_calls.last == [tall_path, 32, 0, 32, 32]
  bx2 = BitmapCache.tileEx('Outdoor', 384 + 1, 0) { yield_calls += 1; :full3 }
  check 'TallTileEx 3-arg cache hit', bx2.equal?(bx) && bx.refs == 2
  r_short3 = BitmapCache.tileEx('Small', 384, 0) { yield_calls += 1; :yielded_short3 }
  check 'TallTileEx 3-arg fallback preserves 3-arg arity', r_short3 == :yielded_short3 && yield_calls == 2

  # Off-switch disables TallTileEx
  $hardrpg_off = ['tall-tile-ex']
  r_off = RPG::Cache.tileEx('Outdoor', 384 + 2, 0, 1, 1) { yield_calls += 1; :yielded_off }
  check 'TallTileEx respects tall-tile-ex off switch', r_off == :yielded_off && yield_calls == 3
  $hardrpg_off = []
end

# --- HardRPGModernEssentials VASP lazy map-exit guard ----------------------------------------
class PathfindingTile; end
$impassable_tiles = [[1, 2], [3, 4]]
vasp_scans = 0
define_method(:update_passable_tiles) do |_full = true|
  vasp_scans += 1
  $impassable_tiles = [[9, 9]]
end
class PokemonMapFactory
  def setMapChanging(_id, _map)
    update_passable_tiles(true)
  end
end
M.instance_variable_set(:@late_applied, false)
M.apply_late_hooks!
mf = PokemonMapFactory.new
mf.setMapChanging(419, nil)
check 'VASP setMapChanging skips tile scan and clears array', vasp_scans == 0 && $impassable_tiles == []
update_passable_tiles
check 'VASP direct call (e.g. calc_path) still scans', vasp_scans == 1 && $impassable_tiles == [[9, 9]]

# --- an older game with its scripts in a folder: the per-section fixes run at the first frame -----
module HardRPGCompat; RUNS = []; def self.run = RUNS << $scene.class; end
Object.const_set(:PokeBattle_Battler, Class.new) unless defined?(PokeBattle_Battler)
HardRPGEssentialsGame.instance_variable_set(:@folder, true)
renderer = Object.send(:remove_const, :TilemapRenderer) if defined?(TilemapRenderer)
HardRPGEssentialsGame.scene_fixes
check 'scripts still loading', HardRPGCompat::RUNS.empty?
class TilemapLoader; end
class OldIntro; end
$scene = OldIntro.new
3.times { HardRPGEssentialsGame.scene_fixes }
check 'fixes run once per scene', HardRPGCompat::RUNS == [OldIntro]
$scene = 'the next one'
2.times { HardRPGEssentialsGame.scene_fixes }
check 'and again for the next scene', HardRPGCompat::RUNS == [OldIntro, String]
Object.const_set(:TilemapRenderer, renderer || Class.new)
$scene = nil
HardRPGEssentialsGame.scene_fixes
check 'v19+ games keep their own way', HardRPGCompat::RUNS.size == 2

# Rejuvenation asks for a Pokemon's image with named arguments.
class Object
  def pbCheckPokemonBitmapFiles(species, back: false, special: '') = ($bitmap_asks = ($bitmap_asks || 0) + 1; "#{species}#{back}#{special}")
  undef_method :__hardrpg_mod_pbCheckPokemonBitmapFiles if method_defined?(:__hardrpg_mod_pbCheckPokemonBitmapFiles) || private_method_defined?(:__hardrpg_mod_pbCheckPokemonBitmapFiles)
end
M.instance_variable_set(:@late_applied, false)
M.apply_late_hooks!
got = [[1, {}], [1, { back: true }], [1, { back: true }], [1, { special: 'x' }]].map { |s, named| pbCheckPokemonBitmapFiles(s, **named) }
check 'image lookup with named arguments', got == %w[1false 1true 1true 1falsex] && $bitmap_asks == 3

tilemap = HardRPGNativeTilemap.allocate
(tilemap.terrain_tags = :tags rescue nil)
check 'the native map takes terrain tags', tilemap.terrain_tags == :tags

# --- HardRPGInfiniteFusion FastPokedex & FastPokedexCount ------------------------------------
begin
  module ::Settings
    NB_POKEMON = 100 unless const_defined?(:NB_POKEMON, false)
  end
  if_nb = Settings::NB_POKEMON
  module ::PBSpecies
    def self.maxValue = (Settings::NB_POKEMON * Settings::NB_POKEMON) + 2000
  end
  module ::GameData
    module Species
      Spec = Struct.new(:id_number, :real_name)
      def self.get(num) = Spec.new(num, "Sp#{num}")
    end
  end
  triple_id = (if_nb * if_nb) + 1500
  define_method(:getDexNumberForSpecies) do |sym|
    sym == :TRIPLE1 ? triple_id : sym.to_i
  end
  pdx_klass = Class.new do
    define_method(:initialize) do
      @seen_standard = Array.new(if_nb + 2, false)
      @seen_standard[0] = nil
      @seen_standard[1] = true
      @seen_standard[25] = true
      @seen_fusion = Array.new(if_nb + 2) { Array.new(if_nb + 2, false) }
      @seen_fusion[0] = nil
      @seen_fusion[4][7] = true       # body=7, head=4 -> 7*nb + 4
      @seen_fusion[if_nb][2] = true   # body=2, head=nb -> 2*nb + nb
      @seen_triple = { TRIPLE1: true, TRIPLE2: false }
    end
    define_method(:isTripleFusion) { |num| num >= (if_nb * if_nb) + 1000 }
    def try_resync_pokedex; end
    def count_true(list)
      $if_count_super += 1
      c = 0
      list.each { |v| c += 1 if v }
      c
    end
  end
  pdx_klass.prepend(HardRPGInfiniteFusion::FastPokedexCount)
  pdx = pdx_klass.new
  f1 = (2 * if_nb) + if_nb
  f2 = (7 * if_nb) + 4
  $Trainer = Struct.new(:pokedex) do
    define_method(:owned?) { |num| [25, f2].include?(num) }
  end.new(pdx)
  scene_klass = Class.new do
    def pbGetDexList(filter_owned = false)
      $if_dex_super += 1
      [:fallback, filter_owned]
    end
  end
  scene_klass.prepend(HardRPGInfiniteFusion::FastPokedex)
  sc = scene_klass.new
  $if_dex_super = 0
  $if_count_super = 0

  all_seen = sc.pbGetDexList(false)
  check 'FastPokedex lists standard, fusion (including head==NB), and triple in order',
        all_seen.map(&:first) == [1, 25, f1, f2, triple_id] && $if_dex_super == 0
  check 'FastPokedex row shape matches stock',
        all_seen[1] == [25, 'Sp25', 0, 0, 26, 0]
  owned_only = sc.pbGetDexList(true)
  check 'FastPokedex filter_owned narrows to owned',
        owned_only.map(&:first) == [25, f2] && $if_dex_super == 0

  check 'FastPokedexCount counts truthy values without super',
        pdx.count_true([nil, false, true, true, 1, false]) == 3 && $if_count_super == 0

  $hardrpg_off = ['if-pokedex']
  check 'FastPokedex respects if-pokedex off switch',
        sc.pbGetDexList(false) == [:fallback, false] && $if_dex_super == 1
  check 'FastPokedexCount respects if-pokedex off switch',
        pdx.count_true([true, false, true]) == 2 && $if_count_super == 1
  $hardrpg_off = []
end

# --- HardRPGStyledText dynamic probe & dispatch ----------------------------------------------
begin
  Color = Struct.new(:red, :green, :blue, :alpha) unless defined?(Color)
  Rect = Struct.new(:x, :y, :width, :height) unless defined?(Rect)

  $st_orig_calls = 0
  # Variant 1: Infinite Fusion style (y += 4, +1 neg pad, 3 shadow offsets)
  Object.class_eval do # where a script section's top-level methods land
    def pbDrawShadowText(bitmap, x, y, width, height, string, baseColor, shadowColor = nil, align = 0)
      $st_orig_calls += 1
      return if !bitmap || !string
      width = (width < 0) ? bitmap.text_size(string).width + 1 : width
      height = (height < 0) ? bitmap.text_size(string).height + 1 : height
      y += 4
      if shadowColor && shadowColor.alpha > 0
        bitmap.font.color = shadowColor
        bitmap.draw_text(x + 2, y, width, height, string, align)
        bitmap.draw_text(x, y + 2, width, height, string, align)
        bitmap.draw_text(x + 2, y + 2, width, height, string, align)
      end
      if baseColor && baseColor.alpha > 0
        bitmap.font.color = baseColor
        bitmap.draw_text(x, y, width, height, string, align)
      end
    end
    private :pbDrawShadowText

    # Variant 2: 8-pass outline (+4 neg pad, no y offset)
    def pbDrawOutlineText(bitmap, x, y, width, height, string, baseColor, shadowColor = nil, align = 0)
      $st_orig_calls += 1
      return if !bitmap || !string
      width = (width < 0) ? bitmap.text_size(string).width + 4 : width
      height = (height < 0) ? bitmap.text_size(string).height + 4 : height
      if shadowColor && shadowColor.alpha > 0
        bitmap.font.color = shadowColor
        bitmap.draw_text(x - 2, y - 2, width, height, string, align)
        bitmap.draw_text(x, y - 2, width, height, string, align)
        bitmap.draw_text(x + 2, y - 2, width, height, string, align)
        bitmap.draw_text(x - 2, y, width, height, string, align)
        bitmap.draw_text(x + 2, y, width, height, string, align)
        bitmap.draw_text(x - 2, y + 2, width, height, string, align)
        bitmap.draw_text(x, y + 2, width, height, string, align)
        bitmap.draw_text(x + 2, y + 2, width, height, string, align)
      end
      if baseColor && baseColor.alpha > 0
        bitmap.font.color = baseColor
        bitmap.draw_text(x, y, width, height, string, align)
      end
    end
    private :pbDrawOutlineText
  end

  HardRPGStyledText.reset_for_test!
  HardRPGStyledText.install!

  fake_bmp = Class.new do
    attr_accessor :styled_calls, :draw_calls, :ret, :font
    def initialize
      @styled_calls = []
      @draw_calls = []
      @ret = true
      @font = Struct.new(:color).new(nil)
    end
    def text_size(_s) = Rect.new(0, 0, 50, 24)
    def draw_text(*a) = (@draw_calls << a)
    def __hardrpg_draw_styled_text(*a)
      @styled_calls << a
      @ret
    end
  end.new

  HardRPGStyledText.draw_modes[fake_bmp.class] = :plain # as if its draw_text were the engine's
  bc = Color.new(255, 255, 255, 255)
  sc = Color.new(32, 32, 32, 255)
  $st_orig_calls = 0

  pbDrawShadowText(fake_bmp, 10, 20, -1, -1, 'Hello', bc, sc, 2)
  check 'StyledText probes y+=4 and +1 neg pad on shadow text',
        $st_orig_calls == 0 && fake_bmp.styled_calls.last == [10, 24, 51, 25, 'Hello', 2, bc, sc, [2, 0, 0, 2, 2, 2]]

  pbDrawOutlineText(fake_bmp, 5, 8, -1, -1, 'HP', bc, sc, 0)
  check 'StyledText probes 8-offset outline and +4 neg pad',
        $st_orig_calls == 0 && fake_bmp.styled_calls.last == [5, 8, 54, 28, 'HP', 0, bc, sc, [-2, -2, 0, -2, 2, -2, -2, 0, 2, 0, -2, 2, 0, 2, 2, 2]]

  fake_bmp.ret = false
  pbDrawShadowText(fake_bmp, 10, 20, 80, 32, 'Squeezed', bc, sc, 0)
  check 'StyledText falls back to original Ruby method when native returns false',
        $st_orig_calls == 1 && fake_bmp.draw_calls.length == 4

  fake_bmp.ret = true
  $hardrpg_off = ['shadow-text']
  pbDrawOutlineText(fake_bmp, 10, 20, 80, 32, 'Off', bc, sc, 0)
  check 'StyledText respects shadow-text off switch',
        $st_orig_calls == 2 && fake_bmp.draw_calls.length == 13
  $hardrpg_off = []

  # Essentials v19+ redefines Bitmap#draw_text (Infinite Fusion's text): lifted, own height.
  v19 = Class.new(fake_bmp.class) do
    alias_method :mkxp_draw_text, :instance_variable_get # an engine method: no source location
    def draw_text(x, y, width, height = nil, text = '', align = 0)
      if x.is_a?(Rect)
        x.y -= (@text_offset_y || 0)
        mkxp_draw_text(x, y, width)
      else
        y -= (@text_offset_y || 0)
        height = text_size(text).height
        mkxp_draw_text(x, y, width, height, text, align)
      end
    end
  end
  lifted = v19.new
  lifted.instance_variable_set(:@text_offset_y, 6)
  $st_orig_calls = 0
  pbDrawShadowText(lifted, 10, 20, 80, 40, 'Hello', bc, sc, 0)
  check 'StyledText follows the draw_text of Essentials v19 and later',
        HardRPGStyledText.draw_mode(v19) == :offset && $st_orig_calls == 0 &&
        lifted.styled_calls.last == [10, 18, 80, 24, 'Hello', 0, bc, sc, [2, 0, 0, 2, 2, 2]]
  other = Class.new(fake_bmp.class) { def draw_text(x, *a) = super(x + 1, *a) }
  odd = other.new
  pbDrawShadowText(odd, 10, 20, 80, 40, 'Hello', bc, sc, 0)
  check 'StyledText leaves an unknown draw_text to the game',
        HardRPGStyledText.draw_mode(other).nil? && $st_orig_calls == 1 && odd.styled_calls.empty? && odd.draw_calls.length == 4

  # drawSingleFormattedChar single-pass C++ styled text (battle messages / dialogue)
  Object.class_eval do
    def isWaitChar(x); x == "\001" || x == "\002"; end
    def drawSingleFormattedChar(bitmap, ch)
      $fmt_orig_calls = ($fmt_orig_calls || 0) + 1
      bitmap.font.size = ch[13] if bitmap.font.size != ch[13]
      if ch[0] != "\n" && ch[0] != "\r" && ch[0] != ' ' && !isWaitChar(ch[0])
        bitmap.font.bold = ch[6] if bitmap.font.bold != ch[6]
        bitmap.font.italic = ch[7] if bitmap.font.italic != ch[7]
        bitmap.font.name = ch[12] if bitmap.font.name != ch[12]
        offset = 0
        if ch[9]
          bitmap.font.color = ch[9]
          if (ch[16] & 1) != 0
            offset = 1
            [[-1,-1],[-1,0],[-1,1],[0,-1],[0,1],[1,-1],[1,0],[1,1]].each do |dx, dy|
              bitmap.draw_text(ch[1] + 1 + dx, ch[2] + 1 + dy, ch[3] + 2, ch[4], ch[0])
            end
          elsif (ch[16] & 2) != 0
            offset = 2
            [[-2,-2],[-2,0],[-2,2],[0,-2],[0,2],[2,-2],[2,0],[2,2]].each do |dx, dy|
              bitmap.draw_text(ch[1] + 2 + dx, ch[2] + 2 + dy, ch[3] + 4, ch[4], ch[0])
            end
          else
            bitmap.draw_text(ch[1] + 2, ch[2], ch[3] + 2, ch[4], ch[0])
            bitmap.draw_text(ch[1], ch[2] + 2, ch[3] + 2, ch[4], ch[0])
            bitmap.draw_text(ch[1] + 2, ch[2] + 2, ch[3] + 2, ch[4], ch[0])
          end
        end
        bitmap.font.color = ch[8]
        bitmap.draw_text(ch[1] + offset, ch[2] + offset, ch[3], ch[4], ch[0])
      end
    end
  end
  fmt_loc = Object.instance_method(:drawSingleFormattedChar).source_location
  natives = HardRPGEssentialsNatives
  natives.instance_variable_set(:@formatted_char_loc, nil)
  HardRPGStyledText.wrap_formatted_char
  check 'StyledText leaves a drawSingleFormattedChar whose text is not known to the game',
        Object.instance_method(:drawSingleFormattedChar).source_location == fmt_loc
  natives.instance_variable_set(:@formatted_char_loc, fmt_loc)
  HardRPGStyledText.wrap_formatted_char
  fmt_font = Struct.new(:color, :size, :bold, :italic, :name).new(nil, 24, false, false, 'Power Green')
  fmt_bmp = Class.new(fake_bmp.class) { define_method(:font) { fmt_font } }.new
  HardRPGStyledText.draw_modes[fmt_bmp.class] = :plain
  $fmt_orig_calls = 0
  drawSingleFormattedChar(fmt_bmp, ['P', 10, 20, 14, 24, false, true, false, bc, sc, false, false, 'Power Green', 24, nil, nil, 0])
  drawSingleFormattedChar(fmt_bmp, ['Q', 24, 20, 14, 24, false, false, false, bc, sc, false, false, 'Power Green', 24, nil, nil, 1])
  drawSingleFormattedChar(fmt_bmp, ['U', 38, 20, 14, 24, false, false, false, bc, sc, true, false, 'Power Green', 24, nil, nil, 0]) # underline falls back
  check 'StyledText accelerates drawSingleFormattedChar shadow and leaves outline and underline to the game',
        $fmt_orig_calls == 2 && fmt_bmp.styled_calls.length == 1 &&
        fmt_bmp.styled_calls[0] == [10, 20, 16, 24, 'P', 0, bc, sc, [2, 0, 0, 2, 2, 2]]
end

# --- HardRPGInfiniteFusion load_base_sprites_list_cache fast path ----------------------------
begin
  Dir.mktmpdir do |dir|
    base_file = File.join(dir, 'BASE_SPRITES')
    File.write(base_file, "1.png\n1a.png\n25.png\n")
    Settings.send(:remove_const, :BASE_SPRITES_FILE_PATH) if Settings.const_defined?(:BASE_SPRITES_FILE_PATH, false)
    Settings.const_set(:BASE_SPRITES_FILE_PATH, base_file)
    unless defined?(HardRPGCustomSpritesIndex)
      Object.const_set(:HardRPGCustomSpritesIndex, Class.new)
    end
    $base_native_calls = 0
    HardRPGCustomSpritesIndex.define_singleton_method(:load_base) do |path|
      $base_native_calls += 1
      { 1 => ['', 'a'], 25 => [''], :path => path }
    end
    $game_temp = Struct.new(:custom_sprites_list, :base_sprites_list).new({}, {})
    $base_super_calls = 0
    game_mod = Module.new do
      def self.load_base_sprites_list_cache
        $base_super_calls += 1
        $game_temp.base_sprites_list = { 99 => [''] }
      end
    end
    game_mod.singleton_class.prepend(HardRPGInfiniteFusion::CompactCustomSpritesList)
    game_mod.load_base_sprites_list_cache
    check 'Fast base sprites loader uses native load_base',
          $base_native_calls == 1 && $base_super_calls == 0 && $game_temp.base_sprites_list[1] == ['', 'a']
    game_mod.load_base_sprites_list_cache
    check 'Fast base sprites loader skips when already populated',
          $base_native_calls == 1 && $base_super_calls == 0
    $game_temp.base_sprites_list = {}
    $hardrpg_off = ['if-base-sprites']
    game_mod.load_base_sprites_list_cache
    check 'Fast base sprites loader respects if-base-sprites off switch',
          $base_super_calls == 1 && $game_temp.base_sprites_list == { 99 => [''] }
    $hardrpg_off = []
  end
end

# --- Loose-script section_text & EBS battle_sprites fast paths -------------------------------
begin
  require 'tmpdir'
  Dir.mktmpdir do |dir|
    Dir.chdir(dir) do
      File.write('sample_ebs.rb', <<~'RUBY')
        class Sprite
          def skew(angle=90)
            return false if !self.bitmap
            angle=angle*(Math::PI/180)
            bitmap=self.bitmap
            rect=Rect.new(0,0,bitmap.width,bitmap.height)
            width=rect.width+((rect.height-1)/Math.tan(angle))
            self.bitmap=Bitmap.new(width,rect.height)
            for i in 0...rect.height
              y=rect.height-i
              x=i/Math.tan(angle)
              self.bitmap.blt(x+rect.x,y+rect.y,bitmap,Rect.new(0,y,rect.width,1))
            end
          end
        end
        class AnimatedBitmapWrapper
          def update
            return false if @actualBitmap.disposed?
            return false if @speed < 1
            case @speed
            # frame skip
            when 1
              @frames=2
            when 2
              @frames=4
            when 3
              @frames=5
            when 4
              @frames=3
            end
            @frame+=1

            if @frame >=@frames
              # processes animation speed
              @currentIndex+=@direction
              @currentIndex=@loop_points[0] if @currentIndex >=@loop_points[1]
              @currentIndex=@loop_points[1]-1 if @currentIndex < @loop_points[0]
              @frame=0
            end
            @actualBitmap.clear
            @actualBitmap.stretch_blt(Rect.new(0,0,@width,@height),@bitmap,Rect.new(@currentIndex*(@width/@scale),0,@width/@scale,@height/@scale))
            yield @actualBitmap, @currentIndex, @scale if block_given?
            # updates the actual bitmap
          end
        end
      RUBY
      check 'section_text reads relative loose .rb scripts',
            HardRPGEssentialsNatives.section_text('sample_ebs.rb')&.include?('def skew')
      check 'section_text rejects absolute paths',
            HardRPGEssentialsNatives.section_text('/etc/passwd').nil?
      # Provide Norm & Bitmap version/skew hooks on test doubles
      Object.const_set(:HardRPGNative, Module.new) unless defined?(HardRPGNative)
      unless defined?(HardRPGNative::Norm)
        HardRPGNative.const_set(:Norm, Module.new do
          def self.norm_line(l); l.sub(/#.*/, '').strip.gsub(/\s+/, ' '); end
        end)
      end
      Sprite.class_eval { attr_accessor :bitmap unless method_defined?(:bitmap=) }
      Bitmap.class_eval do
        attr_reader :skew_calls, :stretch_calls, :width, :height
        def initialize(w = 0, h = 0); @width = w.to_i; @height = h.to_i; @disposed = false; end
        def disposed?; @disposed; end
        def __hardrpg_version; @ver ||= 1; end
        def __hardrpg_skew_rows(src, t); @ver = (@ver || 1) + 1; (@skew_calls ||= []) << [src, t]; end
        def clear; @ver = (@ver || 1) + 1; end
        def stretch_blt(*a); @ver = (@ver || 1) + 1; (@stretch_calls ||= []) << a; end
      end
      eval(File.read('sample_ebs.rb'), TOPLEVEL_BINDING, 'sample_ebs.rb', 1)
      # Respect off switch
      $hardrpg_off = ['ebs-sprites']
      check 'battle_sprites respects ebs-sprites off switch', !HardRPGEssentialsNatives.battle_sprites
      $hardrpg_off = []
      check 'battle_sprites installs Sprite#skew and AnimatedBitmapWrapper#update from loose script',
            HardRPGEssentialsNatives.battle_sprites &&
            HardRPGEssentialsNatives.installed['Sprite#skew'] == 'native skew_rows' &&
            HardRPGEssentialsNatives.installed['AnimatedBitmapWrapper#update'] == 'abw_hybrid'
      sp = Sprite.new
      src_b = Bitmap.new(100, 80)
      sp.bitmap = src_b
      sp.skew(74)
      check 'Sprite#skew routes through __hardrpg_skew_rows',
            sp.bitmap != src_b && sp.bitmap.skew_calls&.size == 1 && sp.bitmap.skew_calls[0][0].equal?(src_b)
      abw = AnimatedBitmapWrapper.allocate
      actual = Bitmap.new(64, 64)
      sheet = Bitmap.new(256, 32)
      abw.instance_variable_set(:@actualBitmap, actual)
      abw.instance_variable_set(:@bitmap, sheet)
      abw.instance_variable_set(:@speed, 3)
      abw.instance_variable_set(:@frames, 5)
      abw.instance_variable_set(:@frame, 0)
      abw.instance_variable_set(:@direction, 1)
      abw.instance_variable_set(:@currentIndex, 0)
      abw.instance_variable_set(:@loop_points, [0, 4])
      abw.instance_variable_set(:@width, 64)
      abw.instance_variable_set(:@height, 64)
      abw.instance_variable_set(:@scale, 2)
      yields = 0
      4.times { abw.update { yields += 1 } }
      check 'AnimatedBitmapWrapper#update skips unchanged frames while still yielding',
            actual.stretch_calls&.size == 1 && yields == 4
      abw.update { yields += 1 } # 5th frame advances currentIndex 0->1
      check 'AnimatedBitmapWrapper#update redraws when frame advances',
            actual.stretch_calls&.size == 2 && yields == 5

      # Loose-script resolution (Xenoverse bare basename + Reborn extensionless path) + battle_menu_cache
      unless defined?(HardRPGEssentials)
        module ::HardRPGEssentials
          def self.wrap(owner, name, tag)
            @wrapped ||= {}
            @wrap_gen ||= 0
            current = owner.instance_method(name)
            return false if @wrapped[[owner, name]] == current
            @wrap_gen += 1
            original = :"__hardrpg_#{tag}_#{@wrap_gen}"
            owner.send(:alias_method, original, name)
            owner.send(:define_method, name, yield(original))
            @wrapped[[owner, name]] = owner.instance_method(name)
            true
          end
        end
      end
      FileUtils.mkdir_p('Data/Scripts/EBS')
      FileUtils.mkdir_p('Scripts/Reborn')
      # Stand-ins with their own texts, listed as known below; the real texts are the checksums in
      # BATTLE_MENUS.
      File.write('Data/Scripts/EBS/074_Battle.rb', <<~'RUBY')
        class CommandMenuButtons < Sprite
          def update(index=0,mode=0)
            refresh(index,mode)
          end
          def refresh(index,mode=0)
            self.bitmap.clear
          end
        end
        class FightMenuButtons < Sprite
          def update(index=0,moves=nil,megaButton=0)
            refresh(index,moves,megaButton)
          end
          def refresh(index,moves,megaButton)
            return if !moves
            self.bitmap.clear
          end
        end
      RUBY
      File.write('Scripts/Reborn/Sample.rb', "class SampleReborn\n  def foo\n    42\n  end\nend\n")
      eval(File.read('Data/Scripts/EBS/074_Battle.rb'), TOPLEVEL_BINDING, '074_Battle.rb', 1)
      HardRPGEssentialsNatives.drop_boot_cache!
      check 'section_text resolves Xenoverse bare basename in nested Data/Scripts',
            HardRPGEssentialsNatives.section_text('074_Battle.rb')&.include?('class CommandMenuButtons')
      check 'section_text resolves Reborn extensionless path in Scripts',
            HardRPGEssentialsNatives.section_text('Reborn/Sample')&.include?('class SampleReborn')
      check 'method_body_at extracts exact normalized method body',
            HardRPGEssentialsNatives.method_body_at('Reborn/Sample', 2,
              HardRPGEssentialsNatives.section_text('Reborn/Sample')) == "def foo\n42"
      check 'battle_menu_cache takes only known texts of refresh', !HardRPGEssentialsNatives.battle_menu_cache
      known = { 'CommandMenuButtons' => :command, 'FightMenuButtons' => :moves }.to_h do |c, kind|
        loc = Object.const_get(c).instance_method(:refresh).source_location
        [c, { HardRPGEssentialsNatives.crc_key(HardRPGEssentialsNatives.def_text(loc)) => kind }]
      end
      HardRPGEssentialsNatives.singleton_class.send(:remove_const, :BATTLE_MENUS)
      HardRPGEssentialsNatives.singleton_class.const_set(:BATTLE_MENUS, known)
      HardRPGEssentialsNatives.instance_variable_set(:@bmenu_seen, nil)
      $hardrpg_off = ['battle-menu-cache']
      check 'battle_menu_cache respects battle-menu-cache off switch', !HardRPGEssentialsNatives.battle_menu_cache
      $hardrpg_off = []
      check 'battle_menu_cache wraps CommandMenuButtons and FightMenuButtons',
            HardRPGEssentialsNatives.battle_menu_cache &&
            HardRPGEssentialsNatives.installed['CommandMenuButtons#update'] == 'skip unchanged' &&
            HardRPGEssentialsNatives.installed['FightMenuButtons#update'] == 'skip unchanged'
      bmp_class = Class.new do
        attr_reader :draws, :version
        def initialize; @draws = []; @version = 0; end
        def __hardrpg_version; @version; end
        def clear; @draws.clear; @version += 1; end
        def blt(*a); @draws << a[0, 2] + [a[3].x, a[3].y]; @version += 1; end
        def bitmap; self; end
        def disposed?; false; end
      end
      fresh = lambda do |klass|
        o = klass.allocate
        o.instance_variable_set(:@test_bitmap, bmp_class.new)
        %i[@buttonbitmap @typebitmap @megaevobitmap].each { |v| o.instance_variable_set(v, bmp_class.new) }
        o.define_singleton_method(:bitmap) { @test_bitmap }
        o
      end
      runs = lambda { |o, *args| v = o.bitmap.version; o.update(*args); o.bitmap.version != v }
      cmd = fresh.(CommandMenuButtons)
      check 'CommandMenuButtons draws first, then only when index or mode change',
            [runs.(cmd, 0, 0), runs.(cmd, 0, 0), runs.(cmd, 1, 0), runs.(cmd, 1, 2), runs.(cmd, 1, 2)] ==
            [true, false, true, true, false]
      cmd.refresh(0, 0)
      check 'CommandMenuButtons draws again after a direct refresh', runs.(cmd, 1, 2)
      mv = Struct.new(:id, :pp, :totalpp, :type, :name)
      moves = [mv.new(1, 10, 10, 0, 'Tackle'), mv.new(2, 5, 5, 1, 'Ember'), mv.new(0, 0, 0, 0, ''), mv.new(0, 0, 0, 0, '')]
      fmb = fresh.(FightMenuButtons)
      seq = [runs.(fmb, 0, moves, 0), runs.(fmb, 0, moves, 0)]
      moves[0].pp = 9
      seq << runs.(fmb, 0, moves, 0) << runs.(fmb, 0, moves, 0)
      moves[1].type = 4
      seq << runs.(fmb, 0, moves, 0) << runs.(fmb, 0, moves, 1) << runs.(fmb, 0, moves, 1)
      moves[0].name << '!'
      seq << runs.(fmb, 0, moves, 1) << runs.(fmb, 0, moves, 1)
      check 'FightMenuButtons draws when PP, type, mega button or name change',
            seq == [true, false, true, false, true, true, false, true, false]
      check 'FightMenuButtons without moves runs the game method', !runs.(fmb, 0, nil, 0)
      changed_menu = File.read('Data/Scripts/EBS/074_Battle.rb').gsub('self.bitmap.clear', 'self.bitmap.clear; @other=1')
      File.write('Data/Scripts/EBS/075_Battle.rb', changed_menu)
      eval(changed_menu, TOPLEVEL_BINDING, '075_Battle.rb', 1)
      HardRPGEssentialsNatives.drop_boot_cache!
      HardRPGEssentialsNatives.battle_menu_cache
      check 'battle_menu_cache leaves a changed refresh alone',
            CommandMenuButtons.instance_method(:update).source_location[0] == '075_Battle.rb'
      HardRPGEssentialsNatives.drop_boot_cache!

      # Shared v21 SpriteWindow x=/y=/zoom_x=/zoom_y=/opacity= no-op privRefresh skip
      win_src = <<~'RUBY'
        class SpriteWindow
          attr_reader :x, :y, :zoom_x, :zoom_y, :opacity, :refreshes
          def initialize
            @x = 0; @y = 0; @zoom_x = 1.0; @zoom_y = 1.0; @opacity = 255
            @visible = true; @refreshes = 0
          end
          def privRefresh; @refreshes += 1; end
          def x=(value)
            @x = value
            privRefresh if @visible
          end
          def y=(value)
            @y = value
            privRefresh if @visible
          end
          def zoom_x=(value)
            @zoom_x = value
            privRefresh if @visible
          end
          def zoom_y=(value)
            @zoom_y = value
            privRefresh if @visible
          end
          def opacity=(value)
            @opacity = value
            @opacity = 0 if @opacity < 0
            @opacity = 255 if @opacity > 255
            privRefresh if @visible
          end
        end
      RUBY
      File.write('Data/Scripts/004_SpriteWindow.rb', win_src)
      eval(win_src, TOPLEVEL_BINDING, '004_SpriteWindow.rb', 1)
      HardRPGEssentialsNatives.drop_boot_cache!
      HardRPGEssentialsNatives.instance_variable_set(:@window_opacity_seen, nil)
      HardRPGEssentialsNatives.instance_variable_set(:@window_setter_seen, nil)
      $hardrpg_off = ['ess-sprites-fast']
      check 'SpriteWindow v21 setters respect ess-sprites-fast off switch',
            !HardRPGEssentialsNatives.window_opacity_skip
      $hardrpg_off = []
      HardRPGEssentialsNatives.instance_variable_set(:@window_opacity_seen, nil)
      HardRPGEssentialsNatives.instance_variable_set(:@window_setter_seen, nil)
      check 'SpriteWindow v21 setters install', HardRPGEssentialsNatives.window_opacity_skip
      sw = SpriteWindow.new
      sw.x = 0; sw.y = 0; sw.zoom_x = 1.0; sw.zoom_y = 1.0; sw.opacity = 255
      check 'SpriteWindow skips privRefresh on unchanged values', sw.refreshes == 0
      sw.x = 10; sw.y = 20; sw.zoom_x = 2.0; sw.zoom_y = 2.0; sw.opacity = 128
      check 'SpriteWindow runs privRefresh when values change', sw.refreshes == 5
      sw.x = 10; sw.y = 20; sw.opacity = 128
      check 'SpriteWindow skips privRefresh again after update', sw.refreshes == 5

      # PluginScripts.rxdata reading + Carmaniac SpeechBubble lazy eval and once-per-frame dedup
      sb_src = <<~'RUBY'
        module SpeechBubble
          def self.active_bubbles; @active ||= []; end
          def self.update_all; @all_calls = (@all_calls || 0) + 1; update_comment_bubbles; end
          def self.update_comment_bubbles
            return unless $game_map && $game_map.events

            $game_map.events.each_value do |ev|
              next unless ev.should_update_for_bubble? # important
              next unless ev.list
              next unless ev.instance_variable_defined?(:@speechbubble_comment_data)
              args_str = ev.instance_variable_get(:@speechbubble_comment_data)
              begin
                args = eval("[#{args_str}]") # kept for compatibility; wrapped in rescue
              rescue
                next
              end

              # Determine target: player (-1) or event itself
              target_id = args[0].is_a?(Integer) ? args[0] : ev.id
              target = target_id == -1 ? $game_player : $game_map.events[target_id]
              next unless target

              # Parse optional max distance (tiles -> pixels)
              max_distance_tiles = args.find { |a| a.is_a?(Hash) && a[:Max] }&.[](:Max)
              max_distance_pixels = max_distance_tiles ? max_distance_tiles * 32 : nil

              # Distance from player to the original event (ev)
              dx = $game_player.screen_x - ev.screen_x
              dy = $game_player.screen_y - ev.screen_y
              distance2 = dx * dx + dy * dy

              if max_distance_pixels && distance2 > max_distance_pixels * max_distance_pixels
                ev.instance_variable_set(:@speechbubble_ready, true)
                ev.instance_variable_set(:@speechbubble_active, false)
                next
              end

              ready = ev.instance_variable_get(:@speechbubble_ready)
              active = ev.instance_variable_get(:@speechbubble_active)
              next unless ready && !active && (!max_distance_pixels || distance2 <= max_distance_pixels * max_distance_pixels)

              # Check for existing bubble for target
              existing = active_bubbles.find { |b| b[:event_id] == target_id }
              if existing
                existing[:window].visible = true
                existing[:faded_in] = true
                existing[:timer_start] = Graphics.frame_count
              else
                # Determine text and options
                if target_id == -1
                  text = args[1].is_a?(String) ? args[1] : ""
                  remaining_args = args[2..] || []
                else
                  text = args[0].is_a?(String) ? args[0] : ""
                  remaining_args = args[1..] || []
                end
                pbSpeechBubble(target_id, text, *remaining_args)
                if target_id == -1
                  new_bubble = active_bubbles.last
                  new_bubble[:source_event_id] = ev.id if new_bubble
                end
              end

              ev.instance_variable_set(:@speechbubble_active, true)
              ev.instance_variable_set(:@speechbubble_ready, false)
            end
          end
        end
        class Window_AdvancedTextPokemon
          def speechbubble_message_update; @msg_upd = (@msg_upd || 0) + 1; end
          def update
            speechbubble_message_update
            SpeechBubble.update_all if $scene.is_a?(Scene_Map)
          end
        end
      RUBY
      File.binwrite('Data/PluginScripts.rxdata', Marshal.dump([['I need this', {}, [['overworld/npc_bubbles.rb', Zlib::Deflate.deflate(sb_src)]]]]))
      eval(sb_src, TOPLEVEL_BINDING, '[I need this] npc_bubbles.rb', 1)
      HardRPGEssentialsNatives.drop_boot_cache!
      check 'section_text reads packed PluginScripts.rxdata entry',
            HardRPGEssentialsNatives.section_text('[I need this] npc_bubbles.rb')&.include?('def self.update_comment_bubbles')
      $hardrpg_off = ['ess-speech-bubble-fast']
      check 'speech_bubble_fast respects ess-speech-bubble-fast off switch',
            !HardRPGEssentialsNatives.speech_bubble_fast
      $hardrpg_off = []
      check 'speech_bubble_fast installs from PluginScripts text',
            HardRPGEssentialsNatives.speech_bubble_fast &&
            HardRPGEssentialsNatives.installed['SpeechBubble.update_comment_bubbles'] == 'lazy eval' &&
            HardRPGEssentialsNatives.installed['Window_AdvancedTextPokemon#update'] == 'once per frame'
      $sb_eval_count = 0
      $sb_opened = []
      Object.send(:define_method, :sb_test_text) { $sb_eval_count += 1; 'hi' }
      Object.send(:define_method, :pbSpeechBubble) { |tid, txt, *rest| $sb_opened << [tid, txt, rest] }
      sb_ev_cls = Class.new do
        attr_accessor :id, :screen_x, :screen_y, :list, :should_calls
        def initialize(id, x, y, data = nil)
          @id = id; @screen_x = x; @screen_y = y; @list = [1]; @should_calls = 0
          if data
            @speechbubble_comment_data = data
            @speechbubble_ready = true
            @speechbubble_active = false
          end
        end
        def should_update_for_bubble?; @should_calls += 1; true; end
      end
      ev_plain = sb_ev_cls.new(1, 100, 100)
      ev_far   = sb_ev_cls.new(2, 500, 500, 'sb_test_text, 2, :F, :Max => 4')
      $game_player = sb_ev_cls.new(-1, 100, 100)
      $game_map = Struct.new(:events).new({ 1 => ev_plain, 2 => ev_far })
      class ::Scene_Map; end unless defined?(::Scene_Map)
      $scene = ::Scene_Map.new
      Graphics.define_singleton_method(:frame_count) { @fc ||= 10 }
      Graphics.define_singleton_method(:frame_count=) { |v| @fc = v }
      SpeechBubble.update_all
      check 'speech_bubble skips non-bubble events and out-of-range eval',
            ev_plain.should_calls == 0 && ev_far.should_calls == 1 && $sb_eval_count == 0 && $sb_opened.empty?
      ev_far.screen_x = 120; ev_far.screen_y = 120
      SpeechBubble.update_all
      check 'speech_bubble runs eval once when ready and in range',
            $sb_eval_count == 1 && $sb_opened.size == 1 && $sb_opened[0][1] == 'hi'
      SpeechBubble.update_all
      check 'speech_bubble skips eval on subsequent frames while active',
            $sb_eval_count == 1
      win = Window_AdvancedTextPokemon.new
      before_calls = SpeechBubble.instance_variable_get(:@all_calls)
      win.update
      check 'Window_AdvancedTextPokemon#update skips duplicate update_all on same frame',
            SpeechBubble.instance_variable_get(:@all_calls) == before_calls
      Graphics.frame_count = 11
      win.update
      check 'Window_AdvancedTextPokemon#update still runs update_all on a new frame',
            SpeechBubble.instance_variable_get(:@all_calls) == before_calls + 1

      # 004_Input.rb v21 controls remapping fast paths (input_to_keys cache + refresh_axis_array idle skip)
      module ::System; def self.uptime; 1.0; end; end unless defined?(::System)
      in_src = <<~'RUBY'
        module ::Input
          module Controller
            @left = [0.0, 0.0]; @right = [0.0, 0.0]; @trig = [0.0, 0.0]
            class << self
              attr_accessor :left, :right, :trig
              def axes_left; @left; end
              def axes_right; @right; end
              def axes_trigger; @trig; end
            end
          end
          DEFAULT_INPUT_MAPPINGS = { 1 => [[:UP], [:DPAD_UP]] }
          ENABLE_GAMEPAD_AXIS = true
          AXIS_HASH = { LSTICK_LEFT: :LSTICK_LEFT }
          AXIS_THRESHOLD = 0.5
          AXIS_REPEAT_INITIAL_DELAY = 0.5
          AXIS_REPEAT_DELAY = 0.1
          @@axis_states = {}
          @@axis_states_old = {}
          @@axis_states_trigger = {}
          @@axis_states_repeat = {}
          @@axis_states_release = {}
          @@axis_states_trigger_time = {}
          @@axis_states_repeat_time = {}
          def self.axis_state(key)
            @axis_calls = (@axis_calls || 0) + 1
            key == :LSTICK_LEFT ? -Controller.axes_left[0] : 0.0
          end
          def self.axis_calls; @axis_calls || 0; end
          def self.input_to_keys(input)
            ret = [DEFAULT_INPUT_MAPPINGS.dig(input, 0)&.clone || [], DEFAULT_INPUT_MAPPINGS.dig(input, 1)&.clone || []]
            if $PokemonSystem && $PokemonSystem.controls[input]
              ret[0].push($PokemonSystem.controls[input][0]) if $PokemonSystem.controls[input][0]
              ret[1].push($PokemonSystem.controls[input][1]) if $PokemonSystem.controls[input][1]
            end
            return (ret[0].empty? && ret[1].empty?) ? nil : ret
          end
          def self.refresh_axis_array
            return if !ENABLE_GAMEPAD_AXIS
            AXIS_HASH.each_key do |k|
              @@axis_states_trigger_time[k] ||= 0
              @@axis_states_repeat_time[k] ||= 0
              @@axis_states_old[k] = @@axis_states[k]
              @@axis_states[k] = axis_state(k) > AXIS_THRESHOLD
              @@axis_states_trigger[k] =  @@axis_states[k] && !@@axis_states_old[k]
              @@axis_states_release[k] = !@@axis_states[k] &&  @@axis_states_old[k]
              @@axis_states_trigger_time[k] = System.uptime if @@axis_states_trigger[k]
              @@axis_states_repeat[k] = @@axis_states_trigger[k] ||
                                        (@@axis_states[k] &&
                                         System.uptime >= @@axis_states_trigger_time[k] + AXIS_REPEAT_INITIAL_DELAY &&
                                         System.uptime >= @@axis_states_repeat_time[k] + AXIS_REPEAT_DELAY)
              @@axis_states_repeat_time[k] = System.uptime if @@axis_states_repeat[k]
            end
          end
        end
      RUBY
      File.write('Data/Scripts/004_Input.rb', in_src)
      eval(in_src, TOPLEVEL_BINDING, '004_Input.rb', 1)
      HardRPGEssentialsNatives.drop_boot_cache!
      $hardrpg_off = ['ess-input-fast']
      check 'v21_input_fast respects ess-input-fast off switch', !HardRPGEssentialsNatives.v21_input_fast
      $hardrpg_off = []
      check 'v21_input_fast installs both Input.input_to_keys and Input.refresh_axis_array',
            HardRPGEssentialsNatives.v21_input_fast &&
            HardRPGEssentialsNatives.installed['Input.input_to_keys'] == 'cached' &&
            HardRPGEssentialsNatives.installed['Input.refresh_axis_array'] == 'idle skip'
      $PokemonSystem = Struct.new(:controls).new({ 1 => [:W, nil] })
      k1 = ::Input.input_to_keys(1)
      k2 = ::Input.input_to_keys(1)
      check 'Input.input_to_keys returns cached identical array', k1 == [%i[UP W], [:DPAD_UP]] && k1.equal?(k2)
      $PokemonSystem.controls[1] = [:I, :LSTICK_UP]
      k3 = ::Input.input_to_keys(1)
      check 'Input.input_to_keys refreshes when controls change', k3 == [%i[UP I], %i[DPAD_UP LSTICK_UP]]
      ::Input.refresh_axis_array
      c1 = ::Input.axis_calls
      ::Input.refresh_axis_array
      ::Input.refresh_axis_array
      check 'Input.refresh_axis_array skips axis loop while all axes stay idle', ::Input.axis_calls == c1
      ::Input::Controller.left = [-0.9, 0.0]
      ::Input.refresh_axis_array
      check 'Input.refresh_axis_array wakes immediately when stick crosses threshold',
            ::Input.axis_calls == c1 + 1 && ::Input.class_variable_get(:@@axis_states)[:LSTICK_LEFT] == true
      ::Input::Controller.left = [0.0, 0.0]
      ::Input.refresh_axis_array
      check 'Input.refresh_axis_array runs release frame before returning to idle',
            ::Input.axis_calls == c1 + 2 && ::Input.class_variable_get(:@@axis_states_release)[:LSTICK_LEFT] == true
      ::Input.refresh_axis_array
      c_idle = ::Input.axis_calls
      ::Input.refresh_axis_array
      check 'Input.refresh_axis_array re-enters idle skip after release clears', ::Input.axis_calls == c_idle

      HardRPGEssentialsNatives.drop_boot_cache!
    end
  end
end

puts "essentials-modern: #{$checks} checks passed"
