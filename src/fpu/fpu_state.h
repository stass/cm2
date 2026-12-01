/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The FPU models' saved form, for the SPRINT part's gather and scatter
 * (docs/design-fpu.md 5.4): one node's FPU as the schema's transfer form,
 * wtl3132_node_t or wtl3164_node_t, from the block-major node arrays and
 * back. Gathering gives 0 for the slot of every stage the section's
 * control holds empty and of the operand bank no pending instruction
 * names, so the saved form does not depend on what a free slot held.
 * Kept apart from fpu.h because the transfer forms are generated in the
 * part's types header, which includes fpu.h.
 */

#ifndef CM2_FPU_FPU_STATE_H
#define CM2_FPU_FPU_STATE_H

#include <stdint.h>

#include "fpu/fpu.h"
#include "sprint/sprint_state_types_gen.h"

void	fpu_gather_w32(const fpu_control_t *control, const fpu_nodes_t *nodes,
	    uint32_t n, wtl3132_node_t *element);
void	fpu_scatter_w32(const fpu_nodes_t *nodes, uint32_t n,
	    const wtl3132_node_t *element);
void	fpu_gather_w64(const fpu_control_t *control, const fpu_nodes_t *nodes,
	    uint32_t n, wtl3164_node_t *element);
void	fpu_scatter_w64(const fpu_nodes_t *nodes, uint32_t n,
	    const wtl3164_node_t *element);

#endif /* CM2_FPU_FPU_STATE_H */
