/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The inspection handle's layout, for the routes that make a handle on
 * their own stack (the felink session, replay) and for tests. An observer
 * sees only the opaque cm2_inspection_t of <cm2/inspect.h> and reaches the
 * machine through its functions.
 */

#ifndef CM2_CORE_INSPECT_IMPL_H
#define CM2_CORE_INSPECT_IMPL_H

#include <cm2/inspect.h>
#include <cm2/machine.h>

/*
 * A handle on a machine, set through cm2_inspection_init(). A handle on no
 * machine (a stand-in machine of a test) is valid, and its functions fail
 * with CM2_ERR_INVALID.
 */
struct cm2_inspection {
	cm2_machine_t	*machine;	/* NULL: nothing to inspect */
};

#endif /* CM2_CORE_INSPECT_IMPL_H */
