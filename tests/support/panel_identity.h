/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The front panel's identity of a machine for tests, filled from its
 * configuration as cm2-emu fills it (tools/cm2-emu/panel.c): the model's
 * and the chip kind's names, the model's title, the sizes and clock, the
 * array starting at physical chip 0, the configuration hash and the
 * canonical text.
 */

#ifndef CM2_TESTS_PANEL_IDENTITY_H
#define CM2_TESTS_PANEL_IDENTITY_H

#include <cm2/config.h>
#include <cm2/error.h>

#include "panel/panel.h"

/*
 * Fill *identity from a validated configuration, its canonical text
 * written into text, which must outlive the identity's use. Fails as
 * cm2_config_hash() and cm2_config_format() do.
 */
cm2_status_t	panel_identity_fill(const cm2_config_t *config,
		    panel_identity_t *identity, char text[CM2_CONFIG_TEXT_MAX],
		    cm2_error_t *error);

#endif /* CM2_TESTS_PANEL_IDENTITY_H */
