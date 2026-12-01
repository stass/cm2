/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The platform layer: the only place cm2 calls host APIs that differ
 * between the primary host (Apple Silicon macOS) and the Linux/x86-64 port.
 * Everything here is internal to libcm2, its tests and the tools in tools/;
 * it is not part of the public API in include/cm2/.
 *
 * - Virtual memory: reserve a large range of address space without backing
 *   it, then commit and decommit page-aligned pieces of it.
 * - Threads: start and join threads, mutexes, condition variables.
 * - Host time: a monotonic clock and a sleep on it.
 * - Host features: whether the CPU offers SHA-256 instructions.
 * - Host random bytes, for names other processes must not guess.
 *
 * Host time and host randomness never enter the modeled machine. cm2 runs
 * are a deterministic function of their inputs: host time is read, and
 * slept on, only where the import table (tests/imports.txt) names the
 * use, and never decides a result.
 */

#ifndef CM2_PLATFORM_H
#define CM2_PLATFORM_H

#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <cm2/error.h>

/*
 * A reserved range of address space. Pages start inaccessible; a page is
 * usable only between cm2_vm_commit() and the next cm2_vm_decommit() of a
 * range containing it. Committed pages read as zero when first touched.
 */
typedef struct cm2_vm_region {
	uint8_t	*base;
	size_t	 size;		/* bytes, a multiple of the page size */
} cm2_vm_region_t;

/* A thread's entry point. The argument is the one given to start. */
typedef void	cm2_thread_entry_t(void *argument);

/*
 * A thread started by cm2_thread_start(). The record is owned by the
 * caller and must stay in place until cm2_thread_join() returns, because
 * the new thread reads its entry function and argument from it.
 */
typedef struct cm2_thread {
	pthread_t		 handle;
	cm2_thread_entry_t	*entry;
	void			*argument;
} cm2_thread_t;

typedef struct cm2_mutex {
	pthread_mutex_t	handle;
} cm2_mutex_t;

typedef struct cm2_cond {
	pthread_cond_t	handle;
} cm2_cond_t;

/* Virtual memory. Offsets and lengths must be multiples of the page size. */
size_t		cm2_vm_page_size(void);
cm2_status_t	cm2_vm_reserve(size_t size, cm2_vm_region_t *region,
		    cm2_error_t *error);
cm2_status_t	cm2_vm_commit(const cm2_vm_region_t *region, size_t offset,
		    size_t length, cm2_error_t *error);
cm2_status_t	cm2_vm_decommit(const cm2_vm_region_t *region, size_t offset,
		    size_t length, cm2_error_t *error);
void		cm2_vm_release(cm2_vm_region_t *region);

/*
 * Test support: after `successes` more successful calls of op, the next
 * call fails with CM2_ERR_NOMEM as if the host had refused it, and the
 * injection disarms; UINT32_MAX disarms it at once. Not thread-safe: for
 * single-threaded tests of the failure paths (design-array.md 11.6).
 */
typedef enum cm2_vm_op {
	CM2_VM_RESERVE,
	CM2_VM_COMMIT,
	CM2_VM_OP_COUNT
} cm2_vm_op_t;

void		cm2_vm_inject_failure(cm2_vm_op_t op, uint32_t successes);

/* Threads. Lock and wait failures are internal errors and abort. */
unsigned int	cm2_cpu_count(void);
cm2_status_t	cm2_thread_start(cm2_thread_t *thread,
		    cm2_thread_entry_t *entry, void *argument,
		    cm2_error_t *error);
void		cm2_thread_join(cm2_thread_t *thread);
cm2_status_t	cm2_mutex_init(cm2_mutex_t *mutex, cm2_error_t *error);
void		cm2_mutex_destroy(cm2_mutex_t *mutex);
void		cm2_mutex_lock(cm2_mutex_t *mutex);
void		cm2_mutex_unlock(cm2_mutex_t *mutex);
cm2_status_t	cm2_cond_init(cm2_cond_t *cond, cm2_error_t *error);
void		cm2_cond_destroy(cm2_cond_t *cond);
void		cm2_cond_wait(cm2_cond_t *cond, cm2_mutex_t *mutex);
void		cm2_cond_signal(cm2_cond_t *cond);
void		cm2_cond_broadcast(cm2_cond_t *cond);

/*
 * Host time in nanoseconds from an arbitrary origin, for measuring
 * intervals; never decreases, and counts on while the host sleeps.
 */
uint64_t	cm2_host_monotonic_ns(void);

/*
 * Sleep for about ns nanoseconds of host time: one nanosleep(2), which
 * returns early, without resuming, when a signal handler runs. A caller
 * that needs a deadline re-reads cm2_host_monotonic_ns() after it.
 */
void		cm2_host_sleep_ns(uint64_t ns);

/* Whether the CPU executes the ARMv8 SHA-256 instructions. */
bool		cm2_platform_cpu_has_sha256(void);

/*
 * The CPU's model name and the OS's product version, for benchmark
 * reports, truncated to size bytes with their terminator; "unknown"
 * where the host does not say.
 */
void		cm2_platform_cpu_name(char *buffer, size_t size);
void		cm2_platform_os_version(char *buffer, size_t size);

/*
 * Fill size bytes of buffer with random bytes from the host's
 * cryptographic source. Fails with CM2_ERR_IO, the buffer's contents then
 * unspecified, only where the host source can fail (Linux getentropy()).
 */
cm2_status_t	cm2_host_random(void *buffer, size_t size, cm2_error_t *error);

#endif /* CM2_PLATFORM_H */
