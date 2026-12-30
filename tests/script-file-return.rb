# launcher/legacy_ruby_compat.rb: a `return` in an event block of a loose script file leaves the block,
# as in Ruby 1.8, although the loader's method (which evaluates the main loop too) is still running.
# The engine's eval is C++ (binding-mri.cpp, legacyKernelEval); the same redirect stands in for it here.
module Kernel
  alias_method :__hardrpg_eval, :eval
end
require_relative '../launcher/legacy_ruby_compat'
$handlers = []
$log = []
def load_files(files, redirect)
  files.each do |name, code|
    redirect ? __hardrpg_eval_script_file(code, name) : eval(code, nil, name)
  end
  $log << :loader_done
end
class Sprite; def x; 7; end; end # an engine class that the files extend
FILES = {
  '000_Classes.rb' => "class Sprite; alias old_x x; def x; old_x + 1; end; end\nmodule Graphics; WIDTH = 5; end\nclass NewOne; end\nCONST = 3\n$loc = 1",
  '001_Event.rb' => "$handlers << proc { |x| return :left if x == 1; :stayed }\ndef from_file; __FILE__; end\nFROM_FILE = self",
  '999_Main.rb' => "$log << $handlers[0].call(1) << $handlers[0].call(2) << from_file << FROM_FILE.equal?(self) << :main_done"
}
load_files(FILES, false)
abort "FAIL: the case the fix is for is gone: #{$log}" unless $log.empty?
$handlers.clear
%i[FROM_FILE NewOne CONST].each { |c| Object.send(:remove_const, c) }
Object.send(:remove_const, :Graphics)
class Sprite; undef x; def x; 7; end; end
load_files(FILES, true)
want = [:left, :stayed, '001_Event.rb', true, :main_done, :loader_done]
abort "FAIL: #{$log.inspect}" unless $log == want
abort "FAIL: classes went elsewhere" unless Sprite.new.x == 8 && Sprite.name == 'Sprite' && NewOne.name == 'NewOne' &&
  Graphics.name == 'Graphics' && Object.const_source_location(:CONST) && nil.send(:from_file) == '001_Event.rb' &&
  !Kernel.const_defined?(:NewOne, false) && Object.instance_method(:from_file).owner == Object
puts 'script-file-return: ok'
