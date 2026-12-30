# Dates with a net under them (preload). Time#strftime once failed on the Vita
# ("wrong argument type" from garbage arguments, sometimes a crash), so every
# date was a row of dashes. With the Ruby of 0.8 all parts of a time and 27
# formats, one of them 2000 times, came out right on a real Vita (2026-12-28),
# and games get real dates again. Should formatting raise, the dashes come back.
class Time
  unless method_defined?(:hardrpg_strftime)
    alias_method :hardrpg_strftime, :strftime
    def strftime(fmt)
      hardrpg_strftime(fmt)
    rescue TypeError
      raise unless fmt.is_a?(String)
      hardrpg_date_dashes(fmt)
    end
  end

  # In the shape the game asked for: a date in a file name must not bring "/" or ":" (LonaRPG).
  def hardrpg_date_dashes(fmt)
    fmt.to_s.gsub(/%[-0^#_:]*\d*([A-Za-z%])/) do
      case $1
      when '%' then '%'
      when 'Y' then '----'
      when 'F' then '----------'
      when 'T', 'X' then '--:--:--'
      when 'R' then '--:--'
      when 'D', 'x' then '--/--/--'
      when 'c' then '----/--/-- --:--'
      when 'L', 'j' then '---'
      else '--'
      end
    end
  end
  private :hardrpg_date_dashes
end
