#!/usr/bin/env ruby
require 'typelib'

# Allow 300MB on top of what the interpreter maps at startup. A recent Ruby
# reserves more than 300MB of address space before running a single line, so
# an absolute limit would fail without any leak.
baseline =
    if File.readable?('/proc/self/status')
        File.read('/proc/self/status')[/VmSize:\s+(\d+)/, 1].to_i * 1024
    else
        0
    end
Process.setrlimit(:AS, baseline + 300*1024**2)

registry = Typelib::CXXRegistry.new

double_vector_t = registry.create_container '/std/vector', '/double'
particle_t = registry.create_compound '/C' do |c|
  c.add 'f', double_vector_t
end
particle_vector_t = registry.create_container '/std/vector', particle_t

internal = particle_t.new(f: [0]*100_000)
10.times do |i|
  vector = particle_vector_t.new
  10.times do
      vector.push internal
  end
end
