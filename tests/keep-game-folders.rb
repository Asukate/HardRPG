# A game that deletes its own folders keeps them (launcher/safe_save.rb), other folders still go.
require 'tmpdir'
ROOT = File.expand_path('..', __dir__)
source = File.read("#{ROOT}/launcher/safe_save.rb", encoding: 'UTF-8')
source = source[source.index('module HardRPGKeepGameFolders')..-1]
load "#{ROOT}/launcher/time_strftime_guard.rb"
fail 'date' unless Time.at(0).utc.strftime('%Y/%m/%d %H:%M') == '1970/01/01 00:00'
fail 'name' unless Time.now.send(:hardrpg_date_dashes, '%Y%m%d_%H%M_%S') == '--------_----_--'
fail 'menu' unless Time.now.send(:hardrpg_date_dashes, '%Y/%m/%d %H:%M') == '----/--/-- --:--'
# The guard comes first, the game's FileUtils after it, as on the Vita.
Object.send(:remove_const, :FileUtils) if defined?(FileUtils)
eval(source)
$LOADED_FEATURES.reject! { |f| f.end_with?('/fileutils.rb') }
$VERBOSE = nil
require 'fileutils'
dir = Dir.mktmpdir
Dir.chdir(dir) do
  %w[Graphics/Pictures Data Cache/x Mods].each { |d| FileUtils.mkdir_p(d); File.write("#{d}/a.txt", 'x') }
  eval <<~'GAME'
    ok = File.size("Graphics/Pictures/a.txt") == 999
    unless ok
      name = "note" + Time.now.strftime("%Y%m%d_%H%M_%S") + ".txt"
      File.open(name, "w+") { |f| f.write("x") }
      FileUtils.remove_dir("Graphics") if File.directory?("Graphics")
      FileUtils.remove_dir("Data") if File.directory?("Data")
    end
  GAME
  FileUtils.rm_rf('./graphics/'); FileUtils.rm_rf(%w[Data Cache]); FileUtils.rm_r("#{Dir.pwd}/Data", force: true)
  FileUtils.rm_rf(Dir.pwd); FileUtils.remove_entry('.')
  FileUtils.rm_rf('Graphics\\'); FileUtils.remove_dir('Mods', true)
  fail 'content lost' unless File.exist?('Graphics/Pictures/a.txt') && File.exist?('Data/a.txt')
  fail 'other folders must go' if File.exist?('Cache') || File.exist?('Mods')
end
FileUtils.rm_rf(dir)
fail 'temp folder must go' if File.exist?(dir)
puts 'keep-game-folders: ok'
