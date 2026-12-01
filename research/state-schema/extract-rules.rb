#!/usr/bin/env ruby
# SPDX-License-Identifier: BSD-2-Clause
#
# Print the rules file the state schema design gives: the prolog block of
# section 5.8 of docs/design-state-schema.md, which is to become
# tools/gen/state.dl. check-rules.rb and time-rules.rb run what it prints.
#
# Usage: ruby extract-rules.rb DESIGN.md > rules.dl

path = ARGV.fetch(0) { abort("usage: extract-rules.rb DESIGN.md") }
text = File.read(path)
section = text[/^### 5\.8 The rules\n.*?(?=^### )/m] or
  abort("extract-rules: #{path} has no section 5.8, The rules")
block = section[/^```prolog\n(.*?)^```\n/m, 1] or
  abort("extract-rules: section 5.8 of #{path} has no prolog block")
print(block)
