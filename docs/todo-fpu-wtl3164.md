# TODO: the WTL3164 model against Weitek's data sheet

Open work on the WTL3164 model that Weitek's data sheet [WTL3164] calls
for. Research survey §57 compares the sheet with the model point by
point: 21 of its 81 rows contradict a reading, 12 answer what the model
leaves unknown or stops on, and 2 stay open. Survey §62 reads TMC's
code where the sheet leaves the boards' use open: the divide spacing
(§62.1), Paris's overflow path (§62.2) and a census of TMC's WTL3164
words (§62.3). [design-fpu.md](design-fpu.md) §6.2 states the target;
bring the model to it, each change with a test in
`tests/test_fpu_wtl3164.c` that cites the page or the record. Page
numbers are the data sheet's PDF pages. This file is linked from
[TODO.md](../TODO.md); closed items are deleted.

## Medium

- **[Medium] Two tests that cannot see what they pin**
  (`tests/test_fpu_wtl3164.c`). (1) Every concurrent multiply-add case
  sends CADD and DADD to R3, where the sum overwrites the product, so a
  concurrent path that stored the sum in both registers, keeping the
  product's exceptions, would pass; add an EXCR case with CADD and DADD
  apart and both values expected at landing (for example the product
  2 × 3 and the sum 1 + 3) [pp. 45, 116-118]. (2) `test_mode_change`
  divides 9 by 3, exact in every mode, so a divide in flight that took
  the new rounding or exception enables would pass; divide 1 by 3 while
  a load moves rounding from nearest to toward zero, and an inexact
  divide whose INX enable a load clears before it lands, and add a
  strict run that stops on `wtl3164-mode-change` [pp. 60, 66].

## Low

- **[Low] A source exception's flags in SR3 a word early**
  (`src/fpu/wtl3164.c`, `add_source_load()`; pp. 74-75). The chip ORs
  them into SR3, and sets FPEX TAKEN, at w + 1; the model does at the
  end of w, so a status load of SR3 or SR11 at w + 1 wins over them on
  the chip and not in the model, silently. TMC's code issues no status
  load there; record an entry for that word or move the flags to
  w + 1.
- **[Low] An unordered compare of a NaN records `wtl3164-exceptions`**
  (`src/fpu/wtl3164_arith.c`, `compare_readings()`). The readings set
  `W64_READ_EXCEPTIONS` for every NaN operand of a compare, but under
  `W64_COND_UNORDERED` it raises no exception, so the entry, whose
  statement says the operand raises NaN, is recorded for a rule the
  word does not use, and strict mode can stop on it. Record it only
  where NaN is raised, or record the entry that covers the unordered
  case.
- **[Low] The code-register map test checks all-ones loads only**
  (`tests/test_fpu_wtl3164.c`, `test_code_register_map()`). It loads
  every bit and reads back through the same map, so two positions in
  one byte that name the same code-word bit (CR4's BADD bits 25 and
  26, say) would pass. Load each bit alone and check it against an
  independently written code-word position.
- **[Low] Crafted snapshots** (security residual; `w64_check_state()`).
  Restore does not check that `fpex_clock` is at least `code_clock`
  when the code class is written, nor, past the first word, that FPEX
  is set on the lines only after a write of it; a crafted snapshot can
  show FPEX a model run never shows. Neither breaks memory safety.
- **[Low] The rest** (same files; `src/core/inference.c`; survey §57
  rows 27, 29, 45, 50, 58, 69, 72, 79, 81). I/O mode 0's earlier
  store and the undefined power-up state (pp. 18, 33-37, 156);
  STATUS-STORE's undefined bits 23:0 (p. 69); the bypass between data
  types (p. 101; `wtl3164-bypass`); the three-cycle mode
  (pp. 52-56); internal NEUT (pp. 71, 96-97); the erratum in bypassed
  divisors (p. 207); and the entries of `src/core/inference.c` that
  cite no WTL3164 data sheet page (`wtl3164-bypass`,
  `wtl3164-io-mode`, `wtl3164-status-registers`,
  `wtl3164-status-store`).
