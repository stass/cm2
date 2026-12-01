# TODO: the packed engine's fixed cost per bundle

Open work to bring the packed array engine's cost per bundle toward
budgets B1 and B2 and requirement N3
([design-array.md](design-array.md) §§12.1-12.3). One thread takes
about 255 to 270 ns per `array-lls` or `array-context` bundle at 8,192
processors, against B1's 60 ns and N3's 190, and 1.30 to 1.47 µs at
65,536, against B2's 190 ns ([host-measurements.md](host-measurements.md)
§24). About 212 ns of every bundle is fixed: decode at issue, the
step's bookkeeping and its tracking (§21). Four sections repeat most of
it. [design-array.md](design-array.md) §6.18 states the target, and the
steps below build it. This file is linked from
[TODO.md](../TODO.md); closed items are deleted.

## How each step lands

- *Measurement.* `cm2-bench` before and after, on `array-context`,
  `array-lls`, `array-flip`, `array-sections` and `array-nop` at 8,192
  and 65,536 processors, one shard: the median of five runs, one
  workload at a time on a quiet host, stating host, compiler, flags and
  load. The numbers go into a dated section of
  [host-measurements.md](host-measurements.md).
- *Success.* A step lands when `array-context` gains at least the lower
  end of its estimate at the size it targets, and no workload slows
  beyond the spread of its five runs. A step that gains less than the
  lower end but at least half of it lands only if it is still a net
  gain and keeps the code simple. A step that gains less than half the
  lower end is dropped, and §6.18 drops it with the measurement.
- *Tests.* While iterating, run the array suites alone (`test_array_*`,
  one fast-path set at a time through `CM2_TEST_FASTPATH_SET`). Run
  `make check`, `check-asan` and `check-ubsan` once per step, on its
  final tree.

## Medium

- **[Medium] Array: cut the packed engine's fixed cost per bundle**
  (`src/array/packed_engine.c`, `src/array/ref_engine.c`,
  `src/array/decode.c`, `src/array/array.c`; `docs/design-array.md`
  §§6.18, 11.2, 12.1). The rewrites inside the engines and the driver
  come first, because they add no fast path and so no harness set. The
  decode split, with the frozen configuration, and the per-part field
  masks follow. §7.2 and decision D35 require them whether or not the
  memo is built, so they land unconditionally. The memo comes last: it
  adds a fast path and a cache for an estimated 30 to 45 ns, so it
  waits for a measurement taken after the others, and only the memo is
  gated.
  The estimates are §12.1's (`array-context`, ns a bundle at 8,192 /
  65,536 processors).
  1. *Cycle-decided inferences in the driver* (`record_cycle_inferences()`
     moved from both engines into `array.c`, called by
     `record_driver_inferences()` once per clocked section,
     `request-write` included, and both engines' copies deleted): no gain
     is expected on one thread, so success is no workload slower. Tests:
     the cycle-decided-inferences case of §11.2, whose selection outcomes
     name the selected chip.
  2. *Class facts per bundle* (`decode.c` `class_facts()`; the entry
     forms of `array_section_action()`, `array_chips_action()`,
     `array_chips_alone()`, `array_parts_read_lanes()`,
     `array_cube_send_reads_lanes()` and `array_lane_rules_open()`; the
     chips' declaration of the cube pins
     (`array_chips_declare_bus()`) as the `cube_pins` fact; the marks
     from the facts; acceptance once per distinct record; the per-section
     walk kept as the marks' oracle): about 5 to 10 / 90 to 120, most of
     it on four sections, so `array-sections` and `array-nop` at 65,536
     show it. Tests: the class-facts case of §11.2, the marks' oracle
     over random bundles among them.
  3. *The decode split and the frozen configuration* (`decode.c`
     `decode_key()`, `decode_static()` and `bind_row()`, with
     `array_decode()` calling the last two in turn; `config_size` in
     `cm2_array_part_ops_t` and the array's frozen copies, charged at
     creation; SPRINT declaring `sizeof(sprint_config_t)`; decision
     D35). It lands unconditionally. No gain is expected, so success is
     no workload slower beyond the spread of its runs. Tests: the
     frozen-configuration case of §11.2; two records that differ only
     in MADDR reach each its own row, and only the reduced one records
     `memory-address-alias`; the differential suite.
  4. *Per-part field masks*: the item "Array: a part's decode still sees
     every cycle field" in [TODO.md](../TODO.md), done inside
     `decode_static()`. It lands unconditionally, as a correctness step
     whose cost is recorded with the step; with the memo, its copy runs
     on misses only.
  5. *The decode memo* (`array-decode-memo`; the table in `decode.c`;
     the generated `cm2_cycle_fields_hash()`; the counter
     `decode-hits`): about 30 to 45 / 30 to 45, and the stepped scan
     slots of `fe-idle-blink` and `fe-idle-scan`. Gate: after steps 1 to
     4, measure two things. Under `research/arrayprof/xprofile.sh`,
     measure what a hit would spare of `array-context`'s bundle at 8,192
     processors: `decode_cycle()`, whose profile share includes the
     cycle's clear, so the clear is counted once. With a microbenchmark
     in `research/arrayprof/`, measure what a hit costs: a hash, a
     comparison and the copy of one decoded cycle. Build the memo only
     if the first exceeds the second by 30 ns or more, the lower end of
     its estimate, as for every step; otherwise record the measurement
     here and drop the memo,
     and nothing else, from §6.18. If the measured memo shows the
     class-facts walk worth caching too, this step adds the facts to the
     decoded cycle, with that measurement (§15). Tests: the decode-memo
     case of §11.2, and the differential suite's reference machine with
     the memo off.

  After all five, with the flipper identity flags, the one-pass STORE
  and the bookkeeping by masks, a bundle at 8,192 processors takes about
  200 to 230 ns, which misses N3's 190 even if every cut gains the top
  of its range, or about 245 to 260 ns without the memo (estimates: the
  measured 257 to 266 ns of `array-context`, host measurements §24, less
  the class facts and the memo). §12.1's model, which starts from §21's
  346 ns, projects about 210 to 240 ns and so runs about 10 ns high. At
  65,536 processors §12.1 projects about 0.4 to 0.5 µs with eight
  shards. Fusion (Stage 7b) and shards come next, and B2 still needs
  the per-section serial work on four sections cut. LOADA's constant
  fills stay (§15).
