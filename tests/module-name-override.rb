# Issue 78 (The Deed, The Deed: Dynasty): the games' Steam scripts give their Achievements module a
# one-argument name method (module_function def name(achievement_symbol)) and then reopen the module.
# The launcher must read class and module names with Module#name itself, never through the game's
# own self.name. Usage: ruby tests/module-name-override.rb

def check(label, ok)
  raise "#{label} failed" unless ok
end

require_relative '../launcher/json_natives'

installed = []
HardRPGJsonNatives.singleton_class.send(:define_method, :install) { |mod| installed << mod }

# The Deed's script_steam_achievements_base, trimmed.
module Achievements
  module_function

  def name(achievement_symbol)
    "ACH_#{achievement_symbol.to_s.upcase}"
  end
end

# script_steam_polling reopens the module: before the fix the :class TracePoint called
# Achievements.name with no argument here and the game closed with ArgumentError.
module Achievements
  STEAM_CALLBACK_POLLING_WAIT = 20
end
check('Achievements reopened', Achievements::STEAM_CALLBACK_POLLING_WAIT == 20)
check('game name method kept', Achievements.name(:boss) == 'ACH_BOSS')
check('Achievements not taken for JSON', installed.empty?)

# A game JSON module with its own self.name is still found by its real name.
module JSON
  def self.name(*) = 'not json'
end
check('JSON found', installed == [JSON])

# A class whose self.name returns something else is not taken for JSON either.
class Fake
  def self.name = 'JSON'
end
class Fake; end
check('fake JSON skipped', installed == [JSON])

# The map speedups' name helper.
module Graphics; def self.update; end; end
module Kernel; private def rgss_main; end; end
$RGSS_SCRIPTS = []
require_relative '../launcher/vxace_map_speedups'
check('helper on override', HardRPGModuleName.of(Achievements) == 'Achievements')
check('helper on anonymous', HardRPGModuleName.of(Module.new).nil?)

puts 'Module name override checks passed'
