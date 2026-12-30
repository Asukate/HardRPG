# HardRPGOffscreenSprites' add-on support: the wrappers around the default update are followed from the
# outside in, and one text that is not exactly a known add-on's keeps the skip off.
src = File.read(File.expand_path('../launcher/native_events.rb', __dir__), encoding: 'UTF-8')
eval("module HardRPGNative\n#{src[/  module Norm.*?\n  end\n/m]}\nend")
eval(src[/^module HardRPGKnownMethods.*?\n^end\n/m])
module Graphics; def self.update; end; def self.width = 544; def self.height = 416; end
module Kernel; private def rgss_main; end; end
$RGSS_SCRIPTS = []
$hardrpg_vxace_scan_cache = File::NULL
require_relative '../launcher/vxace_map_speedups'
O = HardRPGOffscreenSprites

def check(label, ok)
  raise "#{label} failed" unless ok
end

# Stand-ins with the shape of the real add-ons (their texts belong to their authors).
POP = "class Game_CharacterBase\n  attr_accessor :pop_id\nend\nclass Sprite_Character\n  alias pop_update update\n  def update\n    update_pop\n    pop_update\n  end\n" \
      "  alias pop_setup setup_new_effect\n  def setup_new_effect\n    pop_setup\n    @x = 1\n  end\n  def update_pop\n    @p = 1\n  end\nend\n"
LIT = "class Game_CharacterBase\n  attr_reader :lit\nend\nclass Sprite_Character\n  alias lit_update update\n  def update\n    lit_update\n    update_lit\n  end\n  def update_lit\n    @l = 1\n  end\nend\n"
dig = ->(text, name) { HardRPGKnownMethods.digest(HardRPGNative::Norm.methods(text)["Sprite_Character##{name}"][0]) }
addons = {
  'pop' => { 'update' => [dig[POP, 'update'], 'pop_update'], 'setup_new_effect' => [dig[POP, 'setup_new_effect'], 'pop_setup'],
             helpers: { 'update_pop' => dig[POP, 'update_pop'] }, readers: %w[pop_id] },
  'lit' => { 'update' => [dig[LIT, 'update'], 'lit_update'], helpers: { 'update_lit' => dig[LIT, 'update_lit'] }, readers: %w[lit] }
}
O.send(:remove_const, :ADDONS)
O.const_set(:ADDONS, addons)
# On the Vita the default methods are native; here they are the ones this file defines.
def O.native_default?(um, _) = um.source_location[0] == __FILE__

# The add-ons' names for one game's scripts, loaded in order.
run = lambda do |*texts|
  %i[Sprite_Character Game_Event Game_CharacterBase].each { |c| Object.send(:remove_const, c) if Object.const_defined?(c) }
  O.instance_variable_set(:@addon_parsed, nil)
  eval("class Game_CharacterBase; end\nclass Game_Event < Game_CharacterBase; end\n" \
       "class Sprite_Character\n  def update; end\n  def setup_new_effect; end\nend", TOPLEVEL_BINDING, __FILE__, 1)
  $RGSS_SCRIPTS = texts.each_with_index.map { |t, i| [i, "s#{i}", '', t] }
  texts.each_with_index { |t, i| eval(t, TOPLEVEL_BINDING, format('{%04d}', i), 1) }
  (O.addon_chain || [])[0]
end
check('one add-on', run[POP] == %w[pop])
check('two, either order', run[POP, LIT].sort == %w[lit pop] && run[LIT, POP].sort == %w[lit pop])
check('no add-on', run[] == nil)
check('a changed wrapper', run[POP.sub("    update_pop\n", "    update_pop\n    @y = 2\n")].nil?)
check('a changed helper', run[POP, "class Sprite_Character\n  def update_pop\n    @p = 2\n  end\nend\n"].nil?)
check('an unknown wrapper between', run[POP, "class Sprite_Character\n  alias z update\n  def update\n    z\n    @y = 1\n  end\nend\n", LIT].nil?)
check('an unknown setup wrapper', run[LIT, "class Sprite_Character\n  alias z setup_new_effect\n  def setup_new_effect\n    z\n    @y = 1\n  end\nend\n"].nil?)
check('a reader that computes', run[POP, "class Game_Event\n  def pop_id\n    3\n  end\nend\n"].nil?)
puts 'add-on parking checks passed'
