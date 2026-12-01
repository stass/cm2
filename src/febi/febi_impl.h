/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Declarations shared by the FEBI's source files and private to them:
 * the unit's structure, the decoded form of an access, and the helpers
 * through which every file records inferences and reports stops.
 */

#ifndef CM2_FEBI_IMPL_H
#define CM2_FEBI_IMPL_H

#include <stdbool.h>
#include <stdint.h>

#include <cm2/cdefs.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>

#include "febi/febi.h"
#include "febi/febi_prov.h"
#include "febi/nexus.h"
#include "seq/seq_port.h"

/*
 * A febi_t models one FEBI unit, cabled to Nexus host port host: unit
 * FEBI_UNIT of its state, the only unit febi_context() names present. A
 * febi_t on host port h still saves its unit as units[0], which suits the
 * one unit on host port 0 that design-febi.md 1.4 specifies. Every
 * function reaches the unit's state through FEBI_UNIT_OF(), which keeps
 * the febi_t's constness, and the Nexus's as state.nexus.
 */
#define FEBI_UNIT		0
#define FEBI_UNIT_OF(febi)	(&(febi)->state.units[FEBI_UNIT])

struct febi {
	febi_state_t			 state;
	const cm2_seq_port_ops_t		*seq_ops;
	void				*seq;
	const febi_machine_ops_t	*machine_ops;
	void				*machine;
	const cm2_timing_profile_t	*profile;
	cm2_fastpath_set_t		 fastpaths;
	uint32_t			 clock_hz;
	uint32_t			 sequencers;
	uint32_t			 host;
	bool				 strict;
	bool				 eeprom_supplied; /* an image */
};

/* One line the FEBI reads, with the registry entries it rests on. */
typedef struct febi_line {
	febi_prov_t	rests_on;
	bool		value;
} febi_line_t;

/*
 * The lines this unit's host reads through the Nexus, as HSTAT, the
 * condition latches and the posting credit use them: the values of the
 * sequencer's lines for the host (cm2_seq_host_lines()) the FEBI reads,
 * each resting on its own CM2_SEQ_PROV_ bits, as the registry entries
 * cm2_seq_provenance_inference() names, and on R0's provenance, since
 * every line arrives through the route. The exception also carries this
 * host's channel parity error unless R3 disables it. febi_host_lines()
 * forms it in one place, so no reader can leave out the route's or the
 * channel's part. The capacity is the guaranteed acceptance capacity,
 * which only the credit reads, and which rests on nothing the credit
 * records.
 */
typedef struct febi_host_lines {
	febi_line_t	input_empty;
	febi_line_t	input_ready;
	febi_line_t	output_ready;
	febi_line_t	exception;	/* the composite error, and parity */
	uint32_t	input_capacity;
} febi_host_lines_t;

/* What a register window holds. */
typedef enum febi_target {
	FEBI_TARGET_CSR,
	FEBI_TARGET_VECTOR,
	FEBI_TARGET_LAST_DATA,
	FEBI_TARGET_HSTAT,
	FEBI_TARGET_NEXUS_R0,
	FEBI_TARGET_NEXUS_SHADOW,
	FEBI_TARGET_UCSR0,
	FEBI_TARGET_UCSR1,
	FEBI_TARGET_UCSR2,
	FEBI_TARGET_UCCSA,
	FEBI_TARGET_UCCSD,
	FEBI_TARGET_NOOP,
	FEBI_TARGET_FIFO,
	FEBI_TARGET_EEPROM,
	FEBI_TARGET_RESERVED
} febi_target_t;

/* What an access in one direction does before reaching its target. */
typedef enum febi_access_rule {
	FEBI_RULE_ALLOWED,
	FEBI_RULE_ACCESS_ERROR,	/* read only: a local access error */
	FEBI_RULE_UNSUPPORTED	/* response unknown: a modeled stop */
} febi_access_rule_t;

/* No HBUS select: a local register, or the no-op, which keeps the last. */
#define FEBI_NO_SELECT		(-1)

/* One row of the descriptor table: a register window and its rules. */
typedef struct febi_reg_desc {
	const char		*name;
	febi_target_t		 target;
	febi_access_rule_t	 read;
	febi_access_rule_t	 write;
	bool			 hbus;		/* launched on the HBUS */
	int8_t			 read_select;	/* febi-hbus-select */
	int8_t			 write_select;
	/* FEBI_RULE_UNSUPPORTED: the modeled stop and why */
	febi_stop_reason_t	 unsupported_stop;
	const char		*unsupported_reason;
} febi_reg_desc_t;

typedef enum febi_decode_result {
	FEBI_DECODED,		/* a target the access reaches */
	FEBI_DECODE_UNSUPPORTED, /* reserved, or an unknown response */
	FEBI_DECODE_READ_ONLY,	/* a write to a read-only register */
	FEBI_DECODE_NARROW_HBUS	/* a D8 or D16 access launched on the HBUS */
} febi_decode_result_t;

/*
 * An access decoded once: its register, the bits of the word its byte
 * lanes select and the shift that places its data there, and for the
 * EEPROM the byte it selects.
 */
typedef struct febi_decoded {
	const febi_reg_desc_t	*desc;
	febi_decode_result_t	 result;
	uint32_t		 lane_mask;	/* selected bits of the word */
	uint32_t		 shift;		/* data's place in the word */
	uint32_t		 eeprom_index;	/* FEBI_TARGET_EEPROM */
	bool			 eeprom_alias;	/* at or above 0xA000 */
	bool			 narrow;	/* D8 or D16 */
} febi_decoded_t;

/* decode.c */
void		febi_decode(uint32_t offset, uint8_t width, bool write,
		    febi_decoded_t *decoded);
uint32_t	febi_lane_mask(uint32_t offset, uint8_t width);
uint32_t	febi_lane_shift(uint32_t offset, uint8_t width);
febi_prov_t	febi_lanes_prov(const febi_prov_t lane_prov[4],
		    uint32_t lane_mask);
void		febi_lanes_clear_prov(febi_prov_t lane_prov[4],
		    uint32_t lane_mask);
void		febi_lanes_set_prov(febi_prov_t lane_prov[4],
		    uint32_t lane_mask, febi_prov_t prov);
febi_prov_t	febi_bits_prov(const febi_prov_t bit_prov[32], uint32_t bits);

/*
 * One control decision (design-febi.md 5.2): its result from the CSR
 * control bits in controls, which hold only the decision's mask, and
 * from the inputs at arg, merging into *rests_on what those inputs carry.
 * It reads no CSR state of its own; a decision of several values packs
 * them.
 */
typedef uint64_t	febi_decision_fn_t(uint32_t controls, const void *arg,
			    febi_prov_t *rests_on);

/*
 * A decision and the controls it reads, defined once as a static const
 * beside its function, so no caller can hand febi_decide() a mask that
 * leaves out a control the function reads.
 */
typedef struct febi_decision {
	uint32_t		 mask;		/* stored controls it reads */
	febi_decision_fn_t	*decide;
} febi_decision_t;

/*
 * febi.c. The stop helpers fill a stop begun by febi_stop_begin() or
 * febi_stop_begin_cycle() and return false, so a caller can write
 * "return (febi_stop_set(...));":
 * febi_stop_set() raises one of the FEBI's own stops, febi_stop_raise()
 * any stop the FEBI raises by its code, febi_stop_fail() and
 * febi_stop_failed() a failure under the source whose operation failed,
 * and febi_stop_elsewhere() reports a stop another subsystem raised and
 * recorded on the way.
 */
void		febi_stop_begin(febi_stop_t *stop, febi_operation_t operation,
		    uint64_t stamp_ns);
void		febi_stop_begin_cycle(febi_stop_t *stop,
		    const fe_cycle_t *cycle);
bool		febi_stop_set(febi_stop_t *stop, febi_stop_reason_t reason,
		    cm2_status_t status, const char *format, ...)
		    CM2_PRINTFLIKE(4, 5);
bool		febi_stop_raise(febi_stop_t *stop, uint32_t code,
		    cm2_status_t status, const char *format, ...)
		    CM2_PRINTFLIKE(4, 5);
bool		febi_stop_fail(febi_stop_t *stop, uint32_t source,
		    cm2_status_t status, const char *format, ...)
		    CM2_PRINTFLIKE(4, 5);
bool		febi_stop_failed(febi_stop_t *stop, uint32_t source,
		    const cm2_error_t *error);
bool		febi_stop_elsewhere(febi_stop_t *stop, cm2_status_t status,
		    const char *format, ...) CM2_PRINTFLIKE(3, 4);
bool		febi_record_or_stop(febi_t *febi, febi_prov_t prov,
		    febi_stop_t *stop);
bool		febi_record_new_or_stop(febi_t *febi, febi_prov_t prov,
		    febi_prov_t *recorded, febi_stop_t *stop);
bool		febi_advance_to(febi_t *febi, uint64_t stamp_ns,
		    febi_stop_t *stop);
bool		febi_cycle_valid(const fe_cycle_t *cycle, febi_stop_t *stop);
uint64_t	febi_decide(const febi_t *febi, const febi_decision_t *decision,
		    const void *arg, febi_prov_t *rests_on);
uint32_t	febi_control_bits(const febi_t *febi, uint32_t mask,
		    febi_prov_t *rests_on);
bool		febi_strict_refuses(const febi_t *febi, febi_prov_t prov);
uint32_t	febi_r0(const febi_t *febi, cm2_nexus_route_t *route,
		    febi_prov_t *rests_on);
void		febi_host_lines(const febi_t *febi, febi_host_lines_t *lines);
febi_prov_t	febi_prov_of_seq(uint32_t bits);
void		febi_set_condition(febi_t *febi, uint32_t condition,
		    febi_prov_t prov);
void		febi_raise_error(febi_t *febi, uint32_t condition,
		    febi_prov_t prov);
uint32_t	febi_error_reply(bool berr, bool write, uint32_t lane_mask,
		    uint32_t shift, fe_status_t *status);
bool		febi_local_cycle(febi_t *febi, const fe_cycle_t *cycle,
		    const febi_decoded_t *decoded, fe_cycle_result_t *result,
		    febi_stop_t *stop);
bool		febi_read_only_write(febi_t *febi, const fe_cycle_t *cycle,
		    const febi_decoded_t *decoded, fe_cycle_result_t *result,
		    febi_stop_t *stop);

/* eeprom.c */
void		febi_eeprom_input_digest(const cm2_febi_eeprom_image_t *image,
		    cm2_fastpath_set_t fastpaths, cm2_sha256_digest_t *digest);
void		febi_eeprom_write_input(febi_eeprom_state_t *eeprom,
		    const cm2_febi_eeprom_image_t *image);
bool		febi_eeprom_access(febi_t *febi, const fe_cycle_t *cycle,
		    const febi_decoded_t *decoded, uint32_t *word,
		    febi_stop_t *stop);
void		febi_eeprom_commit(febi_eeprom_state_t *eeprom);
bool		febi_eeprom_empty_log_byte(const febi_eeprom_state_t *eeprom,
		    uint32_t index);

/* bus.c */
bool		febi_hbus_cycle(febi_t *febi, const fe_cycle_t *cycle,
		    const febi_decoded_t *decoded, fe_cycle_result_t *result,
		    febi_stop_t *stop);

#endif /* CM2_FEBI_IMPL_H */
