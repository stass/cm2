/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Machines for tests: the 8,192-processor CM-2 of tests/data/cm2-8k.conf
 * built in code, and the same machine as any other partition the
 * configuration admits; budget limits a test can name; and the bring-up
 * a host performs through FEBI unit 0's registers, the way cm2-emu boot
 * does: the CSR's set-up word, R0's power-up routing, the halting
 * reset pulse, a download of a program's words and the start that
 * releases every core at address 0.
 *
 * On a machine of several sequencers, unit 0 reaches the sequencers R0's
 * write ports name: host 0's write group (manual 3.3). At power-up R0 is
 * 0 and that group holds every sequencer, so one write reaches them all.
 * The R0 helpers below regroup them in the moves of the 1991 loader
 * (ARC611 etc.sun4/coldboot-paris, _CMI_do_for_each_ucc_writing, static
 * analysis): one sequencer left alone in host 0's write group while the
 * others are parked, each a group of its own by its disable bit, and all
 * of them rejoined afterwards. The R0 values are the helpers' own, not
 * the loader's: a parked port keeps host field 0, and host 0's read port
 * stays 0 without the direct bit. A regrouping write that would join cores
 * whose FIFOs differ stops the run with gang-skew; every helper here
 * regroups only cores whose FIFOs a reset pulse has emptied or that the
 * caller keeps in step.
 *
 * A machine whose stream a test records is built unbegun and begun on a
 * stream of the native API's shape, no quantum, no bus timer and posting
 * off, which the test then drives through the funnel; a recording of it
 * replays on a fresh machine of the same configuration.
 */

#ifndef CM2_TESTS_MACHINE_DRIVE_H
#define CM2_TESTS_MACHINE_DRIVE_H

#include <stdbool.h>
#include <stdint.h>

#include <cm2/config.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/machine.h>

#include "core/machine_sizes.h"
#include "frontend/frontend.h"
#include "support/seq_loops.h"

/* FEBI unit offsets the drive writes (manual 10.2). */
#define MACHINE_DRIVE_CSR	0x0000u
#define MACHINE_DRIVE_HSTAT	0x0c00u
#define MACHINE_DRIVE_R0	0x1000u
#define MACHINE_DRIVE_UCSR0	0x1800u
#define MACHINE_DRIVE_UCSR1	0x1c00u
#define MACHINE_DRIVE_UCCSA	0x2400u
#define MACHINE_DRIVE_UCCSD	0x2800u
#define MACHINE_DRIVE_FIFO	0x4000u

/* The SunOS driver's CSR set-up word. */
#define MACHINE_DRIVE_CSR_SETUP	0x001a00b2u

/* The configuration of tests/data/cm2-8k.conf. */
void		machine_drive_config(cm2_config_t *config);

/*
 * The configuration of tests/data/cm2-8k.conf with partition's
 * processors and sequencers, one of cm2_partitions[] (machine_sizes.h).
 */
void		machine_drive_partition_config(cm2_config_t *config,
		    const cm2_partition_t *partition);

/*
 * Parameters with fastpaths, the microcycle limit microcycles, and every
 * other limit unset; no EEPROM image, the newest cost model, lenient.
 */
void		machine_drive_params(cm2_machine_params_t *params,
		    cm2_fastpath_set_t fastpaths, uint64_t microcycles);

/*
 * A recording's identification of the configuration of
 * tests/data/cm2-8k.conf with no machine behind it, for recordings of
 * the front end's stand-in machine: its canonical text and hash, the
 * newest cost model, no budget limit, and every other field zero.
 */
void		machine_drive_config_ident(fe_record_ident_t *ident);

/*
 * The identity of m as replay checks it, from machine_record_ident(): the
 * hash of m's configuration, its initial FEBI EEPROM digest and its cost
 * model. Sets those three fields and leaves the others as they are.
 */
void		machine_drive_replay_options(const cm2_machine_t *m,
		    fe_replay_options_t *options);

/*
 * One register write of unit 0 at the machine's current time, which must
 * complete with FE_OK and leave the run going; CM2_ERR_INTERNAL naming
 * the register otherwise. self is the producer's: the machine for the
 * native API, a funnel for a stream of a test's own.
 */
typedef cm2_status_t	machine_drive_write_t(void *self, uint32_t offset,
			    uint32_t value, cm2_error_t *error);

/* The native API's write: self is the cm2_machine_t. */
machine_drive_write_t	machine_drive_native_write;

/*
 * A write through a stream of the test's own, at its last completion:
 * self is the fe_funnel_t.
 */
machine_drive_write_t	machine_drive_funnel_write;

/*
 * Pulse the loader's halting reset on UCSR0 through write, which leaves
 * every core halted and held in reset. Fails as write fails.
 */
cm2_status_t	machine_drive_halt(machine_drive_write_t *write, void *self,
		    cm2_error_t *error);

/*
 * The loader's starting reset pulse on UCSR0 through write: every core
 * of host 0's write group runs the reset word and then address 0, all
 * in the same slot. Fails as write fails.
 */
cm2_status_t	machine_drive_start(machine_drive_write_t *write, void *self,
		    cm2_error_t *error);

/*
 * Bring up a machine through write and start program: set up the CSR,
 * write R0 with 0, pulse the halting reset, write every word of program
 * (core 0's; the program's registers are not used) through UCCSA and
 * UCCSD, then pulse the start, which runs the reset word and then
 * address 0. With R0 0 every write reaches every core, so each core's
 * store receives core 0's words. Fails as write fails.
 */
cm2_status_t	machine_drive_bring_up(machine_drive_write_t *write,
		    void *self, const seq_loops_program_t *program,
		    cm2_error_t *error);

/*
 * The bring-up with a download of its own for each core: as
 * machine_drive_bring_up(), but each core x below sequencers receives
 * program's words of core x alone (machine_drive_download_each()). The
 * start then reaches every core at once. Fails as write fails.
 */
cm2_status_t	machine_drive_bring_up_each(machine_drive_write_t *write,
		    void *self, uint32_t sequencers,
		    const seq_loops_program_t *program, cm2_error_t *error);

/*
 * The bring-up of independent groups: as machine_drive_bring_up_each(),
 * but instead of one start for every core, each core x below sequencers
 * is started alone in host 0's write group, the last sequencer first,
 * with every other core parked (machine_drive_alone()). Core 0 thus
 * ends alone in host 0's write group and every other core runs parked,
 * a group of its own, so no group ever holds two cores, which may run
 * different programs. Fails as write fails.
 */
cm2_status_t	machine_drive_bring_up_apart(machine_drive_write_t *write,
		    void *self, uint32_t sequencers,
		    const seq_loops_program_t *program, cm2_error_t *error);

/* machine_drive_bring_up() through the native API. */
cm2_status_t	machine_drive_load(cm2_machine_t *m,
		    const seq_loops_program_t *program, cm2_error_t *error);

/* One native write that must complete with FE_OK. */
cm2_status_t	machine_drive_write(cm2_machine_t *m, uint32_t offset,
		    uint32_t value, cm2_error_t *error);

/* Every sequencer a machine can have, as a mask: bit x is sequencer x. */
#define MACHINE_DRIVE_EVERY_SEQUENCER	0xfu

/*
 * R0 that parks the sequencers of parked (bit x: sequencer x), each a
 * group of its own by its write port's disable bit, and puts every other
 * sequencer in host 0's write group; every read port is 0, so host 0
 * reads the lowest member of its write group without the direct bit
 * (the inference nexus-read-arbitration).
 * Parking none gives 0, R0's power-up value. The Nexus ignores the ports
 * of sequencers the machine lacks (manual 3.3).
 */
uint32_t	machine_drive_r0_parked(uint32_t parked);

/*
 * Write R0 through write: machine_drive_park() parks the sequencers of
 * parked and routes the rest to host 0; machine_drive_alone() leaves
 * core alone in host 0's write group, every other sequencer parked;
 * machine_drive_rejoin() puts every sequencer back in host 0's write
 * group. Fail as write fails, a gang-skew stop among the failures.
 */
cm2_status_t	machine_drive_park(machine_drive_write_t *write, void *self,
		    uint32_t parked, cm2_error_t *error);
cm2_status_t	machine_drive_alone(machine_drive_write_t *write, void *self,
		    uint32_t core, cm2_error_t *error);
cm2_status_t	machine_drive_rejoin(machine_drive_write_t *write, void *self,
		    cm2_error_t *error);

/*
 * Download program into each core's own store: for each core x below
 * sequencers, R0 leaves x alone in host 0's write group and program's
 * words of core x go through UCCSA and UCCSD; then every sequencer
 * rejoins host 0's write group. The cores must be halted, as
 * machine_drive_halt() leaves them, and in step, since the download
 * leaves their FIFOs alone. Fails as write fails.
 */
cm2_status_t	machine_drive_download_each(machine_drive_write_t *write,
		    void *self, uint32_t sequencers,
		    const seq_loops_program_t *program, cm2_error_t *error);

/*
 * One register read of unit 0 through the funnel at its last
 * completion, which must complete with FE_OK and leave the run going;
 * CM2_ERR_INTERNAL naming the register otherwise.
 */
cm2_status_t	machine_drive_funnel_read(fe_funnel_t *funnel,
		    uint32_t offset, uint32_t *value, cm2_error_t *error);

/*
 * Record the stream of m, whose funnel has not begun, to fd, which the
 * funnel owns from the call, under m's identification with front_end as
 * the recording's version string; fe_begin() or fe_begin_restored()
 * then writes the header. Fails as fe_record_start() fails.
 */
cm2_status_t	machine_drive_record(cm2_machine_t *m, fe_funnel_t *funnel,
		    int fd, const char *front_end, cm2_error_t *error);

/*
 * A machine of config and params, built unbegun, whose stream is
 * recorded to fd, which the funnel owns from the call, and then begun at
 * time 0 in the native API's shape. *funnel is the machine's, which the
 * test drives. Fails as machine_create_unbegun(), fe_record_start() and
 * fe_begin() fail, with *m NULL and nothing left allocated.
 */
cm2_status_t	machine_drive_create_recorded(const cm2_config_t *config,
		    const cm2_machine_params_t *params, int fd,
		    cm2_machine_t **m, fe_funnel_t **funnel,
		    cm2_error_t *error);

/*
 * Replay the recording at path synchronously into m, whose funnel,
 * funnel, has not begun: a machine freshly built or restored from the
 * recording's starting snapshot. With observer, the replay calls it
 * with inspection handles on m. Returns fe_replay()'s status and fills
 * *divergence, or CM2_ERR_IO with the failure FE_REPLAY_IO when path
 * cannot be opened.
 */
cm2_status_t	machine_drive_replay_into(cm2_machine_t *m,
		    fe_funnel_t *funnel, const char *path,
		    const struct fe_observer *observer,
		    fe_divergence_t *divergence);

/*
 * Replay the recording at path synchronously on a fresh machine of
 * config and params, which *m keeps for the caller to compare and
 * destroy. Returns fe_replay()'s status and fills *divergence; fails
 * with *m NULL and nothing built when path cannot be opened (CM2_ERR_IO,
 * the failure FE_REPLAY_IO) or the machine cannot be built.
 */
cm2_status_t	machine_drive_replay(const char *path,
		    const cm2_config_t *config,
		    const cm2_machine_params_t *params, cm2_machine_t **m,
		    fe_divergence_t *divergence, cm2_error_t *error);

#endif /* CM2_TESTS_MACHINE_DRIVE_H */
