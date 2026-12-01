/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The FEBI as a machine's user names it: the initial contents of its
 * EEPROM. Everything else of the FEBI is reached through a machine's
 * register calls (cm2/machine.h).
 */

#ifndef CM2_FEBI_H
#define CM2_FEBI_H

#include <stdint.h>

#include <cm2/cdefs.h>
#include <cm2/sha256.h>

CM2_BEGIN_DECLS

/* The FEBI EEPROM's size in bytes (manual 10.2). */
#define CM2_FEBI_EEPROM_BYTES	2048u

/*
 * The most FEBI boards a machine holds: the units the SunOS driver's
 * kernel configuration entry defines, 0 to 3 [ARC611 sys/cm.config.sun4],
 * unit u cabled to Nexus host port u (design-partitions.md 5.1).
 */
#define CM2_FEBI_UNITS_MAX	4u

/*
 * An EEPROM image: exactly the bytes that were identified and their
 * SHA-256, as the bounded input loader read and hashed them. A machine
 * checks that digest is the SHA-256 of bytes before it takes the image.
 */
typedef struct cm2_febi_eeprom_image {
	uint8_t			bytes[CM2_FEBI_EEPROM_BYTES];
	cm2_sha256_digest_t	digest;
} cm2_febi_eeprom_image_t;

CM2_END_DECLS

#endif /* CM2_FEBI_H */
