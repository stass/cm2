#!/usr/bin/env ruby
# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# analyze.rb: where cm2-bench spends host time in one Time Profiler
# recording of the packed engine (docs/host-measurements.md section 21).
#
# usage: ruby research/arrayprof/analyze.rb [-s] [-n ns] [-a function]
#            export.xml
#
#   export.xml   the time-profile table of an xctrace recording of
#                cm2-bench, as xprofile.sh exports it
#   -n ns        the run's nanoseconds per bundle: also print the split
#                between issue and execution, and each category in ns
#   -s           also print each category's leaf lines and the most
#                frequent stack prefixes
#   -a function  also print the leaf addresses of the function's own
#                samples, unslid (the cm2-bench image's load address
#                taken away and 0x100000000 added), to match against
#                objdump -d of the same binary
#
# It keeps the samples of running threads, drops those of the machine's
# setup (any stack through open_bench: creation, the fill and the
# workload's start) and counts apart those of the bench's own bundle
# generator, which runs outside the timed spans. Each other sample goes
# to the category of the first frame, from the leaf toward the root,
# whose function RULES names; inlined frames count as frames. The memory
# primitives (SKIP) defer to their caller, and where the frame walk lost
# the primitive's caller (its next frame is the caller's caller),
# LOST_CALLER names the copy that frame reaches. Percentages are of the
# timed samples. It prints to standard output and writes nothing else;
# names and paths from the export are printed as printable ASCII.
#
# The export is read by a small tokenizer for the XML xctrace writes:
# elements, quoted attributes, text, comments, the declaration and
# entities. An element with an "id" attribute is kept by its id, and an
# element with a "ref" attribute stands for the earlier element of that
# id. Each row must hold one weight, a count of nanoseconds in decimal
# digits, one thread state and one backtrace (or a sentinel for an empty
# one), and each frame a name. An
# export that is not well formed in these terms, or that holds no timed
# samples, ends the run with a one-line diagnostic on standard error and
# exit status 1, as does a usage error.

require "optparse"

SKIP = %w[
  _platform_memmove _platform_memset _platform_bzero memmove memset
  bzero bcopy DYLD-STUB$$memmove DYLD-STUB$$bzero DYLD-STUB$$memset
  DYLD-STUB$$bcopy
].freeze

GENERATOR = "bench generator (untimed)"

RULES = [
  [GENERATOR, %w[next_lls lls_bundle record_bundle
    cm2_bundle_set_one_group instr_put advance_bit next_nop next_sections
    next_lils array_gen_next]],
  ["ECC and memory check", %w[check_loads check_chip_load stage_deviations
    packed_ecc ecc_check_read packed_row_deviation packed_row_may_deviate
    packed_row_may_deviate_op route_memory_check]],
  ["kernel: STORE carry/flag (store_flag)", %w[store_flag]],
  ["kernel: STORE sum/flip/select (compute_store_lanes)",
    %w[compute_store_lanes]],
  ["kernel: STORE flip skip test (flip_section)", %w[flip_section]],
  ["kernel: STORE global latch, cube select, lines (receive_store)",
    %w[receive_store section_all_ones array_chip_half]],
  ["kernel: LOADA/LOADB plane copies (bcopy)", %w[section_copy]],
  ["kernel: LOADA (receive_loada)", %w[receive_loada]],
  ["kernel: LOADB (receive_loadb)", %w[receive_loadb]],
  ["kernel: LOADI (receive_loadi)", %w[receive_loadi]],
  ["kernel: other ops", %w[receive_read receive_rug register_read
    register_words latch_cube drive_cube]],
  ["memory write (prepare, reserve, funnel)", %w[prepare_write
    prepare_row_write prepare_node_rows_write packed_memory_reserve
    packed_memory_write store_reserve_row range_lanes]],
  ["row lookup", %w[packed_row store_unit_committed check_row]],
  ["tracking: inferences, errors, coverage, written bits",
    %w[record_cycle_inferences array_cube_record_cycle
    array_store_writes_reserved_flag record_pending_errors
    raise_forced_parity_error finish_errors record_driver_inferences
    record_mask_inferences record_applied_marks record_used_provenance
    memory_rows_written section_memory_row cover written_set written_get
    packed_covered array_record array_record_selection
    cm2_inference_exercise pipeline_record trace_bundle
    array_write_may_deviate plane_load field_load]],
  ["step setup and section plumbing", %w[clear_step_errors
    packed_begin_step settle_row_parts take_back_queued_marks
    step_chips_alone section_begin array_range_chips packed_step_alone
    settle_instr_bus settle_global_lines array_section_range
    array_bundle_cycle array_step_section_latch receive_section
    element_write element_change element_after flag_words
    packed_table_expand array_chip_section array_section_blocks
    call_part_rows clear_light_inputs step_bus_by_bus]],
  ["engine commit (packed_commit, commit_element)", %w[packed_commit
    commit_element derive_flip_masks derive_pending]],
  ["driver commit (latches, parts, counters)", %w[commit_step
    next_latches next_router_pending array_cycle_edge hooked_parts
    discard_step]],
  ["execute_bundle and drain loop", %w[execute_bundle drain
    take_queue_head queue_entry]],
  ["issue: decode of the cycle", %w[decode_cycle decode_instr decode_parts
    board_decode opcode_variant bundle_fields_owners array_router_action
    instr_get instr_read_bits loads_cube_in memory_row_index
    cycle_decode_stop offer_stop add_action_parts array_decode
    writes_error_register]],
  ["issue: selection, grouping, chips-alone", %w[array_select
    selected_chip section_parts cm2_cycle_fields_equal latching_groups
    array_chips_alone array_cycle_chips_only array_lane_rules_open
    group_first_section array_section_action array_stop_precedes
    array_decode_bundle]],
  ["issue: marks", %w[array_bundle_marks part_code_kept array_action_stops
    cycle_idle action_inert add_queued_marks]],
  ["issue: acceptance and queue", %w[cm2_array_issue bundle_acceptable
    cm2_section_record_canonical cm2_bundle_groups_canonical
    array_clocked_valid issue]],
  ["bench loop", %w[timed_run run_workload cm2_host_monotonic_ns]]
].freeze

CATEGORY_OF = {}.tap do |map|
  RULES.each { |cat, names| names.each { |n| map[n] ||= cat } }
end.freeze

# The copy a memmove or memset reaches when its next frame is this one.
LOST_CALLER = {
  "packed_step_alone" => "kernel: LOADA/LOADB plane copies (bcopy)",
  "packed_commit" => "memory write (prepare, reserve, funnel)",
  "array_decode_bundle" => "issue: decode of the cycle"
}.freeze

# The tokens of the export: a declaration, a comment, a tag (its "/" if
# it closes, its name, its attributes, its "/" if it is empty), text, or
# a "<" that begins none of these, which is an error.
TOKEN = %r{<\?.*?\?>|<!--.*?-->|
  <(/?)([A-Za-z_][\w.:-]*)((?:\s+[\w.:-]+\s*=\s*(?:"[^"]*"|'[^']*'))*)\s*(/?)>|
  ([^<]+)|(<)}mx
ATTRIBUTE = /([\w.:-]+)\s*=\s*(?:"([^"]*)"|'([^']*)')/m
ENTITY = /&(?:(amp|lt|gt|quot|apos)|#(\d+)|#x(\h+));/
NAMED = { "amp" => "&", "lt" => "<", "gt" => ">", "quot" => "\"",
          "apos" => "'" }.freeze

# A malformed export: the message names what is wrong.
class ParseError < StandardError; end

# text with its entities replaced. A character reference must name a
# Unicode scalar value.
def unescape(text)
  text.gsub(ENTITY) do
    if Regexp.last_match(1)
      NAMED[Regexp.last_match(1)]
    else
      code = Regexp.last_match(2)&.to_i || Regexp.last_match(3).to_i(16)
      unless code.between?(0, 0x10ffff) && !code.between?(0xd800, 0xdfff)
        raise ParseError, "character reference #{code} out of range"
      end

      code.chr(Encoding::UTF_8)
    end
  end
end

# A string from the export as printable ASCII, any other character
# shown as "?", so that no byte of the input reaches the terminal.
def printable(text)
  text&.gsub(/[^\x20-\x7e]/, "?")
end

# The rows of an export as [weight in ms, frames leaf first]; a frame is
# { name:, line:, path:, addr:, load: }, load being the load address of
# the cm2-bench image when the frame lies in it. Raises ParseError when
# the export is not well formed: a stray "<", a close tag that does not
# match the open one, an element left open, a ref to no earlier id, a
# character reference out of range, bytes that are not UTF-8, a row
# without exactly one weight, thread state and backtrace or sentinel, a
# weight that is not a count of nanoseconds, or a frame without a name.
class Export
  attr_reader :rows

  def initialize(text)
    raise ParseError, "not UTF-8" unless text.valid_encoding?

    @by_id = {}
    @rows = []
    parse(text)
  end

  private

  def parse(text)
    stack = []
    text.scan(TOKEN) do |close, name, attrs, empty, chars, stray|
      raise ParseError, "a stray \"<\"" if stray

      if chars
        stack.last[:text] << unescape(chars) unless stack.empty?
      elsif name && close == "/"
        node = stack.pop
        raise ParseError, "</#{printable(name)}> closes no element" unless
          node && node[:name] == name

        finish(node)
      elsif name
        node = { name: name, attrs: attributes(attrs), children: [],
                 text: +"" }
        stack.last[:children] << node unless stack.empty?
        if empty == "/"
          finish(node)
        else
          stack.push(node)
        end
      end
    end
    raise ParseError, "<#{printable(stack.last[:name])}> left open" unless
      stack.empty?
  end

  def attributes(text)
    text.to_s.scan(ATTRIBUTE).to_h { |k, v1, v2| [k, unescape(v1 || v2)] }
  end

  def finish(node)
    @by_id[node[:attrs]["id"]] = node if node[:attrs]["id"]
    row(node) if node[:name] == "row"
  end

  def resolve(node)
    ref = node[:attrs]["ref"]
    return node unless ref

    @by_id.fetch(ref) do
      raise ParseError, "ref #{printable(ref)} names no earlier id"
    end
  end

  # A row is one sample: it must hold one weight, one thread state and
  # one backtrace, or the sentinel xctrace writes for an empty one. Only
  # a running thread's sample is kept.
  def row(node)
    parts = Hash.new { |h, k| h[k] = [] }
    node[:children].each do |c|
      c = resolve(c)
      case c[:name]
      when "weight" then parts[:weight] << weight_of(c[:text])
      when "tagged-backtrace", "backtrace" then parts[:frames] << frames_of(c)
      when "sentinel" then parts[:frames] << []
      when "thread-state" then parts[:state] << c[:text]
      end
    end
    %i[weight state frames].each do |k|
      next if parts[k].size == 1

      raise ParseError, "a row with #{parts[k].size} #{k} elements"
    end
    return unless parts[:state].first == "Running"

    @rows << [parts[:weight].first, parts[:frames].first]
  end

  # A weight in milliseconds, from its nanoseconds: decimal digits only,
  # at most 18 of them, so the count is finite and not negative.
  def weight_of(text)
    unless text.match?(/\A\d{1,18}\z/)
      raise ParseError, "a weight #{printable(text[0, 40]).inspect} is not " \
                        "a count of nanoseconds"
    end

    text.to_i / 1_000_000.0
  end

  def frames_of(backtrace)
    backtrace[:children].filter_map do |f|
      f = resolve(f)
      next unless f[:name] == "frame"

      raise ParseError, "a frame without a name" unless f[:attrs]["name"]

      frame = { name: printable(f[:attrs]["name"]),
                addr: printable(f[:attrs]["addr"]) }
      f[:children].each do |c|
        c = resolve(c)
        case c[:name]
        when "source"
          frame[:line] = printable(c[:attrs]["line"])
          c[:children].each do |p|
            p = resolve(p)
            if p[:name] == "path"
              frame[:path] = File.basename(printable(p[:text]))
            end
          end
        when "binary"
          if c[:attrs]["name"] == "cm2-bench"
            frame[:load] = c[:attrs]["load-addr"]&.to_i(16)
          end
        end
      end
      frame
    end
  end
end

def category(frames)
  if frames.size > 1 && SKIP.include?(frames[0][:name])
    lost = LOST_CALLER[frames[1][:name]]
    return lost if lost
  end
  frames.each do |f|
    next if SKIP.include?(f[:name])

    cat = CATEGORY_OF[f[:name]]
    return cat if cat
  end
  "other: #{frames.first && frames.first[:name]}"
end

def percent_line(value, timed, label)
  format("  %6.1f%%  %6.0f  %s", 100.0 * value / timed, value, label)
end

# End the run with message, whole, as printable ASCII on standard error.
def fail_with(message)
  abort(printable(message))
end

options = {}
parser = OptionParser.new do |o|
  o.banner = "usage: ruby #{$PROGRAM_NAME} [-s] [-n ns] " \
             "[-a function] export.xml"
  o.on("-s") { options[:stacks] = true }
  o.on("-n NS", Float) { |v| options[:ns] = v }
  o.on("-a FUNCTION") { |v| options[:addresses] = v }
end
begin
  parser.parse!
rescue OptionParser::ParseError => e
  fail_with("analyze.rb: #{e.message}")
end
fail_with(parser.banner) unless ARGV.size == 1

begin
  export = Export.new(File.read(ARGV[0], encoding: Encoding::UTF_8))
rescue ParseError, SystemCallError => e
  fail_with("analyze.rb: #{ARGV[0]}: #{e.message}")
end
setup, samples = export.rows.partition do |_, f|
  f.any? { |x| x[:name] == "open_bench" }
end
fail_with("analyze.rb: #{ARGV[0]}: no samples outside the setup") if
  samples.empty?

# The accumulators, each in milliseconds of samples: per category; per
# category, its leaf lines (leaf function and line, behind the memory
# primitive the sample was in, if any); per leaf function, memory
# primitives charged to their caller; per leaf function and source line;
# and per function on the stack, each sample counted once per function
# however often the function appears (inclusive time).
total = samples.sum(&:first)
cats = Hash.new(0.0)
cat_lines = Hash.new { |h, k| h[k] = Hash.new(0.0) }
leaf_fn = Hash.new(0.0)
leaf_line = Hash.new(0.0)
incl = Hash.new(0.0)
samples.each do |w, frames|
  cat = category(frames)
  cats[cat] += w
  leaf = frames.find { |f| !SKIP.include?(f[:name]) } || frames.first
  if leaf
    key = "#{leaf[:name]}:#{leaf[:line]}"
    key = "#{frames.first[:name]} < #{key}" unless frames.first.equal?(leaf)
    cat_lines[cat][key] += w
    leaf_fn[leaf[:name]] += w
    leaf_line["#{leaf[:name]} #{leaf[:path]}:#{leaf[:line]}"] += w
  end
  frames.map { |f| f[:name] }.uniq.each { |n| incl[n] += w }
end
timed = total - cats[GENERATOR]
fail_with("analyze.rb: #{ARGV[0]}: no timed samples") unless
  timed.positive?

printf("setup samples dropped: %.0f ms\n", setup.sum(&:first))
printf("samples: %.0f ms total, %.0f ms excluding the untimed generator\n",
       total, timed)
puts "\nCategories (percent of the timed samples):"
cats.sort_by { |_, v| -v }.each do |k, v|
  puts percent_line(v, timed, k) unless k == GENERATOR
end
printf("  (untimed generator: %.0f ms, %.1f%% of all samples)\n",
       cats[GENERATOR], 100.0 * cats[GENERATOR] / total)
puts "\nLeaf functions, memory primitives charged to their caller (top 40):"
leaf_fn.sort_by { |_, v| -v }.first(40).each do |k, v|
  puts percent_line(v, timed, k)
end
puts "\nLeaf lines (top 60):"
leaf_line.sort_by { |_, v| -v }.first(60).each do |k, v|
  puts percent_line(v, timed, k)
end
puts "\nInclusive (top 50):"
incl.sort_by { |_, v| -v }.first(50).each do |k, v|
  puts percent_line(v, timed, k)
end

if options[:addresses]
  # Inlined frames share the address of the function they sit in.
  hist = Hash.new(0.0)
  samples.each do |w, frames|
    leaf = frames.find { |f| !SKIP.include?(f[:name]) }
    next unless leaf && leaf[:addr] && leaf[:load]
    next unless frames.any? do |f|
      f[:addr] == leaf[:addr] && f[:name] == options[:addresses]
    end

    hist[leaf[:addr].to_i(16) - leaf[:load] + 0x100000000] += w
  end
  puts "\nLeaf addresses within #{printable(options[:addresses])} (unslid):"
  hist.sort.each { |a, w| printf("  0x%x %6.0f\n", a, w) }
end

if (ns = options[:ns])
  # Issue less the drains it runs: a full queue drains inside
  # cm2_array_issue(). The last drain of a timed run, by the observe after
  # the issues, lies outside it, so this undercounts issue by that drain's
  # share, at most a queue of 4,096 bundles in millions.
  issue_only = incl["cm2_array_issue"] - incl["drain"]
  puts "\nTop-level split at #{ns} ns per bundle (percent of timed, ns):"
  [["issue without drain", issue_only],
   ["  array_decode_bundle", incl["array_decode_bundle"]],
   ["    decode_cycle", incl["decode_cycle"]],
   ["    array_bundle_marks", incl["array_bundle_marks"]],
   ["  bundle_acceptable", incl["bundle_acceptable"]],
   ["  add_queued_marks", incl["add_queued_marks"]],
   ["execute (drain)", incl["drain"]],
   ["  step_chips_alone", incl["step_chips_alone"]],
   ["  step_bus_by_bus", incl["step_bus_by_bus"]],
   ["    receive_section", incl["receive_section"]],
   ["      receive_store", incl["receive_store"]],
   ["        compute_store_lanes", incl["compute_store_lanes"]],
   ["        flip_section", incl["flip_section"]],
   ["        store_flag", incl["store_flag"]],
   ["      receive_loada", incl["receive_loada"]],
   ["      receive_loadb", incl["receive_loadb"]],
   ["      receive_loadi", incl["receive_loadi"]],
   ["    prepare_write", incl["prepare_write"]],
   ["  record_driver_inferences", incl["record_driver_inferences"]],
   ["  commit_step", incl["commit_step"]],
   ["    packed_commit", incl["packed_commit"]],
   ["    packed_memory_write", incl["packed_memory_write"]]].each do |k, v|
    printf("  %-34s %6.1f%% %8.1f\n", k, 100.0 * v / timed, ns * v / timed)
  end
  puts "\nCategories in ns per bundle:"
  cats.sort_by { |_, v| -v }.each do |k, v|
    printf("  %8.1f  %s\n", ns * v / timed, k) unless k == GENERATOR
  end
end

if options[:stacks]
  puts "\nEach category's leaf lines (top 8):"
  cats.sort_by { |_, v| -v }.each do |k, v|
    printf("  %6.1f%%  %s\n", 100.0 * v / timed, k)
    cat_lines[k].sort_by { |_, x| -x }.first(8).each do |line, x|
      printf("            %6.1f%%  %s\n", 100.0 * x / timed, line)
    end
  end
  prefix = Hash.new(0.0)
  samples.each do |w, frames|
    key = frames.first(5).map { |f| "#{f[:name]}:#{f[:line]}" }.join(" < ")
    prefix[key] += w
  end
  puts "\nRaw stack prefixes, leaf first (top 70):"
  prefix.sort_by { |_, v| -v }.first(70).each do |k, v|
    puts percent_line(v, timed, k)
  end
end
