/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The microcode symbol file (paris-ucode.mis).
 *
 * The file is ASCII text with one entry per line (manual 15.3):
 *
 *	entry  = "(" name 10( SP number ) ")" LF
 *	name   = 1*128 printable bytes other than space and parentheses
 *	number = 1*10 decimal digits, at most 4,294,967,295
 *
 * The ten numbers are the properties word, the dispatch code and, for
 * each layout, the IMP inline entry, the entry after the input-FIFO pops,
 * and the first and last address. A routine is present in a layout when
 * any of its four numbers there is nonzero; one whose last address lies
 * below its first marks an address without occupying any.
 *
 * Parsing is three steps. Counting the line feeds gives the number of
 * entries, which bounds every allocation before any is made. Parsing then
 * scans each line once with an index that only moves forward, refusing a
 * line past 256 bytes, a malformed entry, a dispatch code of 4,096 or
 * more or one seen before, and an address of 65,536 or more. Indexing
 * last sorts the routines by name and, per layout, the occupied ranges by
 * first address, refusing a repeated name or two overlapping ranges, and
 * keeps the routine of each dispatch code in a table of 4,096 entries.
 * The only superlinear work is the three sorts, O(n log n) in at most
 * 65,536 entries. A failure frees everything.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <cm2/error.h>
#include <cm2/microcode.h>

#include "core/internal.h"

#define MAX_ENTRIES		65536
#define MAX_LINE		256	/* bytes before the line feed */
#define MAX_NAME		128
#define MAX_DIGITS		10
#define DISPATCH_CODES		4096	/* the codes' 12-bit width */
#define ADDRESSES		CM2_CONTROL_STORE_WORDS

/* A layout's four numbers, in file order from its first column. */
enum {
	PLACE_IMP_ENTRY,
	PLACE_AFTER_POPS,
	PLACE_FIRST,
	PLACE_LAST,
	PLACE_COLUMNS
};

/* The ten numbers of an entry, in file order. */
enum {
	COLUMN_PROPERTIES,
	COLUMN_DISPATCH,
	COLUMN_PLACES,		/* the primary's four, then the alternate's */
	NUMBERS_PER_ENTRY = COLUMN_PLACES + CM2_LAYOUT_COUNT * PLACE_COLUMNS
};
_Static_assert(NUMBERS_PER_ENTRY == 10, "an entry has ten numbers");

/* An occupied range of one layout, and the routine it belongs to. */
typedef struct routine_range {
	uint32_t		 first;
	uint32_t		 last;
	uint32_t		 index;		/* in file order */
	const cm2_routine_t	*routine;
} routine_range_t;

struct cm2_symbols {
	cm2_routine_t		*routines;	/* file order */
	char			*names;		/* every name, NUL-terminated */
	const cm2_routine_t	**by_name;	/* sorted by name */
	routine_range_t		*ranges[CM2_LAYOUT_COUNT]; /* by first */
	size_t			 count;
	size_t			 nranges[CM2_LAYOUT_COUNT];
	/*
	 * The routine of each dispatch code, as its index in file order plus
	 * one; 0 where no routine has the code, code 0 included.
	 */
	uint32_t		 by_code[DISPATCH_CODES];
};

/* The parse of one line, for diagnostics. */
typedef struct line_parser {
	const uint8_t	*line;
	size_t		 length;
	size_t		 at;		/* the next byte to read */
	size_t		 number;	/* line number, from 1 */
} line_parser_t;

static size_t	count_entries(const uint8_t *bytes, size_t size);
static cm2_status_t allocate(cm2_symbols_t *symbols, size_t count,
		    size_t size, cm2_error_t *error);
static cm2_status_t parse_entries(cm2_symbols_t *symbols,
		    const uint8_t *bytes, size_t size, cm2_error_t *error);
static cm2_status_t scan_entry(line_parser_t *parser, char *name_out,
		    uint32_t *numbers, cm2_error_t *error);
static cm2_status_t store_entry(const line_parser_t *parser,
		    const uint32_t *numbers, cm2_routine_t *routine,
		    uint64_t *codes_seen, cm2_error_t *error);
static cm2_status_t parse_number(line_parser_t *parser, uint32_t *value,
		    cm2_error_t *error);
static cm2_status_t index_names(cm2_symbols_t *symbols, cm2_error_t *error);
static void	index_codes(cm2_symbols_t *symbols);
static cm2_status_t index_ranges(cm2_symbols_t *symbols,
		    cm2_layout_t layout, cm2_error_t *error);
static bool	is_name_byte(uint8_t byte);
static int	compare_names(const void *a, const void *b);
static int	compare_ranges(const void *a, const void *b);
static void	check_layout(cm2_layout_t layout);

cm2_status_t
cm2_symbols_parse(const uint8_t *bytes, size_t size,
    cm2_symbols_t **symbolsp, cm2_error_t *error)
{
	cm2_symbols_t *symbols;
	cm2_status_t status;
	size_t count;

	*symbolsp = NULL;

	/* Count: the entries bound everything allocated below. */
	if (size > CM2_SYMBOLS_MAX_BYTES)
		return (cm2_error_set(error, CM2_ERR_INVALID, "symbol file: "
		    "%zu bytes, more than %d", size, CM2_SYMBOLS_MAX_BYTES));
	if (size == 0 || bytes[size - 1] != '\n')
		return (cm2_error_set(error, CM2_ERR_INVALID, "symbol file: "
		    "does not end with a line feed"));
	count = count_entries(bytes, size);
	if (count > MAX_ENTRIES)
		return (cm2_error_set(error, CM2_ERR_INVALID, "symbol file: "
		    "%zu entries, more than %d", count, MAX_ENTRIES));

	symbols = calloc(1, sizeof(*symbols));
	if (symbols == NULL)
		return (cm2_error_set(error, CM2_ERR_NOMEM,
		    "no memory for a symbol file"));
	status = allocate(symbols, count, size, error);
	if (status != CM2_OK)
		goto fail;

	/* Parse, then index. */
	status = parse_entries(symbols, bytes, size, error);
	if (status != CM2_OK)
		goto fail;
	status = index_names(symbols, error);
	if (status != CM2_OK)
		goto fail;
	index_codes(symbols);
	for (int layout = 0; layout < CM2_LAYOUT_COUNT; layout++) {
		status = index_ranges(symbols, (cm2_layout_t)layout, error);
		if (status != CM2_OK)
			goto fail;
	}
	*symbolsp = symbols;
	return (CM2_OK);

fail:
	cm2_symbols_free(symbols);
	return (status);
}

void
cm2_symbols_free(cm2_symbols_t *symbols)
{
	if (symbols == NULL)
		return;
	free(symbols->routines);
	free(symbols->names);
	free(symbols->by_name);
	for (int layout = 0; layout < CM2_LAYOUT_COUNT; layout++)
		free(symbols->ranges[layout]);
	free(symbols);
}

size_t
cm2_symbols_count(const cm2_symbols_t *symbols)
{
	return (symbols->count);
}

const cm2_routine_t *
cm2_symbols_at(const cm2_symbols_t *symbols, size_t index)
{
	if (index >= symbols->count)
		cm2_fatal("symbol %zu of %zu out of range", index,
		    symbols->count);
	return (&symbols->routines[index]);
}

const cm2_routine_t *
cm2_symbols_find(const cm2_symbols_t *symbols, const char *name)
{
	size_t low = 0, high = symbols->count;

	/* by_name[low..high) may hold the name. */
	while (low < high) {
		size_t middle = low + (high - low) / 2;
		int order = strcmp(name, symbols->by_name[middle]->name);

		if (order == 0)
			return (symbols->by_name[middle]);
		if (order < 0)
			high = middle;
		else
			low = middle + 1;
	}
	return (NULL);
}

const cm2_routine_t *
cm2_symbols_containing(const cm2_symbols_t *symbols, cm2_layout_t layout,
    uint32_t address)
{
	const routine_range_t *ranges;
	size_t low = 0, high;

	check_layout(layout);
	ranges = symbols->ranges[layout];
	high = symbols->nranges[layout];

	/*
	 * Find the last range that starts at or before the address; the
	 * ranges do not overlap, so only it can hold the address.
	 */
	while (low < high) {
		size_t middle = low + (high - low) / 2;

		if (ranges[middle].first <= address)
			low = middle + 1;
		else
			high = middle;
	}
	if (low == 0 || address > ranges[low - 1].last)
		return (NULL);
	return (ranges[low - 1].routine);
}

const char *
cm2_symbols_name_containing(const cm2_symbols_t *symbols, cm2_layout_t layout,
    uint32_t address)
{
	const cm2_routine_t *routine;

	routine = cm2_symbols_containing(symbols, layout, address);
	return (routine != NULL ? routine->name : NULL);
}

const char *
cm2_symbols_name_of_code(const cm2_symbols_t *symbols, uint32_t code)
{
	uint32_t entry;

	if (code >= DISPATCH_CODES)
		return (NULL);
	entry = symbols->by_code[code];
	return (entry != 0 ? symbols->routines[entry - 1].name : NULL);
}

/* The number of line feeds: one per entry. */
static size_t
count_entries(const uint8_t *bytes, size_t size)
{
	size_t count = 0;

	for (size_t i = 0; i < size; i++) {
		if (bytes[i] == '\n')
			count++;
	}
	return (count);
}

/*
 * The routines, the indexes and one arena for the names: a name with its
 * NUL is no longer than its line with the line feed, so size bytes hold
 * them all.
 */
static cm2_status_t
allocate(cm2_symbols_t *symbols, size_t count, size_t size,
    cm2_error_t *error)
{
	symbols->routines = calloc(count, sizeof(*symbols->routines));
	symbols->names = malloc(size);
	symbols->by_name = calloc(count, sizeof(*symbols->by_name));
	for (int layout = 0; layout < CM2_LAYOUT_COUNT; layout++)
		symbols->ranges[layout] = calloc(count,
		    sizeof(*symbols->ranges[layout]));
	if (symbols->routines == NULL || symbols->names == NULL ||
	    symbols->by_name == NULL ||
	    symbols->ranges[CM2_LAYOUT_PRIMARY] == NULL ||
	    symbols->ranges[CM2_LAYOUT_ALTERNATE] == NULL)
		return (cm2_error_set(error, CM2_ERR_NOMEM,
		    "no memory for a symbol file of %zu entries", count));
	return (CM2_OK);
}

static cm2_status_t
parse_entries(cm2_symbols_t *symbols, const uint8_t *bytes, size_t size,
    cm2_error_t *error)
{
	uint64_t codes_seen[DISPATCH_CODES / 64] = { 0 };
	size_t line_start = 0, name_offset = 0;
	cm2_status_t status;

	/* The file ends with a line feed, so every line has one. */
	while (line_start < size) {
		const uint8_t *feed = memchr(bytes + line_start, '\n',
		    size - line_start);
		line_parser_t parser = {
			.line = bytes + line_start,
			.length = (size_t)(feed - (bytes + line_start)),
			.at = 0,
			.number = symbols->count + 1,
		};
		cm2_routine_t *routine = &symbols->routines[symbols->count];
		uint32_t numbers[NUMBERS_PER_ENTRY];

		status = scan_entry(&parser, symbols->names + name_offset,
		    numbers, error);
		if (status != CM2_OK)
			return (status);
		status = store_entry(&parser, numbers, routine, codes_seen,
		    error);
		if (status != CM2_OK)
			return (status);
		routine->name = symbols->names + name_offset;
		name_offset += strlen(routine->name) + 1;
		symbols->count++;
		line_start += parser.length + 1;
	}
	return (CM2_OK);
}

/*
 * The syntax of one line, the whole of it: "(" name 10( SP number ) ")".
 * Copies the name, with a NUL, to name_out and the numbers to numbers;
 * store_entry() judges their values.
 */
static cm2_status_t
scan_entry(line_parser_t *parser, char *name_out, uint32_t *numbers,
    cm2_error_t *error)
{
	size_t name_start;

	if (parser->length > MAX_LINE)
		return (cm2_error_set(error, CM2_ERR_INVALID, "symbol file "
		    "line %zu: longer than %d bytes", parser->number,
		    MAX_LINE));
	if (parser->length == 0 || parser->line[0] != '(')
		return (cm2_error_set(error, CM2_ERR_INVALID, "symbol file "
		    "line %zu: an entry starts with '('", parser->number));
	parser->at = 1;

	name_start = parser->at;
	while (parser->at < parser->length &&
	    is_name_byte(parser->line[parser->at]))
		parser->at++;
	if (parser->at == name_start || parser->at - name_start > MAX_NAME)
		return (cm2_error_set(error, CM2_ERR_INVALID, "symbol file "
		    "line %zu: a name is 1 to %d printable bytes without "
		    "spaces or parentheses", parser->number, MAX_NAME));
	memcpy(name_out, parser->line + name_start, parser->at - name_start);
	name_out[parser->at - name_start] = '\0';

	for (int i = 0; i < NUMBERS_PER_ENTRY; i++) {
		cm2_status_t status;

		if (parser->at == parser->length ||
		    parser->line[parser->at] != ' ')
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "symbol file line %zu: expected a space and number "
			    "%d of %d", parser->number, i + 1,
			    NUMBERS_PER_ENTRY));
		parser->at++;
		status = parse_number(parser, &numbers[i], error);
		if (status != CM2_OK)
			return (status);
	}
	if (parser->at + 1 != parser->length ||
	    parser->line[parser->at] != ')')
		return (cm2_error_set(error, CM2_ERR_INVALID, "symbol file "
		    "line %zu: an entry ends with ')' after %d numbers",
		    parser->number, NUMBERS_PER_ENTRY));
	return (CM2_OK);
}

/*
 * The values of one entry's numbers: a dispatch code below 4,096 that no
 * earlier entry gave (0 gives none), and addresses below 65,536. Fills
 * *routine but for its name.
 */
static cm2_status_t
store_entry(const line_parser_t *parser, const uint32_t *numbers,
    cm2_routine_t *routine, uint64_t *codes_seen, cm2_error_t *error)
{
	routine->properties = numbers[COLUMN_PROPERTIES];
	routine->dispatch = numbers[COLUMN_DISPATCH];
	if (routine->dispatch >= DISPATCH_CODES)
		return (cm2_error_set(error, CM2_ERR_INVALID, "symbol file "
		    "line %zu: dispatch code %u is not below %d",
		    parser->number, (unsigned int)routine->dispatch,
		    DISPATCH_CODES));
	if (routine->dispatch != 0) {
		uint64_t bit = UINT64_C(1) << (routine->dispatch % 64);

		if ((codes_seen[routine->dispatch / 64] & bit) != 0)
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "symbol file line %zu: dispatch code %u given "
			    "twice", parser->number,
			    (unsigned int)routine->dispatch));
		codes_seen[routine->dispatch / 64] |= bit;
	}

	for (int layout = 0; layout < CM2_LAYOUT_COUNT; layout++) {
		const uint32_t *place_numbers =
		    &numbers[COLUMN_PLACES + layout * PLACE_COLUMNS];
		cm2_routine_place_t *place = &routine->place[layout];

		for (int i = 0; i < PLACE_COLUMNS; i++) {
			if (place_numbers[i] >= ADDRESSES)
				return (cm2_error_set(error, CM2_ERR_INVALID,
				    "symbol file line %zu: address %u is not "
				    "below %d", parser->number,
				    (unsigned int)place_numbers[i], ADDRESSES));
		}
		place->imp_entry = place_numbers[PLACE_IMP_ENTRY];
		place->after_pops = place_numbers[PLACE_AFTER_POPS];
		place->first = place_numbers[PLACE_FIRST];
		place->last = place_numbers[PLACE_LAST];
		place->present = place->imp_entry != 0 ||
		    place->after_pops != 0 || place->first != 0 ||
		    place->last != 0;
	}
	return (CM2_OK);
}

/* 1 to 10 decimal digits, at most 4,294,967,295. */
static cm2_status_t
parse_number(line_parser_t *parser, uint32_t *value, cm2_error_t *error)
{
	uint64_t number = 0;
	size_t digits = 0;

	while (parser->at < parser->length &&
	    parser->line[parser->at] >= '0' &&
	    parser->line[parser->at] <= '9') {
		if (digits == MAX_DIGITS)
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "symbol file line %zu: a number has more than %d "
			    "digits", parser->number, MAX_DIGITS));
		number = number * 10 + (uint64_t)(parser->line[parser->at] -
		    '0');
		digits++;
		parser->at++;
	}
	if (digits == 0)
		return (cm2_error_set(error, CM2_ERR_INVALID, "symbol file "
		    "line %zu: expected a decimal number", parser->number));
	if (number > UINT32_MAX)
		return (cm2_error_set(error, CM2_ERR_INVALID, "symbol file "
		    "line %zu: number %llu is above %u", parser->number,
		    (unsigned long long)number, (unsigned int)UINT32_MAX));
	*value = (uint32_t)number;
	return (CM2_OK);
}

/* Sort the routines by name and refuse a name given twice. */
static cm2_status_t
index_names(cm2_symbols_t *symbols, cm2_error_t *error)
{
	for (size_t i = 0; i < symbols->count; i++)
		symbols->by_name[i] = &symbols->routines[i];
	qsort(symbols->by_name, symbols->count, sizeof(*symbols->by_name),
	    compare_names);
	for (size_t i = 1; i < symbols->count; i++) {
		const char *name = symbols->by_name[i]->name;
		cm2_quoted_t quoted;

		if (strcmp(symbols->by_name[i - 1]->name, name) == 0)
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "symbol file: routine %s is named twice",
			    cm2_quote(&quoted, name, strlen(name))));
	}
	return (CM2_OK);
}

/*
 * Index the routines by dispatch code. The parse refused a code given
 * twice, so each code names at most one routine.
 */
static void
index_codes(cm2_symbols_t *symbols)
{
	for (size_t i = 0; i < symbols->count; i++) {
		uint32_t code = symbols->routines[i].dispatch;

		if (code != 0)
			symbols->by_code[code] = (uint32_t)i + 1;
	}
}

/*
 * Sort the ranges a layout's routines occupy by first address and refuse
 * two that overlap. A routine absent from the layout, or one whose last
 * address lies below its first, occupies none.
 */
static cm2_status_t
index_ranges(cm2_symbols_t *symbols, cm2_layout_t layout, cm2_error_t *error)
{
	routine_range_t *ranges = symbols->ranges[layout];
	size_t count = 0;

	for (size_t i = 0; i < symbols->count; i++) {
		const cm2_routine_place_t *place =
		    &symbols->routines[i].place[layout];

		if (!place->present || place->last < place->first)
			continue;
		ranges[count].first = place->first;
		ranges[count].last = place->last;
		ranges[count].index = (uint32_t)i;
		ranges[count].routine = &symbols->routines[i];
		count++;
	}
	qsort(ranges, count, sizeof(*ranges), compare_ranges);

	for (size_t i = 1; i < count; i++) {
		const char *earlier = ranges[i - 1].routine->name;
		const char *later = ranges[i].routine->name;
		cm2_quoted_t quoted_earlier, quoted_later;

		if (ranges[i].first > ranges[i - 1].last)
			continue;
		return (cm2_error_set(error, CM2_ERR_INVALID, "symbol file: "
		    "routines %s and %s overlap in the %s layout",
		    cm2_quote(&quoted_earlier, earlier, strlen(earlier)),
		    cm2_quote(&quoted_later, later, strlen(later)),
		    cm2_layout_name(layout)));
	}
	symbols->nranges[layout] = count;
	return (CM2_OK);
}

/* Printable ASCII other than space and the two parentheses. */
static bool
is_name_byte(uint8_t byte)
{
	return (byte >= 0x21 && byte <= 0x7e && byte != '(' && byte != ')');
}

static int
compare_names(const void *a, const void *b)
{
	const cm2_routine_t *const *left = a, *const *right = b;

	return (strcmp((*left)->name, (*right)->name));
}

/* By first address; equal firsts by file order, so the sort is stable. */
static int
compare_ranges(const void *a, const void *b)
{
	const routine_range_t *left = a, *right = b;

	if (left->first != right->first)
		return (left->first < right->first ? -1 : 1);
	if (left->index != right->index)
		return (left->index < right->index ? -1 : 1);
	return (0);
}

/* Layouts come from cm2 code, never from input. */
static void
check_layout(cm2_layout_t layout)
{
	if ((int)layout < 0 || layout >= CM2_LAYOUT_COUNT)
		cm2_fatal("layout %d out of range", (int)layout);
}
