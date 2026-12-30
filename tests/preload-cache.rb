# The packaged helper scripts are kept compiled between starts (binding-mri.cpp ScriptCache::helpers).
# Their binary form must come back as the very same instructions, and none may use what only a
# script run from its text has.
root = File.expand_path('..', __dir__)
list = File.read("#{root}/launcher/mkxp.json")[/"preloadScript": \[(.*?)\]/m, 1].scan(/"([^"]+)"/).flatten
raise 'no helper scripts' if list.empty?
list.each do |name|
  raise "#{name}: only app0:/ scripts are kept" unless name.start_with?('app0:/')
  text = File.read("#{root}/launcher/#{name.delete_prefix('app0:/')}", encoding: 'UTF-8')
  raise "#{name}: uses __END__" if text.match?(/^__END__$/)
  a = RubyVM::InstructionSequence.compile(text, name)
  b = RubyVM::InstructionSequence.load_from_binary(a.to_binary)
  raise "#{name}: differs after loading" unless a.disasm == b.disasm && b.path == name
end
src = File.read("#{root}/binding/binding-mri.cpp")
raise 'preload not cached' unless src.include?('runCustomScript(*i, true)') && src.include?('ScriptCache::helpers.save();')
puts "helper script cache checks passed (#{list.size} scripts)"
