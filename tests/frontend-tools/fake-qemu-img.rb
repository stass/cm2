# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# A fake qemu-img for the launcher's tests, loaded by a fake cm2-qemu
# installation's bin/qemu-img as fake-qemu.rb is by its
# bin/qemu-system-sparc. It writes the header qemu-img 11.1.2 wrote for
# "qemu-img create -f qcow2 A.qcow2 64M" (CREATED_HEADER of
# qcow2-layers.rb), with the virtual size it is asked for:
#
#   create -q -f qcow2 DISK SIZE    SIZE in MiB, "64M", or in bytes,
#                                   "67108864"
#   convert -q -O qcow2 json:NODE DISK
#                                   the source's virtual size, from the
#                                   header of the file NODE names; the
#                                   source is only read. NODE must be the
#                                   one form session-import may use, a
#                                   qcow2 node whose file is a "file"
#                                   node and whose backing is another
#                                   such node or null, and the chain must
#                                   be whole: each file's header names a
#                                   backing file but the last one's. Any
#                                   other source makes it exit 1
#
# Each invocation appends its arguments, as one JSON array, to qemu-img.log
# in the installation, so a test can tell whether it ran.
#
# The installation's share/cm2-qemu/fake-img-mode file, when it exists,
# changes that: "hang" writes its process ID to qemu-img.pid in the
# installation and sleeps until a signal ends it, "hang-ignore-term" does
# the same ignoring SIGTERM, "fail" exits 1 with a message.

require "json"

CREATED_HEADER = [
  0x51, 0x46, 0x49, 0xfb, 0x00, 0x00, 0x00, 0x03,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10,
  0x00, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00, 0x70,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
].pack("C*").freeze

def write_disk(path, virtual_size)
  header = CREATED_HEADER.dup
  header[24, 8] = [virtual_size].pack("Q>")
  File.open(path, File::CREAT | File::EXCL | File::WRONLY, 0o644) do |file|
    file.write(header)
    file.write("\0" * 400)
  end
end

# The files of a nested json: name, source first, or nil when the name has
# another form.
def chain_files(source)
  json = source.delete_prefix("json:")
  return nil if json == source

  node = JSON.parse(json)
  files = []
  while node
    return nil unless node.is_a?(Hash) && node["driver"] == "qcow2" &&
                      node.key?("backing")

    file = node["file"]
    return nil unless file.is_a?(Hash) && file["driver"] == "file" &&
                      file["filename"].is_a?(String)

    files << file["filename"]
    node = node["backing"]
  end
  files
end

File.write(File.join($fake_installation, "qemu-img.log"),
           "#{JSON.generate(ARGV)}\n", mode: "a")

mode_path = File.join($fake_installation, "share/cm2-qemu/fake-img-mode")
mode = File.exist?(mode_path) ? File.read(mode_path).strip : "normal"
Signal.trap("TERM", "IGNORE") if mode == "hang-ignore-term"
if mode.start_with?("hang")
  # The process ID tells a test that the hang has begun, and which process
  # to clean up after.
  File.write(File.join($fake_installation, "qemu-img.pid"), "#{Process.pid}\n")
  sleep
end
if mode == "fail"
  warn "qemu-img: fake failure"
  exit 1
end

case ARGV.first
when "create"
  size = ARGV[5]
  bytes = if size.end_with?("M")
            Integer(size.delete_suffix("M"), 10) << 20
          else
            Integer(size, 10)
          end
  write_disk(ARGV[4], bytes)
when "convert"
  source = ARGV[4].to_s
  files = chain_files(source)
  unless files
    warn "fake qemu-img: the source is not a chain of qcow2 nodes ending " \
         "in backing null: #{source}"
    exit 1
  end
  headers = files.map { |path| File.binread(path, 32) }
  backed = headers.map { |header| header.byteslice(8, 8).unpack1("Q>") != 0 }
  unless backed == [true] * (files.size - 1) + [false]
    warn "fake qemu-img: the chain does not end where its headers do: #{source}"
    exit 1
  end
  write_disk(ARGV[5], headers.first.byteslice(24, 8).unpack1("Q>"))
else
  warn "fake qemu-img: unknown command #{ARGV.first.inspect}"
  exit 1
end
exit 0
