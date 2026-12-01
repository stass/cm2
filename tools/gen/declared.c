/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The declared-name check the generators share; declared.h states the
 * contract.
 *
 * declared_check() runs in three stages, each of which can refuse the
 * outputs before the next runs: the recorded names are sorted and every
 * run of equal names is checked for two declarations that meet; the
 * headers the outputs reach are collected, a worklist that starts from
 * the outputs' own #include lines and grows by each header's, with the
 * macros every header defines; and each recorded name is looked up among
 * those macros. A header is read once however many files include it, and
 * the worklist only grows up to DECLARED_MAX_HEADERS, so the walk ends
 * whatever the headers include, cycles included.
 *
 * The headers are the tree's own files, but they are read with the same
 * care as any input: every scan is bounded by the text's length, every
 * name by its buffer, and a header too large, unreadable or not found is
 * a diagnostic, never a crash.
 */

#include <sys/stat.h>

#include <errno.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/cdefs.h>

#include "declared.h"

/* The longest included name and joined path the walk accepts. */
#define INCLUDE_NAME_BYTES	1024
#define PATH_BYTES		4096

/* A macro a hand-written header defines. */
typedef struct macro {
	char		*name;
	size_t		 header;	/* index into the header list */
} macro_t;

/*
 * What the walk has found: the hand-written headers, by the path an
 * include directory joined with an included name gives, in the order
 * they were found (headers[next..count) not yet read), and the macros of
 * the headers read.
 */
typedef struct walk {
	char		*headers[DECLARED_MAX_HEADERS];
	size_t		 header_count;
	macro_t		*macros;
	size_t		 macro_count;
	size_t		 macro_capacity;
} walk_t;

/* Where the walk looks for headers and what it must not read. */
typedef struct search {
	const char		*generator;
	const char		*source_path;
	const declared_output_t	*outputs;
	size_t			 output_count;
	const char *const	*include_dirs;
	size_t			 dir_count;
} search_t;

/*
 * The name a #define or #include line gives: a macro, or the name
 * between an include's delimiters.
 */
typedef struct directive {
	char	name[INCLUDE_NAME_BYTES];
	bool	quoted;		/* an include of "name", not <name> */
} directive_t;

/* What one line of C holds, as far as the walk cares. */
typedef enum line_kind {
	LINE_OTHER,
	LINE_DEFINE,
	LINE_INCLUDE
} line_kind_t;

static bool	check_unique(const declared_t *record, const char *source_path,
		    const declared_output_t *outputs);
static bool	names_meet(const declared_name_t *a, const declared_name_t *b,
		    const declared_output_t *outputs);
static bool	collect_headers(const search_t *search, walk_t *walk);
static bool	scan_text(const search_t *search, walk_t *walk,
		    const char *text, size_t length, const char *includer,
		    bool is_header, size_t header);
static line_kind_t read_line(const char *line, size_t length,
		    directive_t *directive);
static size_t	skip_blanks(const char *line, size_t length, size_t at);
static bool	word_at(const char *line, size_t length, size_t at,
		    const char *word);
static bool	add_include(const search_t *search, walk_t *walk,
		    const directive_t *include, const char *includer);
static bool	is_output(const search_t *search, const char *path);
static const char *without_dot_slash(const char *path);
static bool	is_regular_file(const char *path);
static bool	add_macro(const search_t *search, walk_t *walk,
		    const char *name, size_t header);
static bool	read_header(const search_t *search, const char *path,
		    char **text, size_t *length);
static bool	check_macros(const declared_t *record, const search_t *search,
		    const walk_t *walk);
static void	walk_free(walk_t *walk);
static int	compare_names(const void *a, const void *b);
static int	compare_macros(const void *a, const void *b);
static int	compare_name_to_macro(const void *name, const void *macro);

const char *
declared_add(declared_t *record, unsigned int line, const char *format,
    ...)
{
	va_list arguments;
	const char *name;

	va_start(arguments, format);
	name = declared_vadd(record, line, format, arguments);
	va_end(arguments);
	return (name);
}

const char *
declared_vadd(declared_t *record, unsigned int line, const char *format,
    va_list arguments)
{
	char text[DECLARED_NAME_BYTES];
	declared_name_t *name;
	int needed;

	needed = vsnprintf(text, sizeof(text), format, arguments);
	if (needed < 0 || (size_t)needed >= sizeof(text))
		return (NULL);
	if (record->count == record->capacity) {
		size_t capacity = record->capacity == 0 ? 256 :
		    2 * record->capacity;
		declared_name_t *names;

		names = realloc(record->names, capacity * sizeof(*names));
		if (names == NULL)
			return (NULL);
		record->names = names;
		record->capacity = capacity;
	}

	/*
	 * The text lives in its own allocation, so the pointer returned
	 * survives the array's growth and declared_check()'s sort.
	 */
	name = &record->names[record->count];
	name->text = strdup(text);
	if (name->text == NULL)
		return (NULL);
	name->line = line;
	name->output = record->emitting;
	record->count++;
	return (name->text);
}

bool
declared_check(declared_t *record, const char *generator,
    const char *source_path, const declared_output_t *outputs,
    size_t output_count, const char *const *include_dirs, size_t dir_count)
{
	search_t search = {
		.generator = generator,
		.source_path = source_path,
		.outputs = outputs,
		.output_count = output_count,
		.include_dirs = include_dirs,
		.dir_count = dir_count,
	};
	walk_t *walk;
	bool ok;

	/* Sorting brings equal names together for both checks. */
	qsort(record->names, record->count, sizeof(record->names[0]),
	    compare_names);
	if (!check_unique(record, source_path, outputs))
		return (false);

	walk = calloc(1, sizeof(*walk));
	if (walk == NULL) {
		(void)fprintf(stderr, "%s: out of memory\n", generator);
		return (false);
	}
	ok = collect_headers(&search, walk);
	if (ok)
		ok = check_macros(record, &search, walk);
	walk_free(walk);
	free(walk);
	return (ok);
}

void
declared_free(declared_t *record)
{
	for (size_t i = 0; i < record->count; i++)
		free(record->names[i].text);
	free(record->names);
	bzero(record, sizeof(*record));
}

/*
 * Refuse the outputs if two recorded declarations of one name meet,
 * naming the later source line. The names are sorted, so each name's
 * declarations are adjacent.
 */
static bool
check_unique(const declared_t *record, const char *source_path,
    const declared_output_t *outputs)
{
	const declared_name_t *names = record->names;
	size_t count = record->count;

	for (size_t first = 0, end; first < count; first = end) {
		/* names[first..end) are the declarations of one name. */
		end = first + 1;
		while (end < count &&
		    strcmp(names[first].text, names[end].text) == 0)
			end++;
		for (size_t a = first; a < end; a++) {
			for (size_t b = a + 1; b < end; b++) {
				unsigned int line;

				if (!names_meet(&names[a], &names[b], outputs))
					continue;
				line = names[a].line > names[b].line ?
				    names[a].line : names[b].line;
				(void)fprintf(stderr, "%s:%u: the generated "
				    "name %s is not unique\n", source_path,
				    line, names[a].text);
				return (false);
			}
		}
	}
	return (true);
}

/*
 * Whether two declarations of one name conflict. A header's names are
 * visible wherever it is included, and one translation unit may include
 * every generated header, so a header's name may be declared nowhere
 * else; a source file's names are static and need only differ within
 * the file.
 */
static bool
names_meet(const declared_name_t *a, const declared_name_t *b,
    const declared_output_t *outputs)
{
	if (a->output == b->output)
		return (true);
	return (outputs[a->output].header || outputs[b->output].header);
}

/*
 * Find every hand-written header the outputs reach and the macros each
 * defines: scan the outputs' texts, then read each header found, in the
 * order found, scanning it in turn.
 */
static bool
collect_headers(const search_t *search, walk_t *walk)
{
	for (size_t i = 0; i < search->output_count; i++) {
		const declared_output_t *output = &search->outputs[i];

		if (!scan_text(search, walk, output->text, output->length,
		    output->path, false, 0))
			return (false);
	}

	/* header_count grows as scan_text() finds more headers. */
	for (size_t next = 0; next < walk->header_count; next++) {
		char *text;
		size_t length;
		bool ok;

		if (!read_header(search, walk->headers[next], &text, &length))
			return (false);
		ok = scan_text(search, walk, text, length,
		    walk->headers[next], true, next);
		free(text);
		if (!ok)
			return (false);
	}
	return (true);
}

/*
 * Scan one text line by line, adding the headers its #include lines name
 * to the walk and, when it is hand-written header number header
 * (is_header), the macros its #define lines define; an output's macros
 * are generated names, recorded as they were emitted. includer names the
 * text in diagnostics.
 */
static bool
scan_text(const search_t *search, walk_t *walk, const char *text,
    size_t length, const char *includer, bool is_header, size_t header)
{
	size_t start = 0;

	while (start < length) {
		directive_t directive;
		const char *newline;
		size_t line_length;
		line_kind_t kind;

		newline = memchr(text + start, '\n', length - start);
		line_length = newline == NULL ? length - start :
		    (size_t)(newline - (text + start));
		kind = read_line(text + start, line_length, &directive);
		start += line_length + 1;

		switch (kind) {
		case LINE_DEFINE:
			if (is_header &&
			    !add_macro(search, walk, directive.name, header))
				return (false);
			break;
		case LINE_INCLUDE:
			if (!add_include(search, walk, &directive, includer))
				return (false);
			break;
		case LINE_OTHER:
			break;
		}
	}
	return (true);
}

/*
 * Classify one line: "#define NAME" (blanks allowed before and after the
 * '#') gives NAME, "#include "NAME"" or "#include <NAME>" gives NAME and
 * whether it was quoted. A name that does not fit the directive, a macro
 * name that does not start like an identifier and an include that is not
 * delimited on its line (a computed include) make the line LINE_OTHER: a
 * macro longer than any generated name cannot meet one, and the walk
 * follows only includes it can resolve.
 */
static line_kind_t
read_line(const char *line, size_t length, directive_t *directive)
{
	char *name = directive->name;
	size_t name_size = sizeof(directive->name);
	size_t at, end;
	char close;

	at = skip_blanks(line, length, 0);
	if (at == length || line[at] != '#')
		return (LINE_OTHER);
	at = skip_blanks(line, length, at + 1);

	if (word_at(line, length, at, "define")) {
		at = skip_blanks(line, length, at + strlen("define"));
		end = at;
		while (end < length && (line[end] == '_' ||
		    (line[end] >= 'A' && line[end] <= 'Z') ||
		    (line[end] >= 'a' && line[end] <= 'z') ||
		    (end > at && line[end] >= '0' && line[end] <= '9')))
			end++;
		if (end == at || end - at >= name_size)
			return (LINE_OTHER);
		bcopy(line + at, name, end - at);
		name[end - at] = '\0';
		return (LINE_DEFINE);
	}

	if (word_at(line, length, at, "include")) {
		at = skip_blanks(line, length, at + strlen("include"));
		if (at == length || (line[at] != '"' && line[at] != '<'))
			return (LINE_OTHER);
		directive->quoted = line[at] == '"';
		close = directive->quoted ? '"' : '>';
		at++;
		end = at;
		while (end < length && line[end] != close)
			end++;
		if (end == length || end == at || end - at >= name_size)
			return (LINE_OTHER);
		bcopy(line + at, name, end - at);
		name[end - at] = '\0';
		return (LINE_INCLUDE);
	}
	return (LINE_OTHER);
}

static size_t
skip_blanks(const char *line, size_t length, size_t at)
{
	while (at < length && (line[at] == ' ' || line[at] == '\t'))
		at++;
	return (at);
}

/* Whether line holds word at at, followed by a blank or a delimiter. */
static bool
word_at(const char *line, size_t length, size_t at, const char *word)
{
	size_t word_length = strlen(word);
	char after;

	if (length - at < word_length ||
	    strncmp(line + at, word, word_length) != 0)
		return (false);
	if (at + word_length == length)
		return (true);
	after = line[at + word_length];
	return (after == ' ' || after == '\t' || after == '"' ||
	    after == '<');
}

/*
 * Resolve one included name as the compiler would, trying each include
 * directory in order: a name that resolves to an output is generated and
 * skipped, one that resolves to a file is a hand-written header, added
 * once. A name no directory holds is a system header when it was written
 * in angle brackets; a quoted one is refused.
 */
static bool
add_include(const search_t *search, walk_t *walk,
    const directive_t *include, const char *includer)
{
	char path[PATH_BYTES];

	for (size_t d = 0; d < search->dir_count; d++) {
		int needed;

		needed = snprintf(path, sizeof(path), "%s/%s",
		    search->include_dirs[d], include->name);
		if (needed < 0 || (size_t)needed >= sizeof(path)) {
			(void)fprintf(stderr, "%s: %s: an included path is "
			    "too long\n", search->generator, includer);
			return (false);
		}
		if (is_output(search, path))
			return (true);
		if (!is_regular_file(path))
			continue;

		for (size_t h = 0; h < walk->header_count; h++) {
			if (strcmp(walk->headers[h], path) == 0)
				return (true);
		}
		if (walk->header_count == DECLARED_MAX_HEADERS) {
			(void)fprintf(stderr, "%s: the outputs reach more than "
			    "%d headers\n", search->generator,
			    DECLARED_MAX_HEADERS);
			return (false);
		}
		walk->headers[walk->header_count] = strdup(path);
		if (walk->headers[walk->header_count] == NULL) {
			(void)fprintf(stderr, "%s: out of memory\n",
			    search->generator);
			return (false);
		}
		walk->header_count++;
		return (true);
	}

	if (!include->quoted)
		return (true);
	(void)fprintf(stderr, "%s: the header \"%s\", which %s includes, is "
	    "not in the include directories\n", search->source_path,
	    include->name, includer);
	return (false);
}

static bool
is_output(const search_t *search, const char *path)
{
	for (size_t i = 0; i < search->output_count; i++) {
		if (strcmp(without_dot_slash(search->outputs[i].path),
		    without_dot_slash(path)) == 0)
			return (true);
	}
	return (false);
}

static const char *
without_dot_slash(const char *path)
{
	while (strncmp(path, "./", 2) == 0)
		path += 2;
	return (path);
}

static bool
is_regular_file(const char *path)
{
	struct stat status;

	return (stat(path, &status) == 0 && S_ISREG(status.st_mode));
}

static bool
add_macro(const search_t *search, walk_t *walk, const char *name,
    size_t header)
{
	macro_t *macro;

	if (walk->macro_count == walk->macro_capacity) {
		size_t capacity = walk->macro_capacity == 0 ? 1024 :
		    2 * walk->macro_capacity;
		macro_t *macros;

		macros = realloc(walk->macros, capacity * sizeof(*macros));
		if (macros == NULL) {
			(void)fprintf(stderr, "%s: out of memory\n",
			    search->generator);
			return (false);
		}
		walk->macros = macros;
		walk->macro_capacity = capacity;
	}
	macro = &walk->macros[walk->macro_count];
	macro->name = strdup(name);
	if (macro->name == NULL) {
		(void)fprintf(stderr, "%s: out of memory\n", search->generator);
		return (false);
	}
	macro->header = header;
	walk->macro_count++;
	return (true);
}

/*
 * Read a whole header, refusing one larger than
 * DECLARED_HEADER_MAX_BYTES; at most one byte more than that is read.
 */
static bool
read_header(const search_t *search, const char *path, char **text,
    size_t *length)
{
	FILE *file;
	char *bytes;
	size_t got;
	bool failed;

	file = fopen(path, "rb");
	if (file == NULL) {
		(void)fprintf(stderr, "%s: %s: %s\n", search->generator, path,
		    strerror(errno));
		return (false);
	}
	bytes = malloc(DECLARED_HEADER_MAX_BYTES + 1);
	if (bytes == NULL) {
		(void)fprintf(stderr, "%s: out of memory\n", search->generator);
		(void)fclose(file);
		return (false);
	}
	got = fread(bytes, 1, DECLARED_HEADER_MAX_BYTES + 1, file);
	failed = ferror(file) != 0;
	(void)fclose(file);
	if (failed) {
		(void)fprintf(stderr, "%s: %s: cannot read\n",
		    search->generator, path);
		free(bytes);
		return (false);
	}
	if (got > DECLARED_HEADER_MAX_BYTES) {
		(void)fprintf(stderr, "%s: %s: larger than %d bytes\n",
		    search->generator, path, DECLARED_HEADER_MAX_BYTES);
		free(bytes);
		return (false);
	}
	*text = bytes;
	*length = got;
	return (true);
}

/*
 * Refuse the outputs if a recorded name is a macro of a header the walk
 * found. The names are sorted, so the first meeting name is the same on
 * every run.
 */
static bool
check_macros(const declared_t *record, const search_t *search,
    const walk_t *walk)
{
	qsort(walk->macros, walk->macro_count, sizeof(walk->macros[0]),
	    compare_macros);
	for (size_t i = 0; i < record->count; i++) {
		const declared_name_t *name = &record->names[i];
		const macro_t *macro;

		macro = bsearch(name->text, walk->macros, walk->macro_count,
		    sizeof(walk->macros[0]), compare_name_to_macro);
		if (macro == NULL)
			continue;
		(void)fprintf(stderr, "%s:%u: the generated name %s meets a "
		    "macro of %s\n", search->source_path, name->line,
		    name->text, walk->headers[macro->header]);
		return (false);
	}
	return (true);
}

static void
walk_free(walk_t *walk)
{
	for (size_t h = 0; h < walk->header_count; h++)
		free(walk->headers[h]);
	for (size_t m = 0; m < walk->macro_count; m++)
		free(walk->macros[m].name);
	free(walk->macros);
}

static int
compare_names(const void *a, const void *b)
{
	const declared_name_t *left = a, *right = b;

	return (strcmp(left->text, right->text));
}

static int
compare_macros(const void *a, const void *b)
{
	const macro_t *left = a, *right = b;

	return (strcmp(left->name, right->name));
}

/* bsearch()'s comparison of a name with a macro. */
static int
compare_name_to_macro(const void *name, const void *macro)
{
	const macro_t *right = macro;

	return (strcmp(name, right->name));
}
