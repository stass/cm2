/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Virtual-memory reservation with POSIX mmap(2), which macOS and Linux
 * implement alike for anonymous private mappings. A reservation is a
 * PROT_NONE mapping, and committing a range makes it readable and
 * writable. Decommitting returns the range's pages to the host, so that a
 * later commit reads as zero, and makes it inaccessible again. Linux does
 * that with madvise(MADV_DONTNEED), which discards the pages of a private
 * anonymous mapping, followed by mprotect(2); elsewhere fresh PROT_NONE
 * pages are mapped over the range with MAP_FIXED, because macOS's
 * MADV_DONTNEED may keep the old contents.
 */

#include <sys/mman.h>

#include <errno.h>
#include <stdint.h>
#include <unistd.h>

#include "core/internal.h"
#include "platform/platform.h"

/*
 * MAP_NORESERVE keeps Linux from charging the whole reservation against its
 * overcommit limit; macOS ignores it.
 */
#define RESERVE_FLAGS	(MAP_PRIVATE | MAP_ANON | MAP_NORESERVE)

static cm2_status_t	check_range(const cm2_vm_region_t *region,
			    size_t offset, size_t length, cm2_error_t *error);
static bool		injected_failure(cm2_vm_op_t op);

/*
 * Failure injection for tests (cm2_vm_inject_failure()): per operation,
 * the successful calls still to come before one fails, or UINT32_MAX
 * when none will. Single-threaded tests only; nothing else sets it.
 */
static uint32_t	successes_left[CM2_VM_OP_COUNT] = { UINT32_MAX, UINT32_MAX };

size_t
cm2_vm_page_size(void)
{
	long page_size;

	page_size = sysconf(_SC_PAGESIZE);
	if (page_size <= 0)
		cm2_fatal("sysconf(_SC_PAGESIZE) failed");
	return ((size_t)page_size);
}

cm2_status_t
cm2_vm_reserve(size_t size, cm2_vm_region_t *region, cm2_error_t *error)
{
	void *base;

	if (size == 0 || size % cm2_vm_page_size() != 0)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "reservation of %zu bytes is not a positive multiple of "
		    "the page size", size));

	if (injected_failure(CM2_VM_RESERVE))
		return (cm2_error_set_errno(error, ENOMEM,
		    "cannot reserve %zu bytes of address space (injected)",
		    size));
	base = mmap(NULL, size, PROT_NONE, RESERVE_FLAGS, -1, 0);
	if (base == MAP_FAILED)
		return (cm2_error_set_errno(error, errno,
		    "cannot reserve %zu bytes of address space", size));

	region->base = base;
	region->size = size;
	return (CM2_OK);
}

cm2_status_t
cm2_vm_commit(const cm2_vm_region_t *region, size_t offset, size_t length,
    cm2_error_t *error)
{
	cm2_status_t status;

	status = check_range(region, offset, length, error);
	if (status != CM2_OK)
		return (status);

	if (injected_failure(CM2_VM_COMMIT))
		return (cm2_error_set_errno(error, ENOMEM,
		    "cannot commit %zu bytes at offset %zu (injected)", length,
		    offset));
	if (mprotect(region->base + offset, length,
	    PROT_READ | PROT_WRITE) != 0)
		return (cm2_error_set_errno(error, errno,
		    "cannot commit %zu bytes at offset %zu", length, offset));
	return (CM2_OK);
}

cm2_status_t
cm2_vm_decommit(const cm2_vm_region_t *region, size_t offset, size_t length,
    cm2_error_t *error)
{
	cm2_status_t status;

	status = check_range(region, offset, length, error);
	if (status != CM2_OK)
		return (status);

#if defined(__linux__)
	if (madvise(region->base + offset, length, MADV_DONTNEED) != 0)
		return (cm2_error_set_errno(error, errno,
		    "cannot discard %zu bytes at offset %zu", length, offset));
	if (mprotect(region->base + offset, length, PROT_NONE) != 0)
		return (cm2_error_set_errno(error, errno,
		    "cannot protect %zu decommitted bytes at offset %zu",
		    length, offset));
#else
	if (mmap(region->base + offset, length, PROT_NONE,
	    RESERVE_FLAGS | MAP_FIXED, -1, 0) == MAP_FAILED)
		return (cm2_error_set_errno(error, errno,
		    "cannot decommit %zu bytes at offset %zu", length, offset));
#endif
	return (CM2_OK);
}

void
cm2_vm_release(cm2_vm_region_t *region)
{
	if (region->base == NULL)
		return;
	if (munmap(region->base, region->size) != 0)
		cm2_fatal("munmap of a reserved region failed");
	region->base = NULL;
	region->size = 0;
}

/* A non-empty, page-aligned range that lies inside the region. */
static cm2_status_t
check_range(const cm2_vm_region_t *region, size_t offset, size_t length,
    cm2_error_t *error)
{
	size_t page_size;

	page_size = cm2_vm_page_size();
	if (length == 0 || offset % page_size != 0 || length % page_size != 0)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "range of %zu bytes at offset %zu is empty or not "
		    "page-aligned", length, offset));
	/* Written so that offset + length cannot overflow. */
	if (offset > region->size || length > region->size - offset)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "range of %zu bytes at offset %zu exceeds the %zu-byte "
		    "region", length, offset, region->size));
	return (CM2_OK);
}

void
cm2_vm_inject_failure(cm2_vm_op_t op, uint32_t successes)
{
	successes_left[op] = successes;
}

/* Whether an injected failure takes this call of op, which disarms it. */
static bool
injected_failure(cm2_vm_op_t op)
{
	if (successes_left[op] == UINT32_MAX)
		return (false);
	if (successes_left[op] > 0) {
		successes_left[op]--;
		return (false);
	}
	successes_left[op] = UINT32_MAX;
	return (true);
}
