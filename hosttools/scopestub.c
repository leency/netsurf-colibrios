/* Stub for scopetest.c: customprops.c calls into the gradient rewrite, which
 * lives in html/gradient.c and drags the whole frontend in with it. The
 * selector rewrites under test never reach a gradient, so declining every
 * offer is enough. */
#include <stddef.h>

size_t nscss_try_gradient(const char *src, size_t len, size_t i,
		const char **rep, size_t *replen, size_t *back, size_t *skip);

size_t nscss_try_gradient(const char *src, size_t len, size_t i,
		const char **rep, size_t *replen, size_t *back, size_t *skip)
{
	(void) src; (void) len; (void) i;
	(void) rep; (void) replen; (void) back; (void) skip;
	return 0;
}
