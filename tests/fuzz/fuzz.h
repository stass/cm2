/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The libFuzzer entry point every tests/fuzz/fuzz_*.c defines. The same
 * object links either with libFuzzer (make fuzz) or with replay.c, which
 * feeds it the files of its seed corpus in every run of the suite.
 *
 * A target returns 0 and calls abort() when a property it checks fails,
 * so both drivers and every sanitizer treat the input as a crash.
 */

#ifndef CM2_TESTS_FUZZ_H
#define CM2_TESTS_FUZZ_H

#include <stddef.h>
#include <stdint.h>

int	LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

/*
 * Optional. libFuzzer calls it once, before the first input, when a
 * target defines it; replay.c never calls it. A target that checks its
 * seeds more strictly in the replay than libFuzzer's mutated inputs
 * tells the two drivers apart by it.
 */
int	LLVMFuzzerInitialize(int *argc, char ***argv);

#endif /* CM2_TESTS_FUZZ_H */
