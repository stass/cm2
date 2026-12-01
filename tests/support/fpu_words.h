/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The FPU tests' words (docs/design-fpu.md 6.1, 6.2): the WTL3132's and
 * the WTL3164's static and dynamic fields, encoded from their sources'
 * layouts independently of the models, and the SPRINT words that move
 * the float bus, so that a test reads as the 1991 code's sequences do.
 */

#ifndef CM2_TESTS_FPU_WORDS_H
#define CM2_TESTS_FPU_WORDS_H

#include <stdbool.h>
#include <stdint.h>

#include <cm2/error.h>

#include "support/sprint_rig.h"

/*
 * The WTL3132's fields [WTL3132 p. 32; VAS87 p. 25; ARC61 tape 2,
 * cm-optional defs/beta/f6101/wtl3132-spec.sbin4]: the static field's
 * Cwen- (bit 7) and F (bits 6:4); the dynamic field's Aadd 23:19, Badd
 * 18:14, Cadd 13:9, Mbin- 8, Encn 7, IOCt 6:5, Adst0 4, Adst1 3 and
 * ABin 2:0.
 */
enum {
	W32_F_MISC, W32_F_FSUBR, W32_F_FSUB, W32_F_FADD, W32_F_RESERVED,
	W32_F_FMNA, W32_F_FMNS, W32_F_FMAC
};
enum { W32_IO_NOP, W32_IO_FLOADRC, W32_IO_FSTORE, W32_IO_FLOAD };
enum {
	W32_ABIN_C, W32_ABIN_B, W32_ABIN_T2, W32_ABIN_T1, W32_ABIN_T3,
	W32_ABIN_RESERVED, W32_ABIN_TWO, W32_ABIN_ZERO
};
/*
 * Adst1..0 by destination [WTL3132 p. 16, Fig. 14]: 00 temporary 3,
 * 01 temporary 2, 10 temporary 1, 11 the C bus alone. Adst1 sits in
 * bit 3 and Adst0 in bit 4 of the dynamic field.
 */
enum { W32_DST_T3 = 0, W32_DST_T2 = 1, W32_DST_T1 = 2, W32_DST_NONE = 3 };
/* The misc functions by Badd [WTL3132 pp. 12, 14]. */
enum {
	W32_MISC_FCLSR, W32_MISC_FSTSR, W32_MISC_RESERVED_2, W32_MISC_FMODE,
	W32_MISC_FABS, W32_MISC_FLOAT, W32_MISC_FIX, W32_MISC_FLUT
};

static inline uint32_t
w32_static(uint32_t f, bool c_write)
{
	return ((f & 7) << 4 | (c_write ? 0 : 0x80));
}

typedef struct w32_dyn {
	uint32_t	aadd, badd, cadd, abin, dst, io;
	bool		encn, mbin_c;
} w32_dyn_t;

static inline uint32_t
w32_dynamic(w32_dyn_t d)
{
	return ((d.aadd & 31) << 19 | (d.badd & 31) << 14 | (d.cadd & 31) << 9 |
	    (d.mbin_c ? 0x100u : 0) | (d.encn ? 0x80u : 0) | (d.io & 3) << 5 |
	    (d.dst & 1) << 4 | ((d.dst >> 1) & 1) << 3 | (d.abin & 7));
}

#define W32_DYN(...)	w32_dynamic((w32_dyn_t){ __VA_ARGS__ })

/*
 * The static of the I/O-only instructions: fadd with the C write off,
 * which writes no register or temporary [WTL3132 pp. 9, 32].
 */
#define W32_IO_STATIC	w32_static(W32_F_FADD, false)

/*
 * A dynamic word whose instruction changes nothing a test reads, under
 * any static: no transfer, no temporary, ABin 0.0, Encn clear and Badd
 * naming fabs, so that under misc's static it is no fclsr. The
 * instruction a dynamic word forms executes when the next word is
 * dynamic (wtl3132-stall), so a run of dynamic words ends with this
 * one, which decides the run's last instruction.
 */
#define W32_NOP_DYN							\
	W32_DYN(.badd = W32_MISC_FABS, .dst = W32_DST_NONE,		\
	    .abin = W32_ABIN_ZERO)

/*
 * The WTL3164's fields [ARC61 tape 2, cm-optional
 * defs/beta/f6101/wtl3164-spec.sbin4; NS32580 pp. 20-21]: the static
 * field's FUNC 8:4 and selects ABIN 3, AAIN 2, MAIN 1, MBIN 0; the
 * dynamic field's AADDR 23:19, EFADDR 18:14, CDADDR 13:9, BADDR 8:4 and
 * XCNT 3:0.
 */
enum {
	W64_F_FMUL = 3, W64_F_FADDSUB = 4, W64_F_FCMP = 5, W64_F_FDIV = 7,
	W64_F_DFMUL = 11, W64_F_DFADDSUB = 12, W64_F_DFCMP = 13,
	W64_F_DFDIV = 15, W64_F_CHAIN_ADD = 16, W64_F_CHAIN_SUBR = 17,
	W64_F_CHAIN_SUB = 18, W64_F_FFDMUL_CHAIN = 19, W64_F_DCHAIN_ADD = 20,
	W64_F_DCHAIN_SUBR = 21, W64_F_DCHAIN_SUB = 22, W64_F_FDDMUL_CHAIN = 23,
	W64_F_FADDI = 24, W64_F_ILOG = 25, W64_F_FMULIL = 26, W64_F_FMULIM = 27,
	W64_F_MINMAX = 29, W64_F_MONADIC = 31
};
/* The MONADIC groups BADDR selects. */
enum {
	W64_G_NOP, W64_G_CODE_REG, W64_G_STATUS_STORE, W64_G_STATUS_LOAD,
	W64_G_MUL0, W64_G_MUL1, W64_G_MUL2, W64_G_MUL3, W64_G_ALU0,
	W64_G_ALU1, W64_G_ALU2, W64_G_RESERVED_11, W64_G_ALU3,
	W64_G_RESERVED_13, W64_G_ALU4, W64_G_ALU5
};
/* XCNT: 1-3 store, 4/8/12 Y, 5-7 X and register, 9-11 register, 13-15 X. */
enum {
	W64_X_NONE = 0, W64_X_STORE_LOW = 1, W64_X_STORE_HIGH = 2,
	W64_X_STORE_INT = 3, W64_X_Y_LOW = 4, W64_X_XREG_LOW = 5,
	W64_X_XREG_HIGH = 6, W64_X_XREG_INT = 7, W64_X_Y_HIGH = 8,
	W64_X_REG_LOW = 9, W64_X_REG_HIGH = 10, W64_X_REG_INT = 11,
	W64_X_Y_INT = 12, W64_X_X_LOW = 13, W64_X_X_HIGH = 14,
	W64_X_X_INT = 15
};

/* A static field, as a constant expression for tables. */
#define W64_STATIC(func, abin, aain, main_sel, mbin)			\
	((uint32_t)(((func) & 31) << 4 | ((abin) ? 8 : 0) |		\
	    ((aain) ? 4 : 0) | ((main_sel) ? 2 : 0) | ((mbin) ? 1 : 0)))

static inline uint32_t
w64_static(uint32_t func, bool abin, bool aain, bool main_sel, bool mbin)
{
	return (W64_STATIC(func, abin, aain, main_sel, mbin));
}

/* The MONADIC static whose group-0 code is NOP: every select clear. */
#define W64_MONADIC_NOP	W64_STATIC(W64_F_MONADIC, false, false, false, false)

/*
 * Cold boot's WTL3164 status loads [wtl3164-init-uc.lisp; manual 6.3],
 * in the order it issues them: SR1, SR0, SR2.
 */
#define COLD_SR0	0x01	/* FAST mode, round to nearest */
#define COLD_SR1	0x48	/* bypass, I/O mode 8 */
#define COLD_SR2	0x28	/* traps on overflow and division by zero */

/*
 * A MONADIC static naming status register n: n = 8 ABIN + 4 MBIN +
 * 2 AAIN + MAIN (manual 6.3).
 */
static inline uint32_t
w64_status_static(uint32_t n)
{
	return (w64_static(W64_F_MONADIC, (n & 8) != 0, (n & 2) != 0,
	    (n & 1) != 0, (n & 4) != 0));
}

static inline uint32_t
w64_dynamic(uint32_t aaddr, uint32_t efaddr, uint32_t cdaddr, uint32_t baddr,
    uint32_t xcnt)
{
	return ((aaddr & 31) << 19 | (efaddr & 31) << 14 | (cdaddr & 31) << 9 |
	    (baddr & 31) << 4 | (xcnt & 15));
}

/* The SOP that drives the bypass on the float bus, and that latches it. */
#define FB_READ_BYPASS							\
	SPRINT_RIG_SOP_FIELDS(.fb_read = 1, .fb_device = SPRINT_RIG_BYPASS)
#define FB_WRITE_BYPASS							\
	SPRINT_RIG_SOP_FIELDS(.fb_device = SPRINT_RIG_BYPASS)
/* The SOP that captures the status lines at the status pointer. */
#define CAPTURE_STATUS	SPRINT_RIG_SOP_FIELDS(.sb_write = 1)

#endif /* CM2_TESTS_FPU_WORDS_H */
