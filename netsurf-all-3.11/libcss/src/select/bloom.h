/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 * Copyright 2013 Michael Drake <tlsa@netsurf-browser.org>
 */

/** \file
 * Bloom filter for CSS style selection optimisation.
 *
 * Attempting to match CSS rules by querying the client about DOM nodes via
 * the selection callbacks is slow.  To avoid the slow matching of CSS rule
 * selector chains, we build up two bloom filters.  One describing the rule
 * selector chain, and one describing the node we are selecting for in
 * css_get_style.
 *
 * These bloom filters have bits set according to the node's ancestor element
 * names, class names and id names.
 *
 * Generate the bloom filter by adding calling css_bloom_add_hash() on each
 * ancestor element name, class name and id name for the node.
 *
 * Use the insensitive hash value:
 *
 *     lwc_err = lwc_string_caseless_hash_value(str, &hash);
 *
 * We avoid matching most selector chains by checking whether the rule bloom
 * is a subset of the node bloom.
 */

#ifndef libcss_bloom_h_
#define libcss_bloom_h_

#include <stdint.h>
#include <string.h>

/* Size of the NODE bloom filter as a multiple of 32 bits.
 * Has to be a power of two, 4 to 256.
 *
 * The node bloom is the union of every ancestor's name, id and classes, so
 * how well it rejects is decided by how saturated it gets on a deep page.
 * Upstream's 4 (128 bits, one bit per name) is sized for documents that are
 * not built the way current sites are. abcnews.com nests <div>s about twenty
 * deep with 5-9 hashed class names on each, which takes ~150 hashes; airbnb
 * nests 33 deep with 12 atomic classes on each, which takes ~440. Once the
 * filter is mostly set, a rule whose chain bloom holds a single ancestor
 * class passes the subset test anyway and the filter stops rejecting.
 *
 * Measured with hosttools/hasperf.exe over airbnb's front page -- its six
 * real sheets and the real 2107-element tree recovered from a BOXDUMP
 * (`-T ab-tree.txt`, so tag mix, nesting and class lists are the page's own):
 *
 *	              select   callbacks/select   node_has_class
 *	CSS_BLOOM_SIZE 16	136 ms	   518	    262
 *	CSS_BLOOM_SIZE 32	118 ms	   404	    170
 *	CSS_BLOOM_SIZE 64	110 ms	   349	    123
 *	CSS_BLOOM_SIZE 128	 87 ms	    -	     89
 *	CSS_BLOOM_SIZE 256	 87 ms	    -	     80
 *
 * The host tree is depth<=18 (anonymous boxes collapsed); the device's real
 * DOM nests to 36 on the same page, where the fill rate doubles and the
 * rejection difference grows -- the SELHOT trace names inline <svg> icons at
 * depth 33-36 costing ~7000 callbacks a select under the 64-word filter.
 *
 * abcnews over the same harness goes 134 -> 82 ms, brave 253 -> 228 ms and
 * weather.com 169 -> 152 ms, all with identical match counts. Widening used
 * to cost time as well as memory, because the subset test walked every word
 * and every rule carried a full-width copy of its chain filter. It does not
 * any more: a chain bloom is stored as the handful of words it actually sets
 * (css_chain_bloom below), so 94% of rules -- the ones with no ancestor
 * compound at all -- carry an empty filter that answers in one branch.
 *
 * What the width still costs is the per-node filter: 256 bytes instead of
 * 64, once per element, in a malloc that ColibriOS serves as a whole 4 KiB
 * page either way.
 */
#define CSS_BLOOM_SIZE 256



/* Check valid bloom filter size (any power of two: the index mask below is
 * what the size feeds, and hash >> 5 supplies up to 27 usable index bits). */
#if !(CSS_BLOOM_SIZE == 4 || CSS_BLOOM_SIZE == 8 || CSS_BLOOM_SIZE == 16 || \
	CSS_BLOOM_SIZE == 32 || CSS_BLOOM_SIZE == 64 || \
	CSS_BLOOM_SIZE == 128 || CSS_BLOOM_SIZE == 256)
# error Unsupported bloom filter size.  Size must be a power of two, 4..256.
#endif

/* Setup index bit mask */
#define INDEX_BITS_N (CSS_BLOOM_SIZE - 1)



/* type for bloom */
typedef uint32_t css_bloom;


/**
 * Add a hash value to the bloom filter.
 *
 * \param bloom	bloom filter to insert into
 * \param hash	libwapcaplet hash value to insert
 */
static inline void css_bloom_add_hash(css_bloom bloom[CSS_BLOOM_SIZE],
		lwc_hash hash)
{
	unsigned int bit = hash & 0x1f; /* Top 5 bits */
	unsigned int index = (hash >> 5) & INDEX_BITS_N; /* Next N bits */

	bloom[index] |= (1 << bit);
}


/**
 * Test whether bloom filter contains given hash value.
 *
 * \param bloom	bloom filter to check inside
 * \param hash	libwapcaplet hash value to look for
 * \return true hash value is already set in bloom
 */
static inline bool css_bloom_has_hash(const css_bloom bloom[CSS_BLOOM_SIZE],
		lwc_hash hash)
{
	unsigned int bit = hash & 0x1f; /* Top 5 bits */
	unsigned int index = (hash >> 5) & INDEX_BITS_N; /* Next N bits */

	return (bloom[index] & (1 << bit));
}


/**
 * Test whether bloom 'a' is a subset of bloom 'b'.
 *
 * \param a	potential subset bloom to test
 * \param b	superset bloom
 * \return true iff 'a' is subset of 'b'
 */
static inline bool css_bloom_in_bloom(
		const css_bloom a[CSS_BLOOM_SIZE],
		const css_bloom b[CSS_BLOOM_SIZE])
{
	unsigned int i;

	for (i = 0; i < CSS_BLOOM_SIZE; i++) {
		if ((a[i] & b[i]) != a[i])
			return false;
	}

	return true;
}


/**
 * Merge bloom \ref a into bloom \ref b.
 *
 * \param a	bloom to insert
 * \param b	target bloom
 */
static inline void css_bloom_merge(
		const css_bloom a[restrict CSS_BLOOM_SIZE],
		      css_bloom b[restrict CSS_BLOOM_SIZE])
{
	unsigned int i;

	for (i = 0; i < CSS_BLOOM_SIZE; i++)
		b[i] |= a[i];
}


/**
 * Initialise a bloom filter to 0
 *
 * \param bloom	bloom filter to initialise
 */
static inline void css_bloom_init(css_bloom bloom[CSS_BLOOM_SIZE])
{
	memset(bloom, 0, sizeof(*bloom) * CSS_BLOOM_SIZE);
}


/* How many non-empty words of a chain bloom are stored compactly before it
 * gives up and calls itself saturated. A chain bloom holds only the names of
 * the chain's ANCESTOR compounds, and 94% of a page's rules have no ancestor
 * compound at all: on airbnb's 1.55 MB sheet 18225 of 19462 selectors are a
 * bare compound, so their chain bloom is entirely zero. Storing the filter
 * as its handful of set words rather than as CSS_BLOOM_SIZE words makes the
 * per-rule cost constant, which is what lets the node bloom be widened
 * without paying for it once per rule. */
#define CSS_CHAIN_BLOOM_WORDS 4

/**
 * A selector chain's bloom filter, stored as the words it actually sets.
 *
 * `n` is the number of (index, mask) pairs held. A chain that sets more than
 * CSS_CHAIN_BLOOM_WORDS words is marked saturated and always passes the
 * subset test: over-approximating is the safe direction, the filter is only
 * ever allowed to say "cannot match", never "does match".
 */
typedef struct css_chain_bloom {
	uint8_t n;
	uint8_t saturated;
	uint8_t index[CSS_CHAIN_BLOOM_WORDS];
	css_bloom mask[CSS_CHAIN_BLOOM_WORDS];
} css_chain_bloom;


/**
 * Compact a full bloom filter into its set words.
 *
 * \param full  Filter to compact
 * \param out   Compact form to fill in
 */
static inline void css_chain_bloom_set(const css_bloom full[CSS_BLOOM_SIZE],
		css_chain_bloom *out)
{
	unsigned int i;

	out->n = 0;
	out->saturated = 0;

	for (i = 0; i < CSS_BLOOM_SIZE; i++) {
		if (full[i] == 0)
			continue;
		if (out->n == CSS_CHAIN_BLOOM_WORDS) {
			out->saturated = 1;
			out->n = 0;
			return;
		}
		out->index[out->n] = (uint8_t) i;
		out->mask[out->n] = full[i];
		out->n++;
	}
}


/**
 * Test whether a chain bloom is a subset of a node bloom.
 *
 * \param a  Chain filter, in compact form
 * \param b  Node filter
 * \return true iff every name the chain needs may be present in \a b
 */
static inline bool css_chain_bloom_in(const css_chain_bloom *a,
		const css_bloom b[CSS_BLOOM_SIZE])
{
	unsigned int i;

	if (a->saturated)
		return true;

	for (i = 0; i < a->n; i++) {
		if ((a->mask[i] & b[a->index[i]]) != a->mask[i])
			return false;
	}

	return true;
}

#endif
