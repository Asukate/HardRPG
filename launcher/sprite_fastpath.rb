# Faster character sprites (preload). Every map character has a sprite that the default scripts update
# each frame through several Ruby methods; on the Vita that is the largest part of a busy map's frame
# time. At the game's first frame this file checks, by bytecode checksum, that the game still uses the
# default Sprite_Character code (RPG Maker XP or VX Ace), and only then replaces its update with an
# equivalent shorter one. Any game that changed that code keeps its own update.
#
# What the shorter update skips, with the same picture on screen:
# - VX Ace: a sprite whose character has no graphic and no animation or balloon draws nothing, so its
#   source rectangle, position and blend values are left alone until it gets one. screen_x/screen_y are
#   read once per frame instead of twice.
# - XP: when nothing that feeds a sprite changed since its last update (graphic, position, scroll,
#   pattern, direction, opacity, blend, visibility, jump, priority, animation), the sprite already
#   shows the right thing; only the base sprite update runs.
# - VX: the sprite of an event outside the screen, with no animation, balloon, jump, flash or new
#   graphic pending, is not updated until it comes near the screen (HardRPGVX.offscreen?).
#
# Set $hardrpg_sprite_fastpath = false in a per-game shim to keep the default update.
module HardRPGSpriteFastPath
  # CRC32 of each default method's bytecode as the engine's Ruby 3.1 compiles it, without line numbers.
  # A different Ruby, or a game that edited the method, gives a different checksum.
  VXA = {
    update: '52fcf90f', update_bitmap: '1047d1a3', graphic_changed?: 'b324582c', update_src_rect: 'cfc2e252',
    update_position: '901fccc9', update_other: '63604991', setup_new_effect: 'ed5b5181', move_animation: '95eeccef',
  }.freeze
  # The original Japanese release has update_position without the animation shift; Enterbrain's
  # VXAce_SP1 patch adds it by wrapping the original. Same behaviour as the English default.
  VXA_JP_POSITION = 'f9220b03'
  VXA_SP1_POSITION = '4c5bfa78'
  # MOG Anti Lag hides off-screen event sprites, then calls the default update kept as mog_anti_lag_update.
  VXA_MOG_UPDATE = 'e8daaae5'
  XP_SPRITE_UPDATE = '7a2df0e4'
  XP_CHARACTER = {
    screen_x: '081b0b95', screen_y: '8c3e76bd', screen_z: 'db1af308', bush_depth: 'b3e51d40', jumping?: '68c834ff',
  }.freeze
  # VX: the default text of every method the skipped update runs, "crc32:adler32:bytes" as
  # HardRPGKnownMethods has them. A second text is a known script's version that only places or
  # animates the picture in another way.
  VX = {
    'Sprite_Character#update' => '2097934373:2028391274:561',
    'Sprite_Character#update_bitmap' => ['3245152938:1212084375:739', '765873362:3633254948:831'], # Re:Kinder
    'Sprite_Character#update_src_rect' => ['1645443067:3789378685:266', '4089906386:2132188422:528'], # 8 directions
    'Sprite_Character#update_balloon' => ['948420542:4225858815:387', '540336433:1909161372:391'],
    'Sprite_Base#update' => ['2829411631:4219744241:138', '1507547592:3321378261:158'], # STR11 speed
    'Game_Character#screen_x' => '2900409545:2254837146:72',
    'Game_Character#screen_y' => '2660053431:981879397:236',
    'Game_Character#screen_z' => '2828859750:400704688:210',
    'Game_Character#object?' => '1168551164:3634762885:65',
    'Game_Map#adjust_x' => '2243131656:244657974:138',
    'Game_Map#adjust_y' => '2342796583:3313708712:137',
    'Game_Map#loop_horizontal?' => '3223128669:904796863:76',
    'Game_Map#loop_vertical?' => '642748214:4046526926:74',
  }.freeze
  # Plain readers of Game_Character, and the engine's own sprite methods the update calls.
  VX_READERS = %i[tile_id character_name character_index pattern direction opacity blend_type bush_depth
                  transparent animation_id balloon_id].freeze
  VX_ENGINE = %i[visible= x= y= z= opacity= blend_type= bush_depth= src_rect x y].freeze

  class << self
    attr_reader :status

    def shape(a)
      return a unless a.is_a?(Array)
      if a[0] == 'YARVInstructionSequence/SimpleDataFormat'
        body = a[13].reject { |x| x.is_a?(Integer) || (x.is_a?(Symbol) && x.to_s.start_with?('RUBY_EVENT')) }
        return [a[10], a[11], body.map { |x| shape(x) }]
      end
      # invokesuper records the method name once it has run; compare without it.
      if a[0] == :invokesuper && a[1].is_a?(Hash)
        return [:invokesuper, a[1].reject { |k, _| k == :mid }, *a[2..].map { |x| shape(x) }]
      end
      a.map { |x| shape(x) }
    end

    def digest(meth)
      Zlib.crc32(Marshal.dump(shape(RubyVM::InstructionSequence.of(meth).to_a))).to_s(16).rjust(8, '0')
    end

    # True when klass defines name itself and its bytecode is the expected default.
    def default?(klass, name, want)
      meth = klass.instance_method(name)
      meth.owner == klass && digest(meth) == want
    rescue NameError
      false
    end

    def install
      return @status if @status
      return @status = 'off (disabled)' if $hardrpg_sprite_fastpath == false
      return @status = 'off (no bytecode access)' unless defined?(RubyVM::InstructionSequence) && defined?(Zlib)
      return @status = 'off (no Sprite_Character)' unless defined?(Sprite_Character)
      if defined?(RPG::Sprite) && Sprite_Character.superclass == RPG::Sprite
        install_xp
      elsif defined?(Sprite_Base) && Sprite_Character.superclass == Sprite_Base
        defined?(HardRPGVX) ? install_vx : install_vxa
      else
        @status = 'off (unknown Sprite_Character)'
      end
    rescue StandardError => e
      @status = "off (#{e.class})"
    end

    # Methods the shorter update relies on. If a script redefines one after the fast path switched on
    # (a game that runs frames while its scripts are still loading), every sprite goes back to the
    # game's own update from then on.
    VXA_WATCH = %i[update_bitmap graphic_changed? update_src_rect update_position update_other setup_new_effect
                   move_animation vxace_sp1_update_position].freeze
    XP_WATCH = %i[screen_x screen_y screen_z bush_depth jumping?].freeze

    def watch(klass, names)
      klass.singleton_class.prepend(Module.new do
        define_method(:method_added) do |name|
          super(name)
          # Subclasses inherit this hook; only the watched class's own methods count.
          HardRPGSpriteFastPath.changed(klass, name) if equal?(klass) && names.include?(name)
        end
      end)
    end

    def changed(klass, name)
      return if $hardrpg_sprite_fastpath_off
      $hardrpg_sprite_fastpath_off = true
      @status = "off (#{klass}##{name} changed after start)"
    end

    def install_vxa
      target = :update
      unless default?(Sprite_Character, :update, VXA[:update])
        return @status = 'off (custom update)' unless default?(Sprite_Character, :update, VXA_MOG_UPDATE) &&
                                                        default?(Sprite_Character, :mog_anti_lag_update, VXA[:update])
        target = :mog_anti_lag_update
      end
      custom = VXA.keys.reject do |m|
        m == :update || default?(Sprite_Character, m, VXA[m]) ||
          (m == :update_position && default?(Sprite_Character, :update_position, VXA_SP1_POSITION) &&
           default?(Sprite_Character, :vxace_sp1_update_position, VXA_JP_POSITION))
      end
      return @status = "off (custom #{custom.join(', ')})" unless custom.empty?
      # The base sprite update: a real super for the default update; MOG keeps the default update under
      # another name, where super would look for Sprite_Base#mog_anti_lag_update, so it is called directly.
      base_call = target == :update ? 'super' : 'HardRPGSpriteFastPath.sprite_base_update.bind_call(self)'
      @sprite_base_update = Sprite_Base.instance_method(:update)
      Sprite_Character.send(:alias_method, :hardrpg_default_update, target)
      Sprite_Character.class_eval(<<~RUBY, __FILE__, __LINE__ + 1)
        def #{target}
          c = @character
          return hardrpg_default_update if !c || $hardrpg_sprite_fastpath_off
          #{base_call}
          return if @tile_id == 0 && @character_name && @character_name.empty? && @balloon_duration == 0 && !@animation &&
                    c.tile_id == 0 && c.character_name.empty? && c.character_index == @character_index &&
                    c.animation_id <= 0 && c.balloon_id <= 0
          update_bitmap
          update_src_rect
          sx = c.screen_x
          sy = c.screen_y
          move_animation(sx - x, sy - y) if @animation
          self.x = sx
          self.y = sy
          self.z = c.screen_z
          update_other
          update_balloon
          setup_new_effect
        end
      RUBY
      watch(Sprite_Character, VXA_WATCH)
      watch(Sprite_Base, [:update]) if target != :update
      @status = target == :update ? 'on (VX Ace)' : 'on (VX Ace, MOG Anti Lag)'
    end

    def sprite_base_update; @sprite_base_update; end

    def reader?(klass, name, sections = nil)
      meth = klass.instance_method(name)
      file, line = meth.source_location
      src = if file
              if sections
                sections.key?(file) ? sections[file] : (sections[file] = (HardRPGKnownMethods.section_of(file, true) || [])[1])
              else
                (HardRPGKnownMethods.section_of(file, true) || [])[1]
              end
            end
      meth.owner == Game_Character && src &&
        HardRPGNative::Norm.line_at(src, line).to_s.match?(/\A\s*attr_(reader|accessor)\s.*:#{name}\b/) ? true : false
    end

    def install_vx
      return @status = 'off (switched off)' if Array($hardrpg_off).include?('vx-offscreen')
      return @status = 'off (no text check)' unless defined?(HardRPGKnownMethods) && defined?(Game_Event)
      sections = {}
      custom = HardRPGKnownMethods.locate(VX, true, sections) ? [] :
                 VX.reject { |key, text| HardRPGKnownMethods.locate({ key => text }, true, sections) }.keys
      custom += VX_READERS.reject { |n| reader?(Game_Event, n, sections) }
      custom += VX_ENGINE.reject { |n| Sprite_Character.instance_method(n).owner == ::Sprite }
      from_base = VX.keys.map { |k| k.split('#') }.select { |c, _| c == 'Game_Character' }.map { |_, n| n.to_sym }
      custom += from_base.reject { |n| Game_Event.instance_method(n).owner == Game_Character }
      custom << '@@animations' unless Sprite_Base.class_variable_defined?(:@@animations)
      return @status = "off (custom #{custom.join(', ')})" unless custom.empty?
      HardRPGVX.setup(Game_Event, Sprite_Character, Sprite_Base)
      Sprite_Character.class_eval do
        alias_method :hardrpg_default_update, :update
        def update
          return if HardRPGVX.offscreen?(self) && !$hardrpg_sprite_fastpath_off
          hardrpg_default_update
        end
      end
      names = VX.keys.map { |k| k.split('#') }.group_by(&:first).transform_values { |v| v.map { |_, n| n.to_sym } }
      watch(Sprite_Character, names['Sprite_Character'] - [:update] + VX_ENGINE)
      watch(Sprite_Base, names['Sprite_Base'])
      watch(Game_Character, from_base + VX_READERS)
      watch(Game_Event, from_base + VX_READERS)
      watch(Game_Map, names['Game_Map'])
      @status = 'on (VX)'
    end

    # A character sprite at screen x, y (bottom centre, as XP places them) of size w x h, with a
    # 32-pixel margin, lies wholly outside the screen.
    def off_screen?(x, y, w, h)
      @sw ||= Graphics.width
      @sh ||= Graphics.height
      x + w / 2 < -32 || x - w / 2 > @sw + 32 || y < -32 || y - h > @sh + 32
    end

    def install_xp
      return @status = 'off (custom update)' unless default?(Sprite_Character, :update, XP_SPRITE_UPDATE)
      custom = XP_CHARACTER.reject { |m, want| default?(Game_Character, m, want) }.keys
      return @status = "off (custom Game_Character #{custom.join(', ')})" unless custom.empty?
      Sprite_Character.class_eval do
        alias_method :hardrpg_default_update, :update
        def update
          c = @character
          m = $game_map
          # Off screen: a sprite its last full update placed off screen draws nothing; while its
          # character stays off screen and no animation or effect runs, there is nothing to update.
          # Maps with hundreds of events move most of them off screen while the camera scrolls.
          if @hardrpg_off && !$hardrpg_sprite_fastpath_off && c.animation_id == 0 && !c.jumping? &&
             !@_animation && !@_loop_animation && @_whiten_duration == 0 && @_appear_duration == 0 &&
             @_escape_duration == 0 && @_collapse_duration == 0 && @_damage_duration == 0 &&
             HardRPGSpriteFastPath.off_screen?((c.real_x - m.display_x + 3) / 4 + 16,
                                               (c.real_y - m.display_y + 3) / 4 + 32, @hardrpg_cw, @hardrpg_ch)
            return
          end
          if @hardrpg_seen && !$hardrpg_sprite_fastpath_off && @tile_id == c.tile_id && @character_name == c.character_name &&
             @character_hue == c.character_hue && c.real_x == @hardrpg_rx && c.real_y == @hardrpg_ry &&
             m.display_x == @hardrpg_dx && m.display_y == @hardrpg_dy && c.pattern == @hardrpg_pattern &&
             c.direction == @hardrpg_direction && c.opacity == @hardrpg_opacity && c.blend_type == @hardrpg_blend &&
             c.transparent == @hardrpg_transparent && c.animation_id == 0 && !c.jumping? && !@hardrpg_jumping &&
             c.instance_variable_get(:@always_on_top) == @hardrpg_on_top
            super
            return
          end
          hardrpg_default_update
          @hardrpg_seen = true
          @hardrpg_rx = c.real_x
          @hardrpg_ry = c.real_y
          @hardrpg_dx = m.display_x
          @hardrpg_dy = m.display_y
          @hardrpg_pattern = c.pattern
          @hardrpg_direction = c.direction
          @hardrpg_opacity = c.opacity
          @hardrpg_blend = c.blend_type
          @hardrpg_transparent = c.transparent
          @hardrpg_jumping = c.jumping?
          @hardrpg_on_top = c.instance_variable_get(:@always_on_top)
          @hardrpg_cw = src_rect.width
          @hardrpg_ch = src_rect.height
          @hardrpg_off = HardRPGSpriteFastPath.off_screen?(x, y, @hardrpg_cw, @hardrpg_ch)
        end
      end
      watch(Game_Character, XP_WATCH)
      @status = 'on (XP)'
    end
  end
end

# Installed at the first frame; by then a game's script sections have normally all run (the change
# guard above covers games that draw frames earlier).
class << Graphics
  alias_method :hardrpg_sprite_fastpath_update, :update
  def update(*args)
    HardRPGSpriteFastPath.install unless HardRPGSpriteFastPath.status
    hardrpg_sprite_fastpath_update(*args)
  end
end
