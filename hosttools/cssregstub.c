/* Stub for the harnesses that compile customprops.c WITHOUT linking libcss.
 *
 * The @property pass hands the names it finds under `inherits: false` to
 * libcss's non-inheriting registry; a harness that only exercises the text
 * rewrites has no cascade to register them in. Swallowing them is exactly
 * right there. (atproptest.c does NOT use this: it defines its own recording
 * version, because what gets handed over is the thing it asserts on.)
 */
#include <stddef.h>

#include <libcss/errors.h>

css_error css_custom_property_set_non_inheriting(const char *name, size_t len)
{
	(void) name; (void) len;
	return CSS_OK;
}

void css_custom_property_non_inheriting_reset(void)
{
}

/*
 * gradient.c consults nsoption_bool(fast_mode) when it rasterises, and the
 * accessor macros index a global table rather than call anything -- so a
 * harness that links gradient.c has to supply the table even when it never
 * paints. Zeroed is the right content: every option's default that matters
 * here (fast_mode among them) is false.
 */
#include "utils/nsoption.h"

static struct nsoption_s cp_stub_options[NSOPTION_LISTEND];

struct nsoption_s *nsoptions = cp_stub_options;
struct nsoption_s *nsoptions_default = cp_stub_options;
