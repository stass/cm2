/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * What fp-cost.c and fp-cost-softfloat.c share: the node count and the
 * operand, result and flag arrays, one element per node.
 */

#ifndef FP_COST_H
#define FP_COST_H

#include <stdint.h>

#ifndef COST_NODES
#define COST_NODES	2048	/* a 65,536-processor machine */
#endif

extern uint32_t	cost_a[COST_NODES], cost_b[COST_NODES], cost_c[COST_NODES];
extern uint32_t	cost_r[COST_NODES];
extern uint8_t	cost_flags[COST_NODES];

void	softfloat_add_nodes(void);
void	softfloat_mul_nodes(void);
void	softfloat_mul_add_nodes(void);
void	softfloat_odd_add_nodes(void);

#endif /* FP_COST_H */
