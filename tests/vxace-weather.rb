# Weather particles in one native call (issue 104, HardRPGWeather): the same particles, frame by
# frame, as the scripts' own update, with the same random numbers. weather_fall is done here in Ruby
# as binding/native-events.cpp does it.
src = File.read(File.expand_path('../launcher/native_events.rb', __dir__), encoding: 'UTF-8')
eval("module HardRPGNative\n#{src[/  module Norm.*?\n  end\n/m]}\nend")
eval(src[/^module HardRPGKnownMethods.*?\n^end\n/m])
module Graphics; def self.update; end; def self.width; 544; end; def self.height; 416; end; end
module Kernel; private def rgss_main; end; end
$RGSS_SCRIPTS = []
$hardrpg_vxace_scan_cache = File::NULL + '-none'
require_relative '../launcher/vxace_map_speedups'

# Struct accessors have no source location, like the engine's own.
Sprite = Struct.new(:bitmap, :x, :y, :ox, :oy, :raw_opacity, :zoom_x, :zoom_y) do
  def initialize(*) super(nil, 0, 0, 0, 0, 255, 1.0, 1.0) end
end
Sprite.class_eval do
  native = instance_method(:raw_opacity=)
  define_method(:opacity=) { |v| native.bind(self).call(v.clamp(0, 255)) }
  alias_method :opacity, :raw_opacity
end
module HardRPGNative
  def self.weather_fall(sprites, bitmaps, pick, dx, dy, fade, ox, oy)
    n = pick || 0
    sprites.each do |s|
      b = bitmaps
      if bitmaps.is_a?(Array)
        n = 0 if n >= bitmaps.size
        b = bitmaps[pick ? n : rand(bitmaps.size)]
        n += 1
      end
      s.bitmap = b
      s.x += dx; s.y += dy; s.ox = ox; s.oy = oy; s.opacity -= fade
      yield s if s.opacity < 64
    end
    n
  end
end

def check(label, ok) raise "#{label} failed" unless ok end

STOCK = File.read(File.expand_path('fixtures/vxace-weather-stock.rb', __dir__), encoding: 'UTF-8')
PRISM = File.read(File.expand_path('fixtures/vxace-weather-prism.rb', __dir__), encoding: 'UTF-8')

def load_game(*sections)
  Object.send(:remove_const, :Spriteset_Weather) if Object.const_defined?(:Spriteset_Weather)
  $RGSS_SCRIPTS = sections.map.with_index { |t, i| [i, "s#{i}", '', t] }
  sections.each_with_index { |t, i| eval(t, TOPLEVEL_BINDING, "{%04d}" % i, 1) }
  HardRPGWeather.instance_variable_set(:@status, nil)
  HardRPGVXAceScanCache.instance_variable_set(:@data, {})
end

def run(type, frames)
  srand(42)
  w = Spriteset_Weather.new
  w.type = type; w.power = 30
  (0...frames).map do |f|
    w.ox = f / 3; w.oy = f * 0.5
    w.update
    w.instance_variable_get(:@sprites).map(&:to_a) << w.instance_variable_get(:@screen_updates)
  end << rand(1 << 30)
end

# Sprite's own opacity accessors are defined in Ruby here; the engine's are native.
HardRPGWeather.const_get(:NATIVE)
HardRPGWeather.send(:remove_const, :NATIVE)
HardRPGWeather::NATIVE = %i[bitmap x y].freeze

{ [STOCK] => [%i[rain storm snow none], 'on'],
  [STOCK, PRISM] => [%i[rain storm snow cpr1 cpr2 cpr3 cpr4 cpr5 cpr6 none], 'on (prism)'] }.each do |game, (types, want)|
  load_game(*game)
  before = types.map { |t| run(t, 90) }
  check("status #{HardRPGWeather.status} -> #{want}", HardRPGWeather.install == want)
  types.each_with_index { |t, i| check("#{want}: #{t}", run(t, 90) == before[i]) }
end
load_game(STOCK, "class Spriteset_Weather\n  def update_sprite_rain(sprite)\n    sprite.y += 9\n  end\nend\n")
check('a game with its own rain keeps it', HardRPGWeather.install == 'off (custom weather)')
load_game(STOCK, "class Spriteset_Weather\n  alias x update_sprite\n  def update_sprite(sprite)\n    x(sprite)\n  end\nend\n")
check('an unknown wrapper keeps the script', HardRPGWeather.install == 'off (custom weather)')
puts 'PASS: rain, storm, snow and the prism types match the scripts for 90 frames, random numbers included'
