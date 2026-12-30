# Native Pokemon Essentials methods (preload, RPG Maker XP). The engine
# (binding/essentials-natives.cpp) has C versions of methods every Essentials map runs many times a
# frame: Game_Map#terrain_tag / bush? / deepBush? / in_range?, Game_Character#bush_depth,
# Spriteset_Map#in_range?, ReflectedSprite#update and the SpriteResizer Sprite readers and writers.
# After each game script section this file looks at those methods: one whose text (comments and
# spacing ignored) is a known one is swapped for the C version of that text. A game that edited a
# method keeps its own. Uranium's terrain checks also lean on PBTerrain.isBridge?: they are native
# only while that is the default one-liner, and the Ruby methods come back if a later section
# changes it.
#
# It also gives Essentials' LargePlane (fog, panorama and menu backgrounds) the engine's Plane:
# LargePlane cleared and re-tiled a screen-sized bitmap with blt every time ox/oy changed, which
# a scrolling fog does every frame (Pokemon Uranium's Amatree Town: about a sixth of the frame).
# The engine Plane tiles on the GPU. Only the known LargePlane texts are replaced.
#
# Set $hardrpg_essentials_natives = false in a per-game shim to keep every method in Ruby.
# Pokemon Essentials, found once from the game's scripts before they run. Everything here and
# the engine's Essentials memory rules stay off for other games.
module HardRPGEssentialsGame
  def self.on?
    return @on unless @on.nil?
    @on = ($RGSS_SCRIPTS || []).any? { |s| s.is_a?(Array) && s[3].is_a?(String) && s[3].include?('class PokeBattle_Battler') }
  end
end
module HardRPGEssentialsGame
  # Essentials v19+ games (Infinite Fusion, Nova, etc.) and Reborn keep scripts in
  # loose folders rather than Scripts.rxdata sections, so PokeBattle_Battler never
  # appears in $RGSS_SCRIPTS. Detect all of them so memory rules and Essentials
  # fast paths activate across the full Essentials suite.
  def self.folder_scripts?
    return @folder unless @folder.nil?
    @folder = (
      (File.directory?('Data/Scripts') &&
       (File.exist?('Data/encounters.dat') || File.exist?('Data/species.dat') ||
        File.exist?('Data/map_metadata.dat') || File.exist?('Data/messages_game.dat') ||
        File.exist?('Data/messages.dat'))) ||
      (File.file?('Scripts/Reborn/Bootstrap.rb') && File.file?('Scripts/ScriptLoader.rb')) ||
      (File.directory?('Scripts') && File.file?('Data/messages.dat'))
    )
  rescue StandardError
    @folder = false
  end

  # Essentials v19+ as released: scripts packed in Scripts.rxdata like the old versions, but with the
  # battler class renamed to Battle::Battler (v20) and the map drawn by TilemapRenderer (Pokemon
  # Naughty Version, v21.1).
  def self.packed_modern?
    return @packed unless @packed.nil?
    @packed = ($RGSS_SCRIPTS || []).any? { |s| s.is_a?(Array) && s[3].is_a?(String) && s[3].include?('class TilemapRenderer') }
  end

  def self.modern?
    folder_scripts? || packed_modern?
  end

  # An older game (v16-v18, map drawn by TilemapLoader) whose one packed script evaluates a folder of
  # script files and starts the game from it (Pokemon Xenoverse). HardRPGCompat's fixes run after
  # every packed script, so none ever ran there: the game installed its fonts and asked to be
  # restarted at every start. They run at the first frame, and again when another scene starts.
  def self.old_in_folder?
    folder_scripts? && defined?(::TilemapLoader) && defined?(::PokeBattle_Battler) && !defined?(::TilemapRenderer)
  end

  def self.scene_fixes
    scene = $scene.class
    return if @fixed_scene == scene
    @fixed_scene = scene
    if old_in_folder? && defined?(HardRPGCompat)
      HardRPGCompat.run
    end
    if folder_scripts? && !@folder_natives_done && scene != NilClass &&
       defined?(HardRPGEssentialsNatives)
      @folder_natives_done = true
      HardRPGEssentialsNatives.check
    end
  end

  def self.any?
    on? || modern?
  end
end
HardRPGEssentialsNative.memory_rules if HardRPGEssentialsGame.any? &&
                                        defined?(HardRPGEssentialsNative) &&
                                        HardRPGEssentialsNative.respond_to?(:memory_rules)

# Pokemon Infinite Fusion does not fit the Vita's memory as shipped:
# - messages.dat (30 MB) keeps species names, kinds, Pokedex entries and form names in four tables of
#   1,000,030 entries (one per possible fusion) of which 596 are filled: Marshal.load makes 4 million
#   strings, more than the Vita has. HardRPGEssentialsNative.load_messages reads the same file and
#   keeps only the filled entries of such tables (every name, description and the French file stay);
# - the intro film keeps all 230 full-screen frames in the picture cache (~170 MB): each frame is
#   let go once it has been shown, as the film shows every frame once;
# - copyKeybindings copies PC controller mappings into the save folder (unused on the Vita, and the
#   game then asks to be restarted).
# The game's methods are replaced the moment they are defined (scripts load from Data/Scripts later).
class HardRPGSparseMessages < Hash
  def length
    @length || super
  end
  alias size length
end

module HardRPGInfiniteFusion
  def self.on?
    return @on unless @on.nil?
    @on = HardRPGEssentialsGame.folder_scripts? &&
          (File.read('Game.ini', 4096) =~ /^\s*Title\s*=\s*infinite\s*fusion\s*$/i ? true : false)
  rescue StandardError
    @on = false
  end

  module Shared
    # The game reads all 170,000 lines of the sprite credits file for every sprite it picks (three
    # times per title screen cycle: ~1.3 million objects, ~10 s and ~20 MB on the Vita). Same answer
    # from one cached copy of the file, looking only at lines that start with the sprite name.
    def map_alt_sprite_letters_for_pokemon(spriteName)
      HardRPGInfiniteFusion.alt_sprite_letters(spriteName.to_s)
    end

    # getSpriteCredits scans all 170,000 lines of Sprite_Credits.csv on every fusion and Pokedex
    # sprite lookup (~7-8.6 s stall on Vita). Answer from the same cached credits_text buffer.
    def getSpriteCredits(spriteName)
      return super if Array($hardrpg_off).include?('if-credits')
      HardRPGInfiniteFusion.sprite_credits(spriteName)
    end

    # getCustomSpeciesList lists 501 folders, whose files it then does not use, and makes several
    # objects for each of the 226,000 lines of CUSTOM_SPRITES at every title screen (~16 s and 22 MB
    # on the Vita). Same Array, in the file's order and with its repeats (a Pokemon with more
    # drawings is drawn more often), without those objects. Any unusual line: the game's method.
    def getCustomSpeciesList(allowOnline = true, redownload_file = false)
      unless Array($hardrpg_off).include?('if-species')
        list = HardRPGInfiniteFusion.custom_species
        return list if list
      end
      super
    end
  end

  def self.custom_species
    return nil unless defined?(HardRPGCustomSpritesIndex) && HardRPGCustomSpritesIndex.respond_to?(:species_list)
    path = Settings::CUSTOM_SPRITES_FILE_PATH
    st = File.stat(path)
    sig = [path, st.size, st.mtime.to_i, NB_POKEMON]
    if @species_sig != sig
      @species = HardRPGCustomSpritesIndex.species_list(path, NB_POKEMON)
      @species_sig = sig
    end
    @species && @species.dup # the caller's own, as the game's (memory is shared until it changes it)
  rescue StandardError
    nil
  end

  def self.credits_text
    path = Settings::CREDITS_FILE_PATH
    st = File.stat(path)
    sig = [path, st.size, st.mtime.to_i]
    if @credits_sig != sig
      @credits_text = nil
      @credits_text = "\n" + File.binread(path)
      @credits_sig = sig
    end
    @credits_text
  end

  # map_alt_sprite_letters_for_pokemon of Infinite Fusion 6.x, over the cached text.
  def self.alt_sprite_letters(name)
    text = credits_text
    alt = {}
    return alt if name.empty?
    key = "\n" + name.b
    pos = 0
    while (pos = text.index(key, pos))
      start = pos + 1
      stop = text.index("\n", start)
      line = stop ? text[start..stop] : text[start..-1]
      pos = start
      row = line.force_encoding(Encoding::UTF_8).split(',')
      sprite_name = row[0]
      next unless sprite_name && sprite_name.start_with?(name)
      if sprite_name.length > name.length
        letter = sprite_name[name.length]
        alt[letter] = row[2] ? row[2] : nil if letter.match?(/[a-zA-Z]/)
      else
        alt[''] = row[2] ? row[2].gsub("\n", '') : nil
      end
    end
    alt
  end

  # getSpriteCredits(spriteName) of Infinite Fusion 6.x, over the cached text.
  def self.sprite_credits(name)
    return nil unless name.is_a?(String) && !name.empty? && !name.include?(',')
    text = credits_text
    pos = text.index("\n" + name.b + ',')
    return nil unless pos
    start = pos + 1
    stop = text.index("\n", start)
    line = stop ? text[start..stop] : text[start..-1]
    line.force_encoding(Encoding::UTF_8).split(',')[1]
  end

  # The game loads Data/messages.dat at boot (MessageTypes @@messages) and again, the first
  # time a text is missing, for @@messagesFallback: two copies of the same file, which does
  # not fit in memory after New Game. Messages of the same unchanged file share one copy
  # (the game only reads them; Messages#set is used by the compiler alone).
  @loaded_messages = {}
  class << self
    attr_reader :loaded_messages
  end

  module SparseMessageFile
    def loadMessageFile(filename)
      if filename.is_a?(String) && HardRPGEssentialsNative.respond_to?(:load_messages) && File.file?(filename)
        st = File.stat(filename)
        key = [filename.tr('\\', '/').downcase.sub(%r{\A\./}, ''), st.size, st.mtime.to_i]
        shared = HardRPGInfiniteFusion.loaded_messages[key]
        return @messages = shared if shared
        loaded = HardRPGEssentialsNative.load_messages(filename, HardRPGSparseMessages)
        if loaded.is_a?(Array)
          HardRPGInfiniteFusion.loaded_messages[key] = loaded
          @messages = loaded
          return @messages
        end
      end
      super
    end
  end

  # Movie#playInViewPort of Infinite Fusion 6.x, with each frame's picture let go after it is shown.
  module FrameByFrameFilm
    def playInViewPort(viewport)
      @finished = false
      @currentFrame = 1
      @initialTime = Time.now
      @timeElapsed = Time.now
      ahead = HardRPGInfiniteFusion::FILM_AHEAD
      (1..[ahead, @maxFrame].min).each { |n| HardRPGInfiniteFusion.prefetch_image(sprintf(@framesPath, n)) }
      pbBGMPlay(@bgm)
      while @currentFrame <= @maxFrame
        break if Input.trigger?(Input::C) && @canStopEarly
        upcoming = @currentFrame + ahead
        HardRPGInfiniteFusion.prefetch_image(sprintf(@framesPath, upcoming)) if upcoming <= @maxFrame
        frame = sprintf(@framesPath, @currentFrame)
        picture = Sprite.new(viewport)
        picture.bitmap = HardRPGInfiniteFusion.film_frame(frame)
        picture.visible = true
        pbWait(Graphics.frame_rate / 20)
        bitmap = picture.bitmap
        picture.dispose
        bitmap.dispose if bitmap && !bitmap.disposed?
        @currentFrame += 1
      end
      @finished = true
      pbBGMStop
    end
  end

  # load_bitmap_from_spritesheet of the custom, base and autogen sprite loaders: the same 96x96
  # square, decoded alone from the sheet instead of loading the whole 1920x2784 sheet (21 MB).
  module SheetSquare
    def load_bitmap_from_spritesheet(pif_sprite)
      bitmap = HardRPGInfiniteFusion.sheet_square(self, pif_sprite)
      bitmap || super
    end
  end

  FILM_AHEAD = 3

  # Urgent: the prefetch worker reads it at once instead of waiting for a quiet card.
  def self.prefetch_image(name)
    System.prefetch_asset(:image, name, true) if System.respond_to?(:prefetch_asset)
  rescue StandardError
    nil
  end

  # pbBitmap(frame) without its file search (several file checks, ~18 ms on the Vita) for each of
  # the 230 frames once the film's folder has been found; any other case is pbBitmap itself.
  def self.film_frame(frame)
    folder = frame.tr('\\', '/')[/\A(.*)\//, 1]
    if folder && @film_folder != folder && pbResolveBitmap(frame)
      @film_folder = folder
    end
    if folder && @film_folder == folder && File.file?(frame.tr('\\', '/') + '.png')
      bmp = RPG::Cache.load_bitmap_path(frame)
      bmp.storedPath = frame if bmp.respond_to?(:storedPath=)
      return bmp
    end
    pbBitmap(frame)
  rescue StandardError
    pbBitmap(frame)
  end

  def self.sheet_square(loader, pif_sprite)
    return nil unless HardRPGEssentialsNative.respond_to?(:png_region)
    klass = loader.class
    size = klass::SPRITE_SIZE
    if defined?(BaseSpriteExtracter) && loader.is_a?(BaseSpriteExtracter)
      index = loader.letters_to_index(pif_sprite.alt_letter.to_s)
      columns = klass::NB_COLUMNS_BASESPRITES
    else
      index = pif_sprite.body_id
      columns = klass::COLUMNS
    end
    x, y = loader.get_sprite_position_on_spritesheet(index, size, columns)
    path = pbResolveBitmap(loader.getSpritesheetPath(pif_sprite))
    return nil unless path.is_a?(String)
    path = path.tr('\\', '/')
    path += '.png' unless path =~ /\.png\z/i
    data = HardRPGEssentialsNative.png_region(path, x, y, size, size)
    return nil unless data
    bitmap = Bitmap.new(size, size)
    bitmap.raw_data = data
    bitmap
  rescue StandardError
    nil
  end

  # TilemapRenderer::TilesetBitmaps for tilesets taller than a texture (Infinite Fusion's
  # Indoor tileset is 256x35968): the game loads the whole image (37 MB) and copies it into a
  # 2304x4096 bitmap (another 37 MB) that the Vita cannot place, so every frame retried with a
  # full collection (2.6 s per frame in the player's house). Here the tileset is a 256x4096
  # bitmap holding only the rows the loaded maps use, read from the PNG (png_rows); a row a map
  # shows later is added when a tile asks for it. Maps that use more rows get more columns of
  # 256 pixels (Pokemon Nova's first town uses 158). Same pixels, same tiles.
  module PackedTileset
    def add(filename)
      return super if is_a?(TilemapRenderer::AutotileBitmaps) || nil_or_empty?(filename) || @bitmaps[filename]
      pk = HardRPGInfiniteFusion.packed_tileset(filename)
      return super unless pk
      (@hardrpg_packed ||= {})[filename] = pk
      pk[:owner] = self
      self[filename] = pk[:bitmap]
      @load_counts[filename] = 1
      HardRPGInfiniteFusion.pack_rows(pk, filename, [])
    end

    def remove(filename)
      if @hardrpg_packed && @hardrpg_packed[filename] && @load_counts[filename].to_i <= 1
        @hardrpg_packed.delete(filename)
      end
      super
    end

    def set_src_rect(tile, tile_id)
      pk = @hardrpg_packed && tile.filename && @hardrpg_packed[tile.filename]
      return super unless pk && !is_a?(TilemapRenderer::AutotileBitmaps)
      index = tile_id - TilemapRenderer::TILESET_START_ID
      row = index / TilemapRenderer::TILESET_TILES_PER_ROW
      slot = pk[:rows][row] || HardRPGInfiniteFusion.pack_rows(pk, tile.filename, [row])[row]
      column, slot = (slot || 0).divmod(PACKED_ROWS)
      tile.src_rect.x = (index % TilemapRenderer::TILESET_TILES_PER_ROW) * TilemapRenderer::SOURCE_TILE_WIDTH + column * 256
      tile.src_rect.y = slot * TilemapRenderer::SOURCE_TILE_HEIGHT
    end
  end

  PACKED_ROWS = 128 # one column, 256x4096: 4 MB (2 MB in 16-bit); render_maps knows this number too
  PACKED_COLUMNS = 4

  # A packed tileset record for a PNG tileset 256 wide and taller than a texture, else nil.
  def self.packed_tileset(filename)
    return nil unless HardRPGEssentialsNative.respond_to?(:png_rows)
    path = pbResolveBitmap('Graphics/Tilesets/' + filename)
    return nil unless path.is_a?(String)
    path = path.tr('\\', '/')
    path += '.png' unless path =~ /\.png\z/i
    head = File.binread(path, 24) rescue nil
    return nil unless head && head.bytesize == 24 && head[0, 8] == "\x89PNG\r\n\x1a\n".b
    width, height = head[16, 8].unpack('NN')
    return nil unless width == 256 && height > Bitmap.max_size
    { path: path, rows: {}, columns: 1, height_rows: height / 32, bitmap: Bitmap.new(256, PACKED_ROWS * 32) }
  rescue StandardError
    nil
  end

  # Tileset rows used by the loaded maps drawn with this tileset. Asked on every tile the camera
  # moves, so a map is only counted again when its tiles changed.
  def self.used_rows(filename)
    mf = (defined?($map_factory) && $map_factory) || (defined?($MapFactory) && $MapFactory)
    maps = ((mf && mf.maps) || []) + (defined?($game_map) ? [$game_map] : [])
    old = @map_rows || {}
    @map_rows = {}
    rows = []
    use_native = defined?(HardRPGEssentialsNative) && HardRPGEssentialsNative.respond_to?(:table_used_rows) &&
                 !Array($hardrpg_off).include?('batched-tilemap-fast')
    maps.compact.uniq.each do |map|
      data = map.data rescue nil
      next unless data
      seen = old[map.map_id]
      if use_native
        prev_rev = (seen && seen[0].equal?(data)) ? seen[1] : nil
        res = HardRPGEssentialsNative.table_used_rows(data, prev_rev)
        if res == false
          @map_rows[map.map_id] = seen
        elsif res.is_a?(Array)
          seen = [data, res[0], res[1]]
          @map_rows[map.map_id] = seen
        else
          next
        end
        rows |= seen[2] if (map.tileset_name rescue nil) == filename
      else
        dump = data._dump(0)
        seen = [dump, map_rows(dump)] unless seen && seen.size == 2 && seen[0] == dump
        @map_rows[map.map_id] = seen
        rows |= seen[1] if (map.tileset_name rescue nil) == filename
      end
    end
    rows
  end

  # The tileset rows in a dumped map table: five 32-bit sizes, then the 16-bit tile ids.
  def self.map_rows(dump)
    rows = {}
    dump.unpack('@20s<*').each { |t| rows[(t - 384) >> 3] = true if t >= 384 }
    rows.keys
  end

  # Gives a full packed bitmap all the columns its tileset can use. The rows it has stay where
  # they are; sprites that still show the old bitmap keep it until they are set again.
  def self.grow_packed(pk, filename)
    columns = [(pk[:height_rows] + PACKED_ROWS - 1) / PACKED_ROWS, PACKED_COLUMNS].min
    return if columns <= pk[:columns] || !pk[:owner]
    bitmap = Bitmap.new(256 * columns, PACKED_ROWS * 32)
    bitmap.blt(0, 0, pk[:bitmap], pk[:bitmap].rect)
    pk[:bitmap] = bitmap
    pk[:columns] = columns
    pk[:owner][filename] = bitmap
    ($scene.map_renderer.refresh rescue nil)
  end

  # Adds the rows the loaded maps use plus `extra` to the packed bitmap; one that is full grows,
  # and is repacked from scratch when it cannot. Returns the row => slot table.
  def self.pack_rows(pk, filename, extra)
    want = (used_rows(filename) | extra).select { |r| r >= 0 && r < pk[:height_rows] }
    missing = want.reject { |r| pk[:rows].key?(r) }
    return pk[:rows] if missing.empty?
    grow_packed(pk, filename) if pk[:rows].size + missing.size > PACKED_ROWS * pk[:columns]
    room = PACKED_ROWS * pk[:columns]
    if pk[:rows].size + missing.size > room
      pk[:rows] = {}
      pk[:rows_arr] = nil
      missing = (extra | want).first(room)
      ($scene.map_renderer.refresh rescue nil)
    end
    size = 256 * 32 * 4
    data = HardRPGEssentialsNative.png_rows(pk[:path], 32, missing)
    return pk[:rows] unless data && data.bytesize == missing.size * size
    first = pk[:rows].size
    done = 0
    while done < missing.size # one piece per column
      column, top = (first + done).divmod(PACKED_ROWS)
      count = [missing.size - done, PACKED_ROWS - top].min
      band = Bitmap.new(256, count * 32)
      band.raw_data = count == missing.size ? data : data.byteslice(done * size, count * size)
      pk[:bitmap].clear_rect(column * 256, top * 32, 256, count * 32)
      pk[:bitmap].blt(column * 256, top * 32, band, band.rect)
      band.dispose
      done += count
    end
    missing.each_with_index { |r, i| pk[:rows][r] = first + i }
    arr = pk[:rows_arr] || Array.new(pk[:height_rows], -1)
    missing.each_with_index { |r, i| arr[r] = first + i }
    pk[:rows_arr] = arr
    pk[:rows]
  rescue StandardError
    pk[:rows]
  end

  module NoKeybindingCopy
    def copyKeybindings(*)
      nil
    end

    # The load screen opens with ~1 million objects left from boot (used 108 of 117 MB); the
    # collection that frees them came a few seconds later, so New Game pressed at once ran out
    # of memory loading the first map. Collect before the menu takes input.
    def pbStartLoadScreen(*args)
      GC.start
      super
    end
  end

  # Compact proxy returned by HardRPGCustomSpritesIndex#keys so .keys.sample
  # and .keys.empty? run in O(1) without materializing 150k Ruby Symbols.
  class CustomSpritesKeys
    include Enumerable
    def initialize(idx); @idx = idx; end
    def length; @idx.size; end
    alias size length
    def empty?; @idx.empty?; end
    def include?(k); @idx.include?(k); end
    def [](i)
      n = @idx.size
      i += n if i < 0
      @idx.key_at(i)
    end
    def sample
      n = @idx.size
      n > 0 ? @idx.key_at(rand(n)) : nil
    end
    def each
      return enum_for(:each) unless block_given?
      i = 0
      n = @idx.size
      while i < n
        yield @idx.key_at(i)
        i += 1
      end
      self
    end
    def to_a
      Array.new(@idx.size) { |i| @idx.key_at(i) }
    end
  end

  if defined?(HardRPGCustomSpritesIndex)
    HardRPGCustomSpritesIndex.class_eval do
      def keys
        @__keys ||= HardRPGInfiniteFusion::CustomSpritesKeys.new(self)
      end
    end
  end

  module CompactCustomSpritesList
    def load_custom_sprites_list_cache
      return if $game_temp && $game_temp.custom_sprites_list && !$game_temp.custom_sprites_list.empty?
      if defined?(HardRPGCustomSpritesIndex) && defined?(Settings::CUSTOM_SPRITES_FILE_PATH) &&
         File.file?(Settings::CUSTOM_SPRITES_FILE_PATH)
        idx = HardRPGCustomSpritesIndex.load(Settings::CUSTOM_SPRITES_FILE_PATH)
        if idx
          $game_temp.custom_sprites_list = idx
          return
        end
      end
      super
    end

    def load_base_sprites_list_cache
      return super if Array($hardrpg_off).include?('if-base-sprites')
      return if $game_temp && $game_temp.base_sprites_list && !$game_temp.base_sprites_list.empty?
      if defined?(HardRPGCustomSpritesIndex) &&
         HardRPGCustomSpritesIndex.respond_to?(:load_base) &&
         defined?(Settings::BASE_SPRITES_FILE_PATH) &&
         File.file?(Settings::BASE_SPRITES_FILE_PATH)
        idx = HardRPGCustomSpritesIndex.load_base(Settings::BASE_SPRITES_FILE_PATH)
        if idx
          $game_temp.base_sprites_list = idx
          return
        end
      end
      super
    end
  end

  # Stock Infinite Fusion pbGetDexList allocates a 251k unused array and calls $Trainer.seen?(i)
  # 251,502 times (~20-68 s freeze on every Pokedex open). Scan only the seen arrays/hash directly.
  module FastPokedex
    def pbGetDexList(filter_owned = false)
      return super if Array($hardrpg_off).include?('if-pokedex')
      pdx = ($Trainer && $Trainer.pokedex rescue nil)
      nb = if defined?(Settings::NB_POKEMON) && Settings::NB_POKEMON.is_a?(Integer) && Settings::NB_POKEMON > 0
             Settings::NB_POKEMON
           elsif defined?(NB_POKEMON) && NB_POKEMON.is_a?(Integer) && NB_POKEMON > 0
             NB_POKEMON
           end
      maxv = (defined?(PBSpecies) && PBSpecies.respond_to?(:maxValue) ? PBSpecies.maxValue : nil)
      return super unless pdx && nb && maxv && maxv > 5000
      pdx.try_resync_pokedex if pdx.respond_to?(:try_resync_pokedex)
      std = pdx.instance_variable_get(:@seen_standard)
      fus = pdx.instance_variable_get(:@seen_fusion)
      tri = pdx.instance_variable_get(:@seen_triple)
      return super unless std.is_a?(Array) && fus.is_a?(Array)
      check_triple = pdx.respond_to?(:isTripleFusion)
      ids = []
      limit_std = [nb, std.length - 1, maxv - 1].min
      i = 1
      while i <= limit_std
        ids << i if std[i]
        i += 1
      end
      h_max = [nb, fus.length - 1].min
      h = 1
      while h <= h_max
        row = fus[h]
        if row.is_a?(Array) && row.any?
          b_max = [nb, row.length - 1].min
          b = 1
          while b <= b_max
            if row[b]
              num = b * nb + h
              ids << num if num > nb && num < maxv && (!check_triple || !pdx.isTripleFusion(num))
            end
            b += 1
          end
        end
        h += 1
      end
      if tri.is_a?(Hash) && !tri.empty?
        tri.each do |k, v|
          next unless v
          num = (getDexNumberForSpecies(k) rescue nil)
          ids << num if num.is_a?(Integer) && num >= 1 && num < maxv && (!check_triple || pdx.isTripleFusion(num))
        end
      end
      ids.sort!
      ids.uniq!
      dexlist = []
      ids.each do |num|
        next if filter_owned && !$Trainer.owned?(num)
        species = GameData::Species.get(num)
        dexlist.push([species.id_number, species.real_name, 0, 0, num + 1, 0])
      end
      dexlist
    rescue StandardError
      super
    end
  end

  # Player::Pokedex#count_true loops in Ruby over 251,001 elements on seen_count/owned_count.
  module FastPokedexCount
    def count_true(list)
      return super if Array($hardrpg_off).include?('if-pokedex') || !list.is_a?(Array)
      list.length - list.count(nil) - list.count(false)
    end
  end

  GATES = {
    'Messages' => [SparseMessageFile, %i[loadMessageFile]],
    'Movie' => [FrameByFrameFilm, %i[playInViewPort]],
    'CustomSpriteExtracter' => [SheetSquare, %i[load_bitmap_from_spritesheet]],
    'BaseSpriteExtracter' => [SheetSquare, %i[load_bitmap_from_spritesheet]],
    'AutogenExtracter' => [SheetSquare, %i[load_bitmap_from_spritesheet]],
    'PokemonLoadScreen' => [NoKeybindingCopy, %i[copyKeybindings pbStartLoadScreen]],
    'TilemapRenderer::TilesetBitmaps' => [PackedTileset, %i[set_src_rect]],
    'PokemonPokedex_Scene' => [FastPokedex, %i[pbGetDexList]],
    'Player::Pokedex' => [FastPokedexCount, %i[count_true]]
  }.freeze

  def self.gate(klass, name)
    if klass.name.to_s == 'Game' &&
       (name == :load_custom_sprites_list_cache || name == :load_base_sprites_list_cache) &&
       !(klass.singleton_class < CompactCustomSpritesList)
      klass.singleton_class.prepend(CompactCustomSpritesList)
      return
    end
    entry = GATES[klass.name.to_s]
    return unless entry && entry[1].include?(name) && !(klass < entry[0])
    klass.prepend(entry[0])
  rescue StandardError
    nil
  end

  module Watch
    def method_added(name)
      super
      HardRPGInfiniteFusion.gate(self, name)
    end
    def singleton_method_added(name)
      super
      HardRPGInfiniteFusion.gate(self, name)
    end
  end

  def self.install
    return if @installed || !on?
    @installed = true
    Object.prepend(Shared)
    Module.prepend(Watch) if HardRPGEssentialsGame.modern?
  end
end
HardRPGInfiniteFusion.install

# ==============================================================================
# Native C++ batched GPU tile renderer for Essentials v19-v22 TilemapRenderer
# (Pokemon Infinite Fusion, Pokemon Nova, and modern Essentials games).
# Replaces 663-1674 per-tile Ruby TileSprite objects with one pooled C++
# HardRPGBatchedTilemap per TilemapRenderer, plus PackedTileset for >4096px
# tilesets and SparseMessageFile for >4MB messages.dat files.
# ==============================================================================
module HardRPGModernEssentials
  # The engine's versions of the small v19+ methods, and the game texts each one stands for. v19
  # counts a move in distance left, v20/v21 in timers: the same method name asks a different
  # question, so a method is swapped only when the game's own is one of these texts. They are
  # compared compiled (comments, spacing and `or`/`||` do not matter), which needs no script file:
  # these games load their scripts from folders. "Class#method" => { variant => [texts] }.
  TEXTS = {
    'Game_Character#moving?' => {
      'modern' => ["def moving?\nreturn @real_x != @x * Game_Map::REAL_RES_X ||\n@real_y != @y * Game_Map::REAL_RES_Y\nend"],
      'timer' => ["def moving?\nreturn !@move_timer.nil?\nend"]
    },
    'Game_Character#jumping?' => {
      'modern' => ["def jumping?\nreturn (@jump_distance_left || 0) > 0 || @jump_count > 0\nend"],
      'timer' => ["def jumping?\nreturn !@jump_timer.nil?\nend"]
    },
    'Game_Character#map' => {
      'default' => ["def map\nreturn (@map) ? @map : $game_map\nend"]
    },
    'Game_Event#should_update?' => {
      'modern' => [<<~'RUBY'],
        def should_update?(recalc=false)
          return @to_update if !recalc
          return true if @trigger && (@trigger == 3 || @trigger == 4)
          return true if @move_route_forcing
          return true if @event.name[/update/i]
          range = 2
          return false if self.screen_x - @sprite_size[0]/2 > Graphics.width + range * Game_Map::TILE_WIDTH
          return false if self.screen_x + @sprite_size[0]/2 < -range * Game_Map::TILE_WIDTH
          return false if self.screen_y_ground - @sprite_size[1] > Graphics.height + range * Game_Map::TILE_HEIGHT
          return false if self.screen_y_ground < -range * Game_Map::TILE_HEIGHT
          return true
        end
      RUBY
      'timer' => [<<~'RUBY']
        def should_update?(recalc = false)
          return @to_update if !recalc
          return true if @updated_last_frame
          return true if @trigger && (@trigger == 3 || @trigger == 4)
          return true if @move_route_forcing || @moveto_happened
          return true if @event.name[/update/i]
          range = 2
          return false if self.screen_x - (@sprite_size[0] / 2) > Graphics.width + (range * Game_Map::TILE_WIDTH)
          return false if self.screen_x + (@sprite_size[0] / 2) < -range * Game_Map::TILE_WIDTH
          return false if self.screen_y_ground - @sprite_size[1] > Graphics.height + (range * Game_Map::TILE_HEIGHT)
          return false if self.screen_y_ground < -range * Game_Map::TILE_HEIGHT
          return true
        end
      RUBY
    },
    'Game_Event#update' => { # for FastModernEventUpdate; no engine method of that name is installed
      'modern' => [<<~'RUBY']
        def update
          @to_update = should_update?(true)
          return if !@to_update
          last_moving = moving?
          super
          if !moving? && last_moving
            $game_player.pbCheckEventTriggerFromDistance([2])
          end
          if @need_refresh
            @need_refresh = false
            refresh
          end
          check_event_trigger_auto
          if @interpreter != nil
            unless @interpreter.running?
              @interpreter.setup(@list, @event.id, @map_id)
            end
            @interpreter.update
          end
        end
      RUBY
    },
    'Game_SelfSwitches#[]' => {
      'v16' => ["def [](key)\nreturn (@data[key]==true) ? true : false\nend",
                "def [](key)\nreturn @data[key] == true\nend"]
    },
    'Game_SelfSwitches#[]=' => {
      'v16' => ["def []=(key, value)\n@data[key] = value\nend"]
    },
    # The last text (Reborn and its family) looks a Symbol up first: the engine hands anything but
    # an Integer back to the game's method.
    'Game_Switches#[]' => {
      'v16' => ["def [](switch_id)\nreturn @data[switch_id] if switch_id <= 5000 && @data[switch_id] != nil\nreturn false\nend",
                "def [](switch_id)\nreturn @data[switch_id] if switch_id <= 5000 && @data[switch_id]\nreturn false\nend",
                "def [](switch_id)\nswitch_id = Switches[switch_id] if switch_id.is_a?(Symbol)\nreturn false if switch_id.nil?\n" \
                "if switch_id <= 5000 && @data[switch_id] != nil\nreturn @data[switch_id]\nelse\nreturn false\nend\nend"]
    },
    'Game_Switches#[]=' => {
      'v16' => ["def []=(switch_id, value)\n@data[switch_id] = value if switch_id <= 5000\nend",
                "def []=(switch_id, value)\nswitch_id = Switches[switch_id] if switch_id.is_a?(Symbol)\nreturn if switch_id.nil?\n" \
                "if switch_id <= 5000\n@data[switch_id] = value\nend\nend"]
    }
  }.freeze

  # A compiled method without line numbers and file names.
  ISEQ_MAGIC = 'YARVInstructionSequence/SimpleDataFormat'
  def self.shape(value)
    return value unless value.is_a?(Array)
    if value[0] == ISEQ_MAGIC
      body = value[13].reject { |i| i.is_a?(Integer) || (i.is_a?(Symbol) && i.start_with?('RUBY_EVENT')) }
      return [value[9], value[10], value[11], shape(value[12]), body.map { |i| shape(i) }]
    end
    value.map { |v| shape(v) }
  end

  def self.text_shape(text)
    top = RubyVM::InstructionSequence.compile(text).to_a
    shape(top[13].find { |i| i.is_a?(Array) && i[0] == :definemethod }[2])
  end

  # The variant whose text is the method klass defines itself, or nil.
  def self.variant_of(klass, key)
    name = key.split('#', 2)[1].to_sym
    return nil unless klass.method_defined?(name)
    um = klass.instance_method(name)
    iseq = um.owner.equal?(klass) && RubyVM::InstructionSequence.of(um)
    return nil unless iseq
    mine = shape(iseq.to_a)
    TEXTS[key].each { |variant, texts| return variant if texts.any? { |t| text_shape(t) == mine } }
    nil
  rescue StandardError, SyntaxError
    nil
  end

  # Swaps a method whose text is known. Returns the variant put in place, or nil.
  def self.swap(klass, key)
    variant = variant_of(klass, key)
    variant && HardRPGEssentialsNative.replace(klass, key, variant) ? variant : nil
  rescue StandardError
    nil
  end

  module BatchedTilemapRenderer
    def initialize(viewport)
      return super if $hardrpg_batched_tilemap == false || !defined?(HardRPGBatchedTilemap)
      @tilesets               = TilemapRenderer::TilesetBitmaps.new
      @autotiles              = TilemapRenderer::AutotileBitmaps.new
      @custom_autotile_ids    = {}
      @tiles_horizontal_count = (Graphics.width.to_f / TilemapRenderer::DISPLAY_TILE_WIDTH).ceil + 1
      @tiles_vertical_count   = (Graphics.height.to_f / TilemapRenderer::DISPLAY_TILE_HEIGHT).ceil + 1
      @tone                   = Tone.new(0, 0, 0, 0)
      @old_tone               = Tone.new(0, 0, 0, 0)
      @color                  = Color.new(0, 0, 0, 0)
      @old_color              = Color.new(0, 0, 0, 0)
      @self_viewport          = Viewport.new(0, 0, Graphics.width, Graphics.height)
      @viewport               = viewport ? viewport : @self_viewport
      @old_viewport_ox        = 0
      @old_viewport_oy        = 0
      @tiles                  = []
      @current_map_id         = 0
      @tile_offset_x          = 0
      @tile_offset_y          = 0
      @pixel_offset_x         = 0
      @pixel_offset_y         = 0
      @ox                     = 0
      @oy                     = 0
      @visible                = true
      @need_refresh           = true
      @disposed               = false
      @bridge                 = 0
      @__hr_btm               = HardRPGBatchedTilemap.new(@viewport)
      @__hr_last_vis          = true
      @__hr_last_maps_key     = nil
      @__hr_tflags            = nil
      @__hr_anchor_tile_x     = nil
      @__hr_anchor_tile_y     = nil
      @__hr_last_trans_x      = nil
      @__hr_last_trans_y      = nil
      @__hr_last_z_delta      = nil
    end

    def dispose
      return super unless @__hr_btm
      return if @disposed
      @__hr_btm.dispose unless @__hr_btm.disposed?
      @__hr_btm = nil
      @tilesets.bitmaps.each_value { |b| b.dispose if b && !b.disposed? }
      @tilesets.bitmaps.clear
      @autotiles.bitmaps.each_value { |b| b.dispose if b && !b.disposed? }
      @autotiles.bitmaps.clear
      @self_viewport.dispose if @self_viewport && !@self_viewport.disposed?
      @self_viewport = nil
      @disposed = true
    end

    def __hr_build_terrain_flags
      flags = {}
      return flags unless defined?(GameData::TerrainTag)
      (0..64).each do |i|
        td = (GameData::TerrainTag.try_get(i) rescue nil)
        next unless td
        f = 0
        f |= 1 if (td.shows_reflections rescue false)
        f |= 2 if (td.underwater rescue false)
        f |= 4 if (td.bridge rescue false)
        flags[i] = f if f != 0
      end
      flags
    end

    def update
      return super unless @__hr_btm
      return if @disposed

      if @__hr_last_vis != @visible
        @__hr_last_vis = @visible
        @__hr_btm.visible = @visible
      end

      if @old_tone != @tone
        @__hr_btm.set_tone(@tone.red, @tone.green, @tone.blue, @tone.gray)
        @old_tone = @tone.clone
      end
      if @old_color != @color
        @__hr_btm.set_color(@color.red, @color.green, @color.blue, @color.alpha)
        @old_color = @color.clone
      end

      @tilesets.update
      @autotiles.update

      mf = (defined?($map_factory) && $map_factory) || (defined?($MapFactory) && $MapFactory)
      return unless mf && defined?($game_map) && $game_map

      x_sub = (Game_Map::X_SUBPIXELS rescue 4).to_f
      y_sub = (Game_Map::Y_SUBPIXELS rescue 4).to_f
      src_w = TilemapRenderer::SOURCE_TILE_WIDTH
      src_h = TilemapRenderer::SOURCE_TILE_HEIGHT
      disp_w = TilemapRenderer::DISPLAY_TILE_WIDTH
      disp_h = TilemapRenderer::DISPLAY_TILE_HEIGHT
      zoom_x = TilemapRenderer::ZOOM_X
      zoom_y = TilemapRenderer::ZOOM_Y

      cur_dx = ($game_map.display_x.to_f / x_sub).round
      cur_dy = ($game_map.display_y.to_f / y_sub).round
      tile_x = cur_dx / src_w
      tile_y = cur_dy / src_h
      new_tx = tile_x * zoom_x
      new_ty = tile_y * zoom_y
      new_px = (cur_dx % src_w) * zoom_x
      new_py = (cur_dy % src_h) * zoom_y

      bridge_val = (defined?($PokemonGlobal) && $PokemonGlobal && $PokemonGlobal.bridge) ? $PokemonGlobal.bridge : 0
      bridge_on = bridge_val > 0 ? 1 : 0
      maps = mf.maps
      maps_key = maps.map { |m| [m.map_id, m.tileset_id] }

      vp_moved = (@viewport.ox != @old_viewport_ox || @viewport.oy != @old_viewport_oy)
      if vp_moved
        @old_viewport_ox = @viewport.ox
        @old_viewport_oy = @viewport.oy
      end

      use_margin = !Array($hardrpg_off).include?('batched-tilemap-fast') &&
                   @__hr_btm.respond_to?(:set_scroll_offset)
      margin = use_margin ? 2 : 0
      tile_out = if use_margin
                   @__hr_anchor_tile_x.nil? || @__hr_anchor_tile_y.nil? ||
                     (tile_x - @__hr_anchor_tile_x).abs > margin ||
                     (tile_y - @__hr_anchor_tile_y).abs > margin
                 else
                   (new_tx != @tile_offset_x) || (new_ty != @tile_offset_y)
                 end

      need_rebuild = @need_refresh || @tilesets.changed || @autotiles.changed ||
                     vp_moved || (@current_map_id != $game_map.map_id) ||
                     tile_out ||
                     (bridge_val != @bridge) || (maps_key != @__hr_last_maps_key)

      @current_map_id = $game_map.map_id
      @tile_offset_x = new_tx
      @tile_offset_y = new_ty
      @bridge = bridge_val
      @__hr_last_maps_key = maps_key

      unless need_rebuild
        if use_margin
          dtx = tile_x - @__hr_anchor_tile_x
          dty = tile_y - @__hr_anchor_tile_y
          trans_x = -(dtx * disp_w + new_px)
          trans_y = -(dty * disp_h + new_py)
          z_delta = -(dty * disp_h)
          if trans_x != @__hr_last_trans_x || trans_y != @__hr_last_trans_y || z_delta != @__hr_last_z_delta
            @pixel_offset_x = new_px
            @pixel_offset_y = new_py
            @__hr_last_trans_x = trans_x
            @__hr_last_trans_y = trans_y
            @__hr_last_z_delta = z_delta
            @__hr_btm.set_scroll_offset(trans_x, trans_y, z_delta)
          end
        elsif new_px != @pixel_offset_x || new_py != @pixel_offset_y
          @pixel_offset_x = new_px
          @pixel_offset_y = new_py
          @__hr_btm.set_translation(-new_px, -new_py)
        end
        return
      end

      @__hr_anchor_tile_x = tile_x
      @__hr_anchor_tile_y = tile_y
      @pixel_offset_x = new_px
      @pixel_offset_y = new_py
      @__hr_last_trans_x = -new_px
      @__hr_last_trans_y = -new_py
      @__hr_last_z_delta = 0

      # Ensure packed tall tilesets have every row used by currently visible maps.
      # Skip rescanning map tables on pure scroll rebuilds when the loaded map set is unchanged.
      packed_hash = @tilesets.instance_variable_get(:@hardrpg_packed)
      packed_rows = nil
      if packed_hash && !packed_hash.empty?
        packed_rows = {}
        repack = (@__hr_packed_maps_key != maps_key || @tilesets.changed || @need_refresh)
        packed_hash.each do |fn, pk|
          HardRPGInfiniteFusion.pack_rows(pk, fn, []) if repack || pk[:rows_arr].nil?
          packed_rows[fn] = pk[:rows_arr] if pk[:rows_arr]
        end
        @__hr_packed_maps_key = maps_key if repack
      end

      @__hr_tflags ||= __hr_build_terrain_flags
      ts_bmps = @tilesets.bitmaps
      ts_wraps = @tilesets.instance_variable_get(:@bitmap_wraps) || {}
      at_bmps = @autotiles.bitmaps
      at_wraps = @autotiles.instance_variable_get(:@bitmap_wraps) || {}
      at_frames = @autotiles.current_frames || {}

      extra_auto = {}
      has_if_overrides = respond_to?(:get_autotile_overrides)
      extra_const = TilemapRenderer.const_defined?(:EXTRA_AUTOTILES) ? TilemapRenderer::EXTRA_AUTOTILES : nil
      maps.each do |m|
        if has_if_overrides
          ov = get_autotile_overrides(m.tileset_id, m.map_id)
          extra_auto[m.map_id] = ov if ov && !ov.empty?
        elsif extra_const && extra_const[m.tileset_id]
          extra_auto[m.map_id] = extra_const[m.tileset_id]
        end
      end

      # Infinite Fusion uses underwater_tile -> z=-5 and z_bias=0;
      # Essentials v20/v21 (Nova) uses shows_reflection -> z=-2000 and z_bias=1.
      is_if_style = has_if_overrides
      z_bias = is_if_style ? 0 : 1
      refl_z = is_if_style ? 0 : -2000
      uw_z   = is_if_style ? -5 : 0

      cfg = [
        @tiles_horizontal_count, @tiles_vertical_count,
        disp_w, disp_h, src_w, src_h, zoom_x, zoom_y,
        bridge_on, z_bias, refl_z, uw_z,
        new_px, new_py, x_sub, y_sub,
        Graphics.width, Graphics.height, margin
      ]

      @__hr_btm.render_maps(maps, ts_bmps, ts_wraps, packed_rows,
                            at_bmps, at_wraps, at_frames,
                            @__hr_tflags, extra_auto, cfg)

      @need_refresh = false
      @tilesets.changed = false
      @autotiles.changed = false
    end
  end

  # Per-frame exact cache for UnrealTime's pbGetTimeNow (avoids recomputing Time.local
  # thousands of times per frame during Game_Map#refresh / switchIsOn? / PBDayNight).
  module UnrealTimeCache
    def pbGetTimeNow
      pg = $PokemonGlobal
      if pg && ::UnrealTime::ENABLED
        fc = Graphics.frame_count
        nfc = pg.instance_variable_get(:@newFrameCount) || 0
        es_id = ::UnrealTime::EXTRA_SECONDS
        ed_id = ::UnrealTime::EXTRA_DAYS
        gv = $game_variables
        es = (es_id >= 0 && gv) ? gv[es_id] : nil
        ed = (ed_id >= 0 && gv) ? gv[ed_id] : nil
        if $__hr_ut_fc == fc && $__hr_ut_nfc == nfc && $__hr_ut_es == es && $__hr_ut_ed == ed
          return $__hr_ut_val
        end
        res = super
        $__hr_ut_fc = fc
        $__hr_ut_nfc = pg.instance_variable_get(:@newFrameCount) || 0
        $__hr_ut_es = (es_id >= 0 && gv) ? gv[es_id] : nil
        $__hr_ut_ed = (ed_id >= 0 && gv) ? gv[ed_id] : nil
        $__hr_ut_val = res
        return res
      end
      super
    end
  end

  # O(1) active event page lookup for OverworldShadows (Game_Event already maintains @page).
  module FastActiveEventPage
    def pbGetActiveEventPage(event, mapid = nil)
      if mapid.nil? && defined?(::Game_Event) && event.is_a?(::Game_Event) &&
         event.instance_variable_defined?(:@page)
        return event.instance_variable_get(:@page)
      end
      super
    end
  end

  # Cache parsed `s:` script switch expressions so Game_Event#switchIsOn? avoids
  # regex + MatchData + post_match String allocations on every event refresh.
  # Combined with Ruby's vm_eval.c iseq cache, script switches run allocation-free.
  module FastSwitchIsOn
    def switchIsOn?(id)
      # Reborn, Rejuvenation and Desolation keep System.rxdata in $cache and never set $data_system.
      ds = $data_system || ($cache.respond_to?(:RXsystem) ? $cache.RXsystem : nil)
      return super unless ds && id.is_a?(Integer) && id >= 0
      if !$__hr_sw_ds.equal?(ds)
        $__hr_sw_ds = ds
        $__hr_sw_arr = ds.switches
        $__hr_sw_parsed = []
      end
      parsed = $__hr_sw_parsed[id]
      if parsed.nil?
        name = $__hr_sw_arr[id]
        if !name
          $__hr_sw_parsed[id] = :none # no name: false in some versions, the switch in v21
          return super
        elsif name.start_with?('s:')
          parsed = name.byteslice(2, name.bytesize - 2).freeze
          $__hr_sw_parsed[id] = parsed
        else
          $__hr_sw_parsed[id] = false
          return $game_switches[id]
        end
      end
      return super if parsed == :none
      return $game_switches[id] if parsed == false
      eval(parsed)
    end
  end

  # Fast-skip unchanged/static Game_Event sprites in modern Essentials (v19+):
  # - Graphicless hidden events skip immediately (zero Ruby wrapper cost).
  # - Static visible/tile/NPC events skip all 5 Sprite_Character#update wrappers
  #   (OverworldShadows, Footprints, QuestIcons, DynamicShadows, Sprite_Character)
  #   when stationary, and on scroll-only frames update (x, y, z) + shadow directly,
  #   running a full refresh every 30 frames for day/night tone & state sync.
  module StaticEventSpriteSkip
    def update
      if defined?(HardRPGEssentialsNative) && HardRPGEssentialsNative.respond_to?(:modern_sprite_skip)
        return if HardRPGEssentialsNative.modern_sprite_skip(self)
      end
      ch = @character
      if ch && defined?(::Game_Event) && ch.instance_of?(::Game_Event)
        fc = Graphics.frame_count
        super

        # Record snapshot if eligible for static skip on subsequent frames
        anim_static = !@charbitmapAnimated ||
                      (@charbitmap && @charbitmap.respond_to?(:totalFrames) && @charbitmap.totalFrames <= 1) ||
                      (@charbitmap && (bm = @charbitmap.instance_variable_get(:@bitmap)) &&
                       (fr = bm.instance_variable_get(:@frames)) && fr.is_a?(Array) && fr.size <= 1)
        scroll_fast = !Array($hardrpg_off).include?('ess-scroll-sprite-skip')
        # Left to the game every frame: Dynamic Shadows (@ombrelist), a non-neutral character tone,
        # Rejuvenation's own animations, quest icons. A reflection (@reflection) is updated directly
        # in C++ (nevModernSpriteSkip) when on screen so stationary/off-screen events skip the
        # full Sprite_Character#update wrapper stack while preserving ripple animation.
        refl_ok = !defined?(@reflection) || @reflection.nil? ||
                  (defined?(::Sprite_Reflection) && @reflection.is_a?(::Sprite_Reflection) && scroll_fast)
        tone_ok = !(ch.respond_to?(:tone) && (ct = ch.tone) &&
                    (!ct.is_a?(::Tone) || !ct.respond_to?(:red) ||
                     ct.red != 0 || ct.green != 0 || ct.blue != 0 || ct.gray != 0))
        no_anim = ch.animation_id == 0 && !ch.jumping? &&
                  refl_ok &&
                  (!defined?(@ombrelist) || @ombrelist.nil? || @ombrelist.empty?) &&
                  tone_ok &&
                  !(ch.respond_to?(:advancedAnim) && ch.advancedAnim) &&
                  (!defined?(@_animation) || @_animation.nil?) &&
                  (!defined?(@_loop_animation) || @_loop_animation.nil?) &&
                  (!defined?(@quest_icon) || @quest_icon.nil?) &&
                  (!defined?(@steps) || @steps.nil? || @steps.empty?)
        if anim_static && no_anim && !@manual_refresh && !@pending_bitmap
          m = ch.map
          dx = m.display_x
          dy = m.display_y
          rx = ch.real_x
          ry = ch.real_y
          tile = ch.tile_id
          ttl = 60 + (((ch.id rescue 0).to_i) & 63)
          xsub = ysub = xoff = yoff = gw96 = gh96 = zoff = 0
          sh_dx = 0; sh_dy = -6; sh_dz = -1; round_mode = 0
          zconst = nil
          on = false
          scroll_ok = false
          can_modern = defined?(::Game_Map::X_SUBPIXELS) && defined?(::Game_Map::Y_SUBPIXELS)
          can_v16 = !can_modern && scroll_fast &&
                    defined?(::Game_Map::TILEWIDTH) && defined?(::Game_Map::TILEHEIGHT) &&
                    rx.is_a?(Numeric) && ry.is_a?(Numeric) && dx.is_a?(Numeric) && dy.is_a?(Numeric) &&
                    !(defined?($PokemonSystem) && $PokemonSystem && ($PokemonSystem.tilemap rescue 0) == 2) &&
                    (!defined?($ResizeFactor) || $ResizeFactor.nil? || $ResizeFactor == 1.0)
          if can_modern || can_v16
            if can_modern
              xsub = ::Game_Map::X_SUBPIXELS
              ysub = ::Game_Map::Y_SUBPIXELS
              xoff = ((ch.respond_to?(:width) ? ch.width : 1) * ::Game_Map::TILE_WIDTH) / 2
              yoff = ::Game_Map::TILE_HEIGHT
              round_mode = 0
              sx = ((rx.to_f - dx) / xsub).round + xoff
              sy = ((ry.to_f - dy) / ysub).round + yoff
              sy_raw = sy
            else
              xsub = 4
              ysub = 4
              xoff = ::Game_Map::TILEWIDTH / 2
              yoff = ::Game_Map::TILEHEIGHT
              round_mode = 1
              sx_raw = (rx - dx + 3) / 4 + xoff
              sy_raw = (ry - dy + 3) / 4 + yoff
              sx = sx_raw.to_i
              sy = sy_raw.to_i
            end
            gw96 = Graphics.width + 96
            gh96 = Graphics.height + 96
            on = !(sx < -96 || sx > gw96 || sy < -96 || sy > gh96)
            if ch.instance_variable_get(:@always_on_top)
              zconst = 999
            elsif ch.instance_variable_get(:@under_everything)
              zconst = -1
            elsif ch.instance_variable_get(:@under_player)
              zconst = 0
            elsif (fz = ch.instance_variable_get(:@forced_z) || ch.instance_variable_get(:@force_z))
              zconst = fz
            else
              zconst = nil
              zoff = can_v16 ? (self.z.to_i - sy_raw.floor) : (self.z - sy)
            end
            # Moved along with the map by the engine only when that lands where the game just put
            # the sprite and its shadow (v21 adds x_offset/y_offset; shadow scripts differ).
            sh = defined?(@shadow) ? @shadow : nil
            if sh.nil? || !sh.is_a?(::Sprite) || sh.disposed? || (sh.respond_to?(:visible) && !sh.visible)
              sh_ok = true
            elsif scroll_fast && sh.x.to_i == sx &&
                  (sh.y.to_i == (sy_raw - 6).to_i || sh.y.to_i == (sy_raw - 3).to_i) &&
                  (sh.z - self.z).between?(-64, 0)
              sh_dx = 0
              sh_dy = (sh.y.to_i == (sy_raw - 3).to_i) ? -3 : -6
              sh_dz = sh.z - self.z
              sh_ok = true
            else
              sh_ok = (sh.x == sx && sh.y == sy - 6 && sh.z == self.z - 1)
            end
            if scroll_fast && !on && !ch.moving?
              scroll_ok = true
            else
              scroll_ok = (tile > 0 || on) && !ch.moving? && self.x.to_i == sx && self.y.to_i == sy && sh_ok
            end
          end
          sh_vis = ch.instance_variable_get(:@shadow_visible)
          st = @__hr_st
          if st.is_a?(Array) && st.size == 31
            st[0] = ch; st[1] = ch.instance_variable_get(:@page); st[2] = rx; st[3] = ry
            st[4] = tile; st[5] = ch.character_name; st[6] = ch.character_hue
            st[7] = ch.direction; st[8] = ch.pattern; st[9] = ch.opacity
            st[10] = ch.blend_type; st[11] = ch.transparent; st[12] = dx; st[13] = dy
            st[14] = fc; st[15] = ttl; st[16] = xsub; st[17] = ysub
            st[18] = xoff; st[19] = yoff; st[20] = gw96; st[21] = gh96
            st[22] = on; st[23] = zconst; st[24] = zoff; st[25] = scroll_ok
            st[26] = sh_dx; st[27] = sh_dy; st[28] = sh_dz; st[29] = round_mode
            st[30] = sh_vis
          else
            @__hr_st = [
              ch, ch.instance_variable_get(:@page), rx, ry,
              tile, ch.character_name, ch.character_hue,
              ch.direction, ch.pattern, ch.opacity,
              ch.blend_type, ch.transparent, dx, dy,
              fc, ttl, xsub, ysub,
              xoff, yoff, gw96, gh96,
              on, zconst, zoff, scroll_ok,
              sh_dx, sh_dy, sh_dz, round_mode,
              sh_vis
            ]
          end
        else
          @__hr_st = nil
        end
        return
      end
      super
    end
  end

  # Bounded reuse cache for Essentials' BushBitmap. Game_Character#bush_depth drops to 0
  # while stepping and returns to 12 on landing, so Sprite_Character disposes and rebuilds
  # the same bush-cropped character sheet on every single tall-grass step.
  module FastBushBitmap
    MAX_ENTRIES = 16
    @cache = {}
    # How many BushBitmaps hold each picture: one a sprite still shows is never disposed here.
    @users = ObjectSpace::WeakMap.new

    def self.key(src, is_tile, depth)
      return unless src.is_a?(::Bitmap) && !src.disposed? && src.respond_to?(:__hardrpg_version)
      [src.object_id, src.__hardrpg_version, !!is_tile, depth]
    end

    def self.fetch(src, is_tile, depth)
      key = key(src, is_tile, depth)
      hit = key && @cache.delete(key)
      return if !hit || hit.disposed?
      @users[hit] = @users[hit].to_i + 1
      @cache[key] = hit
    end

    def self.store(src, is_tile, depth, bmp)
      return unless bmp.is_a?(::Bitmap) && !bmp.disposed? && (key = key(src, is_tile, depth))
      old = @cache.delete(key)
      drop(old) if old && !old.equal?(bmp)
      @users[bmp] = @users[bmp].to_i + 1
      @cache[key] = bmp
      drop(@cache.shift[1]) while @cache.size > MAX_ENTRIES
    end

    # Out of the cache: the last one showing it disposes it.
    def self.drop(bmp)
      bmp.dispose if !bmp.disposed? && @users[bmp].to_i <= 0
    end

    def self.leave(bmp)
      return if !bmp || bmp.disposed?
      n = @users[bmp].to_i - 1
      @users[bmp] = n
      bmp.dispose if n <= 0 && @cache.none? { |_, v| v.equal?(bmp) }
    end

    def self.clear
      old = @cache.values
      @cache.clear
      old.each { |b| drop(b) }
    end

    def bitmap
      return super if Array($hardrpg_off).include?('bush-bitmap-fast')
      this_bmp = @isBitmap ? @bitmap : (@bitmap.bitmap rescue nil)
      current = @isBitmap ? 0 : (@bitmap.currentIndex rescue 0)
      return super unless @bitmaps.is_a?(Array) && !@bitmaps[current] && this_bmp
      cached = FastBushBitmap.fetch(this_bmp, @isTile, @depth)
      return @bitmaps[current] = cached if cached
      res = super
      FastBushBitmap.store(this_bmp, @isTile, @depth, res)
      res
    end

    def dispose
      return super unless @bitmaps.is_a?(Array)
      @bitmaps.each { |b| FastBushBitmap.leave(b) }
      @bitmaps.clear
    end
  end

  # Bounded LRU pin for Essentials' SpriteAnimation bitmaps (e.g. tall-grass rustle).
  # Stock SpriteAnimation#dispose_animation disposes the BitmapCache entry as soon as
  # the short field animation ends, forcing a full PNG decode + upload on every step.
  module FastAnimBitmapKeep
    MAX_ENTRIES = 8
    @pinned = []

    def self.pin(bmp)
      return unless bmp.is_a?(::Bitmap) && !bmp.disposed?
      return unless defined?(::SpriteAnimation) && ::SpriteAnimation.class_variable_defined?(:@@_reference_count)
      refs = ::SpriteAnimation.class_variable_get(:@@_reference_count)
      return unless refs.is_a?(Hash) && refs.key?(bmp)
      if (idx = @pinned.index { |b| b.equal?(bmp) })
        @pinned.delete_at(idx)
        @pinned << bmp
        bmp.dispose if bmp.respond_to?(:refcount) && bmp.refcount > 1
        return
      end
      refs[bmp] = refs[bmp].to_i + 1
      @pinned << bmp
      while @pinned.size > MAX_ENTRIES
        release(@pinned.shift)
      end
    rescue StandardError
      nil
    end

    def self.release(bmp)
      return unless bmp && defined?(::SpriteAnimation) && ::SpriteAnimation.class_variable_defined?(:@@_reference_count)
      refs = ::SpriteAnimation.class_variable_get(:@@_reference_count)
      return unless refs.is_a?(Hash) && refs.key?(bmp)
      refs[bmp] = refs[bmp].to_i - 1
      if refs[bmp] <= 0
        refs.delete(bmp)
        bmp.dispose unless bmp.disposed?
      end
    rescue StandardError
      nil
    end

    def self.clear
      while (b = @pinned.shift)
        release(b)
      end
    end

    def animation(anim, *rest)
      r = super
      if !Array($hardrpg_off).include?('anim-bitmap-keep') && @_animation_sprites && @_animation_sprites[0]
        FastAnimBitmapKeep.pin(@_animation_sprites[0].bitmap)
      end
      r
    end
  end

  # Pure-C idle static event skipper for modern Essentials Game_Event#update.
  module FastModernEventUpdate
    def update
      return if HardRPGEssentialsNative.modern_event_update_skip(self)
      super
    end
  end

  # Pure-C idle static/paused event skipper for Essentials v21 timer-based Game_Event#update.
  module FastModernEventUpdateV21
    def update
      return if HardRPGEssentialsNative.modern_event_update_skip_v21(self)
      super
    end
  end

  # Fast skip for Essentials v16-v18 Klein/Sombras ShadowSprite#update:
  # avoids recomputing bush_depth / deepBush? / checkNoShadowNames / pbEventCommentInput
  # every frame for static and invisible event shadows.
  module FastShadowSpriteSkip
    def update
      return if @disposed
      if @rsprite && @rsprite.disposed?
        dispose
        return
      end
      ev = @event
      if ev && ev != $game_player && @sprite && !@sprite.disposed?
        rx = ev.real_x
        ry = ev.real_y
        cn = ev.character_name
        rvis = @rsprite.visible
        pg = ev.instance_variable_get(:@page)
        op = ev.opacity
        if @__hr_sh_ok && @__hr_sh_rx == rx && @__hr_sh_ry == ry &&
           @__hr_sh_cn == cn && @__hr_sh_rvis == rvis &&
           @__hr_sh_pg.equal?(pg) && @__hr_sh_op == op
          return unless @sprite.visible
          m = ev.map
          dx = m.display_x
          dy = m.display_y
          rz = @rsprite.z
          return if @__hr_sh_dx == dx && @__hr_sh_dy == dy && @__hr_sh_rz == rz
          val = @rsprite.src_rect.width
          x = (rx - dx) / 4 - (val == 32 ? 0 : 18)
          @sprite.x = x + val / 2
          @sprite.y = (ry - dy - 10) / 4 + ::Game_Map::TILEHEIGHT
          @sprite.z = rz - 1
          @__hr_sh_dx = dx
          @__hr_sh_dy = dy
          @__hr_sh_rz = rz
          return
        end
        super
        if !@disposed && @sprite && !@sprite.disposed?
          m = ev.map
          @__hr_sh_rx = rx
          @__hr_sh_ry = ry
          @__hr_sh_cn = cn
          @__hr_sh_rvis = rvis
          @__hr_sh_pg = pg
          @__hr_sh_op = op
          @__hr_sh_dx = m.display_x
          @__hr_sh_dy = m.display_y
          @__hr_sh_rz = @rsprite.z
          @__hr_sh_ok = true
        else
          @__hr_sh_ok = false
        end
        return
      end
      super
    end
  end

  SHADOW_SPRITE = %w[1539809143:1050].freeze

  # Fast Game_Event#should_update? for modern Essentials (v19+): caches the
  # `@event.name[/update/i]` regex check once per event and computes screen
  # bounds inline without repeated Float/method dispatch across 200+ events.
  module FastModernEventShouldUpdate
    def should_update?(recalc = false)
      return @to_update unless recalc
      return true if @trigger && (@trigger == 3 || @trigger == 4)
      return true if @move_route_forcing
      if @__hr_name_upd.nil?
        @__hr_name_upd = (@event && @event.name && @event.name[/update/i]) ? true : false
      end
      return true if @__hr_name_upd
      if defined?(::Game_Map::X_SUBPIXELS) && defined?(::Game_Map::Y_SUBPIXELS) && @sprite_size
        m = self.map
        tw = ::Game_Map::TILE_WIDTH
        th = ::Game_Map::TILE_HEIGHT
        sx = ((@real_x - m.display_x) / ::Game_Map::X_SUBPIXELS) + (@width * tw / 2)
        hw = @sprite_size[0] / 2
        return false if sx - hw > Graphics.width + 2 * tw
        return false if sx + hw < -2 * tw
        sy = ((@real_y - m.display_y) / ::Game_Map::Y_SUBPIXELS) + th
        return false if sy - @sprite_size[1] > Graphics.height + 2 * th
        return false if sy < -2 * th
        return true
      end
      super
    end
  end

  # Cache pbEventCommentInput(event, count, *args) per active @page identity.
  # ShadowSprite#update in Essentials v16-v18 forks (e.g. Iberia 210) calls this
  # for every event on every frame (~16% of total CPU scanning @page.list).
  module FastEventCommentInput
    def pbEventCommentInput(*args)
      ev = args[0]
      if defined?(::Game_Event) && ev.is_a?(::Game_Event)
        pg = ev.instance_variable_get(:@page)
        c = ev.instance_variable_get(:@__hr_eci_cache)
        if !c || !ev.instance_variable_get(:@__hr_eci_page).equal?(pg)
          c = {}
          ev.instance_variable_set(:@__hr_eci_page, pg)
          ev.instance_variable_set(:@__hr_eci_cache, c)
        end
        key = args[1..-1]
        return c[key] if c.key?(key)
        return c[key] = super
      end
      super
    end
  end

  # Pure-C page-unchanged fast skip for modern Essentials Game_Event#refresh.
  # Runs cleanly underneath ParticleEngine and mod wrappers; falls through to full
  # Ruby refresh whenever the active page changes or an `s:` script switch is present.
  module FastModernEventRefresh
    def refresh
      return if HardRPGEssentialsNative.event_page_same?(self)
      super
    end
  end

  # Cache Graphics/ path resolutions in pbResolveBitmap for modern folder-script Essentials
  # (speeds up menus, Bag, Party, Summary, Battle UI, and BetterRegionMap/Fly).
  module FastModernResolveBitmap
    def pbResolveBitmap(x)
      return super unless x.is_a?(String) && x.start_with?('Graphics/', 'Graphics\\')
      c = HardRPGEssentialsNatives::BITMAP_PATHS
      return (r = c[x]) ? r.dup : nil if c.key?(x)
      r = super
      c.clear if c.size >= 4096
      c[x.dup.freeze] = r.is_a?(String) ? r.dup.freeze : r
      r
    end
  end

  # Cache pbCheckPokemonBitmapFiles across ALL Essentials versions: probing 15-20 candidate
  # battler paths costs 90-460 ms per Pokemon on battle send-out, switch-in, Party, and Summary.
  POKEMON_BITMAP_FILES_CACHE = {}
  module FastPokemonBitmapFiles
    def pbCheckPokemonBitmapFiles(*args, **named)
      return super unless named.empty?
      c = HardRPGModernEssentials::POKEMON_BITMAP_FILES_CACHE
      if c.key?(args)
        r = c[args]
        return r.is_a?(String) ? r.dup : r
      end
      r = super
      if args.all? { |a| a.nil? || a == true || a == false || a.is_a?(Integer) || a.is_a?(Symbol) || a.is_a?(String) }
        c.clear if c.size >= 4096
        k = args.map { |a| a.is_a?(String) ? a.dup.freeze : a }.freeze
        c[k] = r.is_a?(String) ? r.dup.freeze : r
      end
      r
    end
  end

  # RPG::Cache.tileEx / BitmapCache.tileEx decode the entire tileset PNG into a CPU bitmap just
  # to copy a single 32x32 tile for a tile-graphic map event, then immediately dispose the tileset.
  # On tall tilesets (> Bitmap.max_size, e.g. Infinite Fusion Outdoor.png 256x43808 = 44.8 MB or
  # Rejuvenation/Desolation/Insurgence/Zeta 20-50 MB PNGs), each distinct tile event triggers a
  # multi-second decode and a 45 MB kernel-block spill. Read only the requested tile rectangle via
  # HardRPGEssentialsNative.png_region instead (4 KB).
  @tall_tileset_png = {}
  def self.tall_tileset_png(filename)
    return nil unless filename.is_a?(String) && !filename.empty?
    return nil unless defined?(::Bitmap) && ::Bitmap.respond_to?(:max_size)
    max_sz = ::Bitmap.max_size
    return nil unless max_sz.is_a?(Integer) && max_sz > 0
    cached = @tall_tileset_png[filename]
    return cached == false ? nil : cached unless cached.nil?
    path = nil
    if Object.method_defined?(:pbResolveBitmap) || Object.private_method_defined?(:pbResolveBitmap)
      path = (pbResolveBitmap('Graphics/Tilesets/' + filename) rescue nil)
    end
    path = 'Graphics/Tilesets/' + filename unless path.is_a?(String) && !path.empty?
    path = path.tr('\\', '/')
    path += '.png' unless path =~ /\.png\z/i
    head = nil
    if File.file?(path)
      head = (File.binread(path, 24) rescue nil)
    elsif Object.method_defined?(:pbRgssOpen) || Object.private_method_defined?(:pbRgssOpen)
      head = (pbRgssOpen(path, 'rb') { |f| f.read(24) } rescue nil)
    end
    res = false
    if head && head.bytesize == 24 && head[0, 8] == "\x89PNG\r\n\x1a\n".b
      width, height = head[16, 8].unpack('NN')
      res = path.dup.freeze if width > 0 && height > max_sz
    end
    @tall_tileset_png.clear if @tall_tileset_png.size >= 512
    @tall_tileset_png[filename.dup.freeze] = res
    res ? res : nil
  rescue StandardError
    nil
  end

  module TallTileEx
    def tileEx(*args, &block)
      return super if Array($hardrpg_off).include?('tall-tile-ex')
      return super unless args.length >= 3 &&
                          defined?(HardRPGEssentialsNative) &&
                          HardRPGEssentialsNative.respond_to?(:png_region)
      filename, tile_id, hue = args[0], args[1], args[2]
      width = args.length >= 4 ? args[3] : 1
      height = args.length >= 5 ? args[4] : 1
      return super unless filename.is_a?(String) && !filename.empty? &&
                          tile_id.is_a?(Integer) &&
                          width.is_a?(Integer) && width > 0 &&
                          height.is_a?(Integer) && height > 0
      start_id = defined?(::TilemapRenderer::TILESET_START_ID) ? ::TilemapRenderer::TILESET_START_ID : 384
      per_row = defined?(::TilemapRenderer::TILESET_TILES_PER_ROW) ? ::TilemapRenderer::TILESET_TILES_PER_ROW : 8
      return super if tile_id < start_id
      path = HardRPGModernEssentials.tall_tileset_png(filename)
      return super unless path
      orig_arity = (method(:tileEx).super_method.arity rescue -4)
      key = (orig_arity == 3) ? [filename, tile_id, hue] : [filename, tile_id, hue, width, height]
      ret = respond_to?(:fromCache) ? fromCache(key) : nil
      if ret
        ret.addRef if ret.respond_to?(:addRef)
        return ret
      end
      x = ((tile_id - start_id) % per_row) * 32
      y = (((tile_id - start_id) / per_row) - height + 1) * 32
      w = 32 * width
      h = 32 * height
      return super if x < 0 || y < 0 || w > 4096 || h > 4096
      data = HardRPGEssentialsNative.png_region(path, x, y, w, h)
      return super unless data
      ret = defined?(::BitmapWrapper) ? ::BitmapWrapper.new(w, h) : ::Bitmap.new(w, h)
      ret.raw_data = data
      ret.hue_change(hue) if hue && hue != 0
      if respond_to?(:setKey)
        setKey(key, ret)
      else
        (@cache ||= {})[key] = ret
      end
      ret
    rescue StandardError
      super
    end
  end

  # ZoomMap (Zoom.rb in Pokemon Rejuvenation) shows a new picture of the whole screen every frame
  # and leaves the last one to the garbage collector: the graphics memory filled up every five
  # seconds, and the collection that emptied it stopped the game for 1.2 s. Nothing else has them.
  module ZoomPictures
    def update(*)
      old = hardrpg_zoom_picture
      result = super
      old.dispose if old && !old.equal?(hardrpg_zoom_picture) && !old.disposed?
      result
    end

    def dispose(*)
      old = hardrpg_zoom_picture
      result = super
      old.dispose if old && !old.disposed?
      result
    end

    def hardrpg_zoom_picture
      sprite = @sprites && @sprites['map']
      sprite.bitmap if sprite && !sprite.disposed?
    rescue StandardError
      nil
    end
  end

  # VASP (001_VASP.rb in Pokemon Reborn) registers update_passable_tiles(true) on
  # Events.onMapChanging, scanning every tile x event of the map the player is leaving (up to
  # 21.5 s and +22 MB on large maps) even though calc_path rebuilds $impassable_tiles on demand.
  # Defer the scan during setMapChanging by clearing $impassable_tiles only.
  def self.in_map_changing?
    (@map_changing_depth || 0) > 0
  end

  def self.in_map_changing
    @map_changing_depth = (@map_changing_depth || 0) + 1
    yield
  ensure
    @map_changing_depth -= 1
  end

  module LazyVaspMapChanging
    def setMapChanging(*args, &block)
      HardRPGModernEssentials.in_map_changing { super }
    end
  end

  module Watch
    def method_added(name)
      super
      return unless name == :update || name == :set_src_rect || name == :loadMessageFile
      cn = self.name.to_s
      if cn == 'TilemapRenderer' && name == :update && !(self < BatchedTilemapRenderer)
        prepend(BatchedTilemapRenderer)
      elsif cn == 'TilemapRenderer::TilesetBitmaps' && name == :set_src_rect &&
            !(self < HardRPGInfiniteFusion::PackedTileset)
        prepend(HardRPGInfiniteFusion::PackedTileset)
      elsif cn == 'Messages' && name == :loadMessageFile &&
            !(self < HardRPGInfiniteFusion::SparseMessageFile)
        prepend(HardRPGInfiniteFusion::SparseMessageFile)
      end
    rescue StandardError
      nil
    end

    def singleton_method_added(name)
      super
      return unless name == :tileEx
      cn = self.name.to_s
      if (cn == 'RPG::Cache' || cn == 'BitmapCache') && !(singleton_class < TallTileEx)
        singleton_class.prepend(TallTileEx)
      end
    rescue StandardError
      nil
    end
  end

  # Wrap a global Object method via alias_method (never Object.prepend) so game scripts
  # or mods that subsequently alias_method on Object never trigger prepend+alias recursion.
  def self.wrap_object_method(name, orig_name, body_src)
    has_priv = Object.private_method_defined?(name)
    has_pub = Object.method_defined?(name)
    return false unless has_priv || has_pub
    return false if Object.private_method_defined?(orig_name) || Object.method_defined?(orig_name)
    Object.class_eval do
      alias_method orig_name, name
    end
    Object.class_eval(body_src, __FILE__, __LINE__)
    if has_priv && !has_pub
      Object.class_eval do
        private name, orig_name
      end
    else
      Object.class_eval do
        private orig_name
      end
    end
    true
  rescue StandardError
    false
  end

  def self.apply_late_hooks!
    return if @late_applied
    @late_applied = true
    if defined?(HardRPGEssentialsNative) && HardRPGEssentialsGame.modern?
      # Populate C++ direct ivar readers (RD_EV_PAGES, RD_MAP_DISPLAY_X/Y, etc.) for folder-script games.
      HardRPGEssentialsNatives.interp_readers if defined?(HardRPGEssentialsNatives)
      HardRPGEssentialsNatives.animations_cache if defined?(HardRPGEssentialsNatives)
      found = {}
      TEXTS.each_key do |key|
        next if key == 'Game_Event#update'
        klass = Object.const_get(key.split('#', 2)[0]) rescue next
        # The move natives read real positions in Game_Map's units; without those it is an older game.
        next if key.start_with?('Game_Character#') && !defined?(::Game_Map::REAL_RES_X)
        next if key == 'Game_Event#should_update?' && !defined?(::Game_Map::X_SUBPIXELS)
        v = swap(klass, key)
        found[key] = v if v
      end
      # modern_event_update_skip answers for a whole v19 Game_Event#update: every method it leans on
      # has to be the v19 text, and no plugin may have wrapped update.
      v19_events = %w[Game_Character#moving? Game_Character#jumping? Game_Event#should_update?].all? { |k| found[k] == 'modern' } &&
                   variant_of(::Game_Event, 'Game_Event#update') == 'modern'
    end
    if defined?(::BushBitmap) && !Array($hardrpg_off).include?('bush-bitmap-fast') &&
       !(::BushBitmap < FastBushBitmap)
      ::BushBitmap.prepend(FastBushBitmap)
    end
    if defined?(::SpriteAnimation) && !Array($hardrpg_off).include?('anim-bitmap-keep') &&
       !(::SpriteAnimation < FastAnimBitmapKeep)
      ::SpriteAnimation.prepend(FastAnimBitmapKeep)
    end
    if defined?(::Sprite_Character) && HardRPGEssentialsGame.modern? &&
       !(::Sprite_Character < StaticEventSpriteSkip)
      ::Sprite_Character.prepend(StaticEventSpriteSkip)
    end
    if v19_events && HardRPGEssentialsNative.respond_to?(:modern_event_update_skip) &&
       !(::Game_Event < FastModernEventUpdate)
      ::Game_Event.prepend(FastModernEventUpdate)
    end
    if defined?(::Game_Event) && HardRPGEssentialsGame.modern? &&
       HardRPGEssentialsNative.respond_to?(:event_page_same?) &&
       !(::Game_Event < FastModernEventRefresh)
      ::Game_Event.prepend(FastModernEventRefresh)
    end
    if defined?(::Game_Event) && HardRPGEssentialsGame.modern? &&
       ::Game_Event.method_defined?(:switchIsOn?) && !(::Game_Event < FastSwitchIsOn)
      ::Game_Event.prepend(FastSwitchIsOn)
    end
    if defined?(::Game_CommonEvent) && HardRPGEssentialsGame.modern? &&
       ::Game_CommonEvent.method_defined?(:switchIsOn?) && !(::Game_CommonEvent < FastSwitchIsOn)
      ::Game_CommonEvent.prepend(FastSwitchIsOn)
    end
    if defined?(::Game_Event) && HardRPGEssentialsGame.modern? &&
       !defined?(::Game_Map::X_SUBPIXELS) &&
       ::Game_Event.method_defined?(:should_update?) && !(::Game_Event < FastModernEventShouldUpdate)
      ::Game_Event.prepend(FastModernEventShouldUpdate)
    end
    # FastShadowSpriteSkip places the shadow itself, so only for the text it was written from
    # (Iberia 210; Xenoverse's class of that name puts it elsewhere).
    if defined?(::ShadowSprite) && ::ShadowSprite.method_defined?(:update) &&
       defined?(::Game_Map::TILEHEIGHT) && !(::ShadowSprite < FastShadowSpriteSkip) &&
       SHADOW_SPRITE.include?(HardRPGEssentialsNatives.crc_key(
         HardRPGEssentialsNatives.def_text(::ShadowSprite.instance_method(:update).source_location).to_s))
      ::ShadowSprite.prepend(FastShadowSpriteSkip)
    end
    if HardRPGEssentialsGame.modern?
      wrap_object_method(:pbResolveBitmap, :__hardrpg_mod_pbResolveBitmap, <<~'RUBY')
        def pbResolveBitmap(x)
          return __hardrpg_mod_pbResolveBitmap(x) unless x.is_a?(String) && x.start_with?('Graphics/', 'Graphics\\')
          c = HardRPGEssentialsNatives::BITMAP_PATHS
          return (r = c[x]) ? r.dup : nil if c.key?(x)
          r = __hardrpg_mod_pbResolveBitmap(x)
          c.clear if c.size >= 4096
          c[x.dup.freeze] = r.is_a?(String) ? r.dup.freeze : r
          r
        end
      RUBY
    end
    wrap_object_method(:pbCheckPokemonBitmapFiles, :__hardrpg_mod_pbCheckPokemonBitmapFiles, <<~'RUBY')
      def pbCheckPokemonBitmapFiles(*args, **named)
        key = named.empty? ? args : [args, named]
        c = HardRPGModernEssentials::POKEMON_BITMAP_FILES_CACHE
        if c.key?(key)
          r = c[key]
          return r.is_a?(String) ? r.dup : r
        end
        r = __hardrpg_mod_pbCheckPokemonBitmapFiles(*args, **named)
        if (args + named.values).all? { |a| a.nil? || a == true || a == false || a.is_a?(Integer) || a.is_a?(Symbol) || a.is_a?(String) }
          c.clear if c.size >= 4096
          k = args.map { |a| a.is_a?(String) ? a.dup.freeze : a }.freeze
          k = [k, named.transform_values { |a| a.is_a?(String) ? a.dup.freeze : a }.freeze].freeze unless named.empty?
          c[k] = r.is_a?(String) ? r.dup.freeze : r
        end
        r
      end
    RUBY
    wrap_object_method(:pbEventCommentInput, :__hardrpg_mod_pbEventCommentInput, <<~'RUBY')
      def pbEventCommentInput(*args)
        ev = args[0]
        if defined?(::Game_Event) && ev.is_a?(::Game_Event)
          pg = ev.instance_variable_get(:@page)
          c = ev.instance_variable_get(:@__hr_eci_cache)
          if !c || !ev.instance_variable_get(:@__hr_eci_page).equal?(pg)
            c = {}
            ev.instance_variable_set(:@__hr_eci_page, pg)
            ev.instance_variable_set(:@__hr_eci_cache, c)
          end
          key = args[1..-1]
          return c[key] if c.key?(key)
          return c[key] = __hardrpg_mod_pbEventCommentInput(*args)
        end
        __hardrpg_mod_pbEventCommentInput(*args)
      end
    RUBY
    if defined?(::UnrealTime)
      wrap_object_method(:pbGetTimeNow, :__hardrpg_mod_pbGetTimeNow, <<~'RUBY')
        def pbGetTimeNow
          pg = $PokemonGlobal
          if pg && ::UnrealTime::ENABLED
            fc = Graphics.frame_count
            nfc = pg.instance_variable_get(:@newFrameCount) || 0
            es_id = ::UnrealTime::EXTRA_SECONDS
            ed_id = ::UnrealTime::EXTRA_DAYS
            gv = $game_variables
            es = (es_id >= 0 && gv) ? gv[es_id] : nil
            ed = (ed_id >= 0 && gv) ? gv[ed_id] : nil
            if $__hr_ut_fc == fc && $__hr_ut_nfc == nfc && $__hr_ut_es == es && $__hr_ut_ed == ed
              return $__hr_ut_val
            end
            res = __hardrpg_mod_pbGetTimeNow
            $__hr_ut_fc = fc
            $__hr_ut_nfc = pg.instance_variable_get(:@newFrameCount) || 0
            $__hr_ut_es = (es_id >= 0 && gv) ? gv[es_id] : nil
            $__hr_ut_ed = (ed_id >= 0 && gv) ? gv[ed_id] : nil
            $__hr_ut_val = res
            return res
          end
          __hardrpg_mod_pbGetTimeNow
        end
      RUBY
    end
    wrap_object_method(:pbGetActiveEventPage, :__hardrpg_mod_pbGetActiveEventPage, <<~'RUBY')
      def pbGetActiveEventPage(event, mapid = nil)
        if mapid.nil? && defined?(::Game_Event) && event.is_a?(::Game_Event) &&
           event.instance_variable_defined?(:@page)
          return event.instance_variable_get(:@page)
        end
        __hardrpg_mod_pbGetActiveEventPage(event, mapid)
      end
    RUBY
    [(defined?(::RPG::Cache) ? ::RPG::Cache : nil),
     (defined?(::BitmapCache) ? ::BitmapCache : nil)].compact.uniq.each do |mod|
      if mod.respond_to?(:tileEx) && !(mod.singleton_class < TallTileEx)
        mod.singleton_class.prepend(TallTileEx)
      end
    end
    if !Array($hardrpg_off).include?('zoom-pictures') && defined?(::ZoomMap) && ::ZoomMap.is_a?(Class) &&
       ::ZoomMap.method_defined?(:update) && ::ZoomMap.method_defined?(:dispose) && !(::ZoomMap < ZoomPictures)
      ::ZoomMap.prepend(ZoomPictures)
    end
    if !Array($hardrpg_off).include?('vasp-lazy') &&
       defined?(::PathfindingTile) && defined?(::PokemonMapFactory) &&
       ::PokemonMapFactory.method_defined?(:setMapChanging) &&
       !(::PokemonMapFactory < LazyVaspMapChanging)
      ::PokemonMapFactory.prepend(LazyVaspMapChanging)
      wrap_object_method(:update_passable_tiles, :__hardrpg_mod_update_passable_tiles, <<~'RUBY')
        def update_passable_tiles(*args)
          if HardRPGModernEssentials.in_map_changing?
            $impassable_tiles ? $impassable_tiles.clear : ($impassable_tiles = [])
            return
          end
          __hardrpg_mod_update_passable_tiles(*args)
        end
      RUBY
    end
  rescue StandardError
    nil
  end

  def self.install
    return if @installed || !HardRPGEssentialsGame.any?
    return unless defined?(HardRPGBatchedTilemap)
    @installed = true
    # Pokemon Reborn 19.5 (and forks targeting custom PC mkxp-z) call Audio.se_play_position
    # and TilemapUtils.updateAutoTiles before Scene_Map's first Graphics.update.
    if defined?(::Audio) && !::Audio.respond_to?(:se_play_position)
      ::Audio.define_singleton_method(:se_play_position) do |name, volume = 80, pitch = 100, _x = 0, _y = 0, _z = 0|
        ::Audio.se_play(name, volume, pitch)
      end
    end
    unless defined?(::TilemapUtils)
      Object.const_set(:TilemapUtils, Module.new { def self.updateAutoTiles; end })
    end
    Module.prepend(Watch) if HardRPGEssentialsGame.modern?
    if defined?(Graphics)
      class << Graphics
        alias_method :hardrpg_modern_ess_update, :update
        def update(*args)
          HardRPGEssentialsGame.scene_fixes
          HardRPGStyledText.install!
          if defined?(HardRPGEssentialsNatives)
            HardRPGEssentialsNatives.drop_boot_cache!
          end
          if defined?(Scene_Map) && defined?($scene) && ($scene.is_a?(Scene_Map) rescue false)
            HardRPGModernEssentials.apply_late_hooks!
          end
          hardrpg_modern_ess_update(*args)
        end
      end
    end
  end
end
HardRPGModernEssentials.install

# ==============================================================================
# Single-pass C++ shadow/outline text for pbDrawShadowText & pbDrawOutlineText
# (used by every RPG Maker XP / Essentials menu, HUD, and dialogue window).
# Probes the game's own method once on a mock bitmap to learn its exact offsets
# (e.g. Infinite Fusion's y += 4) and negative-size padding (+1 vs +4), refusing
# to wrap any game that customized the method in an incompatible way.
# Disable with "shadow-text" in rgss-off.txt.
# ==============================================================================
module HardRPGStyledText
  ProbeRect = Struct.new(:x, :y, :width, :height)
  ProbeFont = Struct.new(:color, :size, :bold, :italic, :name)

  class ProbeBitmap
    attr_reader :font, :calls

    def initialize
      @font = ProbeFont.new(nil, 24, false, false, 'Power Green')
      @calls = []
    end

    def text_size(_str)
      ProbeRect.new(0, 0, 10, 20)
    end

    def text_offset_y
      0
    end

    def draw_text(*args)
      if args.length >= 5 && args[0].is_a?(Numeric)
        @calls << [args[0], args[1], args[2], args[3], args[4], args[5] || 0, @font.color]
      else
        @calls << [:unexpected, args]
      end
    end
  end

  Spec = Struct.new(:base_dx, :base_dy, :neg_w_pad, :neg_h_pad, :offsets)

  @probed = {}

  def self.probe_method(orig_sym)
    base_c = Color.new(240, 240, 240, 255)
    shad_c = Color.new(40, 40, 40, 255)
    zero_c = Color.new(0, 0, 0, 0)

    p1 = ProbeBitmap.new
    Object.new.send(orig_sym, p1, 10, 20, 100, 30, 'A', base_c, shad_c, 1)
    return nil if p1.calls.empty? || p1.calls.length > 9
    return nil if p1.calls.any? { |c| c[0] == :unexpected }
    return nil unless p1.calls.all? { |c| c[2] == 100 && c[3] == 30 && c[4] == 'A' && c[5] == 1 }

    base_calls = p1.calls.select { |c| c[6].equal?(base_c) }
    shad_calls = p1.calls.select { |c| c[6].equal?(shad_c) }
    return nil unless base_calls.length == 1 && (base_calls.length + shad_calls.length) == p1.calls.length
    return nil unless p1.calls.last.equal?(base_calls[0]) # base must be drawn on top of shadows
    return nil if shad_calls.empty? || shad_calls.length > 8

    base_dx = base_calls[0][0] - 10
    base_dy = base_calls[0][1] - 20
    return nil unless base_dx.is_a?(Integer) && base_dy.is_a?(Integer)
    return nil if base_dx.abs > 16 || base_dy.abs > 16

    offsets = []
    shad_calls.each do |c|
      dx = c[0] - base_calls[0][0]
      dy = c[1] - base_calls[0][1]
      return nil unless dx.is_a?(Integer) && dy.is_a?(Integer) && dx.abs <= 4 && dy.abs <= 4
      offsets << dx << dy
    end

    # Measure negative width/height padding using text_size -> 10x20.
    p2 = ProbeBitmap.new
    Object.new.send(orig_sym, p2, 10, 20, -1, -1, 'A', base_c, shad_c, 0)
    return nil unless p2.calls.length == p1.calls.length
    neg_w_pad = p2.calls.last[2] - 10
    neg_h_pad = p2.calls.last[3] - 20
    return nil unless neg_w_pad.is_a?(Integer) && neg_h_pad.is_a?(Integer) &&
                      neg_w_pad >= 0 && neg_w_pad <= 16 && neg_h_pad >= 0 && neg_h_pad <= 16

    # Confirm nil shadowColor draws only base.
    p3 = ProbeBitmap.new
    Object.new.send(orig_sym, p3, 10, 20, 100, 30, 'A', base_c, nil, 0)
    return nil unless p3.calls.length == 1 && p3.calls[0][6].equal?(base_c)

    # Confirm zero-alpha base/shadow doesn't raise.
    p4 = ProbeBitmap.new
    Object.new.send(orig_sym, p4, 10, 20, 100, 30, 'A', zero_c, zero_c, 0)

    Spec.new(base_dx, base_dy, neg_w_pad, neg_h_pad, offsets.freeze).freeze
  rescue StandardError
    nil
  end

  # How this kind of bitmap draws text: :plain is the engine's draw_text; :offset is the one of
  # Essentials v19 and later (Infinite Fusion, Nova, Naughty Version), which moves the text up by
  # @text_offset_y and draws it in a box of the text's own height; anything else (nil) is left to
  # the game's method, or text would land where the game does not put it.
  @draw_modes = {}
  class << self; attr_reader :draw_modes; end

  def self.draw_mode(klass)
    @draw_modes.fetch(klass) { @draw_modes[klass] = probe_draw_text(klass) }
  end

  def self.probe_draw_text(klass)
    draw = klass.instance_method(:draw_text)
    return :plain if draw.source_location.nil?
    return nil unless klass.method_defined?(:mkxp_draw_text) &&
                      klass.instance_method(:mkxp_draw_text).source_location.nil?
    bitmap = klass.allocate
    calls = []
    bitmap.define_singleton_method(:mkxp_draw_text) { |*args| calls << args }
    bitmap.define_singleton_method(:text_size) { |text| ProbeRect.new(0, 0, 7 * text.length, 11 + text.length) }
    bitmap.draw_text(10, 20, 100, 30, 'A', 1)
    bitmap.instance_variable_set(:@text_offset_y, 3)
    bitmap.draw_text(-5, 40, 60, 5, 'Abc', 2)
    bitmap.instance_variable_set(:@text_offset_y, -2)
    bitmap.draw_text(1, 2, 3, 4, 'Ab')
    calls == [[10, 20, 100, 12, 'A', 1], [-5, 37, 60, 14, 'Abc', 2], [1, 4, 3, 13, 'Ab', 0]] ? :offset : nil
  rescue StandardError
    nil
  end

  def self.wrap_one(name, orig_sym)
    return if @probed.key?(name)
    return unless Object.private_method_defined?(name) || Object.method_defined?(name)
    return if Object.private_method_defined?(orig_sym) || Object.method_defined?(orig_sym)

    # Script sections define it on Object; ours has to go to the same place to be the one called.
    owner = Object.instance_method(name).owner
    return unless owner == Object || owner == Kernel
    visibility = owner.private_method_defined?(name) ? :private : :public
    owner.send(:alias_method, orig_sym, name)
    owner.send(:private, orig_sym)
    spec = probe_method(orig_sym)
    @probed[name] = spec || :unsupported
    return unless spec

    base_dx = spec.base_dx
    base_dy = spec.base_dy
    neg_w_pad = spec.neg_w_pad
    neg_h_pad = spec.neg_h_pad
    offsets = spec.offsets

    owner.class_eval do
      define_method(name) do |bitmap, x, y, width, height, string, baseColor, shadowColor = nil, align = 0|
        return if !bitmap || !string
        if !Array($hardrpg_off).include?('shadow-text') &&
           bitmap.respond_to?(:__hardrpg_draw_styled_text) &&
           x.is_a?(Numeric) && y.is_a?(Numeric) &&
           width.is_a?(Numeric) && height.is_a?(Numeric) &&
           (baseColor.nil? || baseColor.is_a?(Color)) &&
           (shadowColor.nil? || shadowColor.is_a?(Color)) &&
           align.is_a?(Integer) && (mode = HardRPGStyledText.draw_mode(bitmap.class)) &&
           (mode == :plain || (lift = bitmap.instance_variable_get(:@text_offset_y) || 0).is_a?(Integer))
          w = width < 0 ? bitmap.text_size(string).width + neg_w_pad : width
          if mode == :offset
            h = bitmap.text_size(string).height
          else
            h = height < 0 ? bitmap.text_size(string).height + neg_h_pad : height
            lift = 0
          end
          if bitmap.__hardrpg_draw_styled_text(
            x.to_i + base_dx, y.to_i + base_dy - lift, w.to_i, h.to_i,
            string, align, baseColor, shadowColor, offsets
          )
            return
          end
        end
        __send__(orig_sym, bitmap, x, y, width, height, string, baseColor, shadowColor, align)
      end
      send(visibility, name)
    end
  end

  FMT_SHADOW   = [2, 0, 0, 2, 2, 2].freeze
  FMT_OUTLINE1 = [-1, -1, -1, 0, -1, 1, 0, -1, 0, 1, 1, -1, 1, 0, 1, 1].freeze
  FMT_OUTLINE2 = [-2, -2, -2, 0, -2, 2, 0, -2, 0, 2, 2, -2, 2, 0, 2, 2].freeze

  def self.probe_formatted_char(orig_sym)
    return false unless Object.private_method_defined?(:isWaitChar) || Object.method_defined?(:isWaitChar)
    base_c = Color.new(240, 240, 240, 255)
    shad_c = Color.new(32, 32, 32, 255)
    cases = [
      [0, 10, 20, FMT_SHADOW],
      [1, 11, 21, FMT_OUTLINE1],
      [2, 12, 22, FMT_OUTLINE2]
    ]
    cases.all? do |flags, bx, by, expected_offsets|
      pb = ProbeBitmap.new
      ch = ['A', 10, 20, 14, 24, false, false, false, base_c, shad_c, false, false, 'Power Green', 24, nil, nil, flags]
      Object.new.send(orig_sym, pb, ch)
      base_calls = pb.calls.select { |c| c[6].equal?(base_c) }
      shad_calls = pb.calls.select { |c| c[6].equal?(shad_c) }
      next false unless base_calls.length == 1 && base_calls[0][0] == bx && base_calls[0][1] == by
      next false unless shad_calls.length == expected_offsets.length / 2
      got = []
      shad_calls.each { |c| got << (c[0] - bx) << (c[1] - by) }
      got == expected_offsets
    end
  rescue StandardError
    false
  end

  def self.wrap_formatted_char
    name = :drawSingleFormattedChar
    orig_sym = :__hardrpg_orig_drawSingleFormattedChar
    return if @probed.key?(name)
    return unless Object.private_method_defined?(name) || Object.method_defined?(name)
    return if Object.private_method_defined?(orig_sym) || Object.method_defined?(orig_sym)

    # Only the game texts read and compared; games with their own effects here (Rejuvenation's
    # gradients and shaking text) keep their method. The text is there only while the scripts run,
    # so HardRPGEssentialsNatives.check looks at it.
    method = Object.instance_method(name)
    return unless defined?(HardRPGEssentialsNatives) && method.source_location &&
                  HardRPGEssentialsNatives.formatted_char_loc == method.source_location
    owner = method.owner
    return unless owner == Object || owner == Kernel
    visibility = owner.private_method_defined?(name) ? :private : :public
    owner.send(:alias_method, orig_sym, name)
    owner.send(:private, orig_sym)
    ok = probe_formatted_char(orig_sym)
    @probed[name] = ok ? :formatted_char : :unsupported
    return unless ok

    owner.class_eval do
      define_method(name) do |bitmap, ch|
        if !Array($hardrpg_off).include?('shadow-text') &&
           bitmap && ch.is_a?(Array) && !ch[5] && !ch[10] && !ch[11] &&
           ch[9].is_a?(Color) && ch[8].is_a?(Color) && (ch[16].to_i & 3) == 0 && # outlines: the game's own
           ch[0].is_a?(String) && ch[0] != "\n" && ch[0] != "\r" && ch[0] != ' ' && !isWaitChar(ch[0]) &&
           bitmap.respond_to?(:__hardrpg_draw_styled_text) &&
           ch[1].is_a?(Numeric) && ch[2].is_a?(Numeric) && ch[3].is_a?(Numeric) && ch[4].is_a?(Numeric) &&
           (mode = HardRPGStyledText.draw_mode(bitmap.class)) &&
           (mode == :plain || (lift = bitmap.instance_variable_get(:@text_offset_y) || 0).is_a?(Integer))
          f = bitmap.font
          f.size = ch[13] if f.size != ch[13]
          f.bold = ch[6] if f.bold != ch[6]
          f.italic = ch[7] if f.italic != ch[7]
          f.name = ch[12] if f.name != ch[12]
          if mode == :offset
            h = bitmap.text_size(ch[0]).height
          else
            h = ch[4]
            lift = 0
          end
          if bitmap.__hardrpg_draw_styled_text(
            ch[1].to_i, ch[2].to_i - lift, ch[3].to_i + 2, h.to_i, ch[0], 0, ch[8], ch[9],
            HardRPGStyledText::FMT_SHADOW
          )
            f.color = ch[8] if f.color != ch[8]
            return
          end
        end
        __send__(orig_sym, bitmap, ch)
      end
      send(visibility, name)
    end
  end

  def self.install!
    return if Array($hardrpg_off).include?('shadow-text')
    wrap_one(:pbDrawShadowText, :__hardrpg_orig_pbDrawShadowText)
    wrap_one(:pbDrawOutlineText, :__hardrpg_orig_pbDrawOutlineText)
    wrap_formatted_char
  rescue StandardError
    nil
  end

  def self.reset_for_test!
    @probed = {}
    @draw_modes = {}
  end
end

# ==============================================================================
# Native C++ ::Tilemap adapter for Essentials v16-v18 TilemapLoader
# (Uranium, Insurgence, Iberia, etc.). Replaces Ruby CustomTilemap (which
# allocates an 832x704 CPU bitmap + 50-150 priority Sprites and loops in Ruby)
# and SynchronizedTilemap (which slices autotiles and rebuilds atlases every 15
# frames) with mkxp-z's GPU Tilemap directly.
# ==============================================================================
class HardRPGNativeTilemap < ::Tilemap
  def refresh(*); end
  def shown?; visible; end

  # TilemapLoader sets these as "(@tilemap.terrain_tags = v rescue nil)". In RGSS's Ruby the rescue
  # covered the assignment; since Ruby 1.9 it covers only v, and a map drawer without the method
  # stopped the game (Pokemon Iberia 2.0.3). CustomTilemap, which this replaces, has them.
  %i[terrain_tags tone color].each { |name| attr_accessor name unless method_defined?(:"#{name}=") }
end

module HardRPGEssentialsNatives
  # "Class#method:crc32:bytes" of the normalized text => native variant.
  KNOWN = {
    # Pokemon Uranium 1.3
    'Game_Map#terrain_tag:2222882543:414' => 'uranium',
    'Game_Map#bush?:1299119176:283' => 'uranium',
    'Game_Map#deepBush?:1121049632:335' => 'uranium',
    'Game_Map#in_range?:1358633751:389' => 'uranium',
    'Game_Character#bush_depth:272286521:337' => 'uranium',
    'Spriteset_Map#in_range?:3218610450:409' => 'uranium',
    'ReflectedSprite#update:2982331140:1538' => 'uranium',
    'Sprite#x=:3741133143:297' => 'resizer',
    'Sprite#y=:3026339993:297' => 'resizer',
    'Sprite#zoom_x=:1022030647:298' => 'resizer',
    'Sprite#zoom_y=:4288316903:298' => 'resizer',
    'Sprite#ox=:832596738:52' => 'uranium',
    'Sprite#oy=:1938941871:52' => 'uranium',
    # Pokemon Insurgence 1.2 (Essentials v16 texts)
    'Game_Map#terrain_tag:3758153763:353' => 'classic',
    'Game_Map#bush?:4185346874:282' => 'classic',
    'Game_Map#in_range?:3856815067:452' => 'classic',
    'Game_Character#bush_depth:3417054257:136' => 'classic',
    'Spriteset_Map#in_range?:2400115730:472' => 'classic',
    'ReflectedSprite#update:1047977839:1435' => 'classic',
    'Sprite#x=:1848552780:299' => 'resizer',
    'Sprite#y=:398091883:299' => 'resizer',
    'Sprite#zoom_x=:1568252977:225' => 'resizer',
    'Sprite#zoom_y=:1067479762:225' => 'resizer',
    'Sprite#ox=:3586886761:136' => 'classic',
    'Sprite#oy=:2624039470:136' => 'classic',
    # Both: the SpriteResizer readers
    'Sprite#x:525213658:22' => 'resizer',
    'Sprite#y:2266732973:22' => 'resizer',
    'Sprite#ox:1721453728:24' => 'resizer',
    'Sprite#oy:3330210926:24' => 'resizer',
    'Sprite#zoom_x:195740357:31' => 'resizer',
    'Sprite#zoom_y:1803916947:31' => 'resizer',
    # Both: RPG::Sprite moving its battle animations along
    'RPG::Sprite#x=:4045655542:107' => 'default',
    'RPG::Sprite#y=:1157932205:107' => 'default',
    # One-liners (Uranium, Insurgence)
    'Game_Character#map:3075929596:40' => 'default',
    'Game_Character#map:1534480290:38' => 'default',
    'Game_Map#data:1655852987:25' => 'default',
    # The sprite-made XP tilemap: Uranium 1.3, Insurgence 1.2.7
    'CustomTilemap#addTile:476709692:779' => 'default',
    'CustomTilemap#addTile:377460671:775' => 'default',
    'CustomTilemap#getRegularTile:2385601561:549' => 'default',
    'CustomTilemap#getRegularTile:3090582426:557' => 'default'
  }.freeze
  # Methods defined on one line, which Norm does not read: "Class#method" => [line, variant].
  LINES = {
    'Game_Map#data' => ['def data; return @map.data; end', 'default'],
    'PokemonSystem#tilemap' => ['def tilemap; return MAPVIEWMODE; end', 'default']
  }.freeze
  TARGETS = (KNOWN.keys.map { |k| k.sub(/:\d+:\d+\z/, '') } + LINES.keys).uniq.freeze
  # Group targets by class name once so check() skips absent classes in one check
  # and avoids 70 String#split allocations on every script section (~28k on 400-section games).
  TARGETS_BY_CLASS = begin
    by_cls = {}
    TARGETS.each do |key|
      cname, name = key.split('#', 2)
      (by_cls[cname] ||= []) << [key, name.to_sym, key.sub(/\A[^#]*::/, '')].freeze
    end
    by_cls.transform_values(&:freeze).freeze
  end
  # Natives that are right only while PBTerrain.isBridge? is the default.
  NEEDS_BRIDGE = { 'uranium' => %w[Game_Map#terrain_tag Game_Map#bush? Game_Map#deepBush?] }.freeze
  IS_BRIDGE = ['def PBTerrain.isBridge?(tag)', 'return tag==PBTerrain::Bridge', 'end'].freeze
  # LargePlane class texts (normalized, "crc32:bytes"): Uranium 1.3, Insurgence 1.2.
  BITMAP_PATHS = {}
  EXISTS_PATHS = {}
  ANIM_FILES = %w[Data/PkmnAnimations.rxdata Data/PkmnAnimations.rvdata].freeze
  ANIM_CACHE = {}
  # Read again and again by v16 (isShiny? asks for the map name: ~40 loads per battle, 5 per
  # transfer, ~25 ms each). Small, never written by the game: kept while its mtime is unchanged.
  MAPINFO_FILES = %w[Data/MapInfos.rxdata Data/MapInfos.rvdata].freeze
  # Insurgence reloads Data/messages.dat (~253 ms) on every battle transition from RGSSAD;
  # Infinite Fusion uses SparseMessageFile for its 30 MB messages.dat instead.
  MESSAGE_FILES = %w[Data/messages.dat Data/messages_core.dat Data/messages_game.dat].freeze
  LARGE_PLANE = %w[1734359036:2994 2416912306:2886].freeze
  # Identical LargePlane class texts differing only in whitespace/style
  # (Xenoverse / Iberia 2.10, Iberia 2.03, Desolation, Reborn, Infinite Fusion).
  LARGE_PLANE_MORE = %w[
    1348921660:2988 2346657630:3031 2152019645:2979 4105860263:3114 1841647946:3025
  ].freeze

  @installed = {} # "Class#method" => variant
  @seen = {}      # "Class#method" => source_location already judged

  class << self
    attr_reader :installed

    def status
      return 'off' if $hardrpg_essentials_natives == false
      @installed.empty? ? 'none' : @installed.map { |n, v| "#{n} (#{v})" }.join(', ')
    end

    def loose_index
      return @loose_index unless @loose_index.nil?
      idx = {}
      scan = lambda do |dir, prefix|
        return unless File.directory?(dir)
        Dir.entries(dir).each do |e|
          next if e == '.' || e == '..'
          full = "#{dir}/#{e}"
          if File.directory?(full)
            scan.call(full, prefix.empty? ? e : "#{prefix}/#{e}")
          elsif e.end_with?('.rb')
            idx[full] ||= full
            idx[e] ||= full
            rel = prefix.empty? ? e : "#{prefix}/#{e}"
            idx[rel] ||= full
            idx[rel[0...-3]] ||= full
          end
        end
      end
      scan.call('Data/Scripts', '')
      scan.call('Scripts', '')
      @loose_index = idx
    rescue StandardError
      @loose_index = {}
    end

    def section_text(file)
      s = file.to_s
      if s =~ /\ASection(\d+)\z/ && $RGSS_SCRIPTS.is_a?(Array)
        entry = $RGSS_SCRIPTS[$1.to_i]
        return entry.is_a?(Array) && entry[3].is_a?(String) ? entry[3] : nil
      end
      return nil if s.empty? || s.start_with?('/', '(', '<', 'app0:', 'ux0:')
      cache = (@section_texts ||= {})
      return cache[s] if cache.key?(s)
      if s =~ /\A\[(.+?)\] (.+)\z/
        return (cache[s] = plugin_script_text($1, $2))
      end
      path = if File.file?(s)
               s
             elsif File.file?("Scripts/#{s}.rb")
               "Scripts/#{s}.rb"
             elsif File.file?("Data/Scripts/#{s}")
               "Data/Scripts/#{s}"
             else
               loose_index[s]
             end
      cache[s] = if path && File.file?(path)
                   raw = File.binread(path)
                   raw.force_encoding(Encoding::UTF_8)
                   raw.valid_encoding? ? raw : raw.force_encoding(Encoding::BINARY)
                 end
    rescue StandardError
      nil
    end

    def section_lines(file, src)
      cache = (@section_lines ||= {})
      cache[file] ||= src.lines
    end

    def section_methods(file, src)
      cache = (@parsed_sections ||= {})
      cache[file] ||= HardRPGNative::Norm.methods(src)
    end

    def method_body_at(file, line, src)
      lines = section_lines(file, src)
      i = line - 1
      return nil unless i >= 0 && lines[i]
      ind = lines[i][/\A\s*/]
      j = (i + 1...lines.size).find do |k|
        ln = lines[k]
        ln.start_with?(ind) && ln[ind.size..] =~ /\Aend\s*(#.*)?\z/
      end
      return nil unless j
      lines[i...j].map { |l| norm(l.chomp) }.reject(&:empty?).join("\n")
    end

    def plugin_script_text(plugin_name, script_name)
      @plugin_scripts ||= begin
        out = {}
        if File.file?('Data/PluginScripts.rxdata')
          arr = Marshal.load(File.binread('Data/PluginScripts.rxdata'))
          if arr.is_a?(Array)
            arr.each do |entry|
              next unless entry.is_a?(Array) && entry[0].is_a?(String) && entry[2].is_a?(Array)
              pname = entry[0]
              entry[2].each do |sc|
                next unless sc.is_a?(Array) && sc[0].is_a?(String) && sc[1].is_a?(String)
                raw = Zlib::Inflate.inflate(sc[1])
                raw.force_encoding(Encoding::UTF_8)
                txt = raw.valid_encoding? ? raw : raw.force_encoding(Encoding::BINARY)
                fname = sc[0]
                out[[pname, fname]] = txt
                base = fname.include?('/') ? fname.split('/').last : fname
                out[[pname, base]] ||= txt
              end
            end
          end
        end
        out
      rescue StandardError
        {}
      end
      @plugin_scripts[[plugin_name, script_name]]
    end

    def drop_boot_cache!
      @parsed_sections = nil
      @section_lines = nil
      @def_texts = nil
      @section_texts = nil
      @plugin_scripts = nil
      @loose_index = nil
      @reader_state = nil
    end

    def norm(line)
      HardRPGNative::Norm.norm_line(line)
    end

    def crc_key(text)
      "#{Zlib.crc32(text)}:#{text.bytesize}"
    end

    # The default PBTerrain.isBridge? (`return tag==PBTerrain::Bridge`), or false.
    def default_is_bridge?
      return false unless defined?(PBTerrain) && PBTerrain.respond_to?(:isBridge?)
      file, line = PBTerrain.method(:isBridge?).source_location
      src = file && section_text(file)
      return false unless src
      lines = section_lines(file, src)[line - 1, 3] || []
      lines.map { |l| norm(l.chomp) } == IS_BRIDGE
    end

    def klass_of(cname)
      Object.const_defined?(cname) ? Object.const_get(cname) : nil
    rescue NameError
      nil
    end

    def variant_for(klass, key, name, short_key = nil)
      um = klass.instance_method(name)
      file, line = um.source_location
      return nil unless file && um.owner.equal?(klass)
      src = section_text(file)
      return nil unless src
      if (one = LINES[key]) && norm(section_lines(file, src)[line - 1].to_s.chomp) == one[0]
        return one[1]
      end
      text = method_body_at(file, line, src)
      unless text
        # Norm names a method by its innermost class: RPG::Sprite#x= is "Sprite#x=" there.
        text, at = section_methods(file, src)[short_key || key.sub(/\A[^#]*::/, '')]
        return nil unless text && at == line
      end
      KNOWN["#{key}:#{crc_key(text)}"]
    end

    # Code a native leaves to Ruby, taken from the game's own lines of that method.
    # Uranium's Sprite_Character#update: the branch that loads a new graphic becomes
    # __hardrpg_sc_changed (everything between the 4-line `if @tile_id!=@character.tile_id or ...`
    # condition and its `end`).
    def helpers(klass, key, variant, loc)
      return true unless key == 'Sprite_Character#update' && (variant == 'uranium' || variant == 'ins16')
      file, line = loc
      lines = section_text(file).lines
      if variant == 'uranium'
        head = (line...lines.size).find { |i| lines[i] =~ /\A(\s*)if @tile_id!=@character\.tile_id or\s*\z/ }
        return false unless head
        ind = lines[head][/\A\s*/]
        cond_end = (head...lines.size).find { |i| lines[i].include?('@oldbushdepth!=@character.bush_depth') }
        stop = cond_end && (cond_end + 1...lines.size).find { |i| lines[i] =~ /\A#{ind}end\b/ }
        return false unless stop && cond_end == head + 3
        body = lines[cond_end + 1...stop].join
        klass.class_eval("def __hardrpg_sc_changed\n#{body}end\n", file, cond_end + 1)
        return true
      end
      head = (line...lines.size).find { |i| lines[i] =~ /if\s+@tile_id\s*!=\s*@character\.tile_id\s+or\b/ }
      return false unless head
      cond_end = (head...lines.size).find { |i| lines[i].include?('@character_hue != @character.character_hue') }
      after = cond_end && (cond_end + 1...lines.size).find { |i| lines[i].include?('@charbitmap.update if @charbitmapAnimated') }
      stop = after && (cond_end + 1...after).to_a.reverse.find { |i| lines[i] =~ /\A\s*end\b/ }
      return false unless stop && cond_end == head + 2
      body = lines[cond_end + 1...stop].join
      klass.class_eval("def __hardrpg_sc_changed\n#{body}end\n", file, cond_end + 1)
      true
    rescue StandardError, SyntaxError
      false
    end

    def bridge_dependent?(key, variant)
      (NEEDS_BRIDGE[variant] || []).include?(key)
    end

    def check
      return false if $hardrpg_essentials_natives == false || !HardRPGEssentialsGame.any?
      return false unless defined?(HardRPGEssentialsNative) && defined?(HardRPGNative::Norm)
      changed = false
      bridge_ok = nil
      TARGETS_BY_CLASS.each do |cname, entries|
        klass = klass_of(cname)
        next unless klass.is_a?(Class)
        entries.each do |key, name, short_key|
          next unless klass.method_defined?(name)
          loc = klass.instance_method(name).source_location
          if loc.nil?
            # Ours (a C method) or the engine's: drop ours if what it leans on changed.
            variant = @installed[key]
            next unless variant && bridge_dependent?(key, variant)
            bridge_ok = default_is_bridge? if bridge_ok.nil?
            next if bridge_ok
            HardRPGEssentialsNative.restore(klass, key)
            @installed.delete(key)
            @seen.delete(key)
            changed = true
            next
          end
          if @installed.delete(key) # a later section redefined it: that Ruby method is in place now
            HardRPGEssentialsNative.deactivate(key) if HardRPGEssentialsNative.respond_to?(:deactivate)
          end
          next if @seen[key] == loc
          variant = variant_for(klass, key, name, short_key)
          if variant && bridge_dependent?(key, variant)
            bridge_ok = default_is_bridge? if bridge_ok.nil?
            next unless bridge_ok # PBTerrain not read yet: judge again after the next section
          end
          @seen[key] = loc
          next unless variant && helpers(klass, key, variant, loc)
          next unless HardRPGEssentialsNative.replace(klass, key, variant)
          @installed[key] = variant
          changed = true
        end
      end
      changed = true if large_plane
      if defined?(::BushBitmap) && !Array($hardrpg_off).include?('bush-bitmap-fast') &&
         !(::BushBitmap < HardRPGModernEssentials::FastBushBitmap)
        ::BushBitmap.prepend(HardRPGModernEssentials::FastBushBitmap)
        @installed['BushBitmap'] = 'reuse cache'
        changed = true
      end
      if defined?(::SpriteAnimation) && !Array($hardrpg_off).include?('anim-bitmap-keep') &&
         !(::SpriteAnimation < HardRPGModernEssentials::FastAnimBitmapKeep)
        ::SpriteAnimation.prepend(HardRPGModernEssentials::FastAnimBitmapKeep)
        @installed['SpriteAnimation'] = 'keep bitmaps'
        changed = true
      end
      changed = true if resolve_cache
      changed = true if by_lines
      changed = true if rtp_exists_cache
      changed = true if battle_sprites
      changed = true if battle_menu_cache
      formatted_char_text
      changed = true if animations_cache
      changed = true if animations_preload
      changed = true if map_handoff
      changed = true if transfer_gc
      changed = true if battle_prefetch
      changed = true if file_char_head
      changed = true if script_cache
      changed = true if map_name_copy
      interp_readers
      changed = true if window_opacity_skip
      changed = true if speech_bubble_fast
      changed = true if v21_events_fast
      changed = true if v21_idle_loops_fast
      changed = true if v21_input_fast
      changed = true if native_tilemap_loader
      changed
    end

    # Route Essentials v16-v18 TilemapLoader away from pure-Ruby CustomTilemap
    # and autotile-slicing SynchronizedTilemap to mkxp-z's native GPU ::Tilemap.
    # Leaves Draw_Tilemap (3D perspective) and Insurgence's HM7::Tilemap alone.
    def native_tilemap_loader
      return false if @native_tilemap_loader || $hardrpg_native_tilemap == false
      return false unless defined?(TilemapLoader) && defined?(CustomTilemap) && defined?(::Tilemap)
      return false unless ::Tilemap.instance_method(:initialize).owner == ::Tilemap
      return false unless TilemapLoader.method_defined?(:setClass)
      @native_tilemap_loader = true
      TilemapLoader.class_eval do
        alias_method :__hardrpg_orig_setClass, :setClass unless method_defined?(:__hardrpg_orig_setClass)
        def setClass(cls)
          if $hardrpg_native_tilemap != false &&
             (cls == CustomTilemap || (defined?(SynchronizedTilemap) && cls == SynchronizedTilemap))
            cls = HardRPGNativeTilemap
          end
          __hardrpg_orig_setClass(cls)
        end
        unless method_defined?(:__hardrpg_orig_color)
          def color
            @tilemap.color rescue @color
          end
          def color=(value)
            @tilemap.color = value rescue nil
          end
        end
      end
      @installed['TilemapLoader#setClass'] = 'native ::Tilemap'
      true
    rescue StandardError
      false
    end

    # pbGetFileChar (Essentials v16/v17) answers "does this file exist, and what is its first byte":
    # in a packed game it reads the whole file through load_data for that. The engine reads one byte.
    # Interpreter#pbExecuteScript evals the event's script text each time it runs. Gyms and caves keep
    # hundreds of parallel events whose Conditional Branch scripts run every frame (Insurgence's
    # Erebus Gym: 289 events, 1.3 fps, 70% of the time compiling the same strings). Each distinct
    # script is compiled once into a method of the interpreter and called from then on: same self,
    # same result, `return` still ends it. A script that raises runs once more through the game's
    # own eval, so its error report is the game's.
    SCRIPT_MAX = 4096
    def script_method(script)
      @scripts ||= {}
      return @scripts[script] if @scripts.key?(script)
      return nil if !script.is_a?(String) || @scripts.size >= SCRIPT_MAX
      name = :"__hardrpg_script_#{@scripts.size}"
      @scripts[script] = begin
        Interpreter.class_eval("def #{name}\n#{script}\nend", '(eval)', 0)
        Interpreter.send(:private, name)
        name
      rescue SyntaxError, StandardError
        nil
      end
    end

    # SpriteWindow#opacity= / x= / y= / zoom_x= / zoom_y= rebuild every sprite of the window
    # (privRefresh) even when the value did not change. privRefresh only reads the window's own
    # state, so setting the same value again draws the same thing. Only stock texts are wrapped.
    WINDOW_OPACITY = %w[2208795114:116 3518433473:126].freeze
    WINDOW_SETTERS = {
      :x= => ['3246542132:52', :@x],
      :y= => ['2093201143:52', :@y],
      :zoom_x= => ['3495264832:62', :@zoom_x],
      :zoom_y= => ['779953438:62', :@zoom_y]
    }.freeze
    def window_opacity_skip
      return false unless defined?(SpriteWindow) && SpriteWindow.is_a?(Class)
      changed = false
      if SpriteWindow.method_defined?(:opacity=)
        um = SpriteWindow.instance_method(:opacity=)
        loc = um.source_location
        if loc && um.owner.equal?(SpriteWindow) && @window_opacity_seen != loc
          @window_opacity_seen = loc
          text = def_text(loc)
          if text && WINDOW_OPACITY.include?(crc_key(text)) &&
             !(crc_key(text) == '3518433473:126' && Array($hardrpg_off).include?('ess-sprites-fast'))
            if HardRPGEssentials.wrap(SpriteWindow, :opacity=, 'opacityskip') do |original|
                 proc do |value|
                   if value.is_a?(Integer) && @opacity.is_a?(Integer) && @opacity == value.clamp(0, 255)
                     value
                   else
                     send(original, value)
                   end
                 end
               end
              @installed['SpriteWindow#opacity='] = 'skip same value'
              changed = true
            end
          end
        end
      end
      unless Array($hardrpg_off).include?('ess-sprites-fast')
        seen = (@window_setter_seen ||= {})
        WINDOW_SETTERS.each do |meth, (want_crc, ivar)|
          next unless SpriteWindow.method_defined?(meth)
          um = SpriteWindow.instance_method(meth)
          loc = um.source_location
          next unless loc && um.owner.equal?(SpriteWindow) && seen[meth] != loc
          seen[meth] = loc
          text = def_text(loc)
          next unless text && crc_key(text) == want_crc
          if HardRPGEssentials.wrap(SpriteWindow, meth, "win#{meth.to_s.delete('=')}") do |original|
               proc do |value|
                 cur = instance_variable_get(ivar)
                 if value.is_a?(Numeric) && cur.is_a?(Numeric) && cur == value
                   value
                 else
                   send(original, value)
                 end
               end
             end
            @installed["SpriteWindow##{meth}"] = 'skip same value'
            changed = true
          end
        end
      end
      changed
    rescue StandardError
      false
    end

    # Carmaniac's Speech Bubble V3.0.2 (Essentials v21.1 plugin): update_comment_bubbles scans
    # every map event and calls eval("[#{args_str}]") every frame before checking ready/active or
    # :Max distance (causing dynamic dialogue helpers like NPCDialogues.getDistrictDialogue to run
    # 50+ _INTL lookups every frame even when out of range or already shown), and
    # Window_AdvancedTextPokemon#update triggers a second SpeechBubble.update_all on the same frame.
    SPEECH_BUBBLE_COMMENT = '2096457554:1841'.freeze
    SPEECH_BUBBLE_WIN_UPD = '1449137729:93'.freeze
    def speech_bubble_parse_max(args_str)
      cache = (@sb_max_cache ||= {})
      return cache[args_str] if cache.key?(args_str)
      cache.clear if cache.size >= 512
      # :dynamic means :Max is present without a plain numeric literal, so fall back to eval.
      val = if args_str.include?('Max')
              m = args_str.match(/(?::Max\s*=>|\bMax:)\s*(\d+(?:\.\d+)?)\b/)
              m ? (m[1].to_f * 32.0) : :dynamic
            else
              nil
            end
      cache[args_str] = val
    end

    def speech_bubble_fast
      return false if Array($hardrpg_off).include?('ess-speech-bubble-fast')
      return false unless defined?(::SpeechBubble) && ::SpeechBubble.respond_to?(:update_comment_bubbles)
      changed = false
      sc = ::SpeechBubble.singleton_class
      um = sc.instance_method(:update_comment_bubbles)
      loc = um.source_location
      if loc && um.owner.equal?(sc) && @sb_comment_seen != loc
        @sb_comment_seen = loc
        text = def_text(loc)
        if text && crc_key(text) == SPEECH_BUBBLE_COMMENT
          if HardRPGEssentials.wrap(sc, :update_comment_bubbles, 'sbcomment') do |_original|
               proc do
                 next unless $game_map && $game_map.events
                 $game_map.events.each_value do |ev|
                   next unless ev.instance_variable_defined?(:@speechbubble_comment_data)
                   next unless ev.list
                   next unless ev.should_update_for_bubble?
                   args_str = ev.instance_variable_get(:@speechbubble_comment_data)
                   max_px = HardRPGEssentialsNatives.speech_bubble_parse_max(args_str)
                   if max_px != :dynamic
                     dx = $game_player.screen_x - ev.screen_x
                     dy = $game_player.screen_y - ev.screen_y
                     dist2 = dx * dx + dy * dy
                     if max_px && dist2 > max_px * max_px
                       ev.instance_variable_set(:@speechbubble_ready, true)
                       ev.instance_variable_set(:@speechbubble_active, false)
                       next
                     end
                     ready = ev.instance_variable_get(:@speechbubble_ready)
                     active = ev.instance_variable_get(:@speechbubble_active)
                     next unless ready && !active
                   end
                   begin
                     args = eval("[#{args_str}]")
                   rescue StandardError
                     next
                   end
                   target_id = args[0].is_a?(Integer) ? args[0] : ev.id
                   target = target_id == -1 ? $game_player : $game_map.events[target_id]
                   next unless target
                   max_distance_tiles = args.find { |a| a.is_a?(Hash) && a[:Max] }&.[](:Max)
                   max_distance_pixels = max_distance_tiles ? max_distance_tiles * 32 : nil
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
                   existing = active_bubbles.find { |b| b[:event_id] == target_id }
                   if existing
                     existing[:window].visible = true
                     existing[:faded_in] = true
                     existing[:timer_start] = Graphics.frame_count
                   else
                     if target_id == -1
                       btext = args[1].is_a?(String) ? args[1] : ''
                       remaining_args = args[2..] || []
                     else
                       btext = args[0].is_a?(String) ? args[0] : ''
                       remaining_args = args[1..] || []
                     end
                     pbSpeechBubble(target_id, btext, *remaining_args)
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
            @installed['SpeechBubble.update_comment_bubbles'] = 'lazy eval'
            changed = true
          end
        end
      end
      if ::SpeechBubble.respond_to?(:update_all) && !@sb_update_all_wrapped &&
         @installed['SpeechBubble.update_comment_bubbles']
        @sb_update_all_wrapped = true
        HardRPGEssentials.wrap(sc, :update_all, 'sbupdall') do |original|
          proc do
            @__hr_sb_last_frame = Graphics.frame_count if defined?(Graphics)
            send(original)
          end
        end
      end
      if defined?(::Window_AdvancedTextPokemon) && ::Window_AdvancedTextPokemon.method_defined?(:update) &&
         @sb_update_all_wrapped
        wum = ::Window_AdvancedTextPokemon.instance_method(:update)
        wloc = wum.source_location
        if wloc && wum.owner.equal?(::Window_AdvancedTextPokemon) && @sb_win_seen != wloc
          @sb_win_seen = wloc
          wtext = def_text(wloc)
          if wtext && crc_key(wtext) == SPEECH_BUBBLE_WIN_UPD
            if HardRPGEssentials.wrap(::Window_AdvancedTextPokemon, :update, 'sbwinupd') do |_original|
                 proc do
                   speechbubble_message_update
                   if $scene.is_a?(Scene_Map) &&
                      ::SpeechBubble.instance_variable_get(:@__hr_sb_last_frame) != Graphics.frame_count
                     ::SpeechBubble.update_all
                   end
                 end
               end
              @installed['Window_AdvancedTextPokemon#update'] = 'once per frame'
              changed = true
            end
          end
        end
      end
      changed
    rescue StandardError
      false
    end

    # Essentials v21 timer-based idle Game_Event#update skipper: strictly text-checks the full
    # Game_Event#update -> Game_Character#update -> update_command/update_stop/update_pattern
    # chain so only verified v21 (and exact compatible variants) run the C fast path.
    V21_EV_UPD_STD = '3538397998:426'.freeze
    V21_EV_UPD_QIND = '3197419822:37'.freeze
    V21_EV_AUTO_STD = '4188878338:160'.freeze
    V21_CH_UPD_STD = %w[3446797179:463 2060668229:470].freeze
    V21_CH_CMD_STD = '550245263:246'.freeze
    V21_CH_CMDNEW_STD = '3822936848:177'.freeze
    V21_CH_STOP_STD = %w[1566362009:107 896368887:354].freeze
    V21_CH_PAT_STD = '2092253582:438'.freeze

    def method_crc(klass, meth)
      return nil unless klass.method_defined?(meth)
      loc = klass.instance_method(meth).source_location
      return nil unless loc
      text = def_text(loc)
      text ? crc_key(text) : nil
    end

    def v21_events_fast
      return false if Array($hardrpg_off).include?('ess-events-v21-fast')
      return false unless defined?(HardRPGEssentialsNative) &&
                          HardRPGEssentialsNative.respond_to?(:modern_event_update_skip_v21)
      return false unless defined?(::Game_Event) && defined?(::Game_Character) &&
                          defined?(::Game_Map::X_SUBPIXELS)
      return false if ::Game_Event < HardRPGModernEssentials::FastModernEventUpdateV21
      loc = (::Game_Event.instance_method(:update).source_location rescue nil)
      return false if loc.nil? || @v21_events_seen == loc
      @v21_events_seen = loc

      ev_su_ok = (::Game_Event.instance_method(:should_update?).source_location.nil? rescue false) ||
                 HardRPGModernEssentials.variant_of(::Game_Event, 'Game_Event#should_update?') == 'timer'
      ch_mv_ok = (::Game_Character.instance_method(:moving?).source_location.nil? rescue false) ||
                 HardRPGModernEssentials.variant_of(::Game_Character, 'Game_Character#moving?') == 'timer'
      ch_jp_ok = (::Game_Character.instance_method(:jumping?).source_location.nil? rescue false) ||
                 HardRPGModernEssentials.variant_of(::Game_Character, 'Game_Character#jumping?') == 'timer'
      ch_lk_ok = @installed['Game_Character#lock?'] ||
                 (::Game_Character.instance_method(:lock?).source_location.nil? rescue false)
      return false unless ev_su_ok && ch_mv_ok && ch_jp_ok && ch_lk_ok

      ev_upd_crc = method_crc(::Game_Event, :update)
      ev_upd_ok = (ev_upd_crc == V21_EV_UPD_STD) ||
                  (ev_upd_crc == V21_EV_UPD_QIND &&
                   method_crc(::Game_Event, :quest_indicator_update) == V21_EV_UPD_STD)
      return false unless ev_upd_ok
      return false unless method_crc(::Game_Event, :check_event_trigger_auto) == V21_EV_AUTO_STD
      return false unless V21_CH_UPD_STD.include?(method_crc(::Game_Character, :update))
      return false unless method_crc(::Game_Character, :update_command) == V21_CH_CMD_STD
      return false unless method_crc(::Game_Character, :update_command_new) == V21_CH_CMDNEW_STD
      return false unless V21_CH_STOP_STD.include?(method_crc(::Game_Character, :update_stop))
      return false unless method_crc(::Game_Character, :update_pattern) == V21_CH_PAT_STD

      ::Game_Event.prepend(HardRPGModernEssentials::FastModernEventUpdateV21)
      @installed['Game_Event#update'] = 'v21 idle skip'
      true
    rescue StandardError
      false
    end

    # Essentials v21 C bulk loops for Game_Map#update (idle events + common events),
    # Game_Screen#update (idle pictures), and Spriteset_Global#update (idle picture sprites).
    V21_GAME_MAP_UPD = '2448335419:2262'.freeze
    V21_GAME_CE_UPD = '2457070545:119'.freeze
    V21_GAME_SCREEN_UPD = '1780216420:1452'.freeze
    V21_GAME_PIC_UPD = '1653282005:1365'.freeze
    V21_SS_GLOBAL_UPD = '59641448:757'.freeze

    def v21_idle_loops_fast
      return false if Array($hardrpg_off).include?('ess-idle-loops-fast')
      return false unless defined?(HardRPGEssentialsNative) &&
                          HardRPGEssentialsNative.respond_to?(:update_common_events)
      changed = false

      if defined?(::Game_Map) && ::Game_Map.method_defined?(:update)
        gm_loc = ::Game_Map.instance_method(:update).source_location
        if gm_loc && @v21_gm_seen != gm_loc && !@installed['Game_Map#update']
          @v21_gm_seen = gm_loc
          if method_crc(::Game_Map, :update) == V21_GAME_MAP_UPD
            use_ev = (@installed['Game_Event#update'] == 'v21 idle skip') &&
                     HardRPGEssentialsNative.respond_to?(:update_events_v21)
            use_ce = defined?(::Game_CommonEvent) &&
                     method_crc(::Game_CommonEvent, :update) == V21_GAME_CE_UPD
            if use_ev || use_ce
              if HardRPGEssentials.wrap(::Game_Map, :update, 'v21gmupd') do |_original|
                   proc do
                     uptime_now = System.uptime
                     play_now = $stats.play_time
                     if $map_factory
                       $map_factory.maps.each { |i| i.refresh if i.need_refresh }
                       $map_factory.setCurrentMap
                     end
                     if (@scroll_distance_x || 0) != 0
                       duration = @scroll_distance_x.abs * Game_Map::TILE_WIDTH.to_f / (10 * (2**@scroll_speed))
                       scroll_offset = lerp(0, @scroll_distance_x, duration, @scroll_timer_start, uptime_now)
                       self.display_x = @scroll_start_x + (scroll_offset * Game_Map::REAL_RES_X)
                       @scroll_distance_x = 0 if scroll_offset == @scroll_distance_x
                     end
                     if (@scroll_distance_y || 0) != 0
                       duration = @scroll_distance_y.abs * Game_Map::TILE_HEIGHT.to_f / (10 * (2**@scroll_speed))
                       scroll_offset = lerp(0, @scroll_distance_y, duration, @scroll_timer_start, uptime_now)
                       self.display_y = @scroll_start_y + (scroll_offset * Game_Map::REAL_RES_Y)
                       @scroll_distance_y = 0 if scroll_offset == @scroll_distance_y
                     end
                     if @tile_animations
                       @tile_animations.each { |anim| anim.update }
                       @tile_animations.delete_if { |anim| anim.disposed? }
                     end
                     if !$game_temp.in_menu
                       if use_ev
                         HardRPGEssentialsNative.update_events_v21(@events)
                       else
                         @events.each_value { |event| event.update }
                       end
                     end
                     if use_ce
                       HardRPGEssentialsNative.update_common_events(@common_events)
                     else
                       @common_events.each_value { |common_event| common_event.update }
                     end
                     @fog_scroll_last_update_timer = uptime_now if !@fog_scroll_last_update_timer
                     scroll_mult = (uptime_now - @fog_scroll_last_update_timer) * 5
                     @fog_ox -= @fog_sx * scroll_mult
                     @fog_oy -= @fog_sy * scroll_mult
                     @fog_scroll_last_update_timer = uptime_now
                     if @fog_tone_timer_start
                       @fog_tone.red = lerp(@fog_tone_initial.red, @fog_tone_target.red, @fog_tone_duration, @fog_tone_timer_start, play_now)
                       @fog_tone.green = lerp(@fog_tone_initial.green, @fog_tone_target.green, @fog_tone_duration, @fog_tone_timer_start, play_now)
                       @fog_tone.blue = lerp(@fog_tone_initial.blue, @fog_tone_target.blue, @fog_tone_duration, @fog_tone_timer_start, play_now)
                       @fog_tone.gray = lerp(@fog_tone_initial.gray, @fog_tone_target.gray, @fog_tone_duration, @fog_tone_timer_start, play_now)
                       if play_now - @fog_tone_timer_start >= @fog_tone_duration
                         @fog_tone_initial = nil
                         @fog_tone_timer_start = nil
                       end
                     end
                     if @fog_opacity_timer_start
                       @fog_opacity = lerp(@fog_opacity_initial, @fog_opacity_target, @fog_opacity_duration, @fog_opacity_timer_start, play_now)
                       if play_now - @fog_opacity_timer_start >= @fog_opacity_duration
                         @fog_opacity_initial = nil
                         @fog_opacity_timer_start = nil
                       end
                     end
                   end
                 end
                @installed['Game_Map#update'] = [use_ev ? 'events' : nil, use_ce ? 'common' : nil].compact.join('+')
                changed = true
              end
            end
          end
        end
      end

      if defined?(::Game_Screen) && defined?(::Game_Picture) &&
         ::Game_Screen.method_defined?(:update) &&
         HardRPGEssentialsNative.respond_to?(:update_pictures)
        gs_loc = ::Game_Screen.instance_method(:update).source_location
        if gs_loc && @v21_gs_seen != gs_loc && !@installed['Game_Screen#update']
          @v21_gs_seen = gs_loc
          if method_crc(::Game_Screen, :update) == V21_GAME_SCREEN_UPD &&
             method_crc(::Game_Picture, :update) == V21_GAME_PIC_UPD
            if HardRPGEssentials.wrap(::Game_Screen, :update, 'v21gsupd') do |_original|
                 proc do
                   now = $stats.play_time
                   if @tone_timer_start
                     @tone.red = lerp(@tone_initial.red, @tone_target.red, @tone_duration, @tone_timer_start, now)
                     @tone.green = lerp(@tone_initial.green, @tone_target.green, @tone_duration, @tone_timer_start, now)
                     @tone.blue = lerp(@tone_initial.blue, @tone_target.blue, @tone_duration, @tone_timer_start, now)
                     @tone.gray = lerp(@tone_initial.gray, @tone_target.gray, @tone_duration, @tone_timer_start, now)
                     if now - @tone_timer_start >= @tone_duration
                       @tone_initial = nil
                       @tone_timer_start = nil
                     end
                   end
                   if @flash_timer_start
                     @flash_color.alpha = lerp(@flash_initial_alpha, 0, @flash_duration, @flash_timer_start, now)
                     if now - @flash_timer_start >= @flash_duration
                       @flash_initial_alpha = nil
                       @flash_timer_start = nil
                     end
                   end
                   if @shake_timer_start
                     delta_t = now - @shake_timer_start
                     movement_per_second = @shake_power * @shake_speed * 4
                     limit = @shake_power * 2.5
                     phase = (delta_t * movement_per_second / limit).to_i % 4
                     case phase
                     when 0, 2
                       @shake = (movement_per_second * delta_t) % limit
                       @shake *= -1 if phase == 2
                     else
                       @shake = limit - ((movement_per_second * delta_t) % limit)
                       @shake *= -1 if phase == 3
                     end
                     if delta_t >= @shake_duration
                       @shake_phase = phase if !@shake_phase || phase == 1 || phase == 3
                       if phase != @shake_phase || @shake < 2
                         @shake_timer_start = nil
                         @shake = 0
                       end
                     end
                   end
                   if $game_temp.in_battle
                     HardRPGEssentialsNative.update_pictures(@pictures, 51, 100)
                   else
                     HardRPGEssentialsNative.update_pictures(@pictures, 1, 50)
                   end
                 end
               end
              @installed['Game_Screen#update'] = 'pictures'
              changed = true
            end
          end
        end
      end

      if defined?(::Spriteset_Global) && ::Spriteset_Global.method_defined?(:update) &&
         HardRPGEssentialsNative.respond_to?(:update_picture_sprites) &&
         @installed['Sprite_Picture#update'] == 'v21'
        sg_loc = ::Spriteset_Global.instance_method(:update).source_location
        if sg_loc && @v21_sg_seen != sg_loc && !@installed['Spriteset_Global#update']
          @v21_sg_seen = sg_loc
          if method_crc(::Spriteset_Global, :update) == V21_SS_GLOBAL_UPD
            if HardRPGEssentials.wrap(::Spriteset_Global, :update, 'v21sgupd') do |_original|
                 proc do
                   @follower_sprites.update
                   @playersprite.update
                   if @weather.type != $game_screen.weather_type
                     @weather.fade_in($game_screen.weather_type, $game_screen.weather_max, $game_screen.weather_duration)
                   end
                   if @map_id != $game_map.map_id
                     offsets = $map_factory.getRelativePos(@map_id, 0, 0, $game_map.map_id, 0, 0)
                     if offsets == [0, 0]
                       @weather.ox_offset = 0
                       @weather.oy_offset = 0
                     else
                       @weather.ox_offset += offsets[0] * Game_Map::TILE_WIDTH
                       @weather.oy_offset += offsets[1] * Game_Map::TILE_HEIGHT
                     end
                     @map_id = $game_map.map_id
                   end
                   @weather.ox = ($game_map.display_x / Game_Map::X_SUBPIXELS).round
                   @weather.oy = ($game_map.display_y / Game_Map::Y_SUBPIXELS).round
                   @weather.update
                   HardRPGEssentialsNative.update_picture_sprites(@picture_sprites)
                   @timer_sprite.update
                 end
               end
              @installed['Spriteset_Global#update'] = 'picture sprites'
              changed = true
            end
          end
        end
      end

      changed
    rescue StandardError
      false
    end

    # Essentials Controls-remapping fast paths (004_Input.rb):
    # - input_to_keys: avoid cloning DEFAULT_INPUT_MAPPINGS arrays and querying $PokemonSystem.controls
    #   3 times on every Input.press?/trigger?/repeat?/release? call.
    # - refresh_axis_array: sample Controller axes once per frame (not 10x) and short-circuit when
    #   all axes remain idle inside the deadzone.
    V21_INPUT_TO_KEYS = '3173018058:418'.freeze
    V21_REFRESH_AXIS = '3573698959:757'.freeze

    def v21_input_fast
      return false if Array($hardrpg_off).include?('ess-input-fast')
      return false unless defined?(::Input)
      changed = false
      sc = ::Input.singleton_class

      unless @v21_in2k_done
        %i[input_to_keys altaddon_input_to_keys].each do |meth|
          next unless sc.method_defined?(meth)
          loc = sc.instance_method(meth).source_location
          next unless loc && (@v21_in2k_seen ||= {})[meth] != loc
          @v21_in2k_seen[meth] = loc
          next unless method_crc(sc, meth) == V21_INPUT_TO_KEYS
          if HardRPGEssentials.wrap(sc, meth, "in2k#{meth}") do |_original|
               cache = {}
               proc do |input|
                 def_pair = ::Input::DEFAULT_INPUT_MAPPINGS[input]
                 c_entry = ($PokemonSystem && (ctrls = $PokemonSystem.controls)) ? ctrls[input] : nil
                 c0 = c_entry ? c_entry[0] : nil
                 c1 = c_entry ? c_entry[1] : nil
                 ent = cache[input]
                 if ent && ent[0].equal?(def_pair) && ent[1] == c0 && ent[2] == c1
                   next ent[3]
                 end
                 k0 = def_pair && def_pair[0] ? def_pair[0].dup : []
                 k1 = def_pair && def_pair[1] ? def_pair[1].dup : []
                 k0.push(c0) if c0
                 k1.push(c1) if c1
                 res = (k0.empty? && k1.empty?) ? nil : [k0, k1]
                 cache[input] = [def_pair, c0, c1, res]
                 res
               end
             end
            @v21_in2k_done = true
            @installed["Input.#{meth}"] = 'cached'
            changed = true
            break
          end
        end
      end

      if !@v21_axis_done && sc.method_defined?(:refresh_axis_array) &&
         ::Input.const_defined?(:Controller)
        loc = sc.instance_method(:refresh_axis_array).source_location
        if loc && @v21_axis_seen != loc
          @v21_axis_seen = loc
          if method_crc(sc, :refresh_axis_array) == V21_REFRESH_AXIS
            if HardRPGEssentials.wrap(sc, :refresh_axis_array, 'inaxis') do |original|
                 axes_idle = false
                 proc do
                   next unless ::Input::ENABLE_GAMEPAD_AXIS
                   al = ::Input::Controller.axes_left
                   ar = ::Input::Controller.axes_right
                   at = ::Input::Controller.axes_trigger
                   thr = ::Input::AXIS_THRESHOLD
                   if axes_idle &&
                      al[0] <= thr && -al[0] <= thr && al[1] <= thr && -al[1] <= thr &&
                      ar[0] <= thr && -ar[0] <= thr && ar[1] <= thr && -ar[1] <= thr &&
                      at[0] <= thr && at[1] <= thr
                     next
                   end
                   send(original)
                   axes_idle = al[0] <= thr && -al[0] <= thr && al[1] <= thr && -al[1] <= thr &&
                               ar[0] <= thr && -ar[0] <= thr && ar[1] <= thr && -ar[1] <= thr &&
                               at[0] <= thr && at[1] <= thr &&
                               !::Input.class_variable_get(:@@axis_states).any? { |_, v| v } &&
                               !::Input.class_variable_get(:@@axis_states_release).any? { |_, v| v }
                 end
               end
              @v21_axis_done = true
              @installed['Input.refresh_axis_array'] = 'idle skip'
              changed = true
            end
          end
        end
      end

      changed
    rescue StandardError
      false
    end

    # The interpreter natives read $game_temp, $game_map, character and event command attributes
    # as instance variables while the class's method is a plain reader: attr_reader/accessor, or
    # a def that only returns the variable. Told again after every section.
    def plain_reader?(klass, name)
      return false unless klass.is_a?(Class) && klass.method_defined?(name)
      um = klass.instance_method(name)
      return false unless um.original_name == name && um.arity == 0
      loc = um.source_location
      return false unless loc
      return true if RubyVM::InstructionSequence.of(um).nil? # attr_reader / attr_accessor
      ["def #{name}\nreturn @#{name}\nend", "def #{name}\n@#{name}\nend"].include?(def_text(loc))
    rescue StandardError
      false
    end

    def interp_readers
      return unless HardRPGEssentialsNative.respond_to?(:readers)
      @reader_specs ||= HardRPGEssentialsNative.readers.map do |key|
        cname, name = key.split('#', 2)
        [key, cname, name.to_sym].freeze
      end
      state = (@reader_state ||= {})
      plain_count = 0
      @reader_specs.each do |key, cname, sym|
        klass = (klass_of(cname) rescue nil)
        loc = (klass.is_a?(Class) && klass.method_defined?(sym)) ? klass.instance_method(sym).source_location : :missing
        prev = state[key]
        if prev && prev[0].equal?(klass) && prev[1] == loc
          plain_count += 1 if prev[2]
          next
        end
        ok = plain_reader?(klass, sym)
        HardRPGEssentialsNative.reader(key, ok ? klass : nil)
        state[key] = [klass, loc, ok]
        plain_count += 1 if ok
      end
      if HardRPGEssentialsNative.respond_to?(:hm7_off)
        hm7_off = defined?(HardRPGFlatMode7) && defined?(Game_System) &&
                  Game_System.method_defined?(:hm7) &&
                  Game_System.instance_method(:hm7).owner == HardRPGFlatMode7
        if @hm7_off_last != hm7_off
          @hm7_off_last = hm7_off
          HardRPGEssentialsNative.hm7_off(hm7_off)
        end
      end
      @installed['interpreter readers'] = "#{plain_count}/#{@reader_specs.size}" if @installed['Interpreter#update']
    rescue StandardError
      nil
    end

    # pbGetMapNameFromId runs gsub! on the name pbGetBasicMapNameFromId returns: with MapInfos
    # cached that would edit the cached map name, so hand out a copy.
    def map_name_copy
      return false unless @anim_cache_done && Object.private_method_defined?(:pbGetBasicMapNameFromId)
      return false unless HardRPGEssentials.game_defined?(Object.instance_method(:pbGetBasicMapNameFromId), nil)
      changed = HardRPGEssentials.wrap(Object, :pbGetBasicMapNameFromId, 'mapnamecopy') do |original|
        proc do |*args|
          name = send(original, *args)
          name.is_a?(String) ? name.dup : name
        end
      end
      @installed['pbGetBasicMapNameFromId'] = 'copy' if changed
      changed
    rescue StandardError
      false
    end

    def script_cache
      return false unless defined?(Interpreter) && Interpreter.is_a?(Class) &&
                          (Interpreter.method_defined?(:pbExecuteScript) || Interpreter.private_method_defined?(:pbExecuteScript))
      current = Interpreter.instance_method(:pbExecuteScript)
      wrapped = HardRPGEssentials.instance_variable_get(:@wrapped)
      ours = wrapped && wrapped[[Interpreter, :pbExecuteScript]] == current
      # A later section replaced the method: the command natives must call it again.
      HardRPGEssentialsNative.script_table(nil, nil) if !ours && HardRPGEssentialsNative.respond_to?(:script_table)
      return false if ours
      loc = current.source_location
      return false unless loc
      return false if @script_cache_seen == loc
      @script_cache_seen = loc
      text = def_text(loc)
      return false unless text && text =~ /result\s*=\s*eval\(script\)/
      changed = HardRPGEssentials.wrap(Interpreter, :pbExecuteScript, 'scriptcache') do |original|
        @scripts ||= {}
        HardRPGEssentialsNative.script_table(@scripts, original) if HardRPGEssentialsNative.respond_to?(:script_table)
        proc do |script|
          m = HardRPGEssentialsNatives.script_method(script)
          next send(original, script) unless m
          begin
            send(m)
          rescue Exception => e
            raise if e.is_a?(SystemExit) || (defined?(Hangup) && e.is_a?(Hangup)) || e.class.name == 'Reset'
            send(original, script)
          end
        end
      end
      @installed['pbExecuteScript'] = 'compiled once' if changed
      changed
    rescue StandardError
      false
    end

    def file_char_head
      return false unless HardRPGEssentialsNative.respond_to?(:file_head) &&
                          (Object.private_method_defined?(:pbGetFileChar) || Object.method_defined?(:pbGetFileChar)) &&
                          (Object.private_method_defined?(:canonicalize) || Object.method_defined?(:canonicalize))
      loc = Object.instance_method(:pbGetFileChar).source_location
      return false unless loc
      return false if @file_char_seen == loc
      @file_char_seen = loc
      text = def_text(loc)
      return false unless text && text.include?('load_data(') && text.include?('Marshal.neverload')
      changed = HardRPGEssentials.wrap(Object, :pbGetFileChar, 'filehead') do |_original|
        proc { |file| HardRPGEssentialsNative.file_head(canonicalize(file)) }
      end
      @installed['pbGetFileChar'] = 'first byte' if changed
      changed
    rescue StandardError
      false
    end

    # Battle start decodes ~80 pictures (UI, backdrop, the ball throw's full-screen frames): 2-3 s
    # on the Vita, every battle, since BitmapCache only holds them weakly. The pictures a battle
    # start decoded are written down (per game), and the next encounter asks the prefetch worker
    # for them as soon as its transition starts, so another core decodes them during the ~2 s
    # animation. Pokemon sprites (Graphics/Battlers) differ per battle and are left out.
    # The engine's own prefetch folder: a game started through LoadExec may not create folders.
    BATTLE_LIST_DIR = 'ux0:/data/hardrpg/cache/prefetch-v1'
    BATTLE_LIST_MAX = 64
    BATTLE_SLOW_MS = 12.0
    def battle_list_path
      @battle_list_path ||= begin
        key = Dir.pwd.to_s
        format('%s/essentials-battle-%08x.txt', BATTLE_LIST_DIR, (key.sum(32) ^ (key.bytesize << 16)) & 0xffffffff)
      end
    end

    def battle_list
      @battle_list ||= begin
        File.exist?(battle_list_path) ? File.read(battle_list_path).split("\n").map(&:strip).reject(&:empty?)[0, BATTLE_LIST_MAX] : []
      rescue StandardError
        []
      end
    end

    def battle_recording?
      @battle_recording
    end

    def battle_note(path, ms)
      return unless @battle_recording && ms >= BATTLE_SLOW_MS && path.is_a?(String)
      return if path =~ %r{(\A|/)Battlers/}i || @battle_seen.size >= BATTLE_LIST_MAX
      @battle_seen << path unless @battle_seen.include?(path)
    end

    def battle_begin
      @battle_recording = true
      @battle_seen = []
      cache = defined?(BitmapCache) && BitmapCache.respond_to?(:fromCache)
      battle_list.each do |path|
        next if cache && (BitmapCache.fromCache(path) rescue nil)
        System.prefetch_asset(:image, path)
      end
    rescue StandardError
      nil
    end

    # Stops at the first command menu; the list is written when the battle is over (a card write
    # can take seconds now and then: better in the transition back to the map).
    def battle_stop_recording
      @battle_recording = false
    end

    def battle_end_recording
      @battle_recording = false
      if System.respond_to?(:prefetch_asset) && defined?($game_map) && $game_map
        ts = ($game_map.tileset_name rescue nil)
        if ts.is_a?(String) && !ts.empty?
          System.prefetch_asset(:image, "Graphics/Tilesets/#{ts}", true) rescue nil
        end
      end
      seen = @battle_seen
      @battle_seen = nil
      return if seen.nil? || seen.empty?
      merged = (seen + battle_list).uniq[0, BATTLE_LIST_MAX]
      return if merged == battle_list
      @battle_list = merged
      File.open(battle_list_path, 'wb') { |f| f.write(merged.join("\n")) }
    rescue StandardError => e
      System.puts("Essentials battle prefetch: list not saved (#{e.class}: #{e.message})") if System.respond_to?(:puts)
      nil
    end

    def battle_prefetch
      return false if !System.respond_to?(:prefetch_asset)
      return false unless defined?(BitmapCache) && BitmapCache.respond_to?(:load_bitmap) &&
                          defined?(PokeBattle_Scene) && PokeBattle_Scene.method_defined?(:pbCommandMenu) &&
                          (Object.private_method_defined?(:pbBattleAnimation) || Object.method_defined?(:pbBattleAnimation)) &&
                          defined?(PokeBattle_Battle) && PokeBattle_Battle.method_defined?(:pbStartBattle)
      changed = false
      changed = true if HardRPGEssentials.wrap(BitmapCache.singleton_class, :load_bitmap, 'bprefetch') do |original|
        proc do |path, *rest, &block|
          next send(original, path, *rest, &block) unless HardRPGEssentialsNatives.battle_recording?
          t = Process.clock_gettime(Process::CLOCK_MONOTONIC)
          r = send(original, path, *rest, &block)
          HardRPGEssentialsNatives.battle_note(path, (Process.clock_gettime(Process::CLOCK_MONOTONIC) - t) * 1000.0)
          r
        end
      end
      changed = true if HardRPGEssentials.wrap(Object, :pbBattleAnimation, 'bprefetch') do |original|
        proc do |*args, &block|
          HardRPGEssentialsNatives.battle_begin
          send(original, *args, &block)
        end
      end
      changed = true if HardRPGEssentials.wrap(PokeBattle_Scene, :pbCommandMenu, 'bprefetch') do |original|
        proc do |*args, &block|
          HardRPGEssentialsNatives.battle_stop_recording
          send(original, *args, &block)
        end
      end
      if PokeBattle_Scene.method_defined?(:pbEndBattle)
        changed = true if HardRPGEssentials.wrap(PokeBattle_Scene, :pbEndBattle, 'bprefetch') do |original|
          proc do |*args, &block|
            if System.respond_to?(:prefetch_asset) && defined?($game_map) && $game_map
              ts = ($game_map.tileset_name rescue nil)
              if ts.is_a?(String) && !ts.empty?
                System.prefetch_asset(:image, "Graphics/Tilesets/#{ts}", true) rescue nil
              end
            end
            send(original, *args, &block)
          end
        end
      end
      changed = true if HardRPGEssentials.wrap(PokeBattle_Battle, :pbStartBattle, 'bprefetch') do |original|
        proc do |*args, &block|
          begin
            send(original, *args, &block)
          ensure
            HardRPGEssentialsNatives.battle_end_recording
          end
        end
      end
      @installed['battle picture prefetch'] = battle_list.size.to_s if changed
      changed
    rescue StandardError
      false
    end

    # Scene_Map#autofade loads the destination map only to read its music, then Game_Map#setup
    # loads the same file again (100-280 ms each on the Vita). The copy autofade read, which it
    # leaves untouched, is handed to that next load of the same map, once.
    MAP_FILE = %r{\AData/Map\d+\.rxdata\z}
    def map_load(path)
      return yield unless path.is_a?(String) && path.match?(MAP_FILE)
      hit = @map_handoff
      @map_handoff = nil
      return hit[1] if hit && hit[0] == path && !@in_autofade
      data = yield
      @map_handoff = [path.dup.freeze, data] if @in_autofade
      data
    end

    def autofading
      was = @in_autofade
      @in_autofade = true
      yield
    ensure
      @in_autofade = was
    end

    def map_handoff
      return false if !@anim_cache_done || !defined?(Scene_Map) || !defined?(HardRPGEssentials)
      return false unless Scene_Map.private_method_defined?(:autofade) || Scene_Map.method_defined?(:autofade)
      return false unless Scene_Map.instance_method(:autofade).source_location
      return false unless HardRPGEssentials.wrap(Scene_Map, :autofade, 'autofade') do |original|
        proc { |*args, &block| HardRPGEssentialsNatives.autofading { send(original, *args, &block) } }
      end
      @installed['Scene_Map#autofade'] = 'map handoff'
      true
    end

    # Scene_Map#transfer_player and pbSceneStandby (battles) dispose the map sprites, then call
    # GC.start: a full collection of a ~300k object heap, 0.7-0.8 s on the Vita per map change or
    # battle. Disposing already gave back the textures. Inside those two methods a plain GC.start is a
    # minor collection (~50 ms), and a full one only when images still hold 40 MB of the 56 MB pixel
    # budget or the last full one from here was over a minute ago. Ruby still makes its own full
    # collections when its heap grows.
    FULL_GC_PIXELS = 40 << 20
    FULL_GC_EVERY = 60.0
    def transfer_gc_depth
      @transfer_gc_depth || 0
    end

    def in_transfer_gc(map = false)
      HardRPGModernEssentials::FastAnimBitmapKeep.clear if defined?(HardRPGModernEssentials::FastAnimBitmapKeep)
      @transfer_gc_depth = transfer_gc_depth + 1
      if map
        HardRPGModernEssentials::FastBushBitmap.clear if defined?(HardRPGModernEssentials::FastBushBitmap)
        @map_transfer_depth = (@map_transfer_depth || 0) + 1
        @revealed = false
      end
      yield
    ensure
      @transfer_gc_depth -= 1
      @map_transfer_depth -= 1 if map
    end

    # The GC.start above runs before the new map's sprites exist; making them can push Ruby past a
    # limit, and the full collection then starts on the first frames of the new map (Ruby marks it a
    # step at a time: 40-380 ms of extra script time a frame for ~15 frames, measured at Telnor Town).
    # Graphics.transition still shows the frozen old screen, so a full collection that is due by then
    # is done just before it, unseen.
    def before_reveal
      return if (@map_transfer_depth || 0) == 0 || @revealed
      @revealed = true # once per transfer, however often transition is wrapped
      return unless full_gc_due?
      @last_full_gc = Process.clock_gettime(Process::CLOCK_MONOTONIC)
      GC.start(full_mark: true, immediate_sweep: true)
    end

    # Ruby turns its next collection into a full one once old objects (or old malloc'd memory) near
    # their limits. Left alone that lands a few seconds later, in the middle of a battle's send-out
    # animation (0.7 s). While the screen is between the map and the battle it is not seen.
    FULL_GC_DUE = 0.8
    def full_gc_due?
      st = GC.stat
      old, lim = st[:old_objects], st[:old_objects_limit]
      return true if old && lim && lim > 0 && old >= lim * FULL_GC_DUE
      wb, wbl = st[:remembered_wb_unprotected_objects], st[:remembered_wb_unprotected_objects_limit]
      return true if wb && wbl && wbl > 0 && wb >= wbl * FULL_GC_DUE
      om, oml = st[:oldmalloc_increase_bytes], st[:oldmalloc_increase_bytes_limit]
      !!(om && oml && oml > 0 && om >= oml * FULL_GC_DUE)
    rescue StandardError
      false
    end

    def light_gc(original)
      now = Process.clock_gettime(Process::CLOCK_MONOTONIC)
      @last_full_gc ||= now
      GC.send(original, full_mark: false, immediate_sweep: true)
      if HardRPGEssentialsNative.pixel_block_bytes >= FULL_GC_PIXELS || now - @last_full_gc >= FULL_GC_EVERY ||
         full_gc_due?
        @last_full_gc = now
        GC.send(original)
      end
      nil
    end

    def transfer_gc
      return false if !@anim_cache_done || !defined?(HardRPGEssentials) ||
                      !HardRPGEssentialsNative.respond_to?(:pixel_block_bytes)
      changed = false
      if defined?(Scene_Map) && (Scene_Map.private_method_defined?(:transfer_player) ||
                                 Scene_Map.method_defined?(:transfer_player)) &&
         Scene_Map.instance_method(:transfer_player).source_location
        changed = true if HardRPGEssentials.wrap(Scene_Map, :transfer_player, 'xfergc') do |original|
          proc { |*args, &block| HardRPGEssentialsNatives.in_transfer_gc(true) { send(original, *args, &block) } }
        end
        HardRPGEssentials.wrap(Graphics.singleton_class, :transition, 'revealgc') do |original|
          proc { |*args, &block| HardRPGEssentialsNatives.before_reveal; send(original, *args, &block) }
        end
      end
      if (Object.private_method_defined?(:pbSceneStandby) || Object.method_defined?(:pbSceneStandby)) &&
         Object.instance_method(:pbSceneStandby).source_location
        changed = true if HardRPGEssentials.wrap(Object, :pbSceneStandby, 'standbygc') do |original|
          proc { |*args, &block| HardRPGEssentialsNatives.in_transfer_gc { send(original, *args, &block) } }
        end
      end
      return false unless changed
      unless @gc_wrapped
        @gc_wrapped = true
        HardRPGEssentials.wrap(GC.singleton_class, :start, 'gcstart') do |original|
          proc do |*args, **kw|
            if args.empty? && kw.empty? && HardRPGEssentialsNatives.transfer_gc_depth > 0
              HardRPGEssentialsNatives.light_gc(original)
            else
              send(original, *args, **kw)
            end
          end
        end
      end
      @installed['GC.start in transfers'] = 'minor'
      true
    end

    # Methods matched by their own lines (def to the `end` at the same indent), for what Norm cannot
    # name: top-level defs, and Uranium's weather section (a one-line def there confuses it).
    # key => [owner, method name, {"crc:bytes" => variant}]
    BY_LINES = {
      'Object#pbLoadMetadata' => [-> { Object }, :pbLoadMetadata, { '1770719137:281' => 'default' }],
      'Object#pbGetMetadata' => [-> { Object }, :pbGetMetadata,
                                 { '3825333602:120' => 'default', '1089455556:135' => 'default' }],
      'PBDayNight.self#getTone' => [-> { defined?(PBDayNight) && PBDayNight.singleton_class }, :getTone,
                                    { '3039246813:289' => 'uranium', '2258416158:300' => 'ins16' }],
      'Object#pbDayNightTint' => [-> { Object }, :pbDayNightTint,
                                  { '1490338471:389' => 'uranium', '2247834287:287' => 'ins16' }],
      'RPG::Weather#update' => [-> { defined?(RPG::Weather) && RPG::Weather }, :update,
                                { '1203654943:1403' => 'uranium' }],
      # Uranium 1.3, Insurgence 1.2.7 (differ only in the first-call branch, which stays Ruby)
      'Input.self#update' => [-> { defined?(Input) && Input.singleton_class }, :update,
                              { '285511453:322' => 'default', '3543022316:400' => 'default' }],
      # The event interpreter: Insurgence 1.2.7 and Uranium 1.3 share every text but update
      # (Insurgence also waits for the DexNav).
      'Interpreter#update' => [-> { defined?(Interpreter) && Interpreter }, :update,
                               { '660695072:1128' => 'ins16', '780253143:1099' => 'v16' }],
      'Interpreter#execute_command' => [-> { defined?(Interpreter) && Interpreter }, :execute_command,
                                        { '12691950:2856' => 'v16' }],
      'Interpreter#command_skip' => [-> { defined?(Interpreter) && Interpreter }, :command_skip,
                                     { '3195243300:131' => 'v16' }],
      'Interpreter#command_111' => [-> { defined?(Interpreter) && Interpreter }, :command_111,
                                    { '3590142358:1448' => 'v16' }],
      'Interpreter#command_411' => [-> { defined?(Interpreter) && Interpreter }, :command_411,
                                    { '617477679:138' => 'v16' }],
      'Interpreter#command_117' => [-> { defined?(Interpreter) && Interpreter }, :command_117,
                                    { '1065373745:217' => 'v16' }],
      'Interpreter#command_123' => [-> { defined?(Interpreter) && Interpreter }, :command_123,
                                    { '1838576139:188' => 'v16' }],
      # Insurgence's keyboard module: its 256-key loop every frame.
      'Keys.self#update' => [-> { defined?(Keys) && Keys.is_a?(Module) && Keys.singleton_class }, :update,
                             { '3054444874:854' => 'ins16' }],
      # Insurgence's event page choice (a self switch refreshes every event on the map).
      'Game_Event#refresh' => [-> { defined?(Game_Event) && Game_Event }, :refresh,
                               { '3541910772:1734' => 'ins16', '3814197198:62' => 'particle16',
                                 '1896424958:87' => 'hm7' }],
      # Insurgence's Particle Engine renames that method and calls it from its own refresh.
      'Game_Event#nf_particles_game_map_refresh' => [-> { defined?(Game_Event) && Game_Event },
                                                     :nf_particles_game_map_refresh, { '3541910772:1734' => 'ins16' }],
      # HM7's page scan on every event refresh.
      'Game_Event#check_commands' => [-> { defined?(Game_Event) && Game_Event }, :check_commands,
                                      { '317455500:522' => 'ins16' }],
      # A child interpreter per Call Common Event: set-up and tear-down.
      'Interpreter#initialize' => [-> { defined?(Interpreter) && Interpreter }, :initialize, { '3200265401:158' => 'ins16' }],
      'Interpreter#clear' => [-> { defined?(Interpreter) && Interpreter }, :clear, { '361716717:176' => 'ins16' }],
      'Interpreter#setup' => [-> { defined?(Interpreter) && Interpreter }, :setup, { '1427354097:157' => 'ins16' }],
      'Interpreter#command_end' => [-> { defined?(Interpreter) && Interpreter }, :command_end, { '3192402063:387' => 'ins16' }],
      'Interpreter#get_character' => [-> { defined?(Interpreter) && Interpreter }, :get_character,
                                      { '1860443043:238' => 'ins16' }],
      'Game_SelfSwitches#[]' => [-> { defined?(Game_SelfSwitches) && Game_SelfSwitches }, :[], { '3147546970:56' => 'v16' }],
      'Game_SelfSwitches#[]=' => [-> { defined?(Game_SelfSwitches) && Game_SelfSwitches }, :[]=, { '2495421013:42' => 'v16' }],
      # Small methods every event calls several times a frame (Essentials v16: Uranium 1.3 and
      # Insurgence 1.2.7 share these texts).
      'Game_Character#moving?' => [-> { defined?(Game_Character) && Game_Character }, :moving?,
                                   { '2978101915:100' => 'v16' }],
      'Game_Character#jumping?' => [-> { defined?(Game_Character) && Game_Character }, :jumping?,
                                    { '1865662889:39' => 'v16' }],
      'Game_Character#lock?' => [-> { defined?(Game_Character) && Game_Character }, :lock?, { '3634644282:28' => 'v16' }],
      'Interpreter#running?' => [-> { defined?(Interpreter) && Interpreter }, :running?, { '304624849:36' => 'v16' }],
      'Game_Event#check_event_trigger_auto' => [-> { defined?(Game_Event) && Game_Event }, :check_event_trigger_auto,
                                                { '3864463945:174' => 'v16' }],
      'Game_Event#update' => [-> { defined?(Game_Event) && Game_Event }, :update, { '415506659:321' => 'v16' }],
      'Interpreter#command_209' => [-> { defined?(Interpreter) && Interpreter }, :command_209,
                                    { '498257384:157' => 'v16' }],
      'Object#pbGet' => [-> { Object }, :pbGet, { '3166565081:80' => 'v16' }],
      'Game_Variables#[]' => [-> { defined?(Game_Variables) && Game_Variables }, :[], { '4177660106:120' => 'ins16' }],
      'Game_Switches#[]' => [-> { defined?(Game_Switches) && Game_Switches }, :[],
                             { '4115528993:116' => 'v16', '3913337302:112' => 'v16' }],
      'Game_Switches#[]=' => [-> { defined?(Game_Switches) && Game_Switches }, :[]=,
                              { '2821950988:79' => 'v16', '249725037:77' => 'v16' }],
      'Game_Character#screen_x' => [-> { defined?(Game_Character) && Game_Character }, :screen_x,
                                    { '3699483921:88' => 'v16', '1624874476:163' => 'v21' }],
      'Game_Character#screen_y_ground' => [-> { defined?(Game_Character) && Game_Character }, :screen_y_ground,
                                           { '31624627:137' => 'v21' }],
      'Game_Character#screen_y' => [-> { defined?(Game_Character) && Game_Character }, :screen_y,
                                    { '2070091972:259' => 'v16', '2340028731:193' => 'v16',
                                      '1352962553:131' => 'hm7' }],
      'Game_Character#screen_z' => [-> { defined?(Game_Character) && Game_Character }, :screen_z,
                                    { '1515812087:217' => 'v16', '1478487396:204' => 'v16' }],
      'Game_Character#force_move_route' => [-> { defined?(Game_Character) && Game_Character }, :force_move_route,
                                            { '424814384:283' => 'v16' }],
      'Game_Character#turnGeneric' => [-> { defined?(Game_Character) && Game_Character }, :turnGeneric,
                                       { '3046314133:160' => 'v16' }],
      'Game_Character#update_stop' => [-> { defined?(Game_Character) && Game_Character }, :update_stop,
                                       { '4248303610:159' => 'v16', '260739197:164' => 'v16' }],
      'Game_Character#move_type_custom' => [-> { defined?(Game_Character) && Game_Character }, :move_type_custom,
                                            { '3084087427:2539' => 'v16', '3929471042:2557' => 'v16' }],
      'Game_Character#update' => [-> { defined?(Game_Character) && Game_Character }, :update,
                                  { '1035073738:554' => 'ins16', '24586774:249' => 'walk16',
                                    '1228059995:647' => 'hm7', '385402291:402' => 'uranium' }],
      'Game_CommonEvent#update' => [-> { defined?(Game_CommonEvent) && Game_CommonEvent }, :update,
                                    { '905440672:131' => 'v16' }],
      'Game_Map#refresh' => [-> { defined?(Game_Map) && Game_Map }, :refresh,
                             { '2223721586:169' => 'v16', '1962570219:167' => 'v16' }],
      'Game_Map#update' => [-> { defined?(Game_Map) && Game_Map }, :update,
                            { '3380064566:1072' => 'ins16', '3054948748:1095' => 'uranium' }],
      'SpriteAnimation.self#clear' => [-> { defined?(SpriteAnimation) && SpriteAnimation.singleton_class }, :clear,
                                       { '1955013148:38' => 'v16' }],
      'RPG::Sprite#update' => [-> { defined?(RPG::Sprite) && RPG::Sprite }, :update,
                               { '2750655787:1045' => 'v16' }],
      'Sprite_Character#update' => [-> { defined?(Sprite_Character) && Sprite_Character }, :update,
                                    { '2590189127:2138' => 'uranium', '1991187898:4728' => 'ins16',
                                      '1582101528:304' => 'persp16', '2990499351:109' => 'shadow16',
                                      '2283291632:50' => 'foot16' }],
      'Spriteset_Map#update' => [-> { defined?(Spriteset_Map) && Spriteset_Map }, :update,
                                 { '1662200295:2653' => 'ins16', '4253633624:347' => 'anim16',
                                   '1268125401:95' => 'foot16', '1416960933:1646' => 'hm7' }],
      # Shared Essentials v19-v21: Kernel#validate, GameData lookups, and Game_Map#valid?/terrain_tag/bush?
      'Kernel#validate' => [-> { Kernel }, :validate, { '3703395144:755' => 'v21' }],
      'GameData::ClassMethods#exists?' => [-> { defined?(GameData::ClassMethods) && GameData::ClassMethods }, :exists?,
                                           { '2339774414:212' => 'v21' }],
      'GameData::ClassMethods#get' => [-> { defined?(GameData::ClassMethods) && GameData::ClassMethods }, :get,
                                       { '2923811951:234' => 'v21' }],
      'GameData::ClassMethods#try_get' => [-> { defined?(GameData::ClassMethods) && GameData::ClassMethods }, :try_get,
                                           { '2570378321:237' => 'v21' }],
      'GameData::ClassMethodsSymbols#exists?' => [-> { defined?(GameData::ClassMethodsSymbols) && GameData::ClassMethodsSymbols }, :exists?,
                                                  { '3006382057:203' => 'v21' }],
      'GameData::ClassMethodsSymbols#get' => [-> { defined?(GameData::ClassMethodsSymbols) && GameData::ClassMethodsSymbols }, :get,
                                              { '2392126662:225' => 'v21' }],
      'GameData::ClassMethodsSymbols#try_get' => [-> { defined?(GameData::ClassMethodsSymbols) && GameData::ClassMethodsSymbols }, :try_get,
                                                  { '1330982034:228' => 'v21' }],
      'GameData::ClassMethodsIDNumbers#exists?' => [-> { defined?(GameData::ClassMethodsIDNumbers) && GameData::ClassMethodsIDNumbers }, :exists?,
                                                    { '416117571:152' => 'v21' }],
      'GameData::ClassMethodsIDNumbers#get' => [-> { defined?(GameData::ClassMethodsIDNumbers) && GameData::ClassMethodsIDNumbers }, :get,
                                                { '457812415:174' => 'v21' }],
      'GameData::ClassMethodsIDNumbers#try_get' => [-> { defined?(GameData::ClassMethodsIDNumbers) && GameData::ClassMethodsIDNumbers }, :try_get,
                                                    { '1803175494:177' => 'v21' }],
      'GameData::TerrainTag.self#try_get' => [-> { defined?(GameData::TerrainTag) && GameData::TerrainTag.singleton_class }, :try_get,
                                              { '3967101882:266' => 'v21' }],
      'GameData::PlayerMetadata.self#get' => [-> { defined?(GameData::PlayerMetadata) && GameData::PlayerMetadata.singleton_class }, :get,
                                              { '3927425521:145' => 'v21' }],
      'Game_Map#valid?' => [-> { defined?(Game_Map) && Game_Map }, :valid?, { '2226735491:71' => 'v21' }],
      'Game_Map#terrain_tag' => [-> { defined?(Game_Map) && Game_Map }, :terrain_tag, { '1980176991:401' => 'v21' }],
      'Game_Map#bush?' => [-> { defined?(Game_Map) && Game_Map }, :bush?, { '1935356622:277' => 'v21' }],
      'Sprite_Picture#update' => [-> { defined?(Sprite_Picture) && Sprite_Picture }, :update,
                                  { '1376059403:781' => 'v21' }],
      'Sprite_Reflection#update' => [-> { defined?(Sprite_Reflection) && Sprite_Reflection }, :update,
                                     { '2993013068:1775' => 'v21' }],
      'Sprite_Reflection#__reflection_force_opacity' => [-> { defined?(Sprite_Reflection) && Sprite_Reflection },
                                                         :__reflection_force_opacity,
                                                         { '2993013068:1775' => 'v21' }]
    }.freeze

    # rgss-off.txt switch names for BY_LINES entries that can be disabled independently.
    BY_LINES_SWITCH = {
      'Kernel#validate' => 'ess-gamedata-fast',
      'GameData::ClassMethods#exists?' => 'ess-gamedata-fast',
      'GameData::ClassMethods#get' => 'ess-gamedata-fast',
      'GameData::ClassMethods#try_get' => 'ess-gamedata-fast',
      'GameData::ClassMethodsSymbols#exists?' => 'ess-gamedata-fast',
      'GameData::ClassMethodsSymbols#get' => 'ess-gamedata-fast',
      'GameData::ClassMethodsSymbols#try_get' => 'ess-gamedata-fast',
      'GameData::ClassMethodsIDNumbers#exists?' => 'ess-gamedata-fast',
      'GameData::ClassMethodsIDNumbers#get' => 'ess-gamedata-fast',
      'GameData::ClassMethodsIDNumbers#try_get' => 'ess-gamedata-fast',
      'GameData::TerrainTag.self#try_get' => 'ess-gamedata-fast',
      'GameData::PlayerMetadata.self#get' => 'ess-gamedata-fast',
      'Game_Map#valid?' => 'ess-gamedata-fast',
      'Game_Map#terrain_tag' => 'ess-gamedata-fast',
      'Game_Map#bush?' => 'ess-gamedata-fast',
      ['Game_Character#screen_x', 'v21'] => 'ess-sprites-fast',
      'Game_Character#screen_y_ground' => 'ess-sprites-fast',
      'Sprite_Picture#update' => 'ess-sprites-fast',
      'Sprite_Reflection#update' => 'ess-sprites-fast',
      'Sprite_Reflection#__reflection_force_opacity' => 'ess-sprites-fast'
    }.freeze

    # Wrapper variants only install when the previous layer on that method was our matching native.
    WRAPPER_REQUIRES = {
      ['Game_Character#update', 'walk16'] => 'ins16',
      ['Game_Character#update', 'hm7'] => 'walk16',
      ['Game_Character#screen_y', 'hm7'] => 'v16',
      ['Game_Event#refresh', 'particle16'] => 'ins16',
      ['Game_Event#refresh', 'hm7'] => 'particle16',
      ['Sprite_Character#update', 'persp16'] => 'ins16',
      ['Sprite_Character#update', 'shadow16'] => 'persp16',
      ['Sprite_Character#update', 'foot16'] => 'shadow16',
      ['Sprite_Character#update', 'perspU'] => 'uranium',
      ['Sprite_Character#update', 'footU'] => 'perspU',
      ['Spriteset_Map#update', 'anim16'] => 'ins16',
      ['Spriteset_Map#update', 'foot16'] => 'anim16',
      ['Spriteset_Map#update', 'hm7'] => 'foot16'
    }.freeze

    def def_text(loc)
      cache = (@def_texts ||= {})
      return cache[loc] if cache.key?(loc)
      src = section_text(loc[0])
      lines = src && section_lines(loc[0], src)
      return (cache[loc] = nil) unless lines && lines[loc[1] - 1]
      i = loc[1] - 1
      ind = lines[i][/\A\s*/]
      j = (i + 1...lines.size).find { |k| lines[k] =~ /\A#{ind}end\b/ }
      cache[loc] = j ? lines[i..j].map { |l| norm(l.chomp) }.join("\n") : nil
    end

    def by_lines_grouped
      @by_lines_grouped ||= begin
        groups = {}
        BY_LINES.each do |key, (owner, name, crcs)|
          cname = key.split('#', 2)[0]
          (groups[cname] ||= [owner, []])[1] << [key, name, crcs].freeze
        end
        groups.values
      end
    end

    def by_lines
      changed = false
      @seen_lines ||= {}
      by_lines_grouped.each do |owner, entries|
        klass = owner.call
        next unless klass.is_a?(Module)
        entries.each do |key, name, crcs|
          next unless klass.method_defined?(name) || klass.private_method_defined?(name)
          um = klass.instance_method(name)
          loc = um.source_location
          if loc.nil? # ours, or the engine's
            next
          end
          prev_variant = @installed.delete(key)
          if prev_variant && HardRPGEssentialsNative.respond_to?(:deactivate)
            HardRPGEssentialsNative.deactivate(key)
          end
          next if @seen_lines[key] == loc
          @seen_lines[key] = loc
          next unless um.owner.equal?(klass)
          text = def_text(loc)
          variant = text && crcs[crc_key(text)]
          next unless variant
          sw = BY_LINES_SWITCH[[key, variant]] || BY_LINES_SWITCH[key]
          next if sw && Array($hardrpg_off).include?(sw)
          if key == 'Sprite_Character#update'
            variant = 'perspU' if variant == 'persp16' && prev_variant == 'uranium'
            variant = 'footU'  if variant == 'foot16'  && prev_variant == 'perspU'
          end
          req = WRAPPER_REQUIRES[[key, variant]]
          next if req && prev_variant != req
          next unless helpers(klass, key, variant, loc)
          next unless HardRPGEssentialsNative.replace(klass, key, variant)
          @installed[key] = variant
          changed = true
        end
      end
      changed
    rescue StandardError
      changed
    end

    # pbResolveBitmap (Uranium 051, Insurgence 059: the same text) opens up to 9 files to find one
    # graphic, and Game_Player#character_name calls it every frame the player stands still. Graphics
    # do not change while a game runs, so its answer for a "Graphics/" path is kept.
    RESOLVE_BITMAP = '312823582:502'.freeze
    def resolve_cache
      return false unless Object.private_method_defined?(:pbResolveBitmap)
      loc = Object.instance_method(:pbResolveBitmap).source_location
      return false if loc.nil? || @resolve_seen == loc
      @resolve_seen = loc
      src = section_text(loc[0])
      lines = src && section_lines(loc[0], src)
      return false unless lines
      i = loc[1] - 1
      j = (i...lines.size).find { |k| lines[k] =~ /\Aend\b/ }
      return false unless j && crc_key(lines[i..j].map { |l| norm(l.chomp) }.join("\n")) == RESOLVE_BITMAP
      Object.class_eval do
        alias_method :__hardrpg_pbResolveBitmap, :pbResolveBitmap
        def pbResolveBitmap(x)
          return __hardrpg_pbResolveBitmap(x) unless x.is_a?(String) && x.start_with?('Graphics/', 'Graphics\\')
          c = HardRPGEssentialsNatives::BITMAP_PATHS
          return (r = c[x]) ? r.dup : nil if c.key?(x)
          r = __hardrpg_pbResolveBitmap(x)
          c.clear if c.size >= 4096
          c[x.dup.freeze] = r.is_a?(String) ? r.dup.freeze : r
          r
        end
        private :pbResolveBitmap, :__hardrpg_pbResolveBitmap
      end
      true
    rescue StandardError
      false
    end

    # RTP.exists? (Uranium 051, Insurgence 059) probes up to 7 file names on the card; every sound
    # effect (FileTest.audio_exist? in se_play, e.g. bumping into a wall) goes through it. Kept the
    # same way for "Audio/" and "Graphics/" paths.
    RTP_EXISTS = '521028762:223'.freeze
    def rtp_exists_cache
      return false unless defined?(RTP) && RTP.is_a?(Module) && RTP.respond_to?(:exists?)
      loc = RTP.method(:exists?).source_location
      return false if loc.nil? || @rtp_seen == loc
      @rtp_seen = loc
      src = section_text(loc[0])
      text = src && method_body_at(loc[0], loc[1], src)
      return false unless text && crc_key(text) == RTP_EXISTS
      class << RTP
        alias_method :__hardrpg_exists?, :exists?
        def exists?(filename, extensions = [])
          unless filename.is_a?(String) && filename.start_with?('Audio/', 'Graphics/', 'Audio\\', 'Graphics\\') &&
                 extensions.is_a?(Array)
            return __hardrpg_exists?(filename, extensions)
          end
          c = HardRPGEssentialsNatives::EXISTS_PATHS
          key = extensions.empty? ? filename : "#{filename}\0#{extensions.join("\0")}"
          r = c[key]
          return r unless r.nil?
          r = __hardrpg_exists?(filename, extensions)
          c.clear if c.size >= 4096
          c[key.frozen? ? key : key.dup.freeze] = r
          r
        end
      end
      true
    rescue StandardError
      false
    end

    # Stock Essentials battle code (pbCommonAnimation, pbAnimation, pbThrow) reads the whole
    # Data/PkmnAnimations file with load_data for every animation it plays: 2 MB of Marshal data,
    # tens of thousands of Ruby objects each time. On the Vita that churn fragments the heap until
    # Ruby cannot get a page (Uranium: out-of-memory on the first attack). The battle only reads
    # it, so one loaded copy is kept and handed out again while the file is unchanged.
    def animations_cache
      return false if @anim_cache_done
      return false unless Kernel.private_method_defined?(:load_data) && !Kernel.private_method_defined?(:__hardrpg_load_data)
      @anim_cache_done = true
      Kernel.module_eval do
        alias_method :__hardrpg_load_data, :load_data
        def load_data(path, *rest, &block)
          unless rest.empty? && !block && HardRPGEssentialsNatives::ANIM_FILES.include?(path)
            if rest.empty? && !block && HardRPGEssentialsNatives::MAPINFO_FILES.include?(path)
              stamp = (File.mtime(path).to_f rescue nil)
              hit = HardRPGEssentialsNatives::ANIM_CACHE[path]
              return hit[1] if hit && hit[0] == stamp
              data = __hardrpg_load_data(path)
              HardRPGEssentialsNatives::ANIM_CACHE[path] = [stamp, data] if data.is_a?(Hash)
              return data
            end
            if rest.empty? && !block && HardRPGEssentialsNatives::MESSAGE_FILES.include?(path) &&
               !(defined?(HardRPGInfiniteFusion) && HardRPGInfiniteFusion.on?)
              stamp = (File.mtime(path).to_f rescue nil)
              hit = HardRPGEssentialsNatives::ANIM_CACHE[path]
              return hit[1] if hit && hit[0] == stamp
              data = __hardrpg_load_data(path)
              HardRPGEssentialsNatives::ANIM_CACHE[path] = [stamp, data] if data.is_a?(Array) || data.is_a?(String)
              return data
            end
            return HardRPGEssentialsNatives.map_load(path) { __hardrpg_load_data(path, *rest, &block) }
          end
          stamp = (File.mtime(path).to_f rescue nil)
          hit = HardRPGEssentialsNatives::ANIM_CACHE[path]
          return hit[1] if hit && hit[0] == stamp
          HardRPGEssentialsNatives::ANIM_CACHE.delete(path)
          # ~50k objects in one go: collecting while they arrive only walks a growing heap
          gc_was_off = GC.disable
          begin
            data = __hardrpg_load_data(path)
          ensure
            GC.enable unless gc_was_off
          end
          HardRPGEssentialsNatives::ANIM_CACHE[path] = [stamp, data]
          data
        end
        private :load_data, :__hardrpg_load_data
      end
      @installed['load_data PkmnAnimations'] = 'cache'
      true
    rescue StandardError
      false
    end

    # Loads the animations once, as soon as their classes exist (script load, heap still in one
    # piece), so the first attack does not need ~50k new objects from a fragmented heap.
    def animations_preload
      return false if @anim_preloaded || !@anim_cache_done
      return false unless defined?(PBAnimations) && defined?(PBAnimation) && defined?(PBAnimTiming)
      @anim_preloaded = true
      # Reborn-engine games (Reborn, Desolation, Rejuvenation) already load and cache
      # their battle animations in $cache.animations during script boot.
      if defined?($cache) && $cache && $cache.respond_to?(:animations)
        @installed['PkmnAnimations preload'] = 'game $cache'
        return false
      end
      # FileTest does not see files inside a game archive: just try each name.
      t = Process.clock_gettime(Process::CLOCK_MONOTONIC)
      path = ANIM_FILES.find do |f|
        load_data(f)
        true
      rescue Errno::ENOENT, IOError, RuntimeError
        false
      end
      unless path
        @installed['PkmnAnimations preload'] = 'no file'
        return false
      end
      @installed['PkmnAnimations preload'] = format('%s %.0f ms', path, (Process.clock_gettime(Process::CLOCK_MONOTONIC) - t) * 1000)
      true
    rescue StandardError, NoMemoryError => e
      ANIM_CACHE.clear
      @installed['PkmnAnimations preload'] = "failed: #{e.class}: #{e.message[0, 120]}"
      false
    end

    # Battlers using Elite Battle System / AnimatedBitmapWrapper & DynamicPokemonSprite redraw
    # the animation frame, clone it twice and build a new skewed shadow every frame, leaking
    # megabytes of textures per second until Ruby GC frees them. The patched versions do the same
    # work only when the frame or bitmap actually changed (tracked via Bitmap#__hardrpg_version)
    # and reuse the sprite and shadow bitmaps with Bitmap#__hardrpg_skew_rows.
    BATTLE_SPRITES = {
      'AnimatedBitmapWrapper#update' => {
        '2424681686:542' => :abw_uranium,
        '838718382:561' => :abw_ebs,
        '3151934736:584' => :abw_hybrid
      },
      'DynamicPokemonSprite#update' => {
        '1679676366:509' => :dps_uranium,
        '430283935:1790' => :dps_hybrid
      },
      'BitmapWrapperSprite#update' => {
        '3922805606:126' => :bws_ebs
      }
    }.freeze
    # Uranium's Sprite#skew (does nothing in the game's performance mode) and the standard EBS one.
    SKEW_CRCS = { '1793302624:413' => :performance, '3828366526:370' => :plain }.freeze
    # The shadow is a plain Sprite and Sprite#skew is still the stock or our native-backed one.
    def skew_ok?(sprite)
      @skew_loc && sprite.instance_of?(Sprite) && Sprite.instance_method(:skew).source_location == @skew_loc
    end

    # Setting a new bitmap makes the sprite show all of it. The games did that on every update, so an
    # update that keeps the bitmap must still undo a src_rect set in between.
    def full_rect(sprite)
      b = sprite.bitmap
      return if !b || b.disposed?
      r = sprite.src_rect
      return if r.x == 0 && r.y == 0 && r.width == b.width && r.height == b.height
      r.set(0, 0, b.width, b.height)
    end

    def battle_sprites
      return false if Array($hardrpg_off).include?('ebs-sprites')
      return false unless Bitmap.method_defined?(:__hardrpg_version)
      changed = false
      if Sprite.method_defined?(:skew) && Bitmap.method_defined?(:__hardrpg_skew_rows)
        sl = Sprite.instance_method(:skew).source_location
        if sl && sl != @skew_loc && @skew_seen != sl
          @skew_seen = sl
          if (skew = SKEW_CRCS[crc_key(def_text(sl).to_s)])
            body = SPRITE_SKEW
            body = body.sub("\n", "\n  return false if $PokemonSystem.performance\n") if skew == :performance
            Sprite.class_eval(body, 'essentials_natives.rb (skew)', 1)
            @skew_loc = Sprite.instance_method(:skew).source_location
            @installed['Sprite#skew'] = 'native skew_rows'
            changed = true
          end
        end
      end
      BATTLE_SPRITES.each do |key, variants|
        cname, name = key.split('#', 2)
        klass = klass_of(cname)
        next unless klass.is_a?(Class) && klass.method_defined?(name)
        loc = klass.instance_method(name).source_location
        next if loc.nil? || @seen[key] == loc
        @seen[key] = loc
        variant = variants[crc_key(def_text(loc).to_s)]
        next unless variant
        body = case variant
               when :abw_uranium then ABW_UPDATE
               when :abw_ebs then ABW_EBS_UPDATE
               when :abw_hybrid then ABW_HYBRID_UPDATE
               when :dps_uranium then DPS_UPDATE
               when :dps_hybrid then DPS_HYBRID_UPDATE
               when :bws_ebs then BWS_UPDATE
               end
        klass.class_eval(body, 'essentials_natives.rb (battle)', 1)
        @installed[key] = variant.to_s
        changed = true
      end
      changed
    rescue StandardError
      changed
    end

    SPRITE_SKEW = <<~'RUBY'
      def skew(angle=90)
        return false if !self.bitmap
        t = Math.tan(angle*(Math::PI/180))
        bitmap = self.bitmap
        w = bitmap.width+((bitmap.height-1)/t)
        tgt = Bitmap.new(w,bitmap.height)
        tgt.__hardrpg_skew_rows(bitmap, t)
        self.bitmap = tgt
      end
    RUBY

    ABW_EBS_UPDATE = <<~'RUBY'
      def update
        return false if @actualBitmap.disposed?
        return false if @speed < 1
        case @speed
        when 1 then @frames=2
        when 2 then @frames=4
        when 3 then @frames=5
        end
        @frame+=1
        if @frame >=@frames
          @currentIndex+=@direction if Graphics.frame_count % (Graphics.frame_rate) == 1
          @currentIndex=@loop_points[0] if @currentIndex >=@loop_points[1]
          @currentIndex=@loop_points[1]-1 if @currentIndex < @loop_points[0]
          @frame=0
        end
        a = @actualBitmap
        b = @bitmap
        if @__hr_a.equal?(a) && @__hr_b.equal?(b) && @__hr_i == @currentIndex && @__hr_w == @width &&
           @__hr_h == @height && @__hr_s == @scale && b.is_a?(Bitmap) && !b.disposed? &&
           a.__hardrpg_version == @__hr_av && b.__hardrpg_version == @__hr_bv
          return a
        end
        a.clear
        r = a.stretch_blt(Rect.new(0,0,@width,@height),b,Rect.new(@currentIndex*(@width/@scale),0,@width/@scale,@height/@scale))
        if b.is_a?(Bitmap) && !a.disposed?
          @__hr_a = a; @__hr_b = b; @__hr_i = @currentIndex; @__hr_w = @width; @__hr_h = @height; @__hr_s = @scale
          @__hr_av = a.__hardrpg_version; @__hr_bv = b.__hardrpg_version
        else
          @__hr_a = nil
        end
        r
      end
    RUBY

    ABW_HYBRID_UPDATE = <<~'RUBY'
      def update
        return false if @actualBitmap.disposed?
        return false if @speed < 1
        case @speed
        when 1 then @frames=2
        when 2 then @frames=4
        when 3 then @frames=5
        when 4 then @frames=3
        end
        @frame+=1
        if @frame >=@frames
          @currentIndex+=@direction
          @currentIndex=@loop_points[0] if @currentIndex >=@loop_points[1]
          @currentIndex=@loop_points[1]-1 if @currentIndex < @loop_points[0]
          @frame=0
        end
        a = @actualBitmap
        b = @bitmap
        unless @__hr_a.equal?(a) && @__hr_b.equal?(b) && @__hr_i == @currentIndex && @__hr_w == @width &&
               @__hr_h == @height && @__hr_s == @scale && b.is_a?(Bitmap) && !b.disposed? &&
               a.__hardrpg_version == @__hr_av && b.__hardrpg_version == @__hr_bv
          a.clear
          a.stretch_blt(Rect.new(0,0,@width,@height),b,Rect.new(@currentIndex*(@width/@scale),0,@width/@scale,@height/@scale))
          if b.is_a?(Bitmap) && !a.disposed?
            @__hr_a = a; @__hr_b = b; @__hr_i = @currentIndex; @__hr_w = @width; @__hr_h = @height; @__hr_s = @scale
            @__hr_av = a.__hardrpg_version; @__hr_bv = b.__hardrpg_version
          else
            @__hr_a = nil
          end
        end
        yield @actualBitmap, @currentIndex, @scale if block_given?
      end
    RUBY

    BWS_UPDATE = <<~'RUBY'
      def update
        update_wrapper
        return if @animatedBitmap.nil?
        @animatedBitmap.update
        src = @animatedBitmap.bitmap
        sb = self.bitmap
        if @__hr_src.equal?(src) && @__hr_sb.equal?(sb) && src.is_a?(Bitmap) && !src.disposed? &&
           sb.is_a?(Bitmap) && !sb.disposed? && src.__hardrpg_version == @__hr_srcv &&
           sb.__hardrpg_version == @__hr_sbv
          HardRPGEssentialsNatives.full_rect(self)
          return
        end
        own = @__hr_own
        if own.is_a?(Bitmap) && !own.disposed? && src.is_a?(Bitmap) && !src.disposed? &&
           sb.equal?(own) && own.width == src.width && own.height == src.height
          own.clear
          own.blt(0, 0, src, src.rect)
          self.bitmap = own
        else
          own = src.clone
          self.bitmap = own
          @__hr_own = own
        end
        HardRPGEssentialsNatives.full_rect(self)
        sb = self.bitmap
        if src.is_a?(Bitmap) && sb.is_a?(Bitmap)
          @__hr_src = src; @__hr_sb = sb
          @__hr_srcv = src.__hardrpg_version; @__hr_sbv = sb.__hardrpg_version
        else
          @__hr_src = nil
        end
      end
    RUBY

    DPS_HYBRID_UPDATE = <<~'RUBY'
      def update(angle=74)
        if @still
          @still=false
          return
        end
        return if @lock
        return if !@bitmap || @bitmap.disposed?
        if @isSub
          @substitute.update
          src = @substitute.bitmap
        else
          @bitmap.update do |bitmap,index,scale|
            if @trail
              if !@fainted
                @trailct += 1
                @trails << EAMSprite.new(@viewport)
                @trails.last.x = @sprite.x
                @trails.last.y = @sprite.y
                @trails.last.ox = @sprite.ox
                @trails.last.oy = @sprite.oy
                @trails.last.src_rect = @sprite.src_rect
                @trails.last.z = @sprite.z-1
                @trails.last.bitmap = Bitmap.new(bitmap.width,bitmap.height)
                @trails.last.bitmap.stretch_blt(Rect.new(0,0,bitmap.width,bitmap.height),@bitmap.bitmapFile,Rect.new(index*(bitmap.width/scale),0,bitmap.width/scale,bitmap.height/scale))
                @trails.last.color = Color.new(255,255,255)
                @trails.last.coloring(Color.new(0,0,0),12)
                @trails.last.fade(0,32,:ease_out_cubic)
              end
              before = nil
              for t in @trails
                t.x = @sprite.x
                t.y = @sprite.y
                t.ox = @sprite.ox
                t.oy = @sprite.oy
                t.zoom_x = @sprite.zoom_x
                t.zoom_y = @sprite.zoom_y
                t.angle = @sprite.angle
                t.src_rect = @sprite.src_rect
                before = t
                t.update
                if t.opacity <= 0
                  echoln "disposing t!"
                  @trailct -=1
                  t.bitmap.dispose
                  t.dispose
                  @trails.delete(t)
                end
              end
            end
          end
          src = @bitmap.bitmap
        end
        sb = @sprite.bitmap
        hb = @shadow.bitmap
        unless @__hr_src.equal?(src) && @__hr_angle == angle && @__hr_sub == @isSub &&
               @__hr_sb.equal?(sb) && @__hr_hb.equal?(hb) && src.is_a?(Bitmap) && !src.disposed? &&
               sb.is_a?(Bitmap) && !sb.disposed? && hb.is_a?(Bitmap) && !hb.disposed? &&
               src.__hardrpg_version == @__hr_srcv && sb.__hardrpg_version == @__hr_sbv &&
               hb.__hardrpg_version == @__hr_hbv
          own = @__hr_own
          if own.is_a?(Bitmap) && !own.disposed? && src.is_a?(Bitmap) && !src.disposed? &&
             sb.equal?(own) && own.width == src.width && own.height == src.height
            own.clear
            own.blt(0, 0, src, src.rect)
            @sprite.bitmap = own
          else
            own = src.clone
            @sprite.bitmap = own
            @__hr_own = own
          end
          if HardRPGEssentialsNatives.skew_ok?(@shadow)
            t = Math.tan(angle*(Math::PI/180))
            w = src.width+((src.height-1)/t)
            h = src.height
            tgt = @__hr_hb
            if tgt.is_a?(Bitmap) && !tgt.disposed? && @shadow.bitmap.equal?(tgt) && tgt.width == w.to_i && tgt.height == h
              tgt.clear
            else
              tgt = Bitmap.new(w,h)
            end
            tgt.__hardrpg_skew_rows(src, t)
            @shadow.bitmap = tgt
          else
            mid = src.clone
            @shadow.bitmap = mid
            @shadow.skew(angle)
            mid.dispose unless @shadow.bitmap.equal?(mid) || mid.disposed?
          end
          sb = @sprite.bitmap
          hb = @shadow.bitmap
          if src.is_a?(Bitmap) && sb.is_a?(Bitmap) && hb.is_a?(Bitmap)
            @__hr_src = src; @__hr_angle = angle; @__hr_sub = @isSub; @__hr_sb = sb; @__hr_hb = hb
            @__hr_srcv = src.__hardrpg_version; @__hr_sbv = sb.__hardrpg_version; @__hr_hbv = hb.__hardrpg_version
          else
            @__hr_src = nil
          end
        end
        HardRPGEssentialsNatives.full_rect(@sprite)
        HardRPGEssentialsNatives.full_rect(@shadow)
        if !@anim && !@pulse.nil?
          @pulse += @k
          @k *= -1 if @pulse == 128 || @pulse == 8
          case @status
          when 0
            @sprite.color = Color.new(0,0,0,0)
          when 1 #PSN
            @sprite.color = Color.new(109,55,130,@pulse)
          when 2 #PAR
            @sprite.color = Color.new(204,152,44,@pulse)
          when 3 #FRZ
            @sprite.color = Color.new(56,160,193,@pulse)
          when 4 #BRN
            @sprite.color = Color.new(206,73,43,@pulse)
          end
        end
        @anim = false
        if @selected==2
          @sprite.visible = (@frame%10<7) && !@hidden
        end
        self.formatShadow
      end
    RUBY

    ABW_UPDATE = <<~'RUBY'
      def update
        return false if @actualBitmap.disposed?
        return false if @speed < 1
        case @speed
        when 1 then @frames=3
        when 2 then @frames=5
        when 3 then @frames=6
        when 4 then @frames=3
        when 5 then @frames=6
        end
        @frame+=1
        if @frame >=@frames
          @currentIndex+=@direction
          @currentIndex=@loop_points[0] if @currentIndex >=@loop_points[1]
          @currentIndex=@loop_points[1]-1 if @currentIndex < @loop_points[0]
          @frame=0
        end
        a = @actualBitmap
        b = @bitmap
        if @__hr_a.equal?(a) && @__hr_b.equal?(b) && @__hr_i == @currentIndex && @__hr_w == @width &&
           @__hr_h == @height && @__hr_s == @scale && b.is_a?(Bitmap) && !b.disposed? &&
           a.__hardrpg_version == @__hr_av && b.__hardrpg_version == @__hr_bv
          return a
        end
        a.clear
        r = a.stretch_blt(Rect.new(0,0,@width,@height),b,Rect.new(@currentIndex*(@width/@scale),0,@width/@scale,@height/@scale))
        if b.is_a?(Bitmap) && !a.disposed?
          @__hr_a = a; @__hr_b = b; @__hr_i = @currentIndex; @__hr_w = @width; @__hr_h = @height; @__hr_s = @scale
          @__hr_av = a.__hardrpg_version; @__hr_bv = b.__hardrpg_version
        else
          @__hr_a = nil
        end
        r
      end
    RUBY

    DPS_UPDATE = <<~'RUBY'
      def update(angle=74)
        return if @lock
        return if !@bitmap || @bitmap.disposed?
        @bitmap.update
        src = @bitmap.bitmap
        sb = @sprite.bitmap
        hb = @shadow.bitmap
        perf = $PokemonSystem.performance
        unless @__hr_src.equal?(src) && @__hr_angle == angle && @__hr_perf == perf &&
               @__hr_sb.equal?(sb) && @__hr_hb.equal?(hb) && src.is_a?(Bitmap) && !src.disposed? &&
               sb.is_a?(Bitmap) && !sb.disposed? && hb.is_a?(Bitmap) && !hb.disposed? &&
               src.__hardrpg_version == @__hr_srcv && sb.__hardrpg_version == @__hr_sbv &&
               hb.__hardrpg_version == @__hr_hbv
          # The sprite shows a copy of src. Refill the copy made last time when it is still the
          # sprite's bitmap and the size matches, instead of a new bitmap per animation frame.
          own = @__hr_own
          if own.is_a?(Bitmap) && !own.disposed? && src.is_a?(Bitmap) && !src.disposed? &&
             sb.equal?(own) && own.width == src.width && own.height == src.height
            own.clear
            own.blt(0, 0, src, src.rect)
            @sprite.bitmap=own
          else
            own = src.clone
            @sprite.bitmap=own
            @__hr_own = own
          end
          if !perf && HardRPGEssentialsNatives.skew_ok?(@shadow)
            # Sprite#skew of a clone of src, done in place: the rows come straight from src (the
            # clone was an exact copy) and the last shadow image is reused when the size matches.
            t = Math.tan(angle*(Math::PI/180))
            w = src.width+((src.height-1)/t)
            h = src.height
            tgt = @__hr_hb
            if tgt.is_a?(Bitmap) && !tgt.disposed? && @shadow.bitmap.equal?(tgt) && tgt.width == w.to_i && tgt.height == h
              tgt.clear
            else
              tgt = Bitmap.new(w,h)
            end
            tgt.__hardrpg_skew_rows(src, t)
            @shadow.bitmap=tgt
          else
            mid = src.clone
            @shadow.bitmap=mid
            @shadow.skew(angle)
            mid.dispose unless @shadow.bitmap.equal?(mid) || mid.disposed?
          end
          sb = @sprite.bitmap
          hb = @shadow.bitmap
          if src.is_a?(Bitmap) && sb.is_a?(Bitmap) && hb.is_a?(Bitmap)
            @__hr_src = src; @__hr_angle = angle; @__hr_perf = perf; @__hr_sb = sb; @__hr_hb = hb
            @__hr_srcv = src.__hardrpg_version; @__hr_sbv = sb.__hardrpg_version; @__hr_hbv = hb.__hardrpg_version
          else
            @__hr_src = nil
          end
        end
        HardRPGEssentialsNatives.full_rect(@sprite)
        HardRPGEssentialsNatives.full_rect(@shadow)
          case @status
          when 0
            @sprite.color=Color.new(0,0,0,0)
          when 1 #PSN
            @sprite.color=Color.new(153,102,204,50)
          when 2 #PAR
            @sprite.color=Color.new(255,255,153,50)
          when 3 #FRZ
            @sprite.color=Color.new(153,204,204,50)
          when 4 #BRN
            @sprite.color=Color.new(204,51,51,50)
          end
        @frame+=1
        if @selected==2
          @sprite.visible=(@frame%10<7)
        end
        self.formatShadow
      end
    RUBY

    # Swaps a known LargePlane for HardRPGLargePlane once, right after the section defining it.
    def large_plane
      return false if @large_plane_done || !defined?(LargePlane) || !(LargePlane < Plane)
      file, line = LargePlane.instance_method(:refresh).source_location
      src = file && section_text(file)
      return false unless src
      lines = section_lines(file, src)
      start = (0...line).to_a.reverse.find { |i| lines[i] =~ /\Aclass LargePlane < Plane\b/ }
      return false unless start
      stop = (start...lines.size).find { |i| lines[i] =~ /\Aend\b/ }
      return false unless stop
      text = lines[start..stop].map { |l| norm(l.chomp) }.reject(&:empty?).join("\n")
      @large_plane_done = true
      key = crc_key(text)
      ok = LARGE_PLANE.include?(key) ||
           (!Array($hardrpg_off).include?('large-plane-more') && LARGE_PLANE_MORE.include?(key))
      return false unless ok
      HardRPGLargePlane.install
      @installed['LargePlane'] = 'engine Plane'
      true
    end

    # drawSingleFormattedChar of the games whose text was compared: Uranium and Iberia 2.03, Infinite
    # Fusion, v16 (Insurgence, Desolation, Iberia 2.10, Xenoverse), Naughty Version, Nova, Reborn.
    FORMATTED_CHAR = %w[4035701067:1910 384100278:1914 1981472125:1934 3775683057:2373
                        2432960152:2523 154779453:2183].freeze
    attr_reader :formatted_char_loc

    def formatted_char_text
      name = :drawSingleFormattedChar
      return unless Object.private_method_defined?(name) || Object.method_defined?(name)
      loc = Object.instance_method(name).source_location
      return if loc.nil? || @formatted_seen == loc
      text = def_text(loc)
      return unless text
      @formatted_seen = loc
      @formatted_char_loc = FORMATTED_CHAR.include?(crc_key(text)) ? loc : nil
    end

    # The battle's command and move buttons (Essentials v16 and Reborn's) are cleared and drawn again
    # on every frame, hidden or not. The same drawing is skipped while everything #refresh reads and
    # the bitmap itself are as the last drawing left them. Only the texts of #refresh that were read
    # are taken. The move buttons of Reborn, Desolation and Rejuvenation also depend on weather,
    # field, abilities and form changes through the game's own code, so those are always drawn.
    BATTLE_MENUS = {
      'CommandMenuButtons' => { '3963874759:486' => :command, '390184613:557' => :command,
                                '1080115615:644' => :command },
      'FightMenuButtons' => { '591588905:1743' => :moves, '3286662359:1744' => :moves }
    }.freeze
    BATTLE_MENU_UPDATES = %w[3339193502:50 333565879:56 2844055231:78].freeze

    # What FightMenuButtons#refresh reads of the moves, or nil: draw.
    def battle_moves_key(moves)
      return nil unless moves.is_a?(Array)
      moves.map do |m|
        return nil unless m
        m.id == 0 ? 0 : [m.id, m.type, m.name.dup, m.pp, m.totalpp]
      end
    end

    def battle_menu_cache
      return false if Array($hardrpg_off).include?('battle-menu-cache')
      return false unless Bitmap.method_defined?(:__hardrpg_version)
      changed = false
      @bmenu_seen ||= {}
      BATTLE_MENUS.each do |cname, texts|
        klass = klass_of(cname)
        next unless klass.is_a?(Class) && klass < Sprite &&
                    klass.method_defined?(:update) && klass.method_defined?(:refresh)
        um = klass.instance_method(:update)
        rm = klass.instance_method(:refresh)
        locs = [um.source_location, rm.source_location]
        next if locs.include?(nil) || @bmenu_seen[cname] == locs
        @bmenu_seen[cname] = locs
        next unless um.owner.equal?(klass) && rm.owner.equal?(klass)
        next unless BATTLE_MENU_UPDATES.include?(crc_key(def_text(locs[0]).to_s))
        kind = texts[crc_key(def_text(locs[1]).to_s)]
        next unless kind
        wrapped = HardRPGEssentials.wrap(klass, :update, 'bmenucache') do |original|
          proc do |*args|
            bmp = self.bitmap
            state = kind == :command ? args : [args[0], HardRPGEssentialsNatives.battle_moves_key(args[1]), args[2]]
            if !bmp || bmp.disposed? || (kind == :moves && state[1].nil?)
              @__hrpg_bmenu_state = nil
              next send(original, *args)
            end
            next nil if @__hrpg_bmenu_bmp.equal?(bmp) && @__hrpg_bmenu_ver == bmp.__hardrpg_version &&
                        @__hrpg_bmenu_state == state
            res = send(original, *args)
            @__hrpg_bmenu_bmp = bmp
            @__hrpg_bmenu_ver = bmp.__hardrpg_version
            @__hrpg_bmenu_state = state
            res
          end
        end
        next unless wrapped
        @bmenu_seen[cname] = [klass.instance_method(:update).source_location, locs[1]]
        @installed["#{cname}#update"] = 'skip unchanged'
        changed = true
      end
      changed
    rescue StandardError
      changed
    end
  end
end

# LargePlane on the engine Plane. Same public behaviour: ox/oy keep LargePlane's wrap-around
# adjustment, the plane shows only with a live bitmap, and update does nothing.
module HardRPGLargePlane
  # Engine Plane methods under names LargePlane's own definitions cannot shadow.
  ENGINE = { hardrpg_plane_ox_set: :ox=, hardrpg_plane_oy_set: :oy=, hardrpg_plane_bitmap_set: :bitmap=,
             hardrpg_plane_visible_set: :visible=, hardrpg_plane_zoom_x: :zoom_x,
             hardrpg_plane_zoom_y: :zoom_y, hardrpg_plane_zoom_x_set: :zoom_x=,
             hardrpg_plane_zoom_y_set: :zoom_y= }.freeze
  # LargePlane delegated these to its sprite; the engine Plane has them itself.
  DELEGATED = %i[viewport zoom_x zoom_y opacity blend_type z color tone opacity= blend_type= z= color=
                 tone=].freeze

  BODY = <<~'RUBY'
    def initialize(viewport = nil)
      super(viewport)
      @__disposed = false
      @__ox = 0
      @__oy = 0
      @__bitmap = nil
      @__visible = true
      @borderX = 0
      @borderY = 0
      hardrpg_plane_visible_set(false)
    end

    def disposed?
      @__disposed
    end

    def dispose
      return if @__disposed
      @__bitmap = nil
      @__disposed = true
      super
    end

    def ox; @__ox; end
    def oy; @__oy; end

    def ox=(value)
      if @__ox != value
        @__ox = value
        refresh
      end
    end

    def oy=(value)
      if @__oy != value
        @__oy = value
        refresh
      end
    end

    def bitmap
      @__bitmap
    end

    def bitmap=(value)
      if value.nil?
        unless @__bitmap.nil?
          @__bitmap = nil
          hardrpg_plane_visible_set(false)
        end
      elsif @__bitmap != value && !value.disposed?
        @__bitmap = value
        refresh
      elsif value.disposed?
        unless @__bitmap.nil?
          @__bitmap = nil
          hardrpg_plane_visible_set(false)
        end
      end
    end

    def visible
      @__visible
    end

    def visible=(value)
      @__visible = value
      hardrpg_plane_visible_set(@__visible && !@__bitmap.nil?)
    end

    def zoom_x=(value)
      if hardrpg_plane_zoom_x != value
        hardrpg_plane_zoom_x_set(value)
        refresh
      end
    end

    def zoom_y=(value)
      if hardrpg_plane_zoom_y != value
        hardrpg_plane_zoom_y_set(value)
        refresh
      end
    end

    def update; end

    def refresh
      hardrpg_plane_visible_set(@__visible && !@__bitmap.nil?)
      return unless @__bitmap
      if @__bitmap.disposed?
        hardrpg_plane_visible_set(false)
        return
      end
      zx = hardrpg_plane_zoom_x
      zy = hardrpg_plane_zoom_y
      @__ox += @__bitmap.width * zx if @__ox < 0
      @__oy += @__bitmap.height * zy if @__oy < 0
      @__ox -= @__bitmap.width * zx if @__ox > @__bitmap.width
      @__oy -= @__bitmap.height * zy if @__oy > @__bitmap.height
      begin
        hardrpg_plane_bitmap_set(@__bitmap)
      rescue StandardError
        # Larger than a GPU texture: the engine Plane cannot draw it. Hide rather than stop.
        hardrpg_plane_visible_set(false)
        return
      end
      hardrpg_plane_ox_set(@__ox.to_i)
      hardrpg_plane_oy_set(@__oy.to_i)
    end
  RUBY

  def self.install
    ENGINE.each { |new_name, old| Plane.send(:alias_method, new_name, old) unless Plane.method_defined?(new_name) }
    DELEGATED.each { |m| LargePlane.send(:remove_method, m) if LargePlane.instance_methods(false).include?(m) }
    LargePlane.class_eval(BODY, 'essentials_natives.rb (LargePlane)', 1)
  end
end

if defined?(HardRPGCompat)
  HardRPGCompat.add('Essentials natives') { HardRPGEssentialsNatives.check }
end
