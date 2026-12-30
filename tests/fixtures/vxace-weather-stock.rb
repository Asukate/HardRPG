# The default VX Ace weather methods the speedup compares (tests/vxace-weather.rb).
class Spriteset_Weather
  attr_accessor :type, :ox, :oy
  attr_reader :power
  def initialize
    @type = :none; @ox = @oy = 0; @power = 0; @sprites = []; @screen_updates = 0
    @rain_bitmap = :rain; @storm_bitmap = :storm; @snow_bitmap = :snow
  end
  def update_screen
    @screen_updates += 1
  end
  def add_sprite
    sprite = Sprite.new
    sprite.opacity = 0
    @sprites.push(sprite)
  end
  def power=(power)
    @power = power
    (@power * 10).times { add_sprite }
  end
  def update
    update_screen
    @sprites.each {|sprite| update_sprite(sprite) }
  end
  def update_sprite(sprite)
    sprite.ox = @ox
    sprite.oy = @oy
    case @type
    when :rain
      update_sprite_rain(sprite)
    when :storm
      update_sprite_storm(sprite)
    when :snow
      update_sprite_snow(sprite)
    end
    create_new_particle(sprite) if sprite.opacity < 64
  end
  def update_sprite_rain(sprite)
    sprite.bitmap = @rain_bitmap
    sprite.x -= 1
    sprite.y += 6
    sprite.opacity -= 12
  end
  def update_sprite_storm(sprite)
    sprite.bitmap = @storm_bitmap
    sprite.x -= 3
    sprite.y += 6
    sprite.opacity -= 12
  end
  def update_sprite_snow(sprite)
    sprite.bitmap = @snow_bitmap
    sprite.x -= 1
    sprite.y += 3
    sprite.opacity -= 12
  end
  def create_new_particle(sprite)
    sprite.x = rand(Graphics.width + 100) - 100 + @ox
    sprite.y = rand(Graphics.height + 200) - 200 + @oy
    sprite.opacity = 160 + rand(96)
  end
end
