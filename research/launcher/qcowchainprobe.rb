# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# qcowchainprobe.rb: what qemu-img does with the JSON names cm2-launcher
# session-import can give it. Builds, in SCRATCH, a three-level qcow2
# chain whose top names its backing file by an absolute path and whose
# middle names its own by a relative one, each level holding a 64 KiB
# pattern of its own, and an image with an external data file. Then:
#
# 1. converts the chain given as one JSON name, a qcow2 node per file
#    with nested backing nodes ending in null, and compares the copy with
#    the chain (qemu-img compare) and reads its header's backing name;
# 2. converts the data-file image given with "data-file": null, reads
#    the copy back, then moves the data file away and converts again;
# 3. converts a plain image given with "data-file" set to a node;
# 4. converts the chain with each file named /dev/fd/N, N a descriptor
#    the probe opened and the child inherits;
# 5. with those descriptors still open, moves the chain's three files
#    away and puts decoys, qcow2 images holding other patterns, at their
#    paths: the middle's absolute name, which the top's header holds, the
#    base's relative name, which the middle's holds, and the top's own
#    path. Converts the chain through the descriptors again and compares
#    the copy with step 1's, which step 1 found identical to the real
#    chain. As a control, converts the top alone through its descriptor
#    with its backing left to its header, which reaches the decoys. Then
#    makes the decoys unreadable (mode 0000) and does both again, so a
#    convert that opened a header-named path would fail.
#
# Scratch measurement for docs/host-measurements.md section 13, for
# docs/design-frontend.md 7.1 and 10.6; outside the build and make check.
#
#   ruby research/launcher/qcowchainprobe.rb QEMU_IMG QEMU_IO SCRATCH
#
# QEMU_IMG and QEMU_IO are qemu-img and qemu-io; SCRATCH an empty
# directory. Every child is started with an argument vector and a closed
# standard input, and killed by its process ID after 60 s. Prints one
# line per step.

require "json"
require "open3"

qemu_img, qemu_io, scratch = ARGV
unless qemu_img && qemu_io && scratch
  abort "usage: ruby qcowchainprobe.rb QEMU_IMG QEMU_IO SCRATCH"
end
scratch = File.realpath(scratch)
abort "#{scratch} is not empty" unless Dir.empty?(scratch)

LIMIT_S = 60

# Run program with args and the descriptors in redirects, bounded.
# Returns [exit status, the last line of standard error or output].
def run(program, args, redirects = {})
  out_r, out_w = IO.pipe
  pid = Process.spawn([program, program], *args,
                      { in: :close, out: out_w, err: out_w }.merge(redirects))
  out_w.close
  reader = Thread.new { out_r.read }
  unless reader.join(LIMIT_S)
    Process.kill("KILL", pid)
    Process.waitpid(pid)
    return [:killed, ""]
  end
  _, status = Process.waitpid2(pid)
  [status.exitstatus, reader.value.lines.last.to_s.strip]
ensure
  out_r&.close
end

def node(filename, backing)
  { "driver" => "qcow2",
    "file" => { "driver" => "file", "filename" => filename },
    "backing" => backing }
end

def json_name(top)
  "json:#{JSON.generate(top)}"
end

Dir.chdir(scratch)
Dir.mkdir("a")
Dir.mkdir("b")
base = File.join(scratch, "b/base.qcow2")
mid = File.join(scratch, "a/mid.qcow2")
top = File.join(scratch, "top.qcow2")
data_image = File.join(scratch, "data.qcow2")
data_raw = File.join(scratch, "data.raw")
plain = File.join(scratch, "plain.qcow2")
steps = [
  [qemu_img, ["create", "-q", "-f", "qcow2", base, "4M"]],
  [qemu_io, ["-c", "write -P 0x41 0 64k", base]],
  [qemu_img, ["create", "-q", "-f", "qcow2", "-b", "../b/base.qcow2",
              "-F", "qcow2", mid]],
  [qemu_io, ["-c", "write -P 0x42 64k 64k", mid]],
  [qemu_img, ["create", "-q", "-f", "qcow2", "-b", mid, "-F", "qcow2", top]],
  [qemu_io, ["-c", "write -P 0x43 128k 64k", top]],
  [qemu_img, ["create", "-q", "-f", "qcow2", "-o", "data_file=#{data_raw}",
              data_image, "1M"]],
  [qemu_io, ["-c", "write -P 0x53 0 64k", data_image]],
  [qemu_img, ["create", "-q", "-f", "qcow2", plain, "1M"]]
]
steps.each do |program, args|
  status, last = run(program, args)
  abort "setup: #{File.basename(program)} #{args.first}: #{last}" \
    unless status.zero?
end

chain = node(top, node(mid, node(base, nil)))
status, last = run(qemu_img, ["convert", "-q", "-O", "qcow2",
                              json_name(chain), "copy1.qcow2"])
puts "1 convert nested chain: exit #{status} #{last}"
status, last = run(qemu_img, ["compare", top, "copy1.qcow2"])
puts "1 compare chain and copy: exit #{status} #{last}"
backing = File.binread("copy1.qcow2", 20).byteslice(8, 12).unpack("Q>N")
puts "1 copy's backing offset and size: #{backing.join(' ')}"

with_null = node(data_image, nil).merge("data-file" => nil)
status, last = run(qemu_img, ["convert", "-q", "-O", "qcow2",
                              json_name(with_null), "copy2.qcow2"])
puts "2 convert data-file null: exit #{status} #{last}"
status, last = run(qemu_io, ["-r", "-c", "read -P 0x53 0 64k",
                             "copy2.qcow2"])
puts "2 copy holds the data file's pattern: exit #{status} #{last}"
File.rename(data_raw, "#{data_raw}.moved")
status, last = run(qemu_img, ["convert", "-q", "-O", "qcow2",
                              json_name(with_null), "copy2b.qcow2"])
puts "2 convert data-file null, data file moved: exit #{status} #{last}"
File.rename("#{data_raw}.moved", data_raw)

pinned = node(plain, nil).merge(
  "data-file" => { "driver" => "file", "filename" => plain }
)
status, last = run(qemu_img, ["convert", "-q", "-O", "qcow2",
                              json_name(pinned), "copy3.qcow2"])
puts "3 convert plain image with data-file set: exit #{status} #{last}"

files = [top, mid, base].map { |path| File.open(path, "rb") }
by_fd = node("/dev/fd/#{files[0].fileno}",
             node("/dev/fd/#{files[1].fileno}",
                  node("/dev/fd/#{files[2].fileno}", nil)))
redirects = files.to_h { |file| [file.fileno, file] }
status, last = run(qemu_img, ["convert", "-q", "-O", "qcow2",
                              json_name(by_fd), "copy4.qcow2"], redirects)
puts "4 convert chain by /dev/fd: exit #{status} #{last}"
status, last = run(qemu_img, ["compare", top, "copy4.qcow2"])
puts "4 compare chain and copy: exit #{status} #{last}"

[top, mid, base].each { |path| File.rename(path, "#{path}.real") }
decoys = [
  [qemu_img, ["create", "-q", "-f", "qcow2", base, "4M"]],
  [qemu_io, ["-c", "write -P 0x61 0 192k", base]],
  [qemu_img, ["create", "-q", "-f", "qcow2", "-b", "../b/base.qcow2",
              "-F", "qcow2", mid]],
  [qemu_io, ["-c", "write -P 0x62 0 192k", mid]],
  [qemu_img, ["create", "-q", "-f", "qcow2", top, "4M"]],
  [qemu_io, ["-c", "write -P 0x63 0 192k", top]]
]
decoys.each do |program, args|
  status, last = run(program, args)
  abort "decoys: #{File.basename(program)} #{args.first}: #{last}" \
    unless status.zero?
end
top_by_fd = { "driver" => "qcow2",
              "file" => { "driver" => "file",
                          "filename" => "/dev/fd/#{files[0].fileno}" } }
[["decoys", "5"], ["unreadable decoys", "5b"]].each do |what, label|
  if label == "5b"
    [top, mid, base].each { |path| File.chmod(0o000, path) }
  end
  copy = "copy#{label}.qcow2"
  status, last = run(qemu_img, ["convert", "-q", "-O", "qcow2",
                                json_name(by_fd), copy], redirects)
  puts "#{label} convert chain by /dev/fd, #{what} at its paths: " \
       "exit #{status} #{last}"
  status, last = run(qemu_img, ["compare", "copy1.qcow2", copy])
  puts "#{label} compare that copy and step 1's: exit #{status} #{last}"
  control = "copy#{label}-control.qcow2"
  status, last = run(qemu_img, ["convert", "-q", "-O", "qcow2",
                                json_name(top_by_fd), control], redirects)
  puts "#{label} control, top by /dev/fd with its header's backing: " \
       "exit #{status} #{last}"
  next unless status.zero?

  status, last = run(qemu_img, ["compare", "copy1.qcow2", control])
  puts "#{label} compare the control's copy and step 1's: " \
       "exit #{status} #{last}"
end
files.each(&:close)
