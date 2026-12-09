# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# qcow2 headers for the launcher's tests of the header checks and of
# cm2-launcher session-import's backing chains.

# The first 112 bytes qemu-img 11.1.2 (Homebrew, on the primary host)
# wrote for "qemu-img create -f qcow2 A.qcow2 64M"; "qemu-img convert -O
# qcow2" wrote the same bytes. Each file was 196,616 bytes.
CREATED_HEADER = [
  "514649fb00000003", "0000000000000000",
  "0000000000000010", "0000000004000000",
  "0000000000000001", "0000000000030000",
  "0000000000010000", "0000000100000000",
  "0000000000000000", "0000000000000000",
  "0000000000000000", "0000000000000000",
  "0000000400000070", "0000000000000000"
].join.then { |hex| [hex].pack("H*") }.freeze
FIXTURE_FILE_SIZE = 196_616

# The first 72 bytes qemu-img 11.1.2 wrote for "qemu-img create -f qcow2
# -o compat=0.10 A.qcow2 1M": a version 2 header, which ends where
# version 3 puts its feature fields and its length. The bytes after it
# were zeros, the extension that ends the list; the file was 196,616
# bytes.
V2_CREATED_HEADER = [
  "514649fb00000002", "0000000000000000",
  "0000000000000010", "0000000000100000",
  "0000000000000001", "0000000000030000",
  "0000000000010000", "0000000100000000",
  "0000000000000000"
].join.then { |hex| [hex].pack("H*") }.freeze

# Where qcow2_layer puts the backing name, as qemu-img 11.1.2 put the
# 22-byte name of an overlay it made, after the header and its
# extensions.
LAYER_BACKING_OFFSET = 0x210
LAYER_BYTES = 1024

# One layer of a backing chain, 1,024 bytes. Version 3 is CREATED_HEADER
# with incompatible as bytes 72-79; version 2 is V2_CREATED_HEADER, which
# has no feature fields, so incompatible must be 0. After the header, at
# byte 112 for version 3 and at byte 72 for version 2, comes a
# backing-format extension naming backing_format, when there is a backing
# name and a format, then the extension that ends the list; and the
# backing name, when given, at LAYER_BACKING_OFFSET. The extensions take
# at most 40 bytes.
def qcow2_layer(backing: nil, backing_format: "qcow2", incompatible: 0,
                version: 3)
  if version == 2
    raise ArgumentError, "a version 2 header has no feature bits" \
      unless incompatible.zero?

    layer = V2_CREATED_HEADER.dup.b
  else
    layer = CREATED_HEADER.dup.b
    layer[72, 8] = [incompatible].pack("Q>")
  end
  if backing && backing_format
    format = backing_format.b
    padded = format.ljust((format.bytesize + 7) & ~7, "\0")
    layer << [0xe279_2aca, format.bytesize].pack("NN") << padded
  end
  layer << ("\0" * 8)
  layer = layer.ljust(LAYER_BYTES, "\0")
  if backing
    name = backing.b
    layer[8, 8] = [LAYER_BACKING_OFFSET].pack("Q>")
    layer[16, 4] = [name.bytesize].pack("N")
    layer[LAYER_BACKING_OFFSET, name.bytesize] = name
  end
  layer
end
