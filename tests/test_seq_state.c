/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The sequencer's state through its schema, src/seq/state.schema, on
 * machines of one, two and four sequencers:
 *
 * - seq_save() of a restored random machine gives back, byte for byte,
 *   the form the test encoded by hand from the root's order
 *   (seq_form_encode()), and the restored machine holds what the form
 *   held, every store dirty and decoded from its raw words; no form is
 *   longer than seq_saved_max_bytes(), which the form with every FIFO
 *   full reaches; the compact form without the stores expands to the
 *   saved form (seq_form_expand());
 * - a difference in each part of the root (a core's registers, a store
 *   word, a scratch word, a FIFO's count and words, the host generation)
 *   is named by seq_state_differs() in the saved set and changes the
 *   digest; the store's dirty flag is compared and digested but not
 *   saved;
 * - restore refuses each fault a form can hold (its length, a value
 *   beyond its width, its codes or its mask, a flag byte 2, an unless
 *   rule, a check hook, a relation hook and a relation beyond the
 *   registers), naming the field or relation, leaving the sequencer
 *   failed and its state as seq_create() made it, also when the fault is
 *   the form's last element; a used sequencer is refused before anything
 *   changes;
 * - seq_save() refuses a stopped sequencer with CM2_ERR_INVALID and a
 *   failed one with CM2_ERR_INTERNAL, writing nothing;
 * - seq_register_read() reads every register of the schema's list by
 *   its name.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/error.h>
#include <cm2/microcode.h>

#include "core/schema.h"
#include "harness.h"
#include "seq/microword.h"
#include "seq/seq.h"
#include "seq/seq_state_gen.h"
#include "seq/seq_units.h"
#include "support/seq_fixture.h"
#include "support/seq_form.h"
#include "support/seq_rig.h"
#include "support/seq_rig_host.h"

/* Random machines restored per number of sequencers. */
#define STATES		12
/* The address the tests' words sit at; any address serves. */
#define WORD_ADDRESS	100

#define FIELD(name, value)	{ MICROWORD_FIELD_##name, (value) }

static const uint32_t core_counts[] = { 1, 2, 4 };

static bool
open_fixture(test_context_t *t, seq_fixture_t *f, uint32_t cores)
{
	cm2_error_t error = { 0 };

	return (TEST_REQUIRE_STATUS(t, seq_fixture_init(f, cores,
	    t->fastpaths, &error), CM2_OK, &error));
}

/* A sequencer of the fixture's parameters, fresh from seq_create(). */
static seq_t *
fresh_seq(seq_fixture_t *f)
{
	cm2_error_t error = { 0 };
	seq_t *seq;

	if (seq_create(seq_params_of(f->seq), &f->budget, &seq, &error) !=
	    CM2_OK) {
		fprintf(stderr, "fresh_seq: %s\n", error.message);
		abort();
	}
	return (seq);
}

/* The digest of a sequencer as seq_create() makes it. */
static uint64_t
fresh_digest(seq_fixture_t *f)
{
	seq_t *seq = fresh_seq(f);
	uint64_t digest = seq_state_digest(seq);

	seq_destroy(seq, &f->budget);
	return (digest);
}

/* Restore bytes into a fresh sequencer, which the caller destroys. */
static cm2_status_t
restore_bytes(seq_fixture_t *f, const uint8_t *bytes, size_t length,
    seq_t **seq, cm2_error_t *error)
{
	bool stopped;

	*seq = fresh_seq(f);
	cm2_error_clear(error);
	return (seq_restore_state(*seq, &f->machine, bytes, length, &stopped,
	    error));
}

static bool
fifos_equal(const seq_fifo_copy_t *a, const seq_fifo_copy_t *b)
{
	if (a->count != b->count)
		return (false);
	for (uint32_t i = 0; i < a->count; i++) {
		if (a->word[i].data != b->word[i].data ||
		    a->word[i].parity_ok != b->word[i].parity_ok)
			return (false);
	}
	return (true);
}

static bool
ofifos_equal(const seq_ofifo_copy_t *a, const seq_ofifo_copy_t *b)
{
	if (a->count != b->count)
		return (false);
	for (uint32_t i = 0; i < a->count; i++) {
		if (a->word[i].data != b->word[i].data ||
		    a->word[i].parity_ok != b->word[i].parity_ok ||
		    a->word[i].quarter != b->word[i].quarter)
			return (false);
	}
	return (true);
}

/*
 * Whether two forms hold the same state: the registers by the schema's
 * comparison, the memories word for word, and the host generation.
 */
static bool
forms_equal(const seq_form_t *a, const seq_form_t *b, const char **what)
{
	for (uint32_t x = 0; x < a->cores; x++) {
		*what = "registers";
		if (seq_core_differs(&a->core[x], &b->core[x], NULL,
		    CM2_SCHEMA_COMPARED, NULL))
			return (false);
		*what = "store";
		for (uint32_t w = 0; w < CM2_CONTROL_STORE_WORDS; w++) {
			if (cm2_microword_differs(&a->store[x][w],
			    &b->store[x][w], NULL, CM2_SCHEMA_COMPARED, NULL))
				return (false);
		}
		*what = "scratch";
		for (uint32_t i = 0; i < a->scratch_words; i++) {
			if (a->scratch[x][i].data != b->scratch[x][i].data ||
			    a->scratch[x][i].parity_ok !=
			    b->scratch[x][i].parity_ok)
				return (false);
		}
		*what = "FIFOs";
		if (!fifos_equal(&a->ififo[x], &b->ififo[x]) ||
		    !ofifos_equal(&a->ofifo[x], &b->ofifo[x]))
			return (false);
	}
	*what = "host generation";
	return (a->host_generation == b->host_generation);
}

/*
 * Every store of seq is dirty, and its decoded words at the given
 * addresses are microword_decode()'s of its raw words, field by field.
 */
static bool
stores_rebuilt(const seq_t *seq, uint32_t cores, uint16_t first,
    uint32_t count)
{
	for (uint32_t x = 0; x < cores; x++) {
		const seq_store_t *store = seq_core_store(seq, x);
		const cm2_microword_t *raw = seq_store_raw(store);
		const microword_t *decoded = seq_store_decoded(store);

		if (!seq_store_dirty(store))
			return (false);
		for (uint32_t i = 0; i < count; i++) {
			uint16_t address = (uint16_t)(first + i);
			microword_t expected;

			microword_decode(&raw[address], &expected);
			for (int id = 0; id < MICROWORD_FIELD_COUNT; id++) {
				if (microword_field_value(&decoded[address],
				    (microword_field_id_t)id) !=
				    microword_field_value(&expected,
				    (microword_field_id_t)id))
					return (false);
			}
		}
	}
	return (true);
}

/*
 * The compact form's expansion is the saved form, on machines of one,
 * two and four sequencers whose FIFOs hold a different number of words
 * on each core, so each memories element begins at another offset; a
 * fresh machine's stores hold zero words, as the expansion's do.
 */
static void
test_compact_form(test_context_t *t)
{
	seq_form_bytes_t full = { 0 }, compact = { 0 }, expanded = { 0 };
	cm2_seq_word_t word = { .parity_ok = true };
	seq_form_t *form;
	seq_fixture_t f;

	for (size_t c = 0; c < CM2_NITEMS(core_counts); c++) {
		if (!open_fixture(t, &f, core_counts[c]))
			break;
		form = seq_form_take(f.seq);
		for (uint32_t x = 0; x < form->cores; x++) {
			for (word.data = 0; word.data < 3 * x + 1; word.data++)
				(void)seq_form_push(form, x, SEQ_FIFO_INPUT,
				    &word);
			for (word.data = 0; word.data < 5 * x; word.data++)
				(void)seq_form_push(form, x, SEQ_FIFO_OUTPUT,
				    &word);
		}
		form->host_generation = 0x0123456789abcdefull;
		seq_form_encode(form, &full);
		seq_form_encode_compact(form, &compact);
		seq_form_expand(compact.bytes, compact.length, form->cores,
		    form->scratch_words, &expanded);
		TEST_CHECK(t, expanded.length == full.length &&
		    memcmp(expanded.bytes, full.bytes, full.length) == 0,
		    "%u sequencers: the expansion of %zu compact bytes is "
		    "%zu bytes, not the saved form's %zu",
		    (unsigned int)form->cores, compact.length,
		    expanded.length, full.length);
		seq_form_free(form);
		seq_fixture_fini(&f);
	}
	seq_form_bytes_free(&full);
	seq_form_bytes_free(&compact);
	seq_form_bytes_free(&expanded);
}

/*
 * Random machines restore and save back byte for byte the form encoded
 * by hand, and hold what it held; every form is within the bound, which
 * the form with every FIFO full meets exactly.
 */
static void
test_round_trip(test_context_t *t)
{
	uint64_t rng = 0x5e9a7e57;
	unsigned int round_trips = 0;

	for (size_t c = 0; c < CM2_NITEMS(core_counts); c++) {
		seq_form_bytes_t encoded = { 0 }, saved = { 0 };
		cm2_seq_word_t word = { .data = 7, .parity_ok = true };
		cm2_error_t error = { 0 };
		size_t longest;
		seq_fixture_t f;
		seq_form_t *form, *back;
		const char *what;
		seq_t *seq;

		if (!open_fixture(t, &f, core_counts[c]))
			return;
		longest = seq_saved_max_bytes(f.seq);
		for (int n = 0; n < STATES; n++) {
			form = seq_form_take(f.seq);
			for (uint32_t x = 0; x < f.cores; x++)
				seq_fixture_random_form(form, x, &rng);
			form->host_generation = seq_fixture_random(&rng);
			seq_form_encode(form, &encoded);
			TEST_CHECK(t, encoded.length <= longest,
			    "a form of %zu bytes, above the bound %zu",
			    encoded.length, longest);
			if (!TEST_REQUIRE_STATUS(t, restore_bytes(&f,
			    encoded.bytes, encoded.length, &seq, &error),
			    CM2_OK, &error)) {
				seq_destroy(seq, &f.budget);
				seq_form_free(form);
				break;
			}
			TEST_CHECK(t, stores_rebuilt(seq, f.cores,
			    form->core[0].next_address, 16), "%u sequencers: "
			    "a restored store is clean or not decoded from its "
			    "raw words", (unsigned int)f.cores);
			seq_form_save(seq, &saved);
			TEST_CHECK(t, saved.length == encoded.length &&
			    memcmp(saved.bytes, encoded.bytes,
			    encoded.length) == 0, "%u sequencers, state %d: "
			    "seq_save() gives %zu bytes, not the %zu encoded",
			    (unsigned int)f.cores, n, saved.length,
			    encoded.length);
			back = seq_form_take(seq);
			TEST_CHECK(t, forms_equal(form, back, &what),
			    "%u sequencers, state %d: the restored %s differ",
			    (unsigned int)f.cores, n, what);
			round_trips++;
			seq_form_free(back);
			seq_form_free(form);
			seq_destroy(seq, &f.budget);
			if (t->failures != 0)
				break;
		}

		form = seq_form_take(f.seq);
		for (uint32_t x = 0; x < f.cores; x++) {
			while (seq_form_push(form, x, SEQ_FIFO_INPUT, &word))
				continue;
			while (seq_form_push(form, x, SEQ_FIFO_OUTPUT, &word))
				continue;
		}
		seq_form_encode(form, &encoded);
		TEST_CHECK(t, encoded.length == longest, "%u sequencers: the "
		    "form with every FIFO full is %zu bytes, the bound %zu",
		    (unsigned int)f.cores, encoded.length, longest);
		seq_form_free(form);
		seq_form_bytes_free(&encoded);
		seq_form_bytes_free(&saved);
		seq_fixture_fini(&f);
	}
	TEST_CHECK(t, round_trips == STATES * CM2_NITEMS(core_counts),
	    "%u of %u round trips", round_trips,
	    (unsigned int)(STATES * CM2_NITEMS(core_counts)));
}

/* One difference planted in a form, and the path that names it. */
typedef struct flip {
	const char	*path;
	void		(*plant)(seq_form_t *form);
} flip_t;

static void
flip_register(seq_form_t *form)
{
	form->core[1].reg[5] ^= 1;
}

static void
flip_store_word(seq_form_t *form)
{
	cm2_microword_t raw = form->store[1][WORD_ADDRESS];

	raw.word[2] ^= 4;
	seq_form_put(form, 1, WORD_ADDRESS, &raw);
}

static void
flip_scratch_word(seq_form_t *form)
{
	form->scratch[0][3].data ^= 0x100;
}

static void
flip_ififo_count(seq_form_t *form)
{
	cm2_seq_word_t word = { .data = 9, .parity_ok = true };

	(void)seq_form_push(form, 0, SEQ_FIFO_INPUT, &word);
}

static void
flip_ofifo_word(seq_form_t *form)
{
	form->ofifo[1].word[1].parity_ok = !form->ofifo[1].word[1].parity_ok;
}

static void
flip_generation(seq_form_t *form)
{
	form->host_generation++;
}

/*
 * A difference in each part of the root is named in the saved set and
 * changes the digest; two machines alike but for a store's dirty flag
 * differ in the compared set alone, and digest alike, since the digest
 * hashes the saved form.
 */
static void
test_flip(test_context_t *t)
{
	static const flip_t flips[] = {
		{ "core[1].reg[5]", flip_register },
		{ "memories[1].store[100].word[2]", flip_store_word },
		{ "memories[0].scratch[3].data", flip_scratch_word },
		{ "memories[0].ififo_count", flip_ififo_count },
		{ "memories[1].ofifo[1].parity_ok", flip_ofifo_word },
		{ "host_generation", flip_generation },
	};
	cm2_seq_word_t word = { .data = 1, .parity_ok = true };
	seq_form_bytes_t bytes = { 0 };
	cm2_schema_difference_t difference;
	cm2_error_t error = { 0 };
	seq_t *base, *flipped;
	seq_form_t *form;
	seq_fixture_t f;

	if (!open_fixture(t, &f, 2))
		return;
	form = seq_form_take(f.seq);
	for (uint32_t x = 0; x < 2; x++) {
		(void)seq_form_push(form, x, SEQ_FIFO_INPUT, &word);
		(void)seq_form_push(form, x, SEQ_FIFO_OUTPUT, &word);
		(void)seq_form_push(form, x, SEQ_FIFO_OUTPUT, &word);
	}
	seq_form_encode(form, &bytes);
	seq_form_free(form);
	if (!TEST_REQUIRE_STATUS(t, restore_bytes(&f, bytes.bytes,
	    bytes.length, &base, &error), CM2_OK, &error))
		goto out;

	for (size_t i = 0; i < CM2_NITEMS(flips); i++) {
		form = seq_form_take(base);
		flips[i].plant(form);
		seq_form_encode(form, &bytes);
		seq_form_free(form);
		if (!TEST_REQUIRE_STATUS(t, restore_bytes(&f, bytes.bytes,
		    bytes.length, &flipped, &error), CM2_OK, &error)) {
			seq_destroy(flipped, &f.budget);
			break;
		}
		TEST_CHECK(t, seq_state_differs(base, flipped,
		    CM2_SCHEMA_SAVED, &difference) &&
		    strcmp(difference.path, flips[i].path) == 0,
		    "planted %s, the saved set differs at %s", flips[i].path,
		    difference.path);
		TEST_CHECK(t, seq_state_digest(base) !=
		    seq_state_digest(flipped), "planted %s and the digest "
		    "did not change", flips[i].path);
		seq_destroy(flipped, &f.budget);
	}

	/* A restored store is dirty; identifying it clears the flag. */
	if (TEST_REQUIRE_STATUS(t, restore_bytes(&f, bytes.bytes, bytes.length,
	    &flipped, &error), CM2_OK, &error)) {
		seq_t *clean;

		(void)restore_bytes(&f, bytes.bytes, bytes.length, &clean,
		    &error);
		for (uint32_t x = 0; x < 2; x++)
			TEST_CHECK(t, !seq_core_differs(seq_core(flipped, x),
			    seq_core(clean, x), seq_params_of(clean),
			    CM2_SCHEMA_COMPARED, &difference),
			    "two restores of one form leave sequencer %u's "
			    "registers apart at %s", (unsigned int)x,
			    difference.path);
		seq_core_store_identified(clean, 1, &(seq_identified_t){ 0 });
		TEST_CHECK(t, !seq_state_differs(flipped, clean,
		    CM2_SCHEMA_SAVED, NULL), "the dirty flag is saved");
		TEST_CHECK(t, seq_state_differs(flipped, clean,
		    CM2_SCHEMA_COMPARED, &difference) &&
		    strcmp(difference.path, "memories[1].store_dirty") == 0,
		    "the dirty flag is not compared: %s", difference.path);
		TEST_CHECK(t, seq_state_digest(flipped) ==
		    seq_state_digest(clean), "the dirty flag is digested");
		seq_destroy(clean, &f.budget);
	}
	seq_destroy(flipped, &f.budget);
	seq_destroy(base, &f.budget);
out:
	seq_form_bytes_free(&bytes);
	seq_fixture_fini(&f);
}

/*
 * Restore of bytes into a fresh sequencer is refused with expected,
 * naming needle, and leaves the sequencer failed, no batch open and its
 * state as seq_create() made it.
 */
static void
check_refused(test_context_t *t, seq_fixture_t *f, const uint8_t *bytes,
    size_t length, cm2_status_t expected, const char *needle,
    const char *what)
{
	uint64_t pristine = fresh_digest(f);
	cm2_error_t error = { 0 };
	cm2_status_t status;
	seq_t *seq;

	status = restore_bytes(f, bytes, length, &seq, &error);
	TEST_CHECK(t, status == expected && strstr(error.message, needle) !=
	    NULL, "%s: status %s (%s), expected %s naming \"%s\"", what,
	    cm2_status_name(status), error.message,
	    cm2_status_name(expected), needle);
	TEST_CHECK(t, seq_failure(seq) != NULL && !seq_batch_is_open(seq),
	    "%s: the sequencer is not failed, or a batch is open", what);
	TEST_CHECK(t, seq_state_digest(seq) == pristine, "%s: the refused "
	    "restore changed the state", what);
	seq_destroy(seq, &f->budget);
}

/*
 * A fault a form can hold, planted by an edit of the base form; with
 * poke_bytes nonzero the edit only finds the field's bytes, the first
 * that differ from the base's encoding, and poke is written there,
 * little-endian, for a value no member of the form's C types can hold.
 */
typedef struct refusal {
	const char	*what;
	void		(*edit)(seq_form_t *form);
	unsigned int	poke_bytes;
	uint32_t	poke;
	const char	*needle;
} refusal_t;

static void
edit_stack_depth(seq_form_t *form)
{
	form->core[0].stack_depth = SEQ_STACK_DEPTH + 1;
}

static void
edit_page_mode(seq_form_t *form)
{
	form->core[0].page_mode = SEQ_PAGE_MODE_FAULT_NEVER + 1;
}

static void
edit_pm_next(seq_form_t *form)
{
	form->core[0].pm_next = (seq_pm_next_t)(SEQ_PM_NEXT_FAULT + 1);
}

static void
edit_odd(seq_form_t *form)
{
	form->core[0].odd = true;
}

static void
edit_status_zero(seq_form_t *form)
{
	form->core[0].status.zero = true;
}

static void
edit_bank(seq_form_t *form)
{
	form->core[0].bank = 1;
}

static void
edit_trap_address(seq_form_t *form)
{
	form->core[0].trap_address = UINT32_C(0x10000);
}

static void
edit_ucsr1_latched(seq_form_t *form)
{
	form->core[0].ucsr1_latched = SEQ_UCSR1_SYNC;
}

static void
edit_ucsr0_written(seq_form_t *form)
{
	form->core[0].ucsr0_written = SEQ_UCSR0_IO_READY;
}

static void
edit_ram0(seq_form_t *form)
{
	form->core[0].status.ram0 = true;
	form->core[0].status.ram_ends_valid = false;
}

static void
edit_ofifo_pending(seq_form_t *form)
{
	form->core[0].ofifo_pending = 5;
	form->core[0].ofifo_pending_valid = false;
}

static void
edit_scratch_counter(seq_form_t *form)
{
	form->core[0].scratch_counter = (uint16_t)form->scratch_words;
}

static void
edit_host_trap(seq_form_t *form)
{
	form->core[0].host_trap = 2;
}

static void
edit_zero_negative(seq_form_t *form)
{
	form->core[0].status.zero = true;
	form->core[0].status.negative = true;
}

static void
edit_trap_vector(seq_form_t *form)
{
	form->core[0].trap_vector = 5;
	form->core[0].trap_pending = false;
}

static void
edit_trap_beside_reset_word(seq_form_t *form)
{
	form->core[0].trap_vector = 5;
	form->core[0].trap_pending = true;
	form->core[0].reset_word_next = true;
}

static void
edit_slots_running(seq_form_t *form)
{
	form->core[0].slots_running = 1;
}

static void
edit_pending_beside_held(seq_form_t *form)
{
	form->core[0].ofifo_pending = 5;
	form->core[0].ofifo_pending_valid = true;
	form->core[0].ofifo_held = SEQ_OFIFO_HELD_LOW;
}

static void
edit_scratch_parity(seq_form_t *form)
{
	form->scratch[0][3].parity_ok = false;
}

static void
edit_ififo_count(seq_form_t *form)
{
	cm2_seq_word_t word = { .data = 9, .parity_ok = true };

	(void)seq_form_push(form, 0, SEQ_FIFO_INPUT, &word);
}

/* The form's last element but the host generation: the last core's. */
static void
edit_last_ofifo_parity(seq_form_t *form)
{
	seq_ofifo_copy_t *fifo = &form->ofifo[form->cores - 1];

	fifo->word[fifo->count - 1].parity_ok = false;
}

/* The last core's last output word's tag, to be poked past its width. */
static void
edit_last_ofifo_quarter(seq_form_t *form)
{
	seq_ofifo_copy_t *fifo = &form->ofifo[form->cores - 1];

	fifo->word[fifo->count - 1].quarter = 1;
}

static void
edit_pending_quarter(seq_form_t *form)
{
	form->core[0].ofifo_pending_quarter = 1;
	form->core[0].ofifo_pending_valid = false;
}

static void
edit_pending_beside_room(seq_form_t *form)
{
	form->core[0].ofifo_pending = 5;
	form->core[0].ofifo_pending_valid = true;
}

/* RESET set, as a reset leaves a core, with its FIFOs emptied. */
static void
reset_core(seq_form_t *form)
{
	seq_core_t c = form->core[0];

	c.ucsr0_written |= SEQ_UCSR0_RESET;
	seq_reset_image(&c, &form->core[0]);
	form->ififo[0].count = 0;
	form->ofifo[0].count = 0;
}

static void
edit_reset_off_image(seq_form_t *form)
{
	reset_core(form);
	form->core[0].ififo_head_full = true;
}

static void
edit_reset_with_word(seq_form_t *form)
{
	cm2_seq_word_t word = { .data = 9, .parity_ok = true };

	reset_core(form);
	(void)seq_form_push(form, 0, SEQ_FIFO_OUTPUT, &word);
}

/*
 * The base form of the refusal tests: the fixture's sequencers as
 * seq_create() makes them, each FIFO holding two words with good parity.
 */
static seq_form_t *
base_form(seq_fixture_t *f)
{
	seq_form_t *form = seq_form_take(f->seq);
	cm2_seq_word_t word = { .parity_ok = true };

	for (uint32_t x = 0; x < form->cores; x++) {
		for (word.data = 1; word.data <= 2; word.data++) {
			(void)seq_form_push(form, x, SEQ_FIFO_INPUT, &word);
			(void)seq_form_push(form, x, SEQ_FIFO_OUTPUT, &word);
		}
	}
	return (form);
}

/* The base form's bytes with refusal r planted. */
static void
plant_refusal(seq_fixture_t *f, const refusal_t *r,
    const seq_form_bytes_t *base, seq_form_bytes_t *out)
{
	seq_form_t *form = base_form(f);
	size_t at = 0;

	r->edit(form);
	seq_form_encode(form, out);
	seq_form_free(form);
	if (r->poke_bytes == 0)
		return;
	while (at < base->length && at < out->length &&
	    base->bytes[at] == out->bytes[at])
		at++;
	if (at + r->poke_bytes > base->length) {
		fprintf(stderr, "plant_refusal: %s changed no byte\n", r->what);
		abort();
	}
	bcopy(base->bytes, out->bytes, base->length);
	out->length = base->length;
	for (unsigned int i = 0; i < r->poke_bytes; i++)
		out->bytes[at + i] = (uint8_t)(r->poke >> (8 * i));
}

/*
 * Each fault restore refuses with CM2_ERR_INVALID, naming its field or
 * relation and leaving the state as seq_create() made it; the base form
 * itself restores. The relation messages name what each relation hook
 * and the batch end's relations say.
 */
static void
test_refusals(test_context_t *t)
{
	static const refusal_t refusals[] = {
		{ "stack depth 34", edit_stack_depth, 0, 0, "stack_depth" },
		{ "page mode above its codes", edit_page_mode, 0, 0,
		    "page_mode" },
		{ "pm_next above its codes", edit_pm_next, 0, 0, "pm_next" },
		{ "a flag byte 2", edit_odd, 1, 2, "odd" },
		{ "a nested flag byte 2", edit_status_zero, 1, 2,
		    "status.zero" },
		{ "bank beyond its 2 bits", edit_bank, 1, 4, "bank" },
		{ "trap address beyond its 18 bits", edit_trap_address, 1,
		    0x04, "trap_address" },
		{ "a UCSR1 bit not latched", edit_ucsr1_latched, 0, 0,
		    "ucsr1_latched" },
		{ "a UCSR0 bit not written", edit_ucsr0_written, 0, 0,
		    "ucsr0_written" },
		{ "RAM0 without shift ends", edit_ram0, 0, 0, "ram0" },
		{ "a pending word value without one", edit_ofifo_pending, 0,
		    0, "ofifo_pending" },
		{ "a pending word's tag without one", edit_pending_quarter, 0,
		    0, "ofifo_pending_quarter" },
		{ "the scratch counter at the RAM's size",
		    edit_scratch_counter, 0, 0, "scratch_counter" },
		{ "a host trap request of 2", edit_host_trap, 0, 0,
		    "host_trap" },
		{ "zero and negative", edit_zero_negative, 0, 0, "negative" },
		{ "a trap vector without a trap", edit_trap_vector, 0, 0,
		    "trap_vector" },
		{ "a trap beside the reset word", edit_trap_beside_reset_word,
		    0, 0, "reset word" },
		{ "slots running while halted", edit_slots_running, 0, 0,
		    "slots_running" },
		{ "a pending word beside a held half",
		    edit_pending_beside_held, 0, 0, "ofifo_held" },
		{ "a scratch flag byte 2", edit_scratch_parity, 1, 2,
		    "scratch" },
		{ "an input count of 513", edit_ififo_count, 2, 513,
		    "ififo_count" },
		{ "the last FIFO word's flag byte 2", edit_last_ofifo_parity,
		    1, 2, "ofifo" },
		{ "the last output tag beyond its 2 bits",
		    edit_last_ofifo_quarter, 1, 4, "quarter" },
		{ "a pending word beside output chips with room",
		    edit_pending_beside_room, 0, 0, "pending" },
		{ "RESET off its reset image", edit_reset_off_image, 0, 0,
		    "ififo_head_full" },
		{ "RESET with an output word", edit_reset_with_word, 0, 0,
		    "output chips" },
	};
	seq_form_bytes_t base = { 0 }, planted = { 0 };
	cm2_error_t error = { 0 };
	seq_form_t *form;
	seq_fixture_t f;
	uint64_t before;
	bool stopped;
	seq_t *seq;

	for (size_t c = 0; c < CM2_NITEMS(core_counts); c += 2) {
		if (!open_fixture(t, &f, core_counts[c]))
			return;
		form = base_form(&f);
		seq_form_encode(form, &base);
		seq_form_free(form);
		if (TEST_REQUIRE_STATUS(t, restore_bytes(&f, base.bytes,
		    base.length, &seq, &error), CM2_OK, &error))
			seq_destroy(seq, &f.budget);

		for (size_t i = 0; i < CM2_NITEMS(refusals); i++) {
			plant_refusal(&f, &refusals[i], &base, &planted);
			check_refused(t, &f, planted.bytes, planted.length,
			    CM2_ERR_INVALID, refusals[i].needle,
			    refusals[i].what);
		}

		/* The form's length: truncated, a byte over, too long. */
		check_refused(t, &f, base.bytes, base.length - 1,
		    CM2_ERR_INVALID, "host_generation", "a truncated form");
		bcopy(base.bytes, planted.bytes, base.length);
		planted.length = base.length;
		planted.bytes[planted.length++] = 0;
		check_refused(t, &f, planted.bytes, planted.length,
		    CM2_ERR_INVALID, "left over", "a byte left over");
		while (planted.length <= seq_saved_max_bytes(f.seq))
			planted.bytes[planted.length++] = 0;
		check_refused(t, &f, planted.bytes, planted.length,
		    CM2_ERR_INVALID, "longer than the longest",
		    "a form longer than the longest");

		/*
		 * A sequencer a restore entered is used, and a second
		 * restore is refused before anything changes.
		 */
		if (!TEST_REQUIRE_STATUS(t, seq_restore_state(f.seq,
		    &f.machine, base.bytes, base.length, &stopped, &error),
		    CM2_OK, &error)) {
			seq_fixture_fini(&f);
			break;
		}
		before = seq_state_digest(f.seq);
		TEST_CHECK_STATUS(t, seq_restore_state(f.seq, &f.machine,
		    base.bytes, base.length, &stopped, &error),
		    CM2_ERR_INTERNAL, &error);
		TEST_CHECK(t, seq_state_digest(f.seq) == before &&
		    seq_failure(f.seq) != NULL, "a refused restore of a used "
		    "sequencer changed it or left it working");
		seq_fixture_fini(&f);
	}
	seq_form_bytes_free(&base);
	seq_form_bytes_free(&planted);
}

/* A writer that counts the bytes it is given. */
static void
count_sink(void *self, const uint8_t *bytes, size_t length)
{
	size_t *count = self;

	(void)bytes;
	*count += length;
}

/* seq_save() of seq refuses with expected naming needle, writing nothing. */
static void
check_save_refused(test_context_t *t, const seq_t *seq,
    cm2_status_t expected, const char *needle, const char *what)
{
	size_t written = 0;
	cm2_schema_writer_t writer = { .sink = count_sink, .self = &written };
	cm2_error_t error = { 0 };
	cm2_status_t status;

	status = seq_save(seq, &writer, &error);
	TEST_CHECK(t, status == expected && strstr(error.message, needle) !=
	    NULL && written == 0, "%s: status %s (%s) with %zu bytes "
	    "written, expected %s naming \"%s\" and none", what,
	    cm2_status_name(status), error.message, written,
	    cm2_status_name(expected), needle);
}

/*
 * No saved form holds a stop record, so seq_save() refuses a sequencer
 * that a host operation or a slot stopped; a failed sequencer is refused
 * as every entry point refuses it.
 */
static void
test_save_refusals(test_context_t *t)
{
	static const seq_field_value_t crtn[] = {
		FIELD(SEQ_I, MICROWORD_SEQ_I_CRTN), FIELD(INVT_BR, 1)
	};
	cm2_seq_committed_t committed;
	cm2_seq_prepared_t prepared;
	seq_rig_params_t rig_params = {
		.fastpaths = t->fastpaths,
		.cores = 1,
		.microcycles = CM2_BUDGET_UNLIMITED,
	};
	cm2_error_t error = { 0 };
	seq_slot_result_t result;
	cm2_microword_t raw;
	cm2_seq_op_t op;
	seq_fixture_t f;
	seq_rig_t rig;
	seq_core_t c;
	seq_t *seq;

	/* A push into a core in reset stops the run. */
	if (!open_fixture(t, &f, 1))
		return;
	c = seq_fixture_core(&f, 0);
	c.ucsr0_written |= SEQ_UCSR0_RESET;
	(void)seq_fixture_host_write(&f, 0, &c);
	seq_host_route(&f.route, 0, 0x1, -1, false);
	op = seq_host_op(0, CM2_SEQ_PUSH, CM2_SEQ_REG_UCSR0, 1);
	if (TEST_REQUIRE_STATUS(t, seq_host_do(f.seq, &f.machine, &op,
	    &prepared, &committed, &error), CM2_OK, &error) &&
	    TEST_REQUIRE(t, seq_stop_record(f.seq) != NULL, "the push into "
	    "a core in reset did not stop"))
		check_save_refused(t, f.seq, CM2_ERR_INVALID, "push-in-reset",
		    "a host operation's stop");
	seq_fixture_fini(&f);

	/* A return from an empty stack stops the slot. */
	if (!TEST_REQUIRE_STATUS(t, seq_rig_create(&rig, &rig_params, &error),
	    CM2_OK, &error))
		return;
	seq_word_build(&raw, crtn, CM2_NITEMS(crtn));
	seq_rig_put(&rig, 0, WORD_ADDRESS, &raw);
	c = *seq_core(rig.seq, 0);
	c.ucsr0_written |= SEQ_UCSR0_RUN;
	c.reset_word_next = false;
	c.next_address = WORD_ADDRESS;
	seq_rig_set_core(&rig, 0, &c);
	if (TEST_REQUIRE_STATUS(t, seq_rig_slot(&rig, &result, &error),
	    CM2_OK, &error) &&
	    TEST_REQUIRE(t, seq_stop_record(rig.seq) != NULL, "the return "
	    "from an empty stack did not stop"))
		check_save_refused(t, rig.seq, CM2_ERR_INVALID, "stack-empty",
		    "a slot's stop");
	seq_rig_destroy(&rig);

	/* A sequencer a refused restore failed. */
	if (!open_fixture(t, &f, 1))
		return;
	(void)restore_bytes(&f, NULL, 0, &seq, &error);
	check_save_refused(t, seq, CM2_ERR_INTERNAL, "failed",
	    "a failed sequencer");
	seq_destroy(seq, &f.budget);
	seq_fixture_fini(&f);
}

/*
 * Every register the schema lists reads by its name through
 * seq_register_read(), each element in range and none past it: a field
 * shape the reader cannot take (an array of nested owners, an owner
 * nested twice) stops the test here rather than a debugger later.
 */
static void
test_register_names(test_context_t *t)
{
	const cm2_schema_field_t *field;
	cm2_error_t error = { 0 };
	seq_fixture_t f;
	uint32_t elements;
	uint64_t value;

	if (!open_fixture(t, &f, 1))
		return;
	for (uint32_t i = 0; i < SEQ_CORE_FIELD_COUNT; i++) {
		field = &seq_core_fields[i];
		elements = field->count;
		if (field->kind == CM2_SCHEMA_OWNER) {
			elements = 0;
			for (uint32_t n = 0; n < field->nested_count; n++)
				elements += field->nested[n].count;
		}
		for (uint32_t e = 0; e < elements; e++)
			TEST_CHECK_STATUS(t, seq_register_read(f.seq, 0,
			    field->name, e, &value, &error), CM2_OK, &error);
		cm2_error_clear(&error);
		TEST_CHECK(t, seq_register_read(f.seq, 0, field->name,
		    elements, &value, &error) == CM2_ERR_INVALID,
		    "%s reads at index %u, past its %u elements", field->name,
		    (unsigned int)elements, (unsigned int)elements);
	}
	seq_fixture_fini(&f);
}

static const test_case_t cases[] = {
	TEST_CASE(test_round_trip),
	TEST_CASE(test_compact_form),
	TEST_CASE(test_flip),
	TEST_CASE(test_refusals),
	TEST_CASE(test_save_refusals),
	TEST_CASE(test_register_names),
};

int
main(void)
{
	return (test_main("seq_state", cases, CM2_NITEMS(cases)));
}
