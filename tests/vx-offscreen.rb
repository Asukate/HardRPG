# launcher/sprite_fastpath.rb for RPG Maker VX: the off-screen skip goes on only over known texts, and a
# script that changes one of them later turns it off. The real texts belong to RPG Maker VX, which is not
# in this repository, so stand-in scripts play them here; HardRPGVX.offscreen? is the engine's, played by
# a list of sprites. Pictures and the engine's own check are compared in the emulator.
require 'zlib'
module Graphics; def self.update; end; def self.width; 544; end; def self.height; 416; end; end
def check(label, ok)
  raise "FAIL #{label}" unless ok
  puts "ok #{label}"
end
class Sprite
  attr_accessor :x, :y, :z, :opacity, :blend_type, :bush_depth, :visible, :src_rect
  def update; end
end
module HardRPGVX
  OUT = []
  class << self
    attr_reader :classes
    def setup(*c); @classes = c; end
    def offscreen?(s); OUT.include?(s); end
  end
end
MAP = "class Game_Map\n" + %w[adjust_x(v) adjust_y(v) loop_horizontal? loop_vertical?].map { |m| "  def #{m}\n    0\n  end\n" }.join + "end\n"
CHARACTER = "class Game_Character\n" + %w[tile_id character_name character_index pattern direction opacity blend_type
  bush_depth transparent animation_id balloon_id].map { |r| "  attr_reader   :#{r}\n" }.join +
            %w[screen_x screen_y screen_z object?].map { |m| "  def #{m}\n    1\n  end\n" }.join + "end\nclass Game_Event < Game_Character\nend\n"
SPRITE = <<~RUBY
  class Sprite_Base < Sprite
    @@animations = []
    def update
      super
    end
  end
  class Sprite_Character < Sprite_Base
    def update
      super
      @updates = (@updates || 0) + 1
    end
    def update_bitmap
    end
    def update_src_rect
    end
    def update_balloon
    end
    attr_reader :updates
  end
RUBY
def start(extra = nil)
  %i[Sprite_Character Sprite_Base Game_Event Game_Character Game_Map HardRPGSpriteFastPath].each { |c| Object.send(:remove_const, c) if Object.const_defined?(c) }
  $hardrpg_sprite_fastpath_off = nil
  HardRPGVX::OUT.clear
  $RGSS_SCRIPTS = [MAP, CHARACTER, SPRITE, extra].compact.map { |t| [0, '', '', t] }
  $RGSS_SCRIPTS.each_with_index { |s, i| eval(s[3], TOPLEVEL_BINDING, format('Section%03d', i)) }
  load File.expand_path('../launcher/sprite_fastpath.rb', __dir__)
  texts = [MAP, CHARACTER, SPRITE].map { |t| HardRPGNative::Norm.methods(t) }.reduce(:merge)
  want = HardRPGSpriteFastPath::VX.keys.to_h { |k| [k, HardRPGKnownMethods.digest(texts.fetch(k)[0])] }
  HardRPGSpriteFastPath.send(:remove_const, :VX)
  HardRPGSpriteFastPath.const_set(:VX, want)
  HardRPGSpriteFastPath.install
end
module HardRPGNative; end
module Kernel; private def rgss_main; end; end
load File.expand_path('../launcher/native_events.rb', __dir__)

check('on over the known texts', start == 'on (VX)')
check('the engine gets the classes', HardRPGVX.classes == [Game_Event, Sprite_Character, Sprite_Base])
a = Sprite_Character.new; b = Sprite_Character.new
HardRPGVX::OUT << b
2.times { a.update; b.update }
check('only the sprite off screen is left out', a.updates == 2 && b.updates.nil?)
HardRPGVX::OUT.clear
b.update
check('updated again near the screen', b.updates == 1)
HardRPGVX::OUT << b
Game_Event.class_eval { def screen_x; 5; end }
b.update
check('a later change turns it off', b.updates == 2 && HardRPGSpriteFastPath.status == 'off (Game_Event#screen_x changed after start)')
check('a changed method keeps the game\'s update',
      start("class Sprite_Character\n  def update_src_rect\n    7\n  end\nend\n") == 'off (custom Sprite_Character#update_src_rect)')
check('an event with its own reader keeps it', start("class Game_Event\n  def opacity\n    7\n  end\nend\n") == 'off (custom opacity)')
check('a sprite with its own x= keeps it', start("class Sprite_Character\n  def x=(v)\n    super\n  end\nend\n") == 'off (custom x=)')
$hardrpg_off = ['vx-offscreen']
check('rgss-off.txt', start == 'off (switched off)')
puts 'VX off-screen checks passed'
