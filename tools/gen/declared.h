/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The declared-name check the generators share (microword-gen and
 * state-gen).
 *
 * A generator records every file-scope name its outputs declare (macros,
 * typedef names, enum constants, objects and functions) at the point
 * where an emitter prints the declaration, with the source line the name
 * comes from. declared_check() then refuses the outputs when two of those
 * names meet, or when one of them meets a macro that a hand-written header
 * the outputs include defines, since a macro can replace a generated name
 * without a diagnostic. The names checked are the names printed, so no
 * list of them kept beside the emitters can fall out of step.
 *
 * The headers are found by reading the outputs' own #include lines, not
 * from a list: each included name is looked up in the include directories
 * the caller gives, and each header found is read in turn for its own
 * #include and #define lines, so every hand-written header an output
 * reaches is checked. A header the directories do not hold is a system
 * header when it was written in angle brackets and is skipped; a quoted
 * one must be found. A header that is one of the outputs is skipped: its
 * names are the generated ones, recorded as they are emitted.
 *
 * Structure tags and members live in name spaces of their own and are
 * not recorded. This file links nothing from libcm2.
 */

#ifndef CM2_TOOLS_GEN_DECLARED_H
#define CM2_TOOLS_GEN_DECLARED_H

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>

#include <cm2/cdefs.h>

/* The longest name, including its NUL. */
#define DECLARED_NAME_BYTES	128

/* The most hand-written headers one check reads, and the longest. */
#define DECLARED_MAX_HEADERS	512
#define DECLARED_HEADER_MAX_BYTES (4 * 1024 * 1024)

/* One generated file as the check sees it. */
typedef struct declared_output {
	/*
	 * Its path relative to the tree's root, as an include directory
	 * joined with an included name spells it ("src/seq/x.h").
	 */
	const char	*path;
	const char	*text;		/* the generated contents */
	size_t		 length;
	/*
	 * Whether other files include it: a header's names are visible
	 * wherever it is included, a source file's only within the file.
	 */
	bool		 header;
} declared_output_t;

/*
 * A name an output declares at file scope. Its text is allocated on its
 * own, so it stays where it is while the array of names grows or is
 * sorted.
 */
typedef struct declared_name {
	char		*text;
	unsigned int	line;		/* the source line; 0: a fixed name */
	unsigned int	output;		/* index of the declaring output */
} declared_name_t;

/*
 * The names recorded so far. emitting is the index of the output being
 * emitted, which declared_add() records with each name. Start from a
 * zeroed record; declared_free() releases it.
 */
typedef struct declared {
	declared_name_t	*names;
	size_t		 count;
	size_t		 capacity;
	unsigned int	 emitting;
} declared_t;

/*
 * Record a name made from source line line (0 for a fixed name) and
 * return it for printing. The text returned stays valid, at the same
 * address, until declared_free(), whatever is recorded after it and
 * though declared_check() reorders the record. Returns NULL when the
 * name does not fit DECLARED_NAME_BYTES or memory runs out.
 */
const char	*declared_add(declared_t *record, unsigned int line,
		    const char *format, ...) CM2_PRINTFLIKE(3, 4);
const char	*declared_vadd(declared_t *record, unsigned int line,
		    const char *format, va_list arguments)
		    CM2_PRINTFLIKE(3, 0);

/*
 * Refuse the outputs when two recorded names meet, or a recorded name
 * meets a macro of a hand-written header they include. Two names meet
 * when they are equal and either is declared by a header or both by one
 * file. A macro meets a name of any output: the check does not follow
 * which source includes which header, so it may refuse a static name of
 * one source that only another source's header could reach, which a
 * rename settles.
 *
 * Prints one diagnostic, "SOURCE:LINE: message", on standard error and
 * returns false on a refusal; a header that cannot be read or is too
 * large is a refusal too, "GENERATOR: HEADER: message". include_dirs are
 * relative to the working directory, as the outputs' paths are.
 * Reorders the record.
 */
bool		declared_check(declared_t *record, const char *generator,
		    const char *source_path, const declared_output_t *outputs,
		    size_t output_count, const char *const *include_dirs,
		    size_t dir_count);

void		declared_free(declared_t *record);

#endif /* CM2_TOOLS_GEN_DECLARED_H */
