# State schema design

The state schema declares the machine state that the sequencer, the FEBI
and the Nexus, the cost model, the router, the SPRINT part and the I/O
system keep. One table per subsystem
names each owner of state and each of its fields, with the field's role,
kind, bounds and reset rules. A generator turns each table into the
owners' structs and straight-line C for every consumer, so a field added
to a table is saved, restored, checked, compared and reset with no other
edit, and no hand-written code lists an owner's fields. The generator's C
reader writes the table as Datalog facts; rules evaluated by the vendored
engine awklog derive the fields each consumer covers and refuse
declarations that make no sense together; a C emitter writes the committed
C. A group host operation of the sequencer decides from the group state
alone, so the comparison that keeps a group in step covers whatever it
depends on.

Decisions every reader must know:

- **The table is the only source.** One schema file per subsystem; line
  order is field order (section 5.6).
- **Reader, rules, emitter.** `tools/gen/state-gen` (C) writes a schema
  file's facts, runs the vendored awklog engine on them and on
  `tools/gen/state.dl`, and emits C. The C is committed; `make check`
  regenerates it and compares (decision D23).
- **A role decides consumers through one relation,** `in_set`, which maps
  canonical, parameter and transient to the sets saved, compared and reset.
- **A digest hashes the saved form.** No generated digest exists beside
  `T_encode()`, so no transient field reaches a digest and a restored state
  digests as the state that was saved.
- **Generated code is straight-line,** one block per field. A private
  owner's code is `static`, in an include its owning C file alone
  includes, so its hooks stay `static` and its write funnels closed.
- **A restore checks each element alone, then the relations,** into a copy
  for the cost model and the FEBI, and through `seq_restore_state()` on a
  fresh machine for the sequencer (decision D13).
- **Resets have no defaults.** Every canonical and transient field states a
  rule for every reset kind of its owner; power-up keeps nothing.
- **Group operations decide from the group state,** through a pure shape
  step whose prediction the commit checks on every member.
- **Generation fails closed.** A violated constraint, an awklog warning or
  error, or a nonzero exit fails it, and no output changes.

## 1. Context

### 1.1 The problem

Code that acts on every field of an owner needs the list of its fields,
and a hand-written list can miss a field without anything failing. Saving,
restoring, checking, comparing, resetting, test fixtures and digests each
need the list, and separate lists disagree. A default is a list too: a
reset that zeroes a nested owner decides every nested field at once, which
is wrong for a scratch word, which has good parity at power-up, and for
the Nexus's R2 and R3, which get provenance (`design-febi.md` §10.1). And
the argument that a group of sequencers stays in step would rest on a list
of what a group host operation reads (`design-partitions.md` M6).

### 1.2 Where it sits

A `cm2_machine_t` owns all state (design §3); snapshots restore through
the checked accessors on a fresh machine (decision D13); engine pairs
compare bit for bit (design §12.1). For these subsystems the schema says
which state exists, which of it a snapshot holds, which the engine pairs
compare and how a restore checks it. It refines `design-sequencer.md`
§§5.1, 5.9 and 7.1, `design-partitions.md` M6, `design-febi.md` §5.6,
`design-timing.md` §5.2, `design-router.md` §5.3,
`design-sprint-fpu.md` §5.5 and `design-framebuffer.md` §5.4. It
builds on the
sequencer's commit batches, in which one private function writes a core's
registers and one hands out its memories (`design-sequencer.md` §7.1), and
on the microword generator's bounded reading, all-or-nothing writing and
check of generated names (`design-microword.md` §6.1).
`design-snapshot.md` frames the saved forms into a snapshot, orders the
restores, identifies the format by a layout digest over every saved form's
generated layout text (section 8; decision D28), and declares the
machine's, the funnel's and the container's own state in schema files of
its own.

### 1.3 Terms

- **Owner:** a C struct holding the state of one thing (a core, a FEBI
  unit, the cost model). **Field:** one declared piece of it, a scalar or a
  fixed-size array of **elements**. **Member:** a member of a private
  owner's struct, which stores fields or holds what is not state.
- **Role:** canonical, parameter or transient. **Set:** the fields one
  consumer covers: saved, compared or reset. **Kind:** how an element is
  represented and encoded.
- **Context:** the machine parameters an owner's checks read, one C type
  per schema file. **Hook:** a function the owner's subsystem writes and
  generated code calls (section 7.2). **Relation:** a property tying
  elements together.
- **Fact, rule, constraint:** a ground row the reader writes; a Datalog
  rule deriving rows; a headless rule, `:- body.`, whose every match is an
  error.

## 2. Requirements

### 2.1 Functional

- **F1. One declaration.** Each field of each covered owner is declared
  once, in its schema table; the owner's struct, field enumeration and
  functions come from it.
- **F2. Consumers derive.** Saving, restoring, checking, comparing,
  resetting, random test states and inspection take their fields from the
  declaration; none lists an owner's fields.
- **F3. Roles.** Every field has one role, which decides its consumers
  through one relation.
- **F4. Local element checks.** An element's check reads only the element,
  its index and the context, so the order of a restore decides at most
  which fault it reports.
- **F5. Relations after their elements.** Owner relations, the
  sequencer's batch-end relations and the in-step check of M6 run once
  the elements they read are in place.
- **F6. The group state** covers whatever a group host operation's outcome
  and its effect on the group state depend on, by construction.
- **F7. Bit-exact migration.** Owners move to the schema in steps that keep
  the suite and the engine pairs bit-exact; the slot computation keeps its
  struct layout.
- **F8. Saved forms.** One generated writer and one generated reader per
  owner, in schema order; the cost model's form keeps its fields and
  length in its struct's order, and the FEBI's changes only in its flags
  byte, which becomes three (section 8).
- **F9. Untrusted input.** Parsing checks every bound before using a
  value, refuses with a diagnostic naming the element, and recurses only as
  deep as the schema nests.
- **F10. Generator hygiene.** A schema mistake is a diagnostic naming its
  line; any awklog error, warning or violated constraint fails generation;
  a generated name that meets a hand-written header's macro is an error.
- **F11. Tests** of round trips, refusals, resets, relations, the shape
  steps, snapshot-continue runs over the saved set and engine pairs over
  the compared set.

### 2.2 Non-functional

- **N1.** The slot computation runs on a `seq_core_t` of the same members,
  types and order; the host commit's register check and idle skipping's
  core comparison stay straight-line, with before-and-after `cm2-bench`
  numbers for changes to `src/seq/` and `src/core/timing.c`.
- **N2.** Builds run no generator; `make check` regenerates every output
  and fails on any difference (decision D23).
- **N3.** Generated C is readable ASCII in the style guide's layout, with
  no variable shift, every value canonical and no signed overflow.
- **N4.** Generation needs a POSIX `awk` and the vendored engine, and gives
  the same output under BWK awk, mawk and gawk.
- **N5.** C17, with no platform API beyond `posix_spawnp()`; one
  dependency, awklog, used only by the generator (section 14).

### 2.3 Non-goals

- **The array's item tables** stay: its canonical walk derives from them
  (`design-array.md` §§7.1, 7.8).
- **The snapshot container** and **saved state outside the four
  subsystems** are `design-snapshot.md`'s. It declares them in this
  schema's language: the machine's budget totals, its inference record
  and the container's identity record (`src/core/machine.schema`) and
  the front-end funnel's state (`src/frontend/funnel.schema`); the event
  queue holds no state of its own, and the machine's warning log and stop
  record are members in no set.
- **Members that are not state**, such as the sequencer's error marks,
  stop record and loop summary, are in no set (`design-sequencer.md`
  §5.9). **Wire formats** keep their versions and golden-byte tests.
  **Relations beyond `unless`** are hooks (section 5.4).

## 3. Design overview

### 3.1 The core idea

Every consumer that walks fields is generated from one table, so a list of
fields exists only there. The table is ordered and typed, so people write
it as lines; whether its declarations make sense together is relational,
so Datalog rules state it. The rules see only names, kinds, roles, reset
kinds and lines; values and texts stay in the reader. A shape step
receives only the group state, so what it reads is compared by
construction.

### 3.2 Diagram and data flow

```text
 schema file              state-gen, one run per schema file          committed C
 ---------------------    -----------------------------------------   ----------------
 src/core/timing.schema   reader: lines -> model -> facts.dl          types header
 src/febi/state.schema       |                         |              functions header
 src/seq/state.schema        |  awk -f awklog.awk facts.dl state.dl   source
 tests/support/              |        |                      |        private include
   state.schema              |  constraints: stderr,     queries:       (private owners)
                             |  generation fails         rows
                             v                             |
                           emitter: model + rows -> C <----+

 restore:    parse checks each element -> relations -> commit (a copy, or the batch end)
 comparison: T_differs() over the compared set (engine pairs) or saved set (snapshot-continue)
 group host operation: guard step -> shape step -> effect -> prediction check
```

## 4. Invariants

**S1. Every piece of a covered struct is declared.**
- *Statement.* A generated or private owner's struct holds exactly its
  schema lines; a declared owner's struct holds exactly its fields,
  unpadded.
- *Why it holds.* The emitter writes generated and private structs from
  the lines, each private member with a `means` text saying which fields
  it stores or why it is not state; a declared struct gets `sizeof` and
  `offsetof` assertions.
- *What would violate it.* A hand edit of generated code; a member holding
  state its `means` text calls not state.
- *How it is checked.* `make check-generated`; the build; review of the
  `means` texts; the snapshot-continue harnesses (section 11.5).

**S2. Consumers derive their fields.**
- *Statement.* Code acting on every field of an owner is a generated
  function of it or walks its `T_fields[]`.
- *Why it holds.* The emitter writes one block per field into each
  consumer; per-field meaning enters only through hooks whose prototypes it
  writes, so a missing hook fails the build.
- *What would violate it.* A consumer or test digest written as a list.
- *How it is checked.* The readability review; the coverage tests, which
  flip every element of every public owner (section 11.3).

**S3. A role decides membership through one relation.**
- *Statement.* Saved = canonical and parameter fields; compared = all
  three roles; reset = canonical and transient. A digest covers the saved
  set: it hashes `T_encode()`, the one walk of that set.
- *Why it holds.* `in_set` is its only statement, and the emitter reads the
  sets from the rows of `covers`. Under a field of kind `owner` that is not
  canonical, every nested field has the field's role (a constraint).
- *What would violate it.* A consumer testing a role; a wrong role, such
  as a value later slots read marked transient.
- *How it is checked.* The set test (section 11.2); the snapshot-continue
  harnesses find decisive state left unsaved, and the engine pairs find
  compared state the engines legitimately disagree on.

**S4. Element checks are local; relations follow their elements.**
- *Statement.* Whether an element passes depends on its value, index and
  the context alone; relations run once the elements they read are in
  place.
- *Why it holds.* A check hook's prototype holds no pointer to the state; a
  nested owner's relations run when its element is complete, an owner's
  after its element pass.
- *What would violate it.* A check hook reading state through a global.
- *How it is checked.* The relation tests require the same refusal
  whichever element of a broken relation comes first (section 11.4).

**S5. Resets have no defaults.**
- *Statement.* Each canonical and transient field has exactly one rule per
  reset kind of its owner; a field of kind `owner` takes `nested`, `keep`
  or `hook`, and `nested` needs the nested owner to declare the kind; no
  `power_up` rule is `keep`.
- *Why it holds.* A constraint refuses each breach and the reader a second
  rule, so a field added to a nested owner needs its own rule before any
  parent can reset it.
- *What would violate it.* A dropped constraint; a reset hook setting a
  field whose rule is not `hook`.
- *How it is checked.* One planted mistake per constraint (section 11.2);
  the reset tests (section 11.3).

**S6. A group host operation decides from the group state.**
- *Statement.* Members with equal group states that pass the operation's
  guard step get equal outcomes and leave with equal group states.
- *Why it holds.* The outcome and the group state after come from the
  shape step, whose only inputs are the operation and one member's group
  state, which the in-step comparison covers whole; the commit checks each
  member against the prediction. A guard step may read the whole core, but
  a stop on any member stops the operation before anything commits.
- *What would violate it.* A shape step reading the core; an effect its
  shape step does not predict.
- *How it is checked.* The prediction check in every test; the shape-step
  tests and the M6 property test (section 11.4).

**S7. Generation fails closed.**
- *Statement.* No output changes unless the reader, awklog and the emitter
  all succeed; `make check` fails when a committed output differs from a
  fresh generation.
- *Why it holds.* Outputs are written only after awklog exits 0 with an
  empty standard error and its rows pass the emitter's checks; warnings
  are errors, so a predicate read and never defined, or derived and never
  read, fails the run.
- *What would violate it.* An awklog warning that exits 0; a misspelled
  head of a recursive rule, which awklog cannot detect (the rules have no
  recursion; only the declarations of section 5.7 do).
- *How it is checked.* The generator's failure tests (section 11.2);
  `make check-generated`.

## 5. Data model

### 5.1 Owners

An owner's name is its struct tag, its type the name with `_t`, its
functions `<name>_<operation>` and its macros `<NAME>_...` (style guide).
An owner takes one of three forms:

| Form | Struct written by | Fields reached | Generated functions | Owners |
|---|---|---|---|---|
| `generated` | the emitter, in the types header | as members | external, in the source | `seq_alu_status`, `seq_core`, `cm2_seq_word`, `seq_ofifo_word`, `seq_scratch_word`, `cm2_timing_state`, `nexus_state`, `febi_eeprom_state`, `febi_unit_state`, `febi_state`; `router_live`, `router_deferred`, `router_chip`, `router_state` (`design-router.md` §5.3); `fpu_result`, `fpu_drive`, `fpu_pending`, `fpu_control`, `wtl3132_node`, `wtl3164_node`, `sprint_control`, `sprint_block`, `sprint_node` (`design-sprint-fpu.md` §5.5); `fb_regs`, `fb_board`, `io_state` (`design-framebuffer.md` §5.4); `machine_identity` (`design-snapshot.md` §5.4) |
| `private` | the emitter, in the private include | through access hooks | `static`, in the private include | `seq_memories`, `seq`; `sprint` (`design-sprint-fpu.md` §5.5); `cm2_machine`, `fe_funnel` (`design-snapshot.md` §5.4) |
| `declared` | another header, which the types header includes | as members | external, in the source | `cm2_microword`, `cm2_timing_record` |

Generated and declared owners are **public**. A **private owner** is a
struct one C file keeps to itself so that its write funnels stay closed,
as `src/seq/seq.c` keeps `struct seq`, whose cores one function writes and
whose memories one function hands out, both only inside a commit batch.
Its **owning file** alone includes the schema file's **private include**,
which holds the structs, the hooks' prototypes and the generated
functions, all `static`, the functions also `CM2_UNUSED`. The owning file
declares the typedefs before the include, defines the hooks after it, and
exports ordinary functions, such as `seq_restore_state()`, that call the
generated ones. No other file can call a private hook, so a restore writes
only through the owning file's own writers.

A private owner's fields are logical state, reached through **access
hooks**: `get` copies an element out; `set` stores one through the owning
file's writer; `ref` and `mut` give an element of a nested private owner;
`set` and `mut` work only during a restore. A FIFO's words come out oldest
first wherever its ring begins, the ring being storage private to
`src/seq/seq_fifo.c`; a control store's raw words go in through
`seq_store_write()`, which rebuilds their decode.

A field's elements in use may be fewer than its count. `length=F` names an
unsigned scalar field of the same owner and role, on a line above, that
holds the number, as a FIFO's word count does; `live` takes the number
from the owner's **live hook**, a function of the context, as for the
number of cores. Elements past it are not state.

### 5.2 Roles and sets

| Role | Saved | Compared | Reset rules | On restore | Example |
|---|---|---|---|---|---|
| canonical | yes | yes | one per kind | parsed, checked | `seq_core.reg` |
| parameter | yes | yes | none: kept | must equal the machine's, else `CM2_ERR_MISMATCH` (decision D10) | `cm2_timing_state.sections` |
| transient | no, nor digested | yes | one per kind | holds its `restore=` value | `seq_memories.store_dirty` |

Canonical state is what the machine's future depends on; a parameter is a
copy of the configuration the state keeps for its checks; transient state
is not saved but observable, as a control store's dirty flag decides
whether the store is identified again at its core's next slot
(`design-sequencer.md` §6.11). A restored run legitimately differs from an
uninterrupted one in transient fields, so snapshot-continue runs compare
the saved set and engine pairs the compared set, both through
`T_differs()`. The engine pairs that compare the compared set are the
machine pairs, over every root the state digest covers
(`machine_compared_differs()`); the sequencer's run-ahead and idle-skip
pairs, over the sequencer (`seq_state_differs()`); and the array's
pairs, over its parts' differs hooks (`array_parts_differ()`). A digest
leaves transient fields out, so a machine and its restore digest alike.
A consumer descends into a field of kind `owner` when the field's role
is in its set.

`restore=V` is what a transient field holds after a restore: a public
owner's restore sets it; a private owner's writers leave it so, which the
restore checks through `get`, as a restore writes every control-store
word and `seq_store_write()` sets the dirty flag.

### 5.3 Kinds, encodings and saved forms

| Kind | Element | Encoding |
|---|---|---|
| `uN` | unsigned, N from 1 to 64, in the smallest standard type or `ctype=` | ceil(N/8) bytes, least significant first |
| `bool` | `bool` | one byte, 0 or 1 |
| `enum:E` | a value below E's count, as `E_t` or `ctype=` | as `uW`, W being the width of the count less one |
| `bytes:N` | N bytes, as `uint8_t[N]` or `ctype=` | the N bytes |
| `prov` | `febi_prov_t`, a set of inference registry entries | 2-byte count n, then n increasing 2-byte identifiers from 1 to `CM2_INFERENCE_COUNT` − 1 |
| `record` | `cm2_inference_record_t`, the first cycle of each exercised inference | 2-byte count n, then n entries, each an increasing 2-byte identifier from 1 to `CM2_INFERENCE_COUNT` − 1 and its 8-byte first cycle, below `CM2_ARRAY_CYCLE_LIMIT` (`design-snapshot.md` §5.4) |
| `owner:O` | an element of O | O's saved form |

An owner's **saved form** is the encoding of its saved fields in schema
order, each array's elements in use in index order, nested owners inline,
with no header: the snapshot container frames it, and `T_max_bytes()`
gives the longest form for a context. A change to a saved field's order,
kind, width or count changes the owner's layout text and so the snapshot
layout digest (section 8), and the generated code's diff shows it in
review. The `prov` encoding is the FEBI's
(`design-febi.md` §5.6), stable under registry growth because identifiers
are append-only; its primitives live in `src/febi/febi_prov.h`.

### 5.4 Checks, `unless` and relations

An integer passes when `value <= max` and `(value & ~mask) == 0`. By
default `max` is the largest value of the kind, 2^N − 1 for `uN`, the
count less one for an enumeration and 1 for a `bool`, and `mask` sets
every bit of the kind's width, N for `uN`, W for an enumeration (section
5.3) and 1 for a `bool`, so it refuses nothing `max` admits: a
three-value enumeration has `max` 2 and `mask` 3. `max=` and `mask=`
narrow them, as for the stack depth and the FEBI's CSR.
`check` attaches a **check hook**, which receives the context, the index
and the element and accepts it or says why not: a CLK-CNTL code the
profile defines, the reset word's record at a section the machine lacks.

`unless=G` names a scalar `bool` field G of the same owner and role; while
G is false, the field is zero, a set or record empty: the pending output
word, its parity flag and its quarter tag unless `ofifo_pending_valid`,
the EEPROM's pending write unless `pending`.
It is the one relation the generator writes. Every other relation is the
owner's **relation hook**: the core's rules that no bound or `unless`
states, the cost model's waiting refresh request (`design-timing.md`
§5.2), the FEBI's rules (`design-febi.md` §5.6). The subsystem calls the
same hook where its running code checks the relation, as the host commit
checks the registers it installs, so a restore accepts exactly the states
the running code accepts.

### 5.5 Resets

`reset` lines declare an owner's reset kinds: the core's `power_up` and
`host` (`design-sequencer.md` §6.5), the FEBI's `power_up`, `local` and
`soft` (`design-febi.md` §10.1). Each canonical and transient field gives
one rule per kind:

- `keep`, but never for `power_up`, which starts from nothing;
- a value: a number, a C constant or an enumeration value, and for a
  `prov`, `record` or `bytes` field only `0`, a record's `0` being the
  empty record;
- `nested`, for a field of kind `owner`: the nested owner's kind of the
  same name, applied to each element in use;
- `hook`: left to the owner's **reset hook**, which runs after the rules.

A rule is the same for every element of a field, so a reset cannot depend
on which element it resets. State that differs per element at power-up is
input, which construction writes after the reset, as each FEBI unit's
EEPROM image (`design-febi.md` §5.6). Provenance other than the empty set
comes from a reset hook: the Nexus's power-up gives R2 and R3
`nexus-power-up`, and R2 also `nexus-nvram-enable`. A private owner has no
reset kinds: its construction and resets are its owning file's code.

### 5.6 The schema source

A schema file is ASCII, one directive per line, leading blanks ignored,
`#` to the end of the line a comment, as `research/microword-fields.txt`:

```text
directive  := output | owning | include | uses | context | enum | value
            | owner | reset | field | member | means
output     := "output" TYPES-HEADER FUNCTIONS-HEADER [ SOURCE ] [ PRIVATE-INCLUDE ]
owning     := "owning" FILE         # the one file that includes PRIVATE-INCLUDE
include    := "include" HEADER      # included by the types header
uses       := "uses" HEADER         # included by the functions header
context    := "context" CTYPE       # every hook's context type
enum       := "enum" NAME "prefix=" PREFIX
value      := "value" NAME
owner      := "owner" NAME { owner-attribute }
reset      := "reset" NAME
field      := "field" NAME KIND { field-attribute }
member     := "member" NAME "type=" CTYPE [ "count=" COUNT ]
means      := "means" TEXT
KIND       := "u" N | "bool" | "enum:" NAME | "bytes:" N | "prov" | "record"
            | "owner:" NAME
```

`value` lines number their `enum`'s values from 0; `reset`, `field` and
`member` lines belong to the owner above; `means` lines describe the
owner, field or member above, and every member needs one. An owner's
fields and members share one namespace, so no name appears twice among
them. An `owner:` or
`enum:` kind names a declaration on a line above, as C declares before
use, so owners cannot nest in a cycle. `unless=` may name a field on any
line of its owner; `length=` names one on a line above (section 5.8). The
`output` line names a source, ending in `.c`, exactly when the file
declares a public owner, whose functions it holds, so no schema makes an
empty translation unit; and a private include, ending in `.inc` and
named after the source, exactly when the file declares a private
owner, and an `owning` line then names its owning file, the one C
file that includes it, which the private include's comment names and
`make check-generated` holds it to (section 7.3). A CTYPE is a C type name
without blanks, ending in `*` for a pointer; a path, of an `output`,
`owning`, `include` or `uses` line, is relative, of letters, digits, `_`,
`-`, `.` and `/`, with no empty, `.` or `..` component, at most 127
bytes, as are a CTYPE and a C constant.

| Attribute | On | Meaning |
|---|---|---|
| `struct=generated\|private\|declared` | owner | its form; default `generated` |
| `hooks=relations,reset,live` | owner | the owner-level hooks it defines, each one it uses (section 5.8) |
| `restore` | public owner | write its whole-owner restore |
| `role=ROLE` | field | required |
| `count=C` | field, member | elements, a number or C constant; default 1 |
| `ctype=CTYPE` | `uN`, `enum`, `bytes` | the C type, for `uN` and `enum` unsigned and holding the field's maximum, which static assertions check when the generator does not know the type |
| `max=V`, `mask=V` | `uN`, `enum` | the bounds |
| `check` | field | a check hook |
| `length=F`, `live` | array | the elements in use |
| `unless=F` | field | zero while F is false |
| `restore=V` | transient field not of kind `owner` | required: what it holds after a restore |
| `reset.KIND=RULE` | canonical or transient field | one per reset kind |

Limits are the microword table's: 1 MiB per file, 1,000 bytes per line,
10,000 lines; names of lowercase letters, digits and `_`, starting with a
letter, at most 47 bytes, no C or C++ keyword and not awklog's `not`; at
most 64 owners and 64 enumerations in a file, 32 `include` and 32 `uses`
lines, 512 fields, 512 members and 8 reset kinds in an owner, 256 values
in an enumeration, a `count=` from 1 to 2^32 − 1 and a `bytes:N` of at
most 1 MiB. A `means` text is printable ASCII without a tab, `*/` or
`/*`, since it becomes a C comment. Part of the cost model's file, which
`design-timing.md` §5.2 gives whole:

```text
output src/core/timing_state_types_gen.h src/core/timing_state_gen.h src/core/timing_state_gen.c
context cm2_timing_context_t

owner cm2_timing_state hooks=relations restore
	means When the next slot starts, each section's pending record, the
	means sections in use, and whether a refresh request waits.
reset power_up
field next_start_tick u64 role=canonical reset.power_up=0
	means the next slot's start, in ticks
field pending owner:cm2_timing_record count=CM2_ARRAY_MAX_SECTIONS role=canonical reset.power_up=nested
	means the record of the last word each section's core issued
field sections u8 ctype=uint32_t role=parameter
	means the sections in use: 1, 2 or 4
```

### 5.7 Facts

The reader refuses what a line cannot be: bad syntax, an unknown directive
or attribute, an attribute given twice, a malformed number, a bad name, a
name that resolves to nothing or to two declarations, an `owner:` or
`enum:` kind naming a line below. It makes every check on numbers, since
awklog's integers are exact only to 2^53 (N from 1 to 64, a `ctype=` wide
enough, `max` and `mask` within N bits, a number given as a value within
the kind and within `max` and `mask` where they are numbers, a length
field's maximum at most its array's count, a `_Static_assert` for each
comparison a C constant leaves open, on either side), and the checks one line decides
(`length=` or `live` only on an array, and not both; `restore` only on a
public owner; a `means` text's bytes). It also refuses what the emitter
could not write: an owner without fields, an enumeration without values,
a member without a `means` line, a `prov` or `record` parameter (a copy
of the configuration holds no provenance and no inference record), `unless=` on a field holding an
owner, a private owner's transient field holding an owner (a restore
checks such a field through `get`, which copies out no owner), a
`restore=` on a byte string, set or record other than the number 0, a C
constant included, and an `owning` line
without private owners or private owners without one. Checks that relate
lines are constraints.

Each fact ends in its schema line; a run reads one schema file, so no fact
names a file. Every other column is a checked name or a constant symbol,
so the facts hold no strings and need no escaping.

| Fact | One per |
|---|---|
| `owner(O, Form, Line)` | owner |
| `hook(O, Hook, Line)` | owner-level hook |
| `reset_kind(O, K, Line)` | `reset` line |
| `field(O, F, Kind, Role, Line)` | field; Kind `uint`, `bool`, `enum`, `bytes`, `prov`, `record` or `owner` |
| `array(O, F, Line)` | field with `count=` |
| `nests(O, F, N, Line)` | field of kind `owner:N` |
| `rule(O, F, K, Rule, Line)` | reset rule: `keep`, `zero` (the value 0), `value`, `nested` or `hook` |
| `restore`, `checked`, `live` `(O, F, Line)` | that attribute |
| `unless`, `length` `(O, F, G, Line)` | that attribute, naming G |
| `member(O, M, Line)` | `member` line |

Before the facts, the reader writes `p(A, ...) :- p(A, ...).` for each
predicate it feeds, so an empty one is defined and draws no warning; one
table in the reader gives both these lines and the facts' columns.

### 5.8 The rules

`tools/gen/state.dl` holds the role sets, the rows the emitter reads and
every constraint. awklog has no arithmetic or aggregates, and the rules
need none: "at least one" is a negation, and nothing the emitter reads is
a count or a rank.

```prolog
% SPDX-License-Identifier: BSD-2-Clause
% The state schema's rules. state-gen writes one schema file's facts,
% each ending in its schema line, and reads the rows of covers/2.

% Which consumers cover a role: the one statement of role membership.
in_set(saved, canonical).    in_set(saved, parameter).
in_set(compared, canonical). in_set(compared, parameter).
in_set(compared, transient).
in_set(reset, canonical).    in_set(reset, transient).
is_value(zero).  is_value(value).
opaque(prov).    opaque(record).  opaque(bytes).

% The rows the emitter reads: the lines of the fields each set covers.
covers(S, Line) :- field(_, _, _, R, Line), in_set(S, R).

has_kind(O, K) :- reset_kind(O, K, _).
has_hook(O, H) :- hook(O, H, _).
has_rule(O, F, K) :- rule(O, F, K, _, _).
has_restore(O, F) :- restore(O, F, _).
nesting(O, F) :- nests(O, F, _, _).
is_array(O, F) :- array(O, F, _).
is_private(O) :- owner(O, private, _).
needs_rule(O, F) :- field(O, F, _, R, _), in_set(reset, R).
length_ok(O, F) :- length(O, F, G, Line), field(O, G, uint, R, GLine),
    GLine < Line, not is_array(O, G), field(O, F, _, R, _).

% A field in the reset set has a rule for every reset kind of its owner.
:- needs_rule(O, F), reset_kind(O, K, _), not has_rule(O, F, K),
   field(O, F, _, _, Line).
% A rule is for a reset kind its owner declares, on a field in the reset
% set.
:- rule(O, _, K, _, Line), not has_kind(O, K).
:- rule(O, F, _, _, Line), field(O, F, _, R, _), not in_set(reset, R).
% Power-up starts from nothing, so it keeps nothing.
:- rule(_, _, power_up, keep, Line).
% A field holding an owner takes no value; a set or byte string only 0.
:- rule(O, F, _, V, Line), field(O, F, owner, _, _), is_value(V).
:- rule(O, F, _, value, Line), field(O, F, K, _, _), opaque(K).
% nested is on a field holding an owner that declares the same kind.
:- rule(O, F, _, nested, Line), not nesting(O, F).
:- rule(O, F, K, nested, Line), nests(O, F, N, _), not has_kind(N, K).
% hook needs the owner's reset hook.
:- rule(O, _, _, hook, Line), not has_hook(O, reset).
% Under a field that is not canonical, every nested field has its role.
:- field(O, F, owner, R, Line), R != canonical, nests(O, F, N, _),
   field(N, _, _, S, _), S != R.
% A private owner nests only in a private owner and declares no reset
% kinds; only a private owner has members.
:- nests(O, _, N, Line), is_private(N), not is_private(O).
:- reset_kind(O, _, Line), is_private(O).
:- member(O, _, Line), not is_private(O).
% A transient field not holding an owner says what a restore leaves; no
% other field does.
:- field(O, F, K, transient, Line), K != owner, not has_restore(O, F).
:- restore(O, F, Line), field(O, F, _, R, _), R != transient.
:- restore(O, F, Line), field(O, F, owner, _, _).
% check is only on a saved field.
:- checked(O, F, Line), field(O, F, _, R, _), not in_set(saved, R).
% unless names a scalar bool of the field's own role.
:- unless(O, _, G, Line), field(O, G, K, _, _), K != bool.
:- unless(O, _, G, Line), is_array(O, G).
:- unless(O, F, G, Line), field(O, F, _, R, _), field(O, G, _, S, _),
   R != S.
% length names a scalar unsigned field of the same role on a line above;
% live needs the live hook.
:- length(O, F, _, Line), not length_ok(O, F).
:- live(O, _, Line), not has_hook(O, live).
% An owner-level hook is one its owner uses: the relation hook always, the
% reset hook through a rule, the live hook through a live field.
uses_hook(O, relations) :- owner(O, _, _).
uses_hook(O, reset) :- rule(O, _, _, hook, _).
uses_hook(O, live) :- live(O, _, _).
:- hook(O, H, Line), not uses_hook(O, H).
```

awklog evaluates the rules, then prints each violating match of a
constraint on standard error at the constraint's line, with the match's
named variables in order of first appearance, and exits 1 with no query
output; the comment above that line states the rule in words. A field with
no rule for one of its owner's reset kinds reads:

```text
tools/gen/state.dl:28:1: error: constraint violated: O=seq_core, F=pm_count, K=host, Line=118
```

### 5.9 Generated C

The `output` line names three files beside the schema file, and a fourth
for private owners, none under `include/cm2/`:

- **The types header:** the generated owners' structs in schema order,
  each member with its `means` text as a comment; enumerations; each public
  owner's `<NAME>_FIELD_<FIELD>`, `<NAME>_FIELD_COUNT`,
  `<NAME>_RESET_<KIND>` and `<NAME>_CONTEXT_FREE`, 1 when the owner's
  encoding, comparisons and resets read no context (no live
  count and no reset hook, here or nested), so a caller passing NULL
  says so in a static assertion; and, for an owner whose saved form has
  one length (no length field, live count or `prov` set, here or
  nested), `<NAME>_SAVED_BYTES`, that length as a `size_t` constant
  expression: a literal when every count is a number, the generator
  adding in 64 bits and refusing an overflow, and otherwise a sum of
  `size_t` products, each nested constant named once, which a static
  assertion holds below `SIZE_MAX`. The generator derives these traits
  once per owner, in declaration order, from the owner's fields and the
  traits of the owners it nests, so no question revisits a nested owner.
  It includes `<stdbool.h>`, `<stddef.h>`, `<stdint.h>`, its
  `include` headers and, when a field is of kind `prov`,
  `febi/febi_prov.h` only, so low-level headers include it without a cycle:
  `seq_types.h` for `seq_core_t`, `seq_port.h` for `cm2_seq_word_t`.
- **The functions header:** the public owners' functions, `T_fields[]` and
  their hooks' prototypes (section 7.2); it includes the types header,
  `core/schema.h` and its `uses` headers.
- **The source:** those functions, and each declared owner's assertions.
- **The private include:** the private owners' structs and field
  enumerations, their hooks' `static` prototypes, such as
  `static void seq_memories_set_ififo(seq_memories_t *, uint32_t, const
  cm2_seq_word_t *);`, and their `static` functions. Like the source, it
  includes the system headers its functions use, `<cm2/error.h>`,
  `core/internal.h`, `core/schema.h` and the functions header, so it
  compiles whatever its owning file includes before it.

Each output begins with a comment saying that `state-gen` wrote it from
its schema file; the private include also names its owning file. A count
appears in the generated C as the schema writes it, a C constant by name
and a number in decimal (`csr_prov[32]`, `i < 32`), with the suffix `u`
above `INT32_MAX`; maxima, masks and values are hexadecimal. A
generated parse reads a field as:

```c
	status = cm2_schema_get_u(reader, 1, &value, error);
	if (status != CM2_OK)
		return (cm2_schema_prefix(error, status, "clk_cntl",
		    CM2_SCHEMA_SCALAR));
	if (value > 0xf)
		return (cm2_schema_refuse_above(error, "clk_cntl",
		    CM2_SCHEMA_SCALAR, value, 0xf));
	if (!cm2_timing_record_check_clk_cntl(context, 0, &value, &why))
		return (cm2_schema_refuse(error, "clk_cntl", CM2_SCHEMA_SCALAR,
		    value, why));
	state->clk_cntl = (uint8_t)value;
```

## 6. Algorithms and behavior

### 6.1 Generation

`state-gen` processes one schema file; no output changes unless steps 1
to 5 succeed.

1. **Read** the file into the model, reporting every refusal as
   `FILE:LINE: message`.
2. **Facts:** write `facts.dl` into a temporary directory the generator
   makes under the output root.
3. **Rules:** start awk with `posix_spawnp()`, standard input from
   `/dev/null` and each output stream going to its own file, with the
   argument vector

   ```text
   awk -f third_party/awklog/awklog.awk ./ROOT/TMP/facts.dl ./tools/gen/state.dl
   ```

   and an environment of exactly `PATH`, `LC_ALL=C`, `AWKLOG_FORMAT=tsv`,
   `AWKLOG_SORT=1`, `AWKLOG_WERROR=1` and `AWKLOG_QUERY`, which holds
   `covers(saved, Line)?`, `covers(compared, Line)?` and
   `covers(reset, Line)?`, one per line (awklog `README.md`, "Running
   awklog.awk directly"). The generator's `AWK`, when set, names the awk.
   Each file operand begins with `/` or `./`, so awk never takes one for a
   variable assignment. An exit other than 0, a signal or any byte on
   standard error fails the run, which prints a line naming the schema
   file, then awklog's standard error.
4. **Rows:** the output is three blocks, each but the last ended by one
   empty line; a row is a decimal line number, so no TSV escape occurs,
   and each block is sorted numerically. The emitter refuses as an internal
   error output that is not three blocks, a row naming no field line, and
   a block not strictly increasing, then marks each field with its sets.
5. **Emit** the outputs into memory, walking the model in line order, so
   equal inputs give equal bytes. Refuse two generated identifiers that
   meet, and one that meets a macro of a header the outputs include, found
   by `tools/gen/declared.c`, which `microword-gen` shares.
6. **Write** each output to a temporary file in its directory and rename it
   over its name. A failure removes the remaining temporaries and exits 1;
   a failed rename can leave some outputs replaced, each complete, which
   `make check-generated` then names. The temporary directory goes on every
   exit.

Every mask, maximum and size in the output is a literal or a C constant
guarded by `_Static_assert`; an unused parameter is marked `CM2_UNUSED`.

### 6.2 Encode and parse

`T_encode()` writes each saved field in order, each element in use by
kind, nested owners through their own encode, to a writer: a sink callback
that appends to a buffer or feeds a hash. It cannot fail: every state is
canonical. A private owner's elements come through `get` and `ref`.

`T_parse()`, the element pass, reads its form from a reader, starting at
the reader's offset, and leaves the offset after the form. It reads bytes
only through the reader's decoders, which check that the bytes left hold
what they read (section 7.1). It checks no total length, since a nested
owner's form lies inside its parent's, followed by the parent's other
fields; the entry point that owns the input refuses an input longer than
its root's `T_max_bytes()`, and bytes left over (section 6.3). What a
parse consumes is bounded by construction: it reads each length and
count before using it and refuses one beyond its bound, so it reads at
most its owner's `T_max_bytes()`, which the generator computes from the
same bounds.

A parse writes into its **destination**, which holds the machine's values
when the parse begins: a copy of the machine's state for a public
owner's restore, the fresh machine for a private owner's.

A parse of an owner with a parameter among its saved fields, here or
nested, begins with **the parameter preflight**, `T_parameters()`, on a
copy of the reader. The preflight walks the form as the parse does but
checks nothing a parse refuses in a value: it reads each integer, flag
and enumeration as raw bytes, steps over byte strings, steps over each
`prov` set with `febi_prov_skip()`, which accepts exactly the lists a
parse accepts, so the walk stops wherever a list leaves the parse's
course, as it does at a length out of bounds, walks each nested
element with the nested owner's
preflight against the destination's element, and compares each
parameter it meets with the destination's, the machine's, returning
`CM2_ERR_MISMATCH` at the first that differs. A length field's bound is
the one check it keeps, since what follows depends on it; when the form
ends or a length leaves its bound the walk stops, and the parse finds
that fault itself. The parse returns the mismatch and acts on nothing
else the preflight finds, so a form from another machine is a mismatch
(decision D10) whatever else in it is wrong, wherever its parameter
lies.

The guarantee is a statement about the form as decoded. The preflight
reads the form exactly as the parse would up to each parameter, so a
mismatch means that the form, read as the parse reads it, names another
machine. A fault before a parameter that still decodes, such as a list
count lowered so that the identifiers after it read as the next lists,
moves the parameter's place without being refused, and the bytes
compared are then not the parameter the form's writer wrote: a form from
this machine corrupted that way is refused as a mismatch rather than as
invalid input. Both are refusals, and neither acts on the form. Telling
the two apart would need every parameter ahead of every element of
variable length, which the saved form's schema order (F8) and the cost
model's struct order (F7) rule out. Then, in order:

1. For each saved field and each element in use: decode it; refuse a
   value outside `max` or `mask`, a `bool` byte other than 0 or 1, or a
   malformed `prov` list (a count larger than the bytes left or the
   registry, identifiers not increasing, 0 or not below
   `CM2_INFERENCE_COUNT`); call its check hook; refuse a parameter
   unlike the destination's value, the machine's, with
   `CM2_ERR_MISMATCH`, which only a parse with no preflight before it,
   such as a nested owner's called on its own, can meet; store it. An element of a nested public owner is
   parsed into a local copy of its destination element, taken through
   `get` under a private owner, so that its parameters too compare with
   the machine's, as the FEBI's initial EEPROM digest does; its relations
   run and its check hook sees it whole before it is stored. A length
   field precedes its array. A private owner stores through `set` and
   reaches a nested private element through `mut`; its parameters have
   no `set`, since they hold the machine's value already, and its length
   fields none, since the array's `set` calls, in index order on a fresh
   owner, give them their values, which the parse checks through `get`.
2. Set each transient field of a public owner, nested ones included, to
   its `restore=` value, and run the relations of each element of a
   transient field holding an owner, which must hold on the values it was
   given; check each private owner's transient fields through `get`.

A private owner's length or transient field that does not hold what the
restore needs is no fault of the input but a bug in the owning file's
writers, refused with `CM2_ERR_INTERNAL` through `cm2_schema_unexpected()`
or, for a byte string or set, `cm2_schema_unexpected_element()`.

Construction writes each parameter into every element of its field,
in use or not (section 6.5), so a destination's parameter always holds
the configured value.

`T_relations()`, run after the element pass, checks the owner's `unless`
rules and calls its relation hook. A refusal returns `CM2_ERR_INVALID`,
`CM2_ERR_MISMATCH` or, for an owning file's bug, `CM2_ERR_INTERNAL`,
naming the element's path, `owner.field[index].field`, its integer value,
and the bound's value or the hook's text; each generated
function prefixes its part of the path as the error returns through it. A
refused parse leaves its destination partly written, so callers parse
only into state they discard on refusal.

### 6.3 Restore

**Public owners.** For an owner marked `restore`, `T_restore()` refuses
an input longer than `T_max_bytes()`, copies the state into a heap copy,
parses into it, refuses bytes left over, runs its relations and assigns
it back only when all pass, so a refusal changes nothing; when the copy
cannot be allocated it refuses with `CM2_ERR_NOMEM`, also changing
nothing. `cm2_timing_restore()`, `febi_restore()` and the router's
restore build their contexts and call it. The copy is on the heap
because an owner can be larger than a thread's stack: the router state,
sized for 4096 chips, is 360 KiB (`sizeof(router_state_t)`, 368,648
bytes on the primary host), against 32 bytes for the cost model and
about 12 KiB for a FEBI of four units (`host-measurements.md` §7).

**Private owners** restore through an entry point of their owning file, on
a fresh machine (decision D13). `seq_restore_state()` refuses an input
longer than `seq_max_bytes()`, opens the restore's commit batch, runs the
generated `seq_parse()`, which runs each core's relations once it has
parsed the core, refuses bytes left over, runs `seq_relations()` and
ends the batch, whose end checks the relations between each core's
registers and its memories (`design-sequencer.md` §§5.9, 7.1). The
root's fields put the cores before their memories, so the parse installs
each core through `set` before it reaches the core's memories through
`mut`. The `set` hooks of `seq` and its `mut` hook stop
through `cm2_fatal()` unless the restore's batch is open, since only the
generated parse calls them, inside that entry point; the memories' `set`
hooks act only on memories that `mut` handed out (`design-sequencer.md`
§7.1). A refusal fails the sequencer, which the caller destroys, and
installs the power-up state again, so the parse's writes before it leave
nothing behind and a refused restore changes no state of its
destination. The snapshot's restore restores the timing state and the array before the
sequencer, and the FEBI after it, whose relation hook derives the route
from the restored R0 and refuses one that joins sequencers out of step
(`design-partitions.md` §5.6).

**Worked example.** A saved timing state holds `refresh_pending` 1 and
`next_start_tick` 3. Each element passes its check: a 0 or 1 byte, a
defined CLK-CNTL code in each record. The relation hook finds the tick
within the bound the clock and profile give, then refuses the state:
requests first arrive at the refresh interval I, 224 ticks
(`design-timing.md` §6.4), so a waiting request implies a tick of at
least I. The state is unchanged.

### 6.4 Comparison and digests

`T_differs(a, b, context, set, difference)` compares the fields of `set` in
schema order (a length field before its array; integers by value, bytes
with `bcmp()`, provenance as sets, nested owners by their `differs`) and
fills `difference` with the first difference's path and integer values. A
caller that must not see a field compares a copy in which the field is
made equal: idle skipping copies the core after the observed period, gives
the copy the head's counting register and `pm_count`, and compares it with
the core at the head (`design-sequencer.md` §6.9).

A digest feeds the saved form to a hash: `T_encode()` into a writer
folding each byte with `cm2_digest_bytes()`. The generator writes no
other walk for a digest, so the saved set is the digest's set by
construction: no transient field reaches it, and a restored state, whose
saved form is the one that was saved, digests alike. The compared set,
transient fields included, is compared only through `T_differs()`.
`machine_state_digest()` folds each part's digest into the 64-bit
FNV-1a hash of `src/core/digest.h`; for the parts the schema covers,
that digest is the root's `T_encode()` through such a writer:
`cm2_timing_digest()`, `febi_digest()`, and `seq_state_digest()` in
`seq.c`. The sequencer's stop record is a member in no set, so no
generated function reaches it: `seq_stop_digest()`, beside
`seq_state_digest()` in `seq.c`, takes whether a stop was raised and
every value of the record. The stop's message, kept beside the record,
is left out: it is diagnostic text, not state, and the machine pairs
compare it where it is read, in the machine stop record's explanation.
`seq_state_digest()` folds that digest in after the saved form,
and `seq_state_differs()` compares it, through the same function, as
part of the sequencer's compared set. The engine pairs compare the
compared set (section 5.2), so every one of them compares the whole
stop record: the machine pairs through `machine_compared_differs()`,
whose sequencer row is `seq_state_differs()`, and the run-ahead and
idle-skip pairs through `seq_state_differs()` itself; the machine pairs
also compare the machine stop record. The host rig's
`seq_host_state_digest()` starts from `seq_state_digest()` and folds
each store's dirty flag in itself. Neither the digest nor the
comparison reads the sequencer's error marks, which run-ahead and
lockstep may keep differently (`design-sequencer.md` §11.4).

### 6.5 Resets

`T_reset(state, context, kind)` applies one kind to a public owner in
place: values are written, `nested` resets each element in use with the
nested owner's kind, `keep` does nothing, and the reset hook runs last if
any rule is `hook`. A reset image is a reset applied to a copy: the host
commit installs a core reset with `host`, and the batch-end relation "a
core in reset equals its reset image" compares through
`seq_core_differs()`. Construction writes each parameter from the
configuration into every element of its field, applies `power_up` to
each public root and to each element of a private owner's public
fields, which gives a scratch word good parity, then writes the input of
section 5.5. A private owner's resets are its owning file's code: the
host commit empties both FIFOs of a core it resets.

### 6.6 The group state and shape steps

A group is in step when its members' group states are equal
(`design-partitions.md` §1.3): the values of their FIFO lines and of the
core fields `SEQ_GROUP_CORE_FIELDS` lists (`src/seq/seq_units.h`):

```c
#define SEQ_GROUP_CORE_FIELDS(X)	X(bool, ofifo_pending_valid)

/* What a core shows its group; a shape step reads nothing else. */
typedef struct seq_group_state {
#define X(type, name)	type name;
	CM2_SEQ_FIFO_LINES(X)
	SEQ_GROUP_CORE_FIELDS(X)
#undef X
} seq_group_state_t;
```

`seq_group_state_form()` and `seq_group_states_in_step()` expand the same
two lists, so every member is compared, and a `gang-skew` message names
the first that differs. The lines' provenance and the composite error,
which no group must agree on, are not in it, so no shape step reads them;
nor are the FIFO words' values or the output words' quarter tags, which
members that read their own sections hold differently while in step
(`design-partitions.md` invariant M6).

The lines give a shape step its counts. The output chips' word count is a
line. A core in reset holds no FIFO word and reads input capacity 0
(`design-sequencer.md` §6.5), so a core is in reset exactly when its
capacity reads 0 with its input chips empty, and otherwise its input chips
hold 512 words less the capacity. `seq_lines_form()` takes the lines'
values from `seq_fifo_lines()`, a function of the two word counts and the
reset state, which the shape steps call too, and so does
`seq_group_state()`, which forms a committed core's group state from its
counts without the provenance a host operation's group states never
read: equal to `seq_group_state_form()` of the core's lines by
construction.

Each kind of `cm2_seq_op_kind_t` has three parts, chosen by a `switch`
that `-Wswitch-enum` closes: a **guard step**, which may read anything of
the member and returns a stop with its provenance, or none; a **shape
step**, the pure function below; and the **effect**, the hand-written
commit of one member. A stop on any member stops the operation, which then
commits nothing.

```c
/*
 * op's outcome on a member whose group state is before, and the group
 * state it leaves, from op and before alone.
 */
typedef void	seq_shape_t(const cm2_seq_op_t *op,
		    const seq_group_state_t *before,
		    seq_group_state_t *after, cm2_seq_outcome_t *outcome);
```

| Kind | Guard step stops | Outcome | Group state after |
|---|---|---|---|
| PUSH | `push-in-reset` | DROPPED if the input chips hold 512 words, else ACCEPTED | accepted: one more input word |
| POP | none | WAIT if the output chips are empty, else ACCEPTED | accepted: one output word fewer, and if a pending word is held, one more and none held |
| READ | `register-mode-3`, `control-store-busy` | ACCEPTED | unchanged |
| WRITE | as READ, and `nvm-access` | ACCEPTED | in reset after a UCSR0 write exactly when the written RESET bit is set, after another write exactly when before; in reset before or after: no FIFO word, none pending; otherwise unchanged |

The guard steps are `register_stop()` and the reset test of
`seq_ififo_push_outcome()`; the shape steps hold the full and empty
tests (`src/seq/seq_hostops.c`). The WRITE row holds because the host
commit empties both FIFOs of a core whose installed registers are in
reset (`seq_host_commit_core()`). `decide_outcome()` runs the guard
step on every member and, when none stops, the shape step once, on the
lowest member's group state: a group is in step at every boundary
(invariant M6, `design-partitions.md` §4), so every member's group state
gives the same outcome and prediction. The commit does not take M6 on
trust: before anything changes, `check_in_step_before()` compares every
member's group state with the lowest member's, through
`seq_group_states_in_step()`, and refuses a group not in step with
`CM2_ERR_INTERNAL`, so the one prediction is provably each member's own.
Once `seq_host_batch()` has committed every member and ended its batch,
`commit_prepared()` forms each member's group state and compares it
with that prediction; a difference is `CM2_ERR_INTERNAL` naming the
operation, the member and the first difference, and the machine has
failed. Each effect is checked against the prediction, so members leave
in step. An operation prepared DROPPED or WAIT has no commit and
changes nothing, and a gang out of step meets the slot's in-step check
at its next slot. A shape step needing a value the group state lacks
does not compile until the value joins `SEQ_GROUP_CORE_FIELDS`, which
adds it to the comparison.

Two checks follow a host commit, each guarding its own property.
The batch end's relations (`design-sequencer.md` §5.9) guard each core
alone, after any commit: its registers agree with its memories and its
section's timing, as a pending word requires full output chips. A break
stops the process through `cm2_fatal()` before the prediction check
runs. The prediction check guards the operation: each member's group
state after it is the one the shape step computed from the group state
alone, which is what keeps members in step. It sees only cores that
keep the relations, and it catches an effect that leaves a consistent
core in the wrong state.

**Worked example.** A member's output chips hold 512 words and its core a
pending word. The POP's shape step gives ACCEPTED and 512 − 1 + 1 = 512
words, none pending; the effect pops the oldest word and moves the pending
word into the freed place. An effect that dropped the pending word
instead of moving it would leave 511 words and none pending, a core the
relations accept, and the prediction check fails at the first such POP,
on a single sequencer too. An effect that forgot the pending word
altogether would leave 511 words beside a pending word, which the batch
end's relation stops first.

### 6.7 Cost and termination

Generated functions take time linear in the elements in use; the largest
owner, a control store, holds 1 MiB per core. Loops run over schema counts
or lengths bounded by them. Nested owners are declared on lines above, so
recursion is at most as deep as the file has owners, and no input sets it.
The library and the generated code allocate nothing. The reader is linear
in the file but for sorting names; the rules' cost is in section 12.

## 7. Interfaces

### 7.1 The library

`src/core/schema.h` and `src/core/schema.c`, in `libcm2`, hold what
generated code calls and nothing that knows an owner:

```c
/* Receives an encoding's bytes, in order. */
typedef void	cm2_schema_sink_t(void *self, const uint8_t *bytes,
		    size_t length);
typedef struct cm2_schema_writer {
	cm2_schema_sink_t	*sink;
	void			*self;
} cm2_schema_writer_t;

/*
 * A saved form being read. Generated code reads it only through the
 * decoders, which check the bytes left first and only advance offset,
 * so offset never passes length. The restore entry point that owns the
 * input sets it up over the whole input.
 */
typedef struct cm2_schema_reader {
	const uint8_t	*bytes;
	size_t		 length;
	size_t		 offset;
} cm2_schema_reader_t;
```

It also holds:

- the set bits `CM2_SCHEMA_SAVED`, `_COMPARED` and `_RESET`, and
  `CM2_SCHEMA_SCALAR`, the index in a path of a field that is no array;
- `cm2_schema_difference_t`, a path of up to `CM2_ERROR_MESSAGE_MAX`
  bytes and two integer values;
- `cm2_schema_field_t`, the entry of `T_fields[]`, so a test walks any
  owner without naming its fields: the name; for a nested owner, its
  table and length; the kind, sets, width, count, maximum, mask, offset
  and element size; the indexes of the length and `unless=` fields, or
  `CM2_SCHEMA_NO_FIELD`; whether the field is an array, and whether its
  elements in use come from the live hook;
- the encoders `cm2_schema_put_u()`, `_bool()` and `_bytes()`;
- the decoders `cm2_schema_get_u()`, `_bool()` and `_bytes()`, which
  check that the bytes left hold what they read, refuse with
  `CM2_ERR_INVALID` otherwise and advance the offset past what they read,
  and through which the `prov` decoder of `src/febi/febi_prov.h` reads
  too;
- the refusals, which form the element's path within the error message:
  `cm2_schema_refuse()`, with a reason, and `_refuse_element()`, for an
  element that is no integer; `_refuse_above()` and `_refuse_mask()`,
  which give the bound's value; `cm2_schema_mismatch()` and
  `_mismatch_bytes()`, for a parameter unlike the machine's, the latter
  showing both whole up to 32 bytes, a SHA-256 digest, so two digests
  are told apart wherever they differ; and `cm2_schema_unexpected()` and
  `_unexpected_element()`, with `CM2_ERR_INTERNAL`, for an element an
  owning file's writers left other than a restore needs;
- `cm2_schema_prefix()` and `cm2_schema_nest()`, which put an element's
  path in front of a failed call's message and return the call's status,
  and with a NULL error record only return it;
- `cm2_schema_differ()` and `_differ_nest()`, which record the first
  difference;
- `cm2_schema_require_set()`, which stops through `cm2_fatal()` on a set
  other than the three, and `cm2_schema_zero()`, which tests bytes for
  zero.

### 7.2 Generated functions and hooks

For an owner of type `T_t` in a file whose context is `C_t`:

```c
void		T_encode(const T_t *, const C_t *, const cm2_schema_writer_t *);
size_t		T_max_bytes(const C_t *);
cm2_status_t	T_parameters(const T_t *, const C_t *,
		    cm2_schema_reader_t *, cm2_error_t *);	/* preflight */
cm2_status_t	T_parse(T_t *, const C_t *, cm2_schema_reader_t *,
		    cm2_error_t *);
cm2_status_t	T_relations(const T_t *, const C_t *, cm2_error_t *);
bool		T_differs(const T_t *a, const T_t *b, const C_t *,
		    uint32_t set, cm2_schema_difference_t *difference);
/* The owner's layout text (section 8): a property of the build. */
void		T_layout(const cm2_schema_writer_t *);

/* Public owners only. */
cm2_status_t	T_check(const T_t *, const C_t *, cm2_error_t *);
void		T_reset(T_t *, const C_t *, T_reset_t kind);	/* with kinds */
cm2_status_t	T_restore(T_t *, const C_t *, const uint8_t *bytes,
		    size_t length, cm2_error_t *);		/* restore */
extern const cm2_schema_field_t	T_fields[T_FIELD_COUNT];
```

A private owner's functions are `static` in its private include.
`T_check()` runs a parse's element checks, the relations of nested
transient owners and `T_relations()` on a state in memory; it calls a
nested owner's `T_check()` only when that one can refuse something (an
element check, an `unless` rule or a relations hook, there or nested
deeper), which the generator derives from the schema. The host commit's
register check is `seq_core_check()`. A broken precondition, such as a
set other than the three, stops through `cm2_fatal()` naming the
function and the owner. The hooks, a private owner's `static` in its
owning file:

| Hook | Prototype | Contract |
|---|---|---|
| check | `bool T_check_F(const C_t *, uint32_t index, const E *, const char **why)` | reads only its arguments; called within bounds; false with a static text |
| relations | `cm2_status_t T_relations_hook(const T_t *, const C_t *, cm2_error_t *)` | reads the state and context; `CM2_ERR_INVALID` with a message that begins with the path of a field of the owner, as `cm2_schema_refuse()` writes it, since each caller puts its own part of the path in front |
| reset | `void T_reset_hook(T_t *, const C_t *, T_reset_t)` | sets exactly the fields whose rule for the kind is `hook` |
| live | `uint32_t T_live(const C_t *, T_field_t)` | at most the count, from the context alone |
| get | `void T_get_F(const T_t *, uint32_t index, E *)` | private owners: copies an element out |
| set | `void T_set_F(T_t *, uint32_t index, const E *)` | private owners, during a restore only, which the hook checks, else `cm2_fatal()`, or for a nested owner the `mut` that handed it out: stores through the owning file's writer; none for a length, parameter or transient field |
| ref, mut | `const N_t *T_ref_F(const T_t *, uint32_t)`, `N_t *T_mut_F(T_t *, uint32_t)` | private owners nesting a private N; `mut` during a restore only, else `cm2_fatal()` |

E is `uint64_t` for an integer, `bool` or enumeration element and the
element's C type otherwise; a scalar's index is 0.

### 7.3 The generator and the build

```text
usage: state-gen [-I dir] [-e engine] [-o root] [-r rules] schema
```

`-I` adds a directory where the declared-name check finds quoted includes
(default `include` and `src`); `-e` names awklog's engine (default
`third_party/awklog/awklog.awk`); `-o` names the root the `output` paths
and the temporary directory are under, as for `microword-gen` (default
`.`); `-r` names the rules (default `tools/gen/state.dl`). Flags use
`getopt(3)`; the exit status is 0 on success and 1 otherwise; diagnostics
go to standard error. The generator links nothing from `libcm2`;
`microword-gen` links its `tools/gen/declared.c` for the same
declared-name check (`design-microword.md` §6.1).

`STATE_SCHEMAS` in the `Makefile` lists `src/core/timing.schema`,
`src/febi/state.schema`, `src/net/router.schema`,
`src/sprint/state.schema`, `src/io/io.schema`, `src/seq/state.schema`,
`src/core/machine.schema`, `src/frontend/funnel.schema` and
`tests/support/state.schema` (`design-snapshot.md` §5.4).
`make generate` runs `microword-gen`, then
`state-gen` per schema file. `make check-generated`, part of `make check`,
generates both generators' outputs into the build directory, compares
each with the tree, names each that differs and fails with
`run make generate` (`design-microword.md` §7.1); it also fails unless
the file a schema's `owning` line names is the one file under `src`,
`tests` and `tools` that includes its private include. `tests/check-ascii.sh`
covers `*.schema` and `*.dl`.

### 7.4 The owners' schema files

Each subsystem's design gives its schema file's context, owners, hooks and
resets: `src/core/timing.schema` (in part in section 5.6) in
`design-timing.md` §5.2; `src/febi/state.schema` in `design-febi.md`
§5.6, with the EEPROM image construction writes after the power-up
reset; `src/seq/state.schema` in `design-sequencer.md` §5.9, with, in
§7.1, the hooks `seq.c` defines around `src/seq/seq_state_gen.inc` and
the functions it exports (`seq_restore_state()`, `seq_save()`,
`seq_state_digest()`, `seq_state_differs()`), and, in §11.2, its
restore tests and the rig's restore-based setup; `src/net/router.schema`
in `design-router.md` §5.3, with the array part hooks that call its
generated functions in §7.1; `src/sprint/state.schema` in
`design-sprint-fpu.md` §5.5; `src/io/io.schema` in
`design-framebuffer.md` §5.4, with the I/O part's snapshot hooks, which
call its owners' generated functions, in §7.2.

## 8. Compatibility and migration

The cost model's form (`design-timing.md` §5.2) keeps its 26 bytes and
its fields' encodings in the order of its struct, which the slot
computation keeps (F7): the next start, the four pending records, the
section count and the waiting flag, so the section count and the flag
move from bytes 8 and 9 to bytes 24 and 25. A section count other than
the machine's is refused with `CM2_ERR_MISMATCH` instead of
`CM2_ERR_INVALID` (decision D10). The FEBI's
form (`design-febi.md` §5.6) changes in one place: the unit part's flags
byte becomes three bytes, one per `bool`, moving every later offset of the
unit part by 2. The sequencer's form is the encoding of `seq`. A layout
change is a change of the snapshot format. The generator emits, beside
each owner's encode and parse, `T_layout()`, which writes the owner's
**layout text** from the same model: every owner it reaches, each
declared before the owners that use it, as an `owner` line and one
`field` line per saved field in encoding order, with the field's kind,
its count formatted from the constant the struct uses, `live` and the
length field that governs it; and one `enum` line per enumeration a
saved field uses, with every value's number. The grammar is
`design-snapshot.md` §5.5's. A function rather than a string constant,
because a count may be a C constant that only the compiler knows. The
snapshot container's layout digest covers that text, so a layout change
changes which snapshots a build reads (decision D28); this design
defines no converter.

Each owner moves to the schema in steps that keep `make check` passing and
every engine pair bit-exact: its schema lines first give a struct with the
hand-written one's members, types and order (or the saved form's order
where that fixes one), with generated functions beside the hand-written
ones; each consumer then moves to a generated function, under a test
comparing the two on random states; then the hand-written lists go.
`docs/plan.md` schedules the owners' moves.

## 9. Failure handling, diagnostics and debuggability

| Failure | Detected by | State and cleanup | What the user sees |
|---|---|---|---|
| Saved form longer than its root's longest, short, with bytes left over, or with an element out of bounds | restore entry point, element pass | the cost model and the FEBI discard their copy; the sequencer fails, installs its power-up state again and the caller destroys the machine | `CM2_ERR_INVALID` naming the path, value and reason, or the lengths |
| Parameter unlike the machine's | parameter preflight, before any element is checked | as above | `CM2_ERR_MISMATCH` naming both values or digests |
| A private owner's length or transient field left other than a restore needs, a bug in the owning file's writers | element pass | as above | `CM2_ERR_INTERNAL` naming the path, the value if an integer, and the reason |
| Broken relation | relation pass, the sequencer's batch end | as above | `CM2_ERR_INVALID` naming the owner, element and relation |
| Group not in step before a host operation | host commit, before anything changes | the machine has failed | `CM2_ERR_INTERNAL` naming the operation, the group, the member and the first difference |
| Failed prediction check | host commit | the machine has failed | `CM2_ERR_INTERNAL` naming the operation, member and first difference |
| Broken precondition; a private `set` or `mut` hook outside a restore | generated code, hook | the process stops | `cm2_fatal()` naming the function and owner |
| Refused schema line, violated constraint, awklog failure, bad rows, unwritable output | reader, awklog, `posix_spawnp()`, emitter, writer | tree unchanged or holding complete outputs; temporaries removed | `FILE:LINE: message`; a line naming the schema file, then awklog's `state.dl:LINE:COL: error: ...`; or `state-gen: ...`; exit 1 |
| Committed output unlike a fresh generation | `make check-generated` | none | `check-generated: PATH differs from its schema`, then `check-generated: FAILED: run make generate` |
| A private include included by a file other than its owning file, or not by it | `make check-generated` | none | `check-generated: INCLUDE is included by FILES, not by OWNING alone`, then a `FAILED` line |

Messages give the path, the value in hexadecimal and the reason, in the
schema's names, never a host address, as
`seq.core[1].stack_depth = 0x22: above its maximum 0x21`. `T_fields[]`
prints any public owner by name; failed engine pairs and snapshot-continue
harnesses print the first difference; generated structs carry each
field's `means` text; with `STATE_GEN_KEEP` set, `state-gen` keeps and
prints its temporary directory, so the facts can be queried by hand.

## 10. Security

The design keeps design §2.4's rules in full and adds no other hardening:
no input and no guest action causes host undefined behavior or an access
outside emulator memory.

- **Saved forms** are untrusted. The generated parse is their one reader,
  and it reads only through the bounds-checked decoders, bounds every
  length, count and value before use, recurses only as deep as the file
  nests owners, and writes private owners only through their owning
  file's writers; the restore entry point refuses an input longer than
  its root's longest form and trailing bytes (sections 6.2, 6.3).
- **The write funnels** stay closed by construction: a private owner's
  hooks and generated functions are `static` in its owning file, and its
  `set` and `mut` hooks stop through `cm2_fatal()` outside a restore.
  Guest actions reach state only through these funnels, and the
  prediction check turns a model bug a guest provokes into a failed
  machine with a diagnostic.
- **Schema files and rules** are developers' files, still read with
  bounds; the facts hold only checked names and constant symbols, and a
  `means` text holds no `*/` or `/*`. **awklog** is vendored, pinned by commit and
  hash (design §2.2), and run as section 6.1 step 3 states, never through
  a shell.

**Residual risk.** A check or relation hook with a bug can accept a state
the running code later fails on. Relation hooks are the functions the
running code checks with, and the restore fuzz targets run every accepted
state under the sanitizers, which narrows the gap without closing it; such
a state fails the machine or stops it through `cm2_fatal()`, never
reaching memory outside the emulator's. A second file including a private
include would see the private structs; `make check-generated` refuses any
includer but the owning file the schema names.

## 11. Verification and testing

### 11.1 Map

| Requirement | Tests |
|---|---|
| F1, S1 | `make check-generated`; the build; the snapshot-continue harnesses (11.5) |
| F2, S2, F8 | coverage (11.3); golden saved forms of the cost model and the FEBI |
| F3, S3 | the set test (11.2); the snapshot-continue harnesses; engine pairs |
| F4, F5, S4, F9 | restore and relations (11.4); fuzzing (11.6) |
| F6, S6 | the group state (11.4); `design-partitions.md`'s M6 property test |
| F7 | each migration step compares the hand-written and the generated function on random states |
| F10, S5, S7, N4 | the generator's tests (11.2) |
| F11 | sections 11.2 to 11.6 |
| N1 | `cm2-bench` before and after (section 12) |
| N2 | `make check-generated` in `make check`; no object depends on a generator |
| N3 | `make check-ascii`, `make check-ubsan`, the readability review |

### 11.2 The generator

In `tests/gen/`, under BWK awk, mawk and gawk where present:

- golden outputs for two small schema files, one with a private owner,
  byte for byte, and a second run writing the same bytes; the sets of the
  test owner `sample`, which has a field of every kind, role and
  attribute;
- one crafted line per reader refusal and per limit exceeded by one (1 MiB
  plus a byte, a 1,001-byte line, 10,001 lines, a 48-byte name, `not`, 65
  owners, 513 fields, 9 reset kinds, 257 enumeration values, a kind naming
  an owner on a line below, a `means` text holding `*/` or `/*`), each
  with its `FILE:LINE` message and no file written;
- a schema per comparison the reader leaves to C: a negative C constant
  as a maximum, as a length field's maximum against its array's count,
  as a reset value and as a `restore=` value; a reset or `restore=`
  number beyond a `max=` or `mask=` given as a C constant; and a
  `ctype=` the generator does not know that is signed, or that cannot
  hold the field's maximum (`bool` for a `u8`): each generates, and its
  output fails to compile on a static assertion;
- an owner of 400 fields, more names than the declared-name record
  first holds, generates under the sanitizers and its output compiles;
- one planted mistake per constraint, each failing with one report naming
  its schema line, as `host-measurements.md` §7 ran them on hand-written
  facts; a misspelled head and a misspelled body predicate in a copy of
  the rules, given with `-r`, each failing as a warning made an error;
- stand-in engines, given with `-e`, that exit 0 with bytes on standard
  error, write rows out of order or write four blocks; a missing awk; an
  unwritable output directory, which leaves no temporary file; and an
  output root whose name holds `=`, which runs as any other.

### 11.3 Coverage

`tests/support/` holds `schema_random()` and `schema_flip()`, which draw a
random state of a public owner within its bounds and change one element,
redrawing at most 64 times while a check hook refuses, with a fix-up per
owner that has a relation hook. For every public owner, on random states:
encode then parse gives a state that does not differ; flipping one element
makes `T_differs()` report exactly its path in each set holding it,
changes the encoding when the element is saved, and leaves the encoding,
and so every digest, unchanged when it is transient; after
`T_reset()` every value and nested rule holds and the hook touched only
`hook` fields; `T_check()` accepts every random state and refuses each
value just outside a bound. For every enumeration field of every public
owner, found through `T_fields[]`, each value below the count, in every
element, encodes, parses back to itself and passes `T_check()`, and the
count is refused; a mask equal to the maximum would refuse 1 in the
three-value `seq_pm_next`, `seq_ofifo_held` and `seq_page_mode`. Every
random state's encoding is at most `T_max_bytes()` long, and a state
with every length, live count and `prov` list at its bound, which the
encoder writes without checks, exactly that long. A sequencer restored
from the saved form of a random rig state saves back to the same bytes,
and `seq_state_differs()` over the saved set finds nothing between it
and the original. The library's and `prov` decoders refuse input one
byte short, a `bool` byte 2, unordered or over-long lists, identifier 0
and `CM2_INFERENCE_COUNT`.

### 11.4 Restore, relations and the group state

- Each relation hook and `unless` rule refuses two elements valid alone,
  whichever comes first in the form; the cost model's and the FEBI's
  restores leave the state unchanged on a refusal at the last element; a
  timing state with another section count and a FEBI form with another
  EEPROM digest in its last unit, a parameter nested two owners deep,
  are refused with `CM2_ERR_MISMATCH` naming both values, also when an
  element before the parameter is one its check refuses, a flag byte 2,
  a code above its maximum or a form cut short after the parameter, and
  a FEBI form whose R0 joins sequencers out of step with
  `CM2_ERR_INVALID` naming R0. A valid 26-byte timing form restores, though 18 bytes remain
  when its first pending record's parse begins, against that record's
  longest form of 4; each entry point refuses its root's longest form
  plus one byte.
- The sequencer's restore tests, including the fatal stop of its `set` and
  `mut` hooks outside a restore, are in `design-sequencer.md` §11.2.
- The test schema's private box stands for them in `tests/`: parameters
  of each private form (an integer, an enumeration, a byte string and a
  nested public owner) unlike the machine's are refused with
  `CM2_ERR_MISMATCH`, an enumeration's value above its maximum and a form
  whose cell holds a word its check refuses before the parameter among
  them, `unless` rules on a private owner refuse a nonzero
  integer and byte string, each writer fault the owning file can plant (a
  word stored but not counted, a transient flag, set or byte string left
  other than its `restore=` value) is refused with `CM2_ERR_INTERNAL`
  and leaves the box equal in the compared set, transient fields
  included, to a copy taken before, and a parse with no restore open
  stops the process at its first `set` hook.
- A transient owner's relation hook that refuses its `restore=` values
  under some context refuses every restore of its parent under that
  context, leaving the destination as it was, and `T_check()` of the
  parent refuses an element of it that breaks the relation.
- For each operation kind, on single cores with and without a pending
  word, chips empty, half full and full, in and out of reset, running and
  halted, the shape step's prediction equals what the effect leaves and
  its outcome is one `cm2_seq_outcome_allowed()` allows; a prediction
  differing in each member of the group state in turn is named; an R0
  write grouping a core that holds a pending word with one that holds none
  raises `gang-skew` naming `ofifo_pending_valid`; the M6 property test
  runs with the shape steps.

### 11.5 Snapshot-continue harnesses

Each owner with a saved form has a harness on its test rig showing that
its saved set is enough to continue a run: run a random script to a random
boundary; save the owner's root; restore the form into a second rig
through the owner's restore entry point; run the rest of the script on
both rigs; compare the owner's saved set, with `CM2_SCHEMA_SAVED`,
wherever the script compares and at its end, and the rigs' other parts by
their digests. The sequencer and cost model harness
(`tests/support/seq_rig.c`) restores a fresh sequencer with
`seq_restore_state()` and the timing state with `cm2_timing_restore()`
and runs random microcode with host traffic on one, two and four cores;
the FEBI harness (`tests/support/febi_rig.c`) restores through
`febi_restore()` and runs random register cycles with FIFO traffic. State
outside the schema, or a role that leaves out state the run depends on,
makes the restored run diverge. The machine-level harness, over every
root of a snapshot with the funnel and the budget's totals, is
`design-snapshot.md`'s (§11.3).

### 11.6 Fuzzing and sanitizers

`fuzz_timing`, `fuzz_febi_restore` and `fuzz_seq_restore` feed their
restores, the last on fresh one-, two- and four-core machines whose
control stores it fills with zero words (`design-sequencer.md` §11.6);
each runs an accepted state for a bounded number of steps and requires
no internal error. The replay of `fuzz_seq_restore`'s corpus requires
each seed marked valid to be accepted, so a schema change that turns a
valid seed into a refusal fails `make check`. Every build replays their
corpora, which
`tests/tools/state-corpus.c` seeds with the generated encoders and
`seq_save()`, so no script copies a layout. `make check-asan` and
`make check-ubsan` are required for changes to the library, the
generator, the generated code and the restores.

## 12. Performance

The slot computation reads the same `seq_core_t`, and the cost model's
slot function reads the timing state by member name. Two hot consumers
become generated straight-line code, as an X-macro expansion gives: the
register check, which the host commit runs twice on each member of a READ
or WRITE (`form_batch()` and `seq_host_commit_core()`), and idle
skipping's core comparison at every skip (`still_repeats()`), which adds
a copy of the core, 496 bytes (`sizeof` measured, `host-measurements.md`
§7). The prediction check adds to each host operation one group state
and one shape step, from the lowest member, and per member of its group
two comparisons of eleven values, one before the operation and one
after. A generated check calls a nested owner's
check only when that one can refuse something (§7.2).

This design predicts no run-time number. Each change to `src/seq/` or
`src/core/timing.c` comes with before-and-after `cm2-bench` numbers on the
primary host, median of five, against the commit before: `timing-slot`,
`timing-period`, `fe-idle-blink` (`design-sequencer.md` §12), the suite's
wall time, and `seq-host`, a workload this design adds (10^6 host
operations, PUSH, POP, READ and WRITE in turn, on a gang of four
sequencers over an 8,192-processor array, in ns per operation).

Generation runs in `make check`. The pinned awklog evaluates the rules
over synthetic one-file facts of 75 fields in 0.08 to 0.10 s under BWK
awk and of 150 fields in 0.17 to 0.20 s, on a host loaded by other work,
mawk and gawk taking less (measured, `host-measurements.md` §7). The
schema files hold about 75 fields (the sequencer's), 35 (the FEBI's)
and 8 (the cost model's), counted from the structs they declare, so
`make check-generated` spends well under a second in awk (estimated
from those times).

## 13. Portability

All the code is C17; the generator's one platform call, `posix_spawnp()`,
exists on macOS and Linux. awklog needs a POSIX awk and `/dev/stderr`,
which both have, and gives the same rows under BWK awk, mawk and gawk
(awklog `README.md`, "Portability"; `host-measurements.md` §7). Saved
forms and outputs depend on no host, locale, time or absolute path.

## 14. Dependencies

**awklog**, the project owner's Datalog engine in POSIX awk, BSD-2-Clause,
maintained by its author: `awklog.awk` and its `LICENSE`, vendored
unmodified under `third_party/awklog/` at commit `c0e57ed` (warnings as
errors, headless constraints, typed sorting), its `sh` wrapper not
vendored; design §2.2 pins the commit and the files' SHA-256. It pays for
itself because the relational checks are a page of rules, each beside its
meaning, instead of C loop nests that grow with each attribute, and awk is
on every host, so `make check` always regenerates. It costs two vendored
files and a fraction of a second per `make check` (section 12).

## 15. Alternatives considered

**relic, linked in-process.** relic, also the project owner's, is a
Datalog engine with a C library (relic 1.0.0, revision `856d228`,
`include/relic.h`) and the stronger engine. awklog fits this generator
better: it needs no build or install, so the regeneration in `make check`
never skips for a missing tool, and as a subprocess it keeps a second
library out of the generator. The engine sits behind facts in and rows
out, so moving to relic changes only step 3 of section 6.1.

**Other generators.** Hand-written Datalog as the source would need a
numbered column and a rule to keep the table's order, and its diagnostics
would name facts, not lines. Checks in C would be a loop nest per relation
between lines. Extended X-macro lists need no generator, but checks
relating rows are beyond the preprocessor.

**A run-time table walker.** One library walking descriptor tables needs
every representation through generic pointers and offsets, which private
owners give only by exposing their structs, and turns the register check
and idle skipping's comparison into walks slower than straight-line code.

**Private owners' code in the shared source.** Generated code in an
ordinary source file reaches a private struct through external hooks any
file can call, so the restore's install of a core and its way to the
memories leave `seq.c`'s funnel, each needing a check of its callers.

**Other ways to keep a group in step.** Comparing whole cores is too
strong, since members compute different data; a list of what host
operations read is only as good as the list; comparing members' group
states after each operation finds a skew on gangs only. The shape step
makes equal outcomes follow from equal group states, and its prediction
check finds the same bug on one core.

## 16. Risks and open questions

| Risk | Likelihood | Impact | Mitigation |
|---|---|---|---|
| A shape step derives a count or reset state wrongly in a corner | low | an internal error in tests | the prediction check over the states of section 11.4, on one core |
| A private hook bypasses its file's writer | low | a broken invariant, such as a stale decoded word | the hooks are the owning file's own functions; the decoded-word restore test |
| A missing relation lets restore accept a state the running code fails on | medium | `cm2_fatal()` on a hostile snapshot | relation hooks are the functions the running code checks with; restore fuzzing |
| The schema language collects special cases | medium | a generator as complex as what it replaces | an attribute enters only with a correctness argument and a constraint or reader check |
| awklog slows or behaves other than section 6.1 relies on | low | a slower suite; failed generation | the emitter's row checks; the generator's tests; relic behind the same interface |

Open questions, each with a recommendation:

1. **The FEBI's flags byte:** three one-byte flags (recommended: one
   encoding per kind) or a kind packing `bool` fields into one byte.
   Settled by whether any FEBI saved form must stay readable as it is.
2. **The host generation:** canonical (recommended: 8 bytes cost less
   than arguing that no output reads it) or a member.
3. **Stop records** stay members (recommended), because a restore builds a
   running machine. `seq_save()` therefore refuses a stopped sequencer
   with `CM2_ERR_INVALID` (`design-sequencer.md` §7.1), so no saved form
   stands for a stopped run whose restore would drop the stop and accept
   operations the stopped machine refuses. Saving stopped machines would
   need kinds for static names and a restore that rebuilds the stop.
4. **Wire formats** stay outside the schema (recommended), each with
   `_Static_assert` on its struct's size, so an added member fails the
   build until its encoding is decided.

## 17. References

- [design.md](design.md): §§2.1, 2.2, 2.4, 3, 12.1, 14; decisions D10,
  D13, D23, D27.
- [design-sequencer.md](design-sequencer.md): §§5.1, 5.9, 6.5, 6.9, 6.11,
  7.1, 11.2, 11.4, 12.
- [design-partitions.md](design-partitions.md): §1.3, M6, §5.6.
- [design-febi.md](design-febi.md): §§5.6, 10.1.
- [design-timing.md](design-timing.md): §§5.2, 6.4.
- [design-microword.md](design-microword.md): §§6.1, 7.1.
- [design-array.md](design-array.md): §§7.1, 7.8.
- [host-measurements.md](host-measurements.md): §7.
- [style.md](style.md): names and typedefs, `CM2_UNUSED`, `getopt(3)`.
- cm2's code at commit `5312ad4`: `src/seq/` (`seq.c`, `seq_digest.c`,
  `seq_store.c`, `seq_fifo.c`, `seq_types.h`, `seq_port.h`, `seq_host.c`,
  `seq_hostops.c`, `seq_slot.c`, `seq_skip.c`, `seq_units.h`), `src/febi/`
  (`febi.h`, `febi.c`, `saved.c`), `src/core/` (`timing.c`, `machine.c`,
  `digest.h`), `tests/support/` (`seq_rig.c`, `seq_rig_host.c`,
  `febi_rig.c`, `machine_pairs.c`), `tools/gen/microword-gen.c`.
- awklog (`github.com/stass/awklog`), commit
  `c0e57ed8eb476a7aa4f61de815227fc278254c81` (2026-10-24): `README.md`,
  "Output formats", "Diagnostics and exit status", "Running awklog.awk
  directly", "Numbers", "Portability".
- relic 1.0.0, revision
  `856d22847070a401ad1714eb9b3e3b91e5ad872b`: `include/relic.h`.
