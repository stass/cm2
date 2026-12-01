/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The front panel's identity of a machine for tests (see
 * panel_identity.h).
 */

#include <strings.h>

#include <cm2/config.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/sha256.h>

#include "core/config_keys.h"
#include "panel/panel.h"
#include "support/panel_identity.h"

cm2_status_t
panel_identity_fill(const cm2_config_t *config, panel_identity_t *identity,
    char text[CM2_CONFIG_TEXT_MAX], cm2_error_t *error)
{
	cm2_sha256_digest_t hash;
	cm2_status_t status;

	bzero(identity, sizeof(*identity));
	status = cm2_config_hash(config, cm2_fastpath_set_default(), &hash,
	    error);
	if (status != CM2_OK)
		return (status);
	status = cm2_config_format(config, text, NULL, error);
	if (status != CM2_OK)
		return (status);

	identity->model = cm2_config_value_name(config, CM2_CONFIG_KEY_MODEL);
	identity->chip = cm2_config_value_name(config, CM2_CONFIG_KEY_CHIP);
	identity->title = cm2_model_display_name(config->model);
	identity->processors = config->processors;
	identity->sequencers = config->sequencers;
	identity->first_chip = 0;
	identity->clock_hz = config->clock_hz;
	identity->memory_bits = config->memory_bits;
	bcopy(hash.bytes, identity->config_sha256,
	    sizeof(identity->config_sha256));
	identity->config_text = text;
	return (CM2_OK);
}
