/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The loader's selection of the dispatch cycle and the digests of a
 * layout under each selection (see seq_known.h).
 *
 * The rewrite names fields only through the generated identifiers: the
 * literal is MICROWORD_FIELD_LIT, and microword_set_parity() finds the
 * parity field in the metadata. Setting the parity bit so that the 128
 * bits are odd is the loader's rule of flipping it when the new word
 * needs it, whatever the bit held before.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/error.h>
#include <cm2/microcode.h>
#include <cm2/sha256.h>

#include "core/internal.h"
#include "seq/microword.h"
#include "seq/seq_known.h"

/*
 * The digests cm2-assets -K printed for each control-store image of the
 * asset table (src/core/assets.c), measured on the recovered copies its
 * origins name: for each layout, the 65,536 words the loader writes with
 * address 13 rewritten to jump to each dispatch cycle, 14 to 18 in order.
 * Every image's address 13 jumps to 16 as written, in both layouts.
 */
static const seq_known_entry_t known_stores[] = {
	/* The CM-2 image of CMOST 6.1.1, runtime 6104 (cmss611.zip). */
	{
		.image_sha256_hex = "d7186c7e333c176e61382ae0431af16f"
		    "ef73bf252ef54a3bb4ddd92df8f2e12e",
		.layout = CM2_LAYOUT_PRIMARY,
		.cycle_hex = {
			"b94d725224ea06d4f343ae53cfa3bb71"
			    "80de5996e4bac585b9b66c30cd961ce7",
			"2cf38cd0391b4f478d43be8a03bc0ac4"
			    "10f1026f0efc4b64f963481bc4d823b3",
			"3d6cce930b60fc7dac5c85c3931e2a5c"
			    "f9abd96b0100092a27caf016bc8c0143",
			"bd78476f1ecdb60dc2ea918d70201083"
			    "eb3d6f2eb682d0eec588ee8781b9fd04",
			"e1910645074fa868d80c785e5229037a"
			    "bfa4895e73e3a26ac0c0946b44aaeabf",
		},
	},
	{
		.image_sha256_hex = "d7186c7e333c176e61382ae0431af16f"
		    "ef73bf252ef54a3bb4ddd92df8f2e12e",
		.layout = CM2_LAYOUT_ALTERNATE,
		.cycle_hex = {
			"fdde3e56975724b82a393ef05a17eba9"
			    "6704401c6709f60efeda1f481bc6b996",
			"a58eed39c285d96c62a8569dbebe3869"
			    "32919a97dd608c1c19b5ec1330e329e6",
			"6685dbab4f514f800fe93ef473cffcc7"
			    "ceee00dbdcd2d49def8d600074480228",
			"174f0ed466d9cfbe1baf63055e2aeac8"
			    "ba5b57a477fb26057853776d623cc08f",
			"be9670cd116cb53561fd728fae8be79d"
			    "ab03934960a1a33eebac1e2f3b7d5954",
		},
	},
	/* The CM-200 image of CMOST 6.1.1, runtime 6104 (cmss611.zip). */
	{
		.image_sha256_hex = "48541701b7ffda65a8a4f29215f401d3"
		    "74cd2d066e8caaf8fa4609e797cb33a3",
		.layout = CM2_LAYOUT_PRIMARY,
		.cycle_hex = {
			"487713e1916c6a0d8d36868b6631cebe"
			    "c5d4dc830baefcaa3c2962f09665bf6d",
			"773496d2cba729e32b24656058f48181"
			    "dce5816bcb9f62cc5f9b0bc0c91ae09c",
			"be703f9d990b40c1ca8bc2b4122971bd"
			    "b19c254c0d77ce885ca5c93b2b3a0178",
			"a35db6cc57d39e4379cba49dc013a8d0"
			    "a238e928e6ff5a22193438c2e18c8d16",
			"746b979382960a528464cabab597b8d9"
			    "343d498f729526120746489d902a5e86",
		},
	},
	{
		.image_sha256_hex = "48541701b7ffda65a8a4f29215f401d3"
		    "74cd2d066e8caaf8fa4609e797cb33a3",
		.layout = CM2_LAYOUT_ALTERNATE,
		.cycle_hex = {
			"55dddb93e84577f016e7561bff90c0f4"
			    "e44596b509fd84ad68a241bc3579bea3",
			"94ce6bac75e50dc9b7db695a3b7965e2"
			    "1ee6a64250e84805c675b586ff067264",
			"98b9d6c2756df9ea24a41b5e59e0903c"
			    "c1f25099afc73e4f3d72a6e286dc0dfd",
			"df62ca9dd2c7fa08da74ecfc6f86294d"
			    "ebddf7bdff9c76d022211838820e678c",
			"bc63d73bda70b98431f96d86bd8bec0a"
			    "154936a721080c38e64491b23378edff",
		},
	},
	/* The CM-2 image of CMSS 6.1, Paris 6.1 final (cmss61.zip). */
	{
		.image_sha256_hex = "c08be7521c057f4c230775fca6e25806"
		    "50f98ad6a97f97973d2cbd2df30e1150",
		.layout = CM2_LAYOUT_PRIMARY,
		.cycle_hex = {
			"33174c452b7a3490366f09f30e471d88"
			    "1ef8117fe7b365b9e244e5231aee3338",
			"12e1b753662ddae9a3db6bab639a7e3b"
			    "07c6f42ba642196560879d06ff612857",
			"9b34524b1a5e31a9195ba8894de5a810"
			    "4e79fa9a4680030a3d6ef03af0b2f191",
			"d518738324fc697df4e83dc7893f0448"
			    "4a5f3cefd0882ed9d9a03c61ba35771b",
			"ef92a2b94c4e9f527a9a1026b4648853"
			    "6dc8b998c28e90d037f1e81d714735b2",
		},
	},
	{
		.image_sha256_hex = "c08be7521c057f4c230775fca6e25806"
		    "50f98ad6a97f97973d2cbd2df30e1150",
		.layout = CM2_LAYOUT_ALTERNATE,
		.cycle_hex = {
			"cf203fd4ba3e93ea761466684eecde1e"
			    "be074f8d5497bccd4181e93ebc5d3b9d",
			"e02aa69c302eed79ed5ac44e1d08bfba"
			    "69813d926b6380332baa7776b5359a9b",
			"1f38d88c2a5b427a8ad4e70659ebc5a1"
			    "4e2d1e1bfc82bb30f9c6a78035cbb530",
			"28bc8b2d7d4aef4e4cc1a53d72bd5f0c"
			    "859837bc8183373281f822e7289aba05",
			"3207d048ece4be538f58b4ef4af82114"
			    "3c14727b7ab54aefa5b36d560237c471",
		},
	},
};

const seq_known_entry_t *
seq_known_table(size_t *count)
{
	*count = CM2_NITEMS(known_stores);
	return (known_stores);
}

/*
 * Each entry's digests are compared in the hexadecimal form the table
 * holds them in; a digest is in at most one entry, since two layouts or
 * images with the same 65,536 words would be the same store.
 */
seq_known_verdict_t
seq_known_identify(const seq_known_entry_t *table, size_t count,
    const cm2_sha256_digest_t *digest, cm2_layout_t configured,
    seq_known_identity_t *identity)
{
	char hex[CM2_SHA256_HEX_SIZE];

	identity->entry = NULL;
	identity->dispatch_cycle = 0;
	cm2_sha256_format_hex(digest, hex);
	for (size_t e = 0; e < count; e++) {
		for (uint32_t i = 0; i < SEQ_DISPATCH_COUNT; i++) {
			if (strcmp(table[e].cycle_hex[i], hex) != 0)
				continue;
			identity->entry = &table[e];
			identity->dispatch_cycle = SEQ_DISPATCH_FIRST + i;
			if (table[e].layout != configured)
				return (SEQ_KNOWN_OTHER_LAYOUT);
			return (SEQ_KNOWN_MATCH);
		}
	}
	return (SEQ_KNOWN_UNKNOWN);
}

void
seq_known_select_dispatch(cm2_microword_t *word, uint32_t target)
{
	if (target < SEQ_DISPATCH_FIRST ||
	    target >= SEQ_DISPATCH_FIRST + SEQ_DISPATCH_COUNT)
		cm2_fatal("dispatch cycle %u is not one of %d to %d",
		    (unsigned int)target, SEQ_DISPATCH_FIRST,
		    SEQ_DISPATCH_FIRST + SEQ_DISPATCH_COUNT - 1);
	/* The literal is 32 bits wide, so every target fits it. */
	if (!microword_field_set(word, MICROWORD_FIELD_LIT, target))
		cm2_fatal("dispatch cycle %u does not fit the literal",
		    (unsigned int)target);
	microword_set_parity(word);
}

/*
 * Lay out the 65,536 words the loader writes, the zero word at an unused
 * address, then digest them once per dispatch cycle with only address 13
 * rewritten. The results are collected in a local copy and published
 * only when all five digests succeed, so a failure leaves *digests as it
 * was.
 */
cm2_status_t
seq_known_layout_digests(const cm2_cs_image_t *image, cm2_layout_t layout,
    cm2_fastpath_set_t fastpaths, seq_known_digests_t *digests,
    cm2_error_t *error)
{
	seq_known_digests_t result;
	cm2_microword_t *words, written;
	cm2_status_t status = CM2_OK;

	words = malloc(CM2_CONTROL_STORE_WORDS * sizeof(*words));
	if (words == NULL)
		return (cm2_error_set(error, CM2_ERR_NOMEM,
		    "no memory for the words of a layout"));
	cm2_layout_words(image, layout, words);
	written = words[SEQ_DISPATCH_SELECT_ADDRESS];

	result.written = -1;
	for (int i = 0; i < SEQ_DISPATCH_COUNT; i++) {
		cm2_microword_t *selector = &words[SEQ_DISPATCH_SELECT_ADDRESS];

		*selector = written;
		seq_known_select_dispatch(selector,
		    (uint32_t)(SEQ_DISPATCH_FIRST + i));
		if (bcmp(selector, &written, sizeof(written)) == 0)
			result.written = i;
		status = cm2_microword_sha256(words, CM2_CONTROL_STORE_WORDS,
		    fastpaths, &result.cycle[i], error);
		if (status != CM2_OK)
			break;
	}
	free(words);

	if (status == CM2_OK)
		*digests = result;
	return (status);
}
