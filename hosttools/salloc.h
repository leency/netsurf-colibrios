/* Callsite-attributing allocator shim for the libcss selection profile.
 *
 * The ColibriOS profile says CSS selection asks for 32 allocations per
 * element (415 MB of page traffic over one weather.com scroll, because a
 * malloc there costs a 4 KiB kernel page). Which 32? This answers that on the
 * host: every libcss translation unit is compiled with `-include salloc.h`,
 * so its malloc/calloc/realloc/free carry __FILE__ and __LINE__ into a tally.
 *
 * salloc.c must NOT be compiled with this header -- it needs the real
 * functions. The macros are function-like, so the declarations in <stdlib.h>
 * are untouched (`void *malloc(size_t)` does not look like a call).
 */
#ifndef SALLOC_H
#define SALLOC_H

/* Pulled in HERE, ahead of the macros, and this header is force-included
 * first: <stdlib.h> declares `void *calloc(size_t _N, size_t _S)`, which a
 * function-like `calloc(n, s)` macro happily rewrites into nonsense. Getting
 * the real declarations in before the rewriting starts is the whole trick. */
#include <stdlib.h>
#include <stddef.h>

void *salloc_malloc(size_t n, const char *file, int line);
void *salloc_calloc(size_t n, size_t sz, const char *file, int line);
void *salloc_realloc(void *p, size_t n, const char *file, int line);
void salloc_free(void *p);

/** Start attributing; everything before this is setup (parsing, interning). */
void salloc_arm(void);
/** Stop attributing. */
void salloc_disarm(void);
/** Print the tally, one line per callsite, biggest first. */
void salloc_report(const char *title, unsigned long per);

#define malloc(n)	salloc_malloc((n), __FILE__, __LINE__)
#define calloc(n, s)	salloc_calloc((n), (s), __FILE__, __LINE__)
#define realloc(p, n)	salloc_realloc((p), (n), __FILE__, __LINE__)
#define free(p)		salloc_free(p)

#endif
