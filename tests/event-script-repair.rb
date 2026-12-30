# Check the event-script quote repair and the unreadable-escape fallback in
# launcher/rgss_extensions.rb against the stock VX Ace Game_Interpreter and
# Window_Base code, with the broken lines of Demoness Litty's English patch
# (issue 54). Usage: ruby tests/event-script-repair.rb

class MiniFFI
  def initialize(*) = nil
  def call(*) = 0
end
Win32API = MiniFFI
module Graphics
  def self.width = 544
  def self.height = 416
end
module Audio; end
require_relative '../launcher/rgss_extensions'

def check(label, expected, actual)
  raise "#{label}: expected #{expected.inspect}, got #{actual.inspect}" unless expected == actual
end

module RPG
  class EventCommand
    attr_accessor :code, :indent, :parameters
    def initialize(code = 0, indent = 0, parameters = [])
      @code, @indent, @parameters = code, indent, parameters
    end
  end
end

# Stock VX Ace (RGSS3) script command and escape parsing.
class Game_Interpreter
  attr_accessor :list, :index
  def next_event_code = @list[@index + 1].code
  def command_355
    script = @list[@index].parameters[0] + "\n"
    while next_event_code == 655
      @index += 1
      script += @list[@index].parameters[0] + "\n"
    end
    eval(script)
  end
end

class Window_Base
  def obtain_escape_code(text)
    text.slice!(/^[\$\.\|\^!><\{\}\\]|^[A-Z]+/i)
  end
  def process_escape_character(code, text, pos)
    case code.upcase
    when 'C' then :color
    end
  end
  # The stock character loop, returning the drawn characters.
  def draw(text)
    text = text.gsub(/\\/) { "\e" }
    drawn = +''
    until text.empty?
      c = text.slice!(0, 1)
      if c == "\e" then process_escape_character(obtain_escape_code(text), text, nil)
      else drawn << c
      end
    end
    drawn
  end
end
class Window_Message < Window_Base
  def process_escape_character(code, text, pos)
    case code.upcase
    when '>' then :fast
    else super
    end
  end
end

def script_list(*lines)
  cmds = lines.each_with_index.map { |line, i| RPG::EventCommand.new(i.zero? ? 355 : 655, 0, [line]) }
  cmds + [RPG::EventCommand.new(0, 0, [])]
end

def run(list)
  interp = Game_Interpreter.new
  interp.list = list
  interp.index = 0
  interp.command_355
  interp
end

# Without the hooks: the errors of the issue, as on Windows.
broken = script_list('$wrkword = ', '"\e> [Uncle]', '\e> Splat!')
begin
  run(broken)
  raise 'unrepaired script ran'
rescue SyntaxError => e
  check('stock error', true, e.message.include?('unterminated'))
end
begin
  Window_Message.new.draw("\\> But\n\\ >Having")
  raise 'unreadable escape drew'
rescue NoMethodError => e
  check('stock escape error', true, e.message.include?('upcase'))
end

HardRPGCompat.run
HardRPGCompat.run # a second pass changes nothing
check('interpreter hooked once', false, HardRPGCompat.wrap(Game_Interpreter, :command_355) { raise 'rewrapped' })

# 1. Closing quote lost at the end (CE256, the NPC of save 2).
interp = run(broken)
check('closing quote', "\e> [Uncle]\n\e> Splat!", $wrkword)
check('index after the script', 2, interp.index)
check('event text repaired', '\e> Splat!"', broken[2].parameters[0])
run(broken) # the repaired event runs as a plain eval
check('second run', "\e> [Uncle]\n\e> Splat!", $wrkword)

# Closing quote before the `end` of an if (CE258).
$game_variables = [0, 4]
run(script_list('if $game_variables[1] == 4', '$wrkword = ', '"\e> Hi', '\e> there', 'end'))
check('quote before end', "\e> Hi\n\e> there", $wrkword)

# Quote lost on one of several assignments (CE62).
run(script_list('$wrk1="Slow"', '$wrk3="Climaxing', '$wrk5="End"'))
check('middle line', %w[Climaxing End], [$wrk3, $wrk5])

# 2. Opening quote lost (CE259).
run(script_list('$wrkword = ', '\e>【Soldier】', '\e> Please be careful!'))
check('opening quote', "\e>【Soldier】\n\e> Please be careful!", $wrkword)

# 3. Quote lost inside a line (CE283).
run(script_list('seikou=$game_variables[1].to_s', '$wrkword4 = "Continue! (Rate)+seikou+"％)"'))
check('inside a line', 'Continue! (Rate)4％)', $wrkword4)

# Other syntax errors and errors raised by the script itself still stop the game.
begin
  run(script_list('foo(', 'bar'))
  raise 'unrepairable script ran'
rescue SyntaxError
end
begin
  run(script_list('eval("\\"oops")'))
  raise 'nested syntax error swallowed'
rescue SyntaxError
end

# The unreadable escape is dropped; the rest draws as text and real codes still work.
check('escape fallback', " But\n >Having", Window_Message.new.draw("\\> But\n\\ >Having"))
check('known code untouched', :fast, Window_Message.new.process_escape_character(Window_Base.new.obtain_escape_code('>'), '', nil))

# A later script section aliases obtain_escape_code and wraps it again (ATS and
# Yea Message System in Weird and Unfortunate Things, issue 66). The wrapper
# must be an alias on the class, not a prepend: an alias captured from a
# prepended module re-enters through super until SystemStackError.
class Window_Base
  alias maatspf_obtainesccode_2jk3 obtain_escape_code
  def obtain_escape_code(*args, &block)
    code = maatspf_obtainesccode_2jk3(*args, &block)
    code.nil? ? '' : code
  end
end
HardRPGCompat.run
check('aliased escape override', " But\n >Having", Window_Message.new.draw("\\> But\n\\ >Having"))
check('known code after alias', :fast,
      Window_Message.new.process_escape_character(Window_Base.new.obtain_escape_code('>'), '', nil))

# The same for command_355: a later section aliases it and calls the alias
# from its replacement. The repair still runs inside the game's chain.
class Game_Interpreter
  alias game_command_355 command_355
  def command_355
    @game_hook = true
    game_command_355
  end
end
HardRPGCompat.run
interp = run(script_list('$wrkword = ', '"\e> Alias', '\e> chain'))
check('aliased command_355', ["\e> Alias\n\e> chain", true], [$wrkword, interp.instance_variable_get(:@game_hook)])

# A later section replaces the method with a plain def (N.P.C. Dreams'
# preset bug fixes redefine obtain_escape_code): the fallback is wrapped
# around the new method on the next run, once.
class Window_Base
  def obtain_escape_code(text)
    text.slice!(/^[\$\.\|\^!><\{\}\\]|^[A-Z]+/i)
  end
end
HardRPGCompat.run
HardRPGCompat.run
check('redefined escape wrapped again', " But\n >Having", Window_Message.new.draw("\\> But\n\\ >Having"))
check('wrapped once after redefinition', false, HardRPGCompat.wrap(Window_Base, :obtain_escape_code) { raise 'rewrapped' })

puts 'event-script-repair: ok'
