# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# The check list shared by the front-end tools' tests, which load this file
# with require_relative, the path to the tools' library, and time_bound,
# which scales every wall-clock bound of the tests. Each test prints one
# line per check and exits 1 if any failed.

require_relative "../time-bounds"

LIBRARY_DIR = File.expand_path("../../tools/frontend/lib", __dir__)
TOOLS_DIR = File.expand_path("../../tools/frontend", __dir__)
$LOAD_PATH.unshift(LIBRARY_DIR)

$failures = 0

# Record one check: name the case, and on failure print what was expected
# and what happened.
def check(name, passed, detail = nil)
  puts "#{passed ? 'ok' : 'FAIL'}: #{name}"
  return if passed

  puts detail.to_s.gsub(/^/, "    ") if detail
  $failures += 1
end

# Run the block and return the exception of class error_class it raises,
# or nil when it raises nothing. Any other exception propagates.
def raised(error_class)
  yield
  nil
rescue error_class => e
  e
end

def finish(test_name)
  if $failures.zero?
    puts "#{test_name}: ok"
    exit 0
  end
  puts "#{test_name}: #{$failures} failed"
  exit 1
end
