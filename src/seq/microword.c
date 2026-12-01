/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The hand-written half of the microword decoder: questions about a
 * decoded word, setting fields of a raw word, and the two texts of a
 * word, its description and the explanation of its faults.
 *
 * Nothing here states a field's position, width, condition or code: they
 * come from the generated metadata (microword_fields[] and the rule
 * tables). microword_field_set() is the one function that shifts by a
 * field's position, and it checks the metadata's promise that a field
 * lies in one 32-bit word before it shifts.
 *
 * The texts are the format of the research tool's show command
 * (research/ucdecode.rb), word for word, so that the two readings of the
 * field table can be compared on every word of an image.
 */

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <cm2/microcode.h>

#include "core/internal.h"
#include "seq/microword.h"

/*
 * A text being rendered into a caller's buffer of size bytes: length is
 * what the whole text needs so far, which may exceed what fits.
 */
typedef struct text_writer {
	char	*text;
	size_t	 size;
	size_t	 length;
} text_writer_t;

static const microword_field_info_t *field_info(microword_field_id_t id);
static uint32_t	word_parity(const cm2_microword_t *raw);
static const char *code_name(const microword_field_info_t *info,
		    uint32_t value);
static void	writer_start(text_writer_t *writer, char *text, size_t size);
static void	append(text_writer_t *writer, const char *format, ...)
		    CM2_PRINTFLIKE(2, 3);
static void	append_value(text_writer_t *writer, unsigned int width,
		    uint32_t value);
static void	append_alternatives(text_writer_t *writer,
		    unsigned int width, const uint32_t *values, uint32_t count);
static void	append_separator(text_writer_t *writer, bool *first,
		    const char *separator);

bool
microword_defined(const microword_t *w)
{
	return (w->faults.undefined == 0 && w->faults.reserved == 0 &&
	    w->faults.broken == 0);
}

bool
microword_field_present(const microword_t *w, microword_field_id_t id)
{
	const microword_field_info_t *info = field_info(id);
	uint32_t selector_value;

	if (info->selector == MICROWORD_FIELD_COUNT)
		return (true);
	/* A selector is at most 5 bits wide, so its value indexes the set. */
	selector_value = microword_field_value(w, info->selector);
	if (selector_value >= 32)
		return (false);
	return (((info->selector_values >> selector_value) & 1u) != 0);
}

bool
microword_field_set(cm2_microword_t *raw, microword_field_id_t id,
    uint32_t value)
{
	const microword_field_info_t *info = field_info(id);
	unsigned int word = info->bit / 32u, offset = info->bit % 32u;
	uint32_t mask;

	/* The shifts below are defined only for a field inside its word. */
	if (info->width < 1 || info->width > 32 || offset + info->width > 32)
		cm2_fatal("microword field %s does not fit its word",
		    info->name);
	mask = info->width == 32 ? UINT32_MAX :
	    (UINT32_C(1) << info->width) - 1;
	if (value > mask)
		return (false);

	raw->word[word] = (raw->word[word] & ~(mask << offset)) |
	    (value << offset);
	return (true);
}

void
microword_set_parity(cm2_microword_t *raw)
{
	microword_field_id_t parity_field = MICROWORD_FIELD_COUNT;

	for (int id = 0; id < MICROWORD_FIELD_COUNT; id++) {
		if (microword_fields[id].kind == MICROWORD_KIND_PARITY)
			parity_field = (microword_field_id_t)id;
	}
	/* The generator refuses a table without a parity field. */
	if (parity_field == MICROWORD_FIELD_COUNT)
		cm2_fatal("the microword has no parity field");

	(void)microword_field_set(raw, parity_field, 0);
	if (word_parity(raw) == 0)
		(void)microword_field_set(raw, parity_field, 1);
}

size_t
microword_describe(const microword_t *w, char *text, size_t size)
{
	text_writer_t writer;
	bool first = true;

	writer_start(&writer, text, size);
	for (int id = 0; id < MICROWORD_FIELD_COUNT; id++) {
		const microword_field_info_t *info = &microword_fields[id];
		uint32_t value;
		const char *name;

		if (!microword_field_present(w, (microword_field_id_t)id))
			continue;
		value = microword_field_value(w, (microword_field_id_t)id);
		if (value == 0 && !info->shown_when_zero)
			continue;

		append_separator(&writer, &first, " ");
		append(&writer, "%s=", info->name);
		append_value(&writer, info->width, value);
		name = code_name(info, value);
		if (name != NULL)
			append(&writer, "(%s)", name);
	}
	return (writer.length);
}

size_t
microword_explain(const microword_t *w, char *text, size_t size)
{
	const microword_faults_t *faults = &w->faults;
	text_writer_t writer;
	bool first = true;

	writer_start(&writer, text, size);

	/* "NAME holds V, which no code defines", field by field. */
	for (int id = 0; id < MICROWORD_FIELD_COUNT && id < 64; id++) {
		const microword_field_info_t *info = &microword_fields[id];

		if (((faults->undefined >> id) & 1u) == 0)
			continue;
		append_separator(&writer, &first, "; ");
		append(&writer, "%s holds ", info->name);
		append_value(&writer, info->width,
		    microword_field_value(w, (microword_field_id_t)id));
		append(&writer, ", which no code defines");
	}

	/* "bit B is set" or "bits F-L hold X", "which SELECTOR V reserves". */
	for (int r = 0; r < MICROWORD_ZERO_RULE_COUNT; r++) {
		const microword_zero_rule_t *rule = &microword_zero_rules[r];
		const microword_field_info_t *selector =
		    field_info(rule->selector);
		unsigned int width = (unsigned int)(rule->last - rule->first) +
		    1u;

		if (((faults->reserved >> r) & 1u) == 0)
			continue;
		append_separator(&writer, &first, "; ");
		if (width == 1) {
			append(&writer, "bit %u is set",
			    (unsigned int)rule->first);
		} else {
			append(&writer, "bits %u-%u hold ",
			    (unsigned int)rule->first,
			    (unsigned int)rule->last);
			append_value(&writer, width, faults->reserved_bits[r]);
		}
		append(&writer, ", which %s ", selector->name);
		append_value(&writer, selector->width,
		    microword_field_value(w, rule->selector));
		append(&writer, " reserves");
	}

	/* "NAME V requires NAME A, B or C, not W". */
	for (int c = 0; c < MICROWORD_REQUIRES_RULE_COUNT; c++) {
		const microword_requires_rule_t *rule =
		    &microword_requires_rules[c];
		const microword_field_info_t *premise =
		    field_info(rule->premise);
		const microword_field_info_t *consequence =
		    field_info(rule->consequence);

		if (((faults->broken >> c) & 1u) == 0)
			continue;
		append_separator(&writer, &first, "; ");
		append(&writer, "%s ", premise->name);
		append_value(&writer, premise->width,
		    microword_field_value(w, rule->premise));
		append(&writer, " requires %s ", consequence->name);
		append_alternatives(&writer, consequence->width,
		    rule->allowed_values, rule->nallowed_values);
		append(&writer, ", not ");
		append_value(&writer, consequence->width,
		    microword_field_value(w, rule->consequence));
	}

	if (faults->even_parity) {
		append_separator(&writer, &first, "; ");
		append(&writer, "even parity");
	}
	return (writer.length);
}

size_t
cm2_microword_describe(const cm2_microword_t *word, char *text, size_t size)
{
	microword_t decoded;

	microword_decode(word, &decoded);
	return (microword_describe(&decoded, text, size));
}

size_t
cm2_microword_explain(const cm2_microword_t *word, char *text, size_t size)
{
	microword_t decoded;

	microword_decode(word, &decoded);
	return (microword_explain(&decoded, text, size));
}

/* Field identifiers come from cm2 code, never from input. */
static const microword_field_info_t *
field_info(microword_field_id_t id)
{
	if ((int)id < 0 || id >= MICROWORD_FIELD_COUNT)
		cm2_fatal("microword field %d out of range", (int)id);
	return (&microword_fields[id]);
}

/* 1 when the 128 bits have odd parity, 0 when even. */
static uint32_t
word_parity(const cm2_microword_t *raw)
{
	uint32_t parity = raw->word[0] ^ raw->word[1] ^ raw->word[2] ^
	    raw->word[3];

	parity ^= parity >> 16;
	parity ^= parity >> 8;
	parity ^= parity >> 4;
	parity ^= parity >> 2;
	parity ^= parity >> 1;
	return (parity & 1u);
}

/* The mnemonic of a defined code, or NULL. */
static const char *
code_name(const microword_field_info_t *info, uint32_t value)
{
	for (uint32_t c = 0; c < info->ncodes; c++) {
		if (info->codes[c].value == value)
			return (info->codes[c].name);
	}
	return (NULL);
}

static void
writer_start(text_writer_t *writer, char *text, size_t size)
{
	writer->text = text;
	writer->size = size;
	writer->length = 0;
	if (size > 0)
		text[0] = '\0';
}

/*
 * Append formatted text, writing what fits (always NUL-terminated) and
 * counting the whole length, so the caller learns how much it needed.
 */
static void
append(text_writer_t *writer, const char *format, ...)
{
	va_list arguments;
	size_t room;
	int needed;

	room = writer->length < writer->size ?
	    writer->size - writer->length : 0;
	va_start(arguments, format);
	needed = vsnprintf(room > 0 ? writer->text + writer->length : NULL,
	    room, format, arguments);
	va_end(arguments);
	if (needed < 0)
		cm2_fatal("cannot format a microword text");
	writer->length += (size_t)needed;
}

/* A value as the description renders a field of this width. */
static void
append_value(text_writer_t *writer, unsigned int width, uint32_t value)
{
	if (width > 4)
		append(writer, "0x%x", (unsigned int)value);
	else
		append(writer, "%u", (unsigned int)value);
}

/* "A", "A or B", "A, B or C": the values are ascending and distinct. */
static void
append_alternatives(text_writer_t *writer, unsigned int width,
    const uint32_t *values, uint32_t count)
{
	for (uint32_t i = 0; i < count; i++) {
		if (i > 0)
			append(writer, "%s", i + 1 == count ? " or " : ", ");
		append_value(writer, width, values[i]);
	}
}

static void
append_separator(text_writer_t *writer, bool *first, const char *separator)
{
	if (!*first)
		append(writer, "%s", separator);
	*first = false;
}
