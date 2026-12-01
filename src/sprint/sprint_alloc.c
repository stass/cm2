/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The part's heap, apart from sprint.c so that a test program can define
 * sprint_alloc() and sprint_free() itself and refuse a chosen allocation
 * (tests/test_sprint_alloc.c): the linker then leaves this file, which
 * holds only those two, out of the program. Every heap block of the
 * part, its state arrays and a saved form's buffer, comes from
 * sprint_alloc() and goes back through sprint_free().
 */

#include <stdlib.h>

#include "sprint/sprint_impl.h"

void *
sprint_alloc(size_t bytes)
{
	return (calloc(1, bytes));
}

void
sprint_free(void *block)
{
	free(block);
}
