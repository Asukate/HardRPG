# Check HardRPGNameLabels (launcher/vxace_map_speedups.rb): a name-label script whose start_namepop
# replaces words of @namepop makes each label once, not once a frame, with the same text and place;
# a changed text makes a new one; anything but fixed replacements keeps it off.
src = File.read(File.expand_path('../launcher/native_events.rb', __dir__), encoding: 'UTF-8')
eval("module HardRPGNative\n#{src[/  module Norm.*?\n  end\n/m]}\nend")
eval(src[/^module HardRPGKnownMethods.*?\n^end\n/m])
module Graphics; def self.update; end; end
module Kernel; private def rgss_main; end; end
$hardrpg_vxace_scan_cache = nil
$RGSS_SCRIPTS = []
require_relative '../launcher/vxace_map_speedups'

def check(label, ok)
  raise "#{label} failed" unless ok
  puts "ok #{label}"
end

$made = 0
class Bitmap
  attr_reader :text
  def initialize(*) = $made += 1
  def draw_text(*a) = (@text = a[4])
  def dispose = nil
end
class Sprite
  attr_accessor :bitmap, :x, :y, :z, :ox, :oy, :viewport, :height
  def initialize(vp = nil) = (@viewport, @x, @y, @z, @height = vp, 5, 6, 7, 32)
  def update = nil
  def dispose = nil
end
Mover = Struct.new(:namepop)

def script(replace, extra = '')
  <<~RUBY
    class Sprite_Character < Sprite_Base
      alias tmnpop_sprite_character_update update
      def update
        tmnpop_sprite_character_update
        update_namepop
        if @character.namepop != @namepop
          @namepop = @character.namepop
          start_namepop
        end
      end
      def start_namepop
        dispose_namepop
        return if @namepop == "none" || @namepop == nil
        @namepop_sprite = ::Sprite.new(viewport)
        h = 20
        @namepop_sprite.bitmap = Bitmap.new(h * 10, h)
        #{replace}
        @namepop_sprite.bitmap.draw_text(0, 0, h * 10, h, @namepop, 1)
        @namepop_sprite.ox = h * 5
        @namepop_sprite.oy = h
        update_namepop
      end
      def update_namepop
        if @namepop_sprite
          @namepop_sprite.x = x
          @namepop_sprite.y = y - height
          @namepop_sprite.z = z + 200
        end
      end
      def dispose_namepop
        if @namepop_sprite
          @namepop_sprite.bitmap.dispose
          @namepop_sprite.dispose
          @namepop_sprite = nil
        end
      end
      #{extra}
    end
  RUBY
end

def fresh(text, off = nil)
  Object.send(:remove_const, :Sprite_Character) if defined?(Sprite_Character)
  Object.send(:remove_const, :Sprite_Base) if defined?(Sprite_Base)
  eval('class Sprite_Base < Sprite; end; class Sprite_Character < Sprite_Base; def initialize(c); super(nil); @character = c; end; end', TOPLEVEL_BINDING)
  $RGSS_SCRIPTS = [[0, 'labels', '', text]]
  eval(text, TOPLEVEL_BINDING, '{0000}')
  $hardrpg_off = off
  HardRPGNameLabels.instance_variable_set(:@status, nil)
  HardRPGNameLabels.install
end

# What every frame shows, for a character whose text changes on the way.
def frames
  c = Mover.new('宝箱 A')
  s = Sprite_Character.new(c)
  $made = 0
  out = Array.new(40) do |i|
    c.namepop = 'none' if i == 10
    c.namepop = '宝箱 B' if i == 15
    c.namepop = nil if i == 25
    c.namepop = 'Door' if i == 30
    s.x = i
    s.update
    l = s.instance_variable_get(:@namepop_sprite)
    l && [l.bitmap.text, l.x, l.y, l.z, l.ox, l.oy]
  end
  [out, $made]
end

GSUB = %(@namepop = @namepop.gsub("宝箱", "Chest ")\n@namepop = @namepop.gsub("ベッド", "Bed"))
check('switched off', fresh(script(GSUB), ['name-labels']) == 'off (switched off)')
plain, made = frames
check('the script makes a label every frame', made > 20)
check('on for fixed replacements', fresh(script(GSUB)) == 'on')
kept, made = frames
check('same labels in every frame', kept == plain && kept[0][0] == 'Chest  A')
check('one label per text', made == 3)

check('original script left alone', fresh(script('')) == 'off (nothing to fix)')
check('text with a variable', fresh(script('@namepop = @namepop.gsub("X", "#{$game_variables[1]}")')) == 'off (label reads other state)')
check('other rewriting', fresh(script('@namepop = translate(@namepop)')) == 'off (custom start_namepop)')
check('in-place rewriting', fresh(script("@namepop.gsub!('A', 'B')")) == 'off (nothing to fix)') # the character's text changes with it
check('another reader', fresh(script(GSUB, "def label\n    @namepop\n  end")) == 'off (Sprite_Character#label reads the text)')
check('no labels', begin
  Sprite_Character.send(:remove_method, :start_namepop)
  HardRPGNameLabels.instance_variable_set(:@status, nil)
  HardRPGNameLabels.install == 'off (no labels)'
end)
puts 'Name label checks passed'
