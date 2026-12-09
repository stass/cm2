# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# The tree the front-end tools run from: a source tree, or an installed
# copy of its tools in PREFIX/libexec/cm2 (design-frontend.md section
# 7.7). Every tool finds its files through its own real path; this
# module adds the three things that differ between the two: where the
# cm2-emu beside the tools is, where the shipped configurations are, and
# where the tree's revision comes from.

module Cm2fe
  module Tree
    # The tree this library is part of, four levels above lib/cm2fe/,
    # found through the library's real path (__dir__ resolves links).
    DIR = File.expand_path("../../../..", __dir__)

    # A bare configuration name, as -c takes it: lowercase letters, digits
    # and hyphens, no slash and no dot. Anything else is a path.
    CONFIG_NAME = /\A[a-z0-9][a-z0-9-]{0,63}\z/

    # PREFIX when dir is an installed copy, nil for a source tree. Only
    # make install writes a revision file, at the top of
    # PREFIX/libexec/cm2, so its presence is what makes a copy installed,
    # whatever the directories are called.
    def self.prefix(dir = DIR)
      return nil unless File.file?(File.join(dir, "revision"))

      File.expand_path("../..", dir)
    end

    # The cm2-emu beside the tools: PREFIX/bin/cm2-emu in an installed
    # copy, the default build's in a source tree. It may not exist.
    def self.emu_path(dir = DIR)
      root = prefix(dir)
      return File.join(root, "bin", "cm2-emu") if root

      File.join(dir, "build", "default", "bin", "cm2-emu")
    end

    # The directory of the shipped launcher configurations.
    def self.config_dir(dir = DIR)
      root = prefix(dir)
      return File.join(root, "share", "cm2", "conf") if root

      File.join(dir, "tools", "frontend", "conf")
    end

    # The file -c names: for a bare name, NAME.conf in config_dir;
    # anything else is a path, as given. The argument's bytes alone
    # decide, never what the current directory holds; they are matched
    # as bytes, so a path that is not valid UTF-8 is a path too.
    def self.config_path(argument, dir = DIR)
      return argument unless CONFIG_NAME.match?(argument.b)

      File.join(config_dir(dir), "#{argument}.conf")
    end

    # The file that holds an installed copy's revision, which make install
    # writes; nil for a source tree, whose revision git gives.
    def self.revision_file(dir = DIR)
      prefix(dir) ? File.join(dir, "revision") : nil
    end
  end
end
