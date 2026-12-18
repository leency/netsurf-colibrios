/* Minimal <endian.h> for the tcc host build of the wasm3 harness.
 *
 * wasm3_defs.h only reaches for this header to find byte-swap helpers, and
 * only uses them on big-endian hosts. tcc is not recognised as gcc/clang/
 * msvc, so it lands in that branch; give it the three names it looks for. */
#ifndef NSK_WASMBULK_ENDIAN_H
#define NSK_WASMBULK_ENDIAN_H

#define __bswap_16(x) ((unsigned short)((((x) >> 8) & 0xffu) | (((x) & 0xffu) << 8)))
#define __bswap_32(x) ((unsigned int)((((x) >> 24) & 0xffu) | (((x) >> 8) & 0xff00u) | \
                                      (((x) << 8) & 0xff0000u) | (((x) << 24) & 0xff000000u)))
#define __bswap_64(x) ((unsigned long long)( \
	(((unsigned long long)(x) >> 56) & 0xffull) | \
	(((unsigned long long)(x) >> 40) & 0xff00ull) | \
	(((unsigned long long)(x) >> 24) & 0xff0000ull) | \
	(((unsigned long long)(x) >>  8) & 0xff000000ull) | \
	(((unsigned long long)(x) <<  8) & 0xff00000000ull) | \
	(((unsigned long long)(x) << 24) & 0xff0000000000ull) | \
	(((unsigned long long)(x) << 40) & 0xff000000000000ull) | \
	(((unsigned long long)(x) << 56) & 0xff00000000000000ull)))

#endif
