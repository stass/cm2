/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * SPRINT's indirect addressing (docs/design-sprint-fpu.md 6.5): address
 * formation and an ISOP's selection. Every
 * SOP that reads a device onto the float bus, and every ISOP, drives the
 * device's word onto SPRINT's offset bus, and each node forms an address
 * from it [ARC61 tape 2, cm-optional cmis/uc/f6101/mi-ia.lisp;
 * paris/hardware/sprint/f6100/indirect-address.lisp]. The receive turns
 * the address into a RAS/CAS value with memory_sprint_ras_cas() and puts
 * it in the pipeline, where it lands at the end of the next cycle; an
 * ISOP two words after the formation reaches memory at it.
 */

#include <stdbool.h>
#include <stdint.h>

#include "sprint/sprint_impl.h"

/*
 * With o the offset's bits 19:0 and the condition bit taken at the
 * source's pointer:
 *
 * 1. VP-SCRATCH, with no error, when configuration bit 16
 *    (AB-CONDITIONAL-SCRATCH) is set and the condition bit is 0;
 * 2. otherwise VP-SCRATCH, flagged bad, when o >= VP-SIZE
 *    (sprint-bound-compare for o = VP-SIZE);
 * 3. otherwise VP-SCRATCH, flagged bad, when o + VP-BASE carries out of
 *    bit 19;
 * 4. otherwise o + VP-BASE.
 *
 * [ARC61 tape 2, cm-optional
 * diagnostics/sprint/f6100/indirect-address-tests.sbin4, the comparator,
 * adder and conditional tests; CMIS p. 38.]
 */
uint32_t
sprint_form_address(uint32_t offset, bool condition, uint32_t vp_base,
    uint32_t vp_size, uint32_t vp_scratch, uint32_t config)
{
	uint32_t o = offset & SPRINT_ADDRESS_MASK, sum;

	vp_base &= SPRINT_ADDRESS_MASK;
	vp_size &= SPRINT_ADDRESS_MASK;
	vp_scratch &= SPRINT_ADDRESS_MASK;
	if ((config & SPRINT_CONFIG_AB_SCRATCH) != 0 && !condition)
		return (vp_scratch);
	if (o >= vp_size)
		return (vp_scratch | (uint32_t)(SPRINT_IA_BAD |
		    (o == vp_size ? SPRINT_IA_BOUND_EQUAL : 0)) <<
		    SPRINT_IA_FLAGS_SHIFT);
	sum = o + vp_base;
	if (sum > SPRINT_ADDRESS_MASK)
		return (vp_scratch |
		    (uint32_t)SPRINT_IA_BAD << SPRINT_IA_FLAGS_SHIFT);
	return (sum);
}

bool
sprint_isop_selects(bool odd, uint32_t config)
{
	return (((config & SPRINT_CONFIG_EVEN_ODD) != 0) == odd);
}
