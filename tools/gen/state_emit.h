/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The state schema generator's emitter: the C files a schema's model
 * gives, written into memory in line order, so equal inputs give equal
 * bytes.
 *
 * se_emit() takes a model whose fields carry their sets, from the rules'
 * covers rows, and writes the types header, the functions header, the
 * source and, when the schema declares private owners, the private
 * include. It records every file-scope name it prints in the declared
 * record, for declared_check(). Running out of memory, or a name too
 * long for its buffer, stops the program (se_fail()); nothing is written
 * to disk by then.
 */

#ifndef CM2_TOOLS_GEN_STATE_EMIT_H
#define CM2_TOOLS_GEN_STATE_EMIT_H

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>

#include <cm2/cdefs.h>

#include "declared.h"
#include "state_schema.h"

/*
 * A growing text. text_put() keeps it NUL-terminated once it holds
 * anything; an empty text may have no storage, so read it through
 * text_string().
 */
typedef struct text {
	char	*bytes;
	size_t	 length;
	size_t	 capacity;
} text_t;

void		text_put(text_t *out, const char *format, ...)
		    CM2_PRINTFLIKE(2, 3);
void		text_vput(text_t *out, const char *format, va_list arguments)
		    CM2_PRINTFLIKE(2, 0);
const char	*text_string(const text_t *text);
void		text_free(text_t *text);

/*
 * The name a generated file includes another output by: its path
 * without the first directory, which is on the include path ("src/",
 * "tests/"), so "src/core/x.h" is included as "core/x.h".
 */
const char	*se_include_name(const char *path);

/*
 * Emit every output the schema names into outputs[], indexed by
 * ss_output_t, recording the names each declares.
 */
void		se_emit(const ss_schema_t *schema, const char *schema_path,
		    text_t outputs[SS_OUTPUT_COUNT], declared_t *declared);

/* Print "state-gen: message" and exit 1. */
void		se_fail(const char *format, ...) CM2_PRINTFLIKE(1, 2)
		    CM2_NORETURN;

#endif /* CM2_TOOLS_GEN_STATE_EMIT_H */
