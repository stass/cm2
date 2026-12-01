/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The configuration keys, shared by the configuration model (core/config.c)
 * and the text parser (load/config_parse.c).
 *
 * Every key is one entry of cm2_config_key_t, and every configuration has
 * every key. The key table gives its name and, for a key whose value is a
 * name, the names it accepts (a key without a name list takes a decimal
 * number). cm2_config_get() and cm2_config_set() map keys to cm2_config_t
 * fields. The parser's duplicate and missing-key checks and the
 * validator's value checks iterate the key table, so a key added here is
 * covered by them without further code.
 */

#ifndef CM2_CORE_CONFIG_KEYS_H
#define CM2_CORE_CONFIG_KEYS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <cm2/config.h>

/* In the order a configuration file lists them. */
typedef enum cm2_config_key {
	CM2_CONFIG_KEY_MODEL,
	CM2_CONFIG_KEY_CLOCK_HZ,
	CM2_CONFIG_KEY_PROCESSORS,
	CM2_CONFIG_KEY_SEQUENCERS,
	CM2_CONFIG_KEY_MEMORY_BITS,
	CM2_CONFIG_KEY_CHIP,
	CM2_CONFIG_KEY_SPRINT,
	CM2_CONFIG_KEY_FPU,
	CM2_CONFIG_KEY_IO,
	CM2_CONFIG_KEY_MICROCONTROLLER,
	CM2_CONFIG_KEY_NEXUS,
	CM2_CONFIG_KEY_FEBI,
	CM2_CONFIG_KEY_FEBI_UNITS,
	CM2_CONFIG_KEY_FEBI_VME_BASE,
	CM2_CONFIG_KEY_FEBI_VME_AM,
	CM2_CONFIG_KEY_COUNT
} cm2_config_key_t;

/*
 * One accepted name of a named value. A name can be known but not
 * supported: it names a real variant cm2 does not model, and is rejected
 * with CM2_ERR_UNSUPPORTED instead of as an unknown value.
 */
typedef struct cm2_config_value {
	const char	*name;
	uint32_t	 value;		/* the enumerator it stands for */
	bool		 supported;
} cm2_config_value_t;

typedef struct cm2_config_key_spec {
	const char			*name;
	const cm2_config_value_t	*values;	/* NULL: a number */
	size_t				 value_count;
} cm2_config_key_spec_t;

const cm2_config_key_spec_t	*cm2_config_key_spec(cm2_config_key_t key);

/* The named value of a key with the given name, or NULL. */
const cm2_config_value_t	*cm2_config_value_by_name(
				    const cm2_config_key_spec_t *spec,
				    const char *name, size_t name_length);

/* The named value of a key standing for the given number, or NULL. */
const cm2_config_value_t	*cm2_config_value_by_number(
				    const cm2_config_key_spec_t *spec,
				    uint32_t value);

/*
 * The name of the value config gives a named key, or NULL for a numeric
 * key or a value without a name.
 */
const char	*cm2_config_value_name(const cm2_config_t *config,
		    cm2_config_key_t key);

/* The field a key sets, as a number (enumerators convert exactly). */
uint32_t	cm2_config_get(const cm2_config_t *config,
		    cm2_config_key_t key);
void		cm2_config_set(cm2_config_t *config, cm2_config_key_t key,
		    uint32_t value);

/* A set of keys: bit (1 << key) is set when key is a member. */
typedef uint32_t	cm2_config_key_set_t;

#define CM2_CONFIG_KEY_BIT(key)	((cm2_config_key_set_t)1 << (key))

/*
 * A cross-field rule: a check that relates several keys. The keys come
 * from the rule's table entry, never from the check, so a failed rule
 * always names the keys it relates.
 */
typedef struct cm2_config_rule {
	const char		*name;
	cm2_config_key_set_t	 keys;
	cm2_status_t		(*check)(const cm2_config_t *config,
				    cm2_error_t *error);
} cm2_config_rule_t;

/* The cross-field rules, in the order they are checked. */
size_t			 cm2_config_rule_count(void);
const cm2_config_rule_t	*cm2_config_rule_at(size_t index);

/*
 * cm2_config_validate(), also giving the keys of the check that failed so
 * the parser can name the entries that set them: the key itself for a
 * value check, the table entry's keys for a cross-field rule. *failed is
 * set on every return: the empty set when the configuration is valid.
 */
cm2_status_t	cm2_config_check(const cm2_config_t *config,
		    cm2_config_key_set_t *failed, cm2_error_t *error);

#endif /* CM2_CORE_CONFIG_KEYS_H */
