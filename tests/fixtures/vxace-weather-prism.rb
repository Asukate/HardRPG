# update_sprite of Hoshigata's prism rain script, which the speedup compares (tests/vxace-weather.rb).
class Spriteset_Weather
  alias initialize_cpr initialize
  def initialize
    initialize_cpr
    @cpr_bitmap1, @cpr_bitmap2, @cpr_bitmap3, @cpr_bitmap4, @cpr_bitmap5 = :c1, :c2, :c3, :c4, :c5
  end
  alias update_sprite_cpr update_sprite
  def update_sprite(sprite)
    if !@type.to_s.include?("cpr")
      update_sprite_cpr(sprite)
      return
    else
      @ex_w_count = 0 if @ex_w_count == nil or @ex_w_count > 4
      case @type
      when :cpr1
        sprite.bitmap != @cpr_bitmap1 &&
        sprite.bitmap != @cpr_bitmap2 &&
        sprite.bitmap != @cpr_bitmap3 &&
        sprite.bitmap != @cpr_bitmap4 &&
        sprite.bitmap != @cpr_bitmap5
        if @ex_w_count == 0
          sprite.bitmap = @cpr_bitmap1
        elsif @ex_w_count == 1
          sprite.bitmap = @cpr_bitmap2
        elsif @ex_w_count == 2
          sprite.bitmap = @cpr_bitmap3
        elsif @ex_w_count == 3
          sprite.bitmap = @cpr_bitmap4
        elsif @ex_w_count == 4
          sprite.bitmap = @cpr_bitmap5
        end
        sprite.x -= 1
        sprite.y += 1
      when :cpr2
        case rand(5)
        when 0
          sprite.bitmap = @cpr_bitmap1
        when 1
          sprite.bitmap = @cpr_bitmap2
        when 2
          sprite.bitmap = @cpr_bitmap3
        when 3
          sprite.bitmap = @cpr_bitmap4
        when 4
          sprite.bitmap = @cpr_bitmap5
        end
        sprite.x -= 1
        sprite.y += 1
      when :cpr3
        sprite.bitmap != @cpr_bitmap1 &&
        sprite.bitmap != @cpr_bitmap2 &&
        sprite.bitmap != @cpr_bitmap3 &&
        sprite.bitmap != @cpr_bitmap4 &&
        sprite.bitmap != @cpr_bitmap5
        if @ex_w_count == 0
          sprite.bitmap = @cpr_bitmap1
        elsif @ex_w_count == 1
          sprite.bitmap = @cpr_bitmap2
        elsif @ex_w_count == 2
          sprite.bitmap = @cpr_bitmap3
        elsif @ex_w_count == 3
          sprite.bitmap = @cpr_bitmap4
        elsif @ex_w_count == 4
          sprite.bitmap = @cpr_bitmap5
        end
        sprite.x += 1
        sprite.y += 1
      when :cpr4
        case rand(5)
        when 0
          sprite.bitmap = @cpr_bitmap1
        when 1
          sprite.bitmap = @cpr_bitmap2
        when 2
          sprite.bitmap = @cpr_bitmap3
        when 3
          sprite.bitmap = @cpr_bitmap4
        when 4
          sprite.bitmap = @cpr_bitmap5
        end
        sprite.x += 1
        sprite.y += 1
      when :cpr5
        sprite.bitmap != @cpr_bitmap1 &&
        sprite.bitmap != @cpr_bitmap2 &&
        sprite.bitmap != @cpr_bitmap3 &&
        sprite.bitmap != @cpr_bitmap4 &&
        sprite.bitmap != @cpr_bitmap5
        if @ex_w_count == 0
          sprite.bitmap = @cpr_bitmap1
        elsif @ex_w_count == 1
          sprite.bitmap = @cpr_bitmap2
        elsif @ex_w_count == 2
          sprite.bitmap = @cpr_bitmap3
        elsif @ex_w_count == 3
          sprite.bitmap = @cpr_bitmap4
        elsif @ex_w_count == 4
          sprite.bitmap = @cpr_bitmap5
        end
        sprite.y += 1
      when :cpr6
        case rand(5)
        when 0
          sprite.bitmap = @cpr_bitmap1
        when 1
          sprite.bitmap = @cpr_bitmap2
        when 2
          sprite.bitmap = @cpr_bitmap3
        when 3
          sprite.bitmap = @cpr_bitmap4
        when 4
          sprite.bitmap = @cpr_bitmap5
        end
        sprite.y += 1
      end
      @ex_w_count += 1
      sprite.ox = @ox
      sprite.oy = @oy
      sprite.opacity -= 8
      x = sprite.x - @ox
      y = sprite.y - @oy
      if sprite.opacity < 64
        sprite.x = rand(800) - 100 + @ox
        sprite.y = rand(600) - 200 + @oy
        sprite.opacity = 255
        data = rand(50) * 0.01
        sprite.zoom_x = 0.5 + data
        sprite.zoom_y = 0.5 + data
      end
      create_new_particle(sprite) if sprite.opacity < 64
    end
  end
end
