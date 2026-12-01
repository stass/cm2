/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The context of the I/O system's state schema (src/io/io.schema): the
 * board's sizes, which its owners' counts name, and the machine's I/O
 * configuration, which the generated functions take. No count or bound
 * of the schema depends on the configuration, so the functions read
 * nothing of it.
 */

#ifndef CM2_IO_IO_CONTEXT_H
#define CM2_IO_IO_CONTEXT_H

#include <cm2/config.h>

/*
 * The framebuffer's memories. Scratch memory holds a word for every
 * AUTOINC value (inference fb-scratch-size). Video memory holds 2,048 x
 * 1,024 pixels [research survey 58, findings 2 and 8]. LUT-GO's colour
 * tables are 256 red, 256 green and 256 blue entries and the overlay's
 * three colours, the library's layout at scratch words 0x400 to 0x708
 * [research survey 58, finding 10].
 */
#define FB_SCRATCH_WORDS	65536u
#define FB_PIXELS		2097152u
#define FB_LUT_BYTES		777u

typedef cm2_io_config_t	io_context_t;

#endif /* CM2_IO_IO_CONTEXT_H */
