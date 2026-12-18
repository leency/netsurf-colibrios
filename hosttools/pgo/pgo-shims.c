/* Host stand-ins for the ColibriOS hooks quickjs.c calls under
 * -DNSK_MONOTONIC_NS. Only the PGO training run links this. */
#include <stdio.h>
#include <stdint.h>
#include <windows.h>

uint64_t nsk_mono_ns(void)
{
	static LARGE_INTEGER f;
	LARGE_INTEGER t;

	if (f.QuadPart == 0)
		QueryPerformanceFrequency(&f);
	QueryPerformanceCounter(&t);
	return (uint64_t) ((double) t.QuadPart * 1e9 / (double) f.QuadPart);
}

uint64_t nsk_hires_ns(void)
{
	return nsk_mono_ns();
}

void nsk_log_stack(const char *tag, int depth)
{
	(void) depth;
	fprintf(stderr, "%s\n", tag);
}
