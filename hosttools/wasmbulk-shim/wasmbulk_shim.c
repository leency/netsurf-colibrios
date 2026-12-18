/* Builtins tcc 0.9.27 does not provide, for the wasm3 host harness.
 *
 * wasm3 uses them for clz/ctz/popcount and the LEB reader wants strtoull.
 * The bit-twiddling ops are only reached by wasm modules that use those
 * instructions; the harness's modules do not, but they still have to link. */

#include <stdlib.h>

int __builtin_clz(unsigned int x)
{
	int n = 0;

	if (x == 0)
		return 32;
	while (!(x & 0x80000000u)) {
		x <<= 1;
		n++;
	}
	return n;
}

int __builtin_clzll(unsigned long long x)
{
	int n = 0;

	if (x == 0)
		return 64;
	while (!(x & 0x8000000000000000ull)) {
		x <<= 1;
		n++;
	}
	return n;
}

int __builtin_ctz(unsigned int x)
{
	int n = 0;

	if (x == 0)
		return 32;
	while (!(x & 1u)) {
		x >>= 1;
		n++;
	}
	return n;
}

int __builtin_ctzll(unsigned long long x)
{
	int n = 0;

	if (x == 0)
		return 64;
	while (!(x & 1ull)) {
		x >>= 1;
		n++;
	}
	return n;
}

int __builtin_popcount(unsigned int x)
{
	int n = 0;

	while (x) {
		n += (int)(x & 1u);
		x >>= 1;
	}
	return n;
}

int __builtin_popcountll(unsigned long long x)
{
	int n = 0;

	while (x) {
		n += (int)(x & 1ull);
		x >>= 1;
	}
	return n;
}

unsigned long long strtoull(const char *s, char **end, int base)
{
	/* Only reached by wasm3's error/info formatting paths here. */
	return (unsigned long long)strtoul(s, end, base);
}
