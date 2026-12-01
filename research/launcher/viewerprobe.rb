# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# viewerprobe.rb: checks the Ruby facts the front-panel viewer's start
# rests on (docs/design-panel.md sections 6.8, 6.9, 14; host-measurements
# section 12).
#
# usage: ruby research/launcher/viewerprobe.rb
#
# It prints one line per check. It starts the interpreter it runs under
# (RbConfig.ruby) with an argument vector, never a shell, to see which
# libraries load under --disable-gems; it binds TCP sockets on 127.0.0.1
# only and closes everything it opens. It reads no file but Ruby's own
# securerandom.rb, which it hashes.
require "digest/sha2"
require "fcntl"
require "rbconfig"
require "securerandom"
require "socket"

def report(name, value)
  puts "#{name}: #{value}"
end

ruby = RbConfig.ruby
report("RbConfig.ruby", ruby)
report("RbConfig.ruby, real path", File.realpath(ruby))
report("RUBY_VERSION", RUBY_VERSION)

# 1. Libraries under --disable-gems, each in a fresh interpreter.
%w[socket json digest/sha2 securerandom fcntl rbconfig base64].each do |lib|
  pid = Process.spawn([ruby, ruby], "--disable-gems", "-e", "require #{lib.dump}",
                      in: File::NULL, out: File::NULL, err: File::NULL)
  _, status = Process.wait2(pid)
  report("--disable-gems require #{lib}", status.success? ? "loads" : "fails")
end

# 2. IO.pipe: close-on-exec on both ends; the write end is a pipe, write-only.
r, w = IO.pipe
[["read end", r], ["write end", w]].each do |name, io|
  cloexec = (io.fcntl(Fcntl::F_GETFD) & Fcntl::FD_CLOEXEC) != 0
  report("IO.pipe #{name} close-on-exec", cloexec)
end
report("IO.pipe write end File::Stat#pipe?", w.stat.pipe?)
access = w.fcntl(Fcntl::F_GETFL) & Fcntl::O_ACCMODE
report("IO.pipe write end O_ACCMODE is O_WRONLY", access == Fcntl::O_WRONLY)
r.close
w.close

# 3. TCPServer on 127.0.0.1, port 0: the port the system chose, and a
# second bind of the same port refused.
server = TCPServer.new("127.0.0.1", 0)
addr = server.addr
report("TCPServer#addr", addr.inspect)
port = addr[1]
begin
  TCPServer.new("127.0.0.1", port).close
  report("second bind of the same port", "accepted")
rescue SystemCallError => e
  report("second bind of the same port", e.class.name)
end
report("TCPServer close-on-exec",
       (server.fcntl(Fcntl::F_GETFD) & Fcntl::FD_CLOEXEC) != 0)
server.close

# 4. BasicSocket.for_fd on a socket pair's descriptor: its type.
a, b = UNIXSocket.pair
s = BasicSocket.for_fd(a.fileno)
s.autoclose = false
type = s.getsockopt(Socket::SOL_SOCKET, Socket::SO_TYPE).int
report("BasicSocket.for_fd SO_TYPE is SOCK_STREAM", type == Socket::SOCK_STREAM)
a.close
b.close

# 5. SecureRandom: the token's form and where its bytes come from.
token = SecureRandom.hex(16)
report("SecureRandom.hex(16) form", token.match?(/\A[0-9a-f]{32}\z/) ? "32 lowercase hex digits" : token.inspect)
file, line = SecureRandom.method(:gen_random).source_location
report("SecureRandom.gen_random source", "#{file}:#{line}")
report("securerandom.rb SHA-256", Digest::SHA256.file(file).hexdigest)
File.foreach(file).with_index(1) do |text, number|
  report("securerandom.rb line #{number}", text.strip) if text.include?("urandom")
end
