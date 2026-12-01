/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The WTL3132's instruction fields, as the WTL3132 model decodes them
 * and cm2-bench's FPU kernels encode them (docs/design-fpu.md 6.1). Only
 * src/fpu and tools include this header.
 */

#ifndef CM2_FPU_WTL3132_FIELDS_H
#define CM2_FPU_WTL3132_FIELDS_H

/*
 * The static field: bit 7 Cwen- (0 enables the C-port write) and bits
 * 6:4 the function F; bits 8 and 3:0 are unconnected. The dynamic field:
 * Abin 2:0, Adst1 3, Adst0 4, IOCt 6:5, Encn 7, Mbin- 8, Cadd 13:9,
 * Badd 18:14, Aadd 23:19 [ARC61 tape 2, cm-optional
 * defs/beta/f6101/wtl3132-spec.sbin4; VAS87 p. 25; WTL3132 p. 32].
 */
#define STATIC_CWEN_N		0x080
#define STATIC_F_SHIFT		4
#define DYNAMIC_ADST1		0x000008
#define DYNAMIC_ADST0		0x000010
#define DYNAMIC_IOCT_SHIFT	5
#define DYNAMIC_ENCN		0x000080
#define DYNAMIC_MBIN_N		0x000100
#define DYNAMIC_CADD_SHIFT	9
#define DYNAMIC_BADD_SHIFT	14
#define DYNAMIC_AADD_SHIFT	19

/* IOCt [WTL3132 p. 22]. */
enum {
	IOCT_NOP, IOCT_FLOADRC, IOCT_FSTORE, IOCT_FLOAD
};

/* ABin [WTL3132 p. 18, Fig. 17]. */
enum {
	ABIN_C_BUS, ABIN_B_BUS, ABIN_TEMP2, ABIN_TEMP1, ABIN_TEMP3,
	ABIN_RESERVED, ABIN_TWO, ABIN_ZERO
};

/* F [WTL3132 p. 12, Figs. 9-10]; F = 0 selects a misc function by Badd. */
enum {
	STATIC_F_MISC, STATIC_F_FSUBR, STATIC_F_FSUB, STATIC_F_FADD,
	STATIC_F_RESERVED, STATIC_F_FMNA, STATIC_F_FMNS, STATIC_F_FMAC
};

#endif /* CM2_FPU_WTL3132_FIELDS_H */
