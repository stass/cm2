/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Print the size of each state struct the state schema design cites
 * (docs/design-state-schema.md 6.3, 12), from the tree's own headers.
 * It is not part of the build; compile it by hand from the tree's root:
 *
 *	cc -std=c17 -I include -I src -o "$TMPDIR/state-sizes" \
 *	    research/state-schema/state-sizes.c && "$TMPDIR/state-sizes"
 */

#include <stdio.h>

#include "core/timing_impl.h"
#include "febi/febi.h"
#include "febi/nexus.h"
#include "seq/seq_types.h"
#include "seq/seq_units.h"

int
main(void)
{
	printf("CM2_INFERENCE_COUNT %d\n", (int)CM2_INFERENCE_COUNT);
	printf("cm2_timing_state_t %zu\n", sizeof(cm2_timing_state_t));
	printf("febi_state_t %zu\n", sizeof(febi_state_t));
	printf("febi_eeprom_state_t %zu\n", sizeof(febi_eeprom_state_t));
	printf("nexus_state_t %zu\n", sizeof(nexus_state_t));
	printf("febi_prov_t %zu\n", sizeof(febi_prov_t));
	printf("seq_core_t %zu\n", sizeof(seq_core_t));
	printf("seq_group_state_t %zu\n", sizeof(seq_group_state_t));
	printf("cm2_seq_lines_t %zu\n", sizeof(cm2_seq_lines_t));
	return (0);
}
