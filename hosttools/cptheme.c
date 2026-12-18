/* Host harness: which palette does the custom-property collector keep when a
 * sheet ships one under `:root` and another under `:root.dark`?
 *
 * The collector builds ONE document-wide map -- the gradient painter reads
 * var() out of it (nscss_customprops_expand_value), because a gradient is
 * baked into an x-grad: URL at parse time and has no element behind it. A
 * `:root.dark{--x:...}` block cannot match a document whose <html> has no
 * `dark` class, but it was ranked document-wide all the same and, coming
 * last, won.
 *
 *   ./build-cptheme.sh && ./cptheme.exe
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "content/handlers/css/customprops.h"

static int fails;

static void chk(const char *what, const char *sheet, const char *expr,
		const char *want)
{
	size_t n = 0;
	char *got;

	nscss_customprops_reset();
	nscss_customprops_collect(sheet, strlen(sheet), 997);
	got = nscss_customprops_expand_value(expr, strlen(expr), &n);

	printf("%-46s -> %-24s%s\n", what, got ? got : "(null)",
		(got != NULL && strcmp(got, want) == 0) ? "" : "  <-- FAIL");
	if (got == NULL || strcmp(got, want) != 0) {
		printf("%-46s    want %s\n", "", want);
		fails++;
	}
	free(got);
}

int main(void)
{
	nscss_customprops_set_dark_mode(false);

	/* brave.com's search-widget palette, trimmed to the one token the
	 * search box's fade gradient reads. The light block comes first and
	 * the `:root.dark` one after it, unguarded by any @media. */
	chk("brave: :root then :root.dark",
		":root,:host,:after,:before,::backdrop{--bar:#ffffff}"
		":root.dark,:host(.dark),:root.dark :after,"
		":root.dark :before{--bar:#242731}",
		"var(--bar)", "#ffffff");

	/* the same sheet with the theme we DO present as last: still ours */
	chk("light block last still wins",
		":root.dark{--bar:#242731}"
		":root,:before{--bar:#ffffff}",
		"var(--bar)", "#ffffff");

	/* a document-wide light scope is not thrown away by the same test */
	chk("(:root.light) is our own scope",
		":root{--bar:#111111}:root.light{--bar:#ffffff}",
		"var(--bar)", "#ffffff");

	/* the word inside a longer class name is a component, not a theme */
	chk("`.dark-band` is a component scope",
		":root{--bar:#ffffff}html.dark-band{--bar:#242731}",
		"var(--bar)", "#242731");

	/* `dark` in a :not() is a guard on a LIGHT rule, not a dark scope */
	chk(":not(.dark) is a light guard",
		":root{--bar:#242731}:root:not(.dark){--bar:#ffffff}",
		"var(--bar)", "#ffffff");

	/* a component scope naming the other theme keeps its old rank-1
	 * treatment -- only the document-wide arm drops the block. Two
	 * different rank-1 values still mark the token conflicted, so the
	 * usage falls back rather than picking one of them. */
	chk(".dark .card is still a rank-1 conflict",
		".card{--bar:#ffffff}.dark .card{--bar:#242731}",
		"var(--bar)", "initial");

	/* presenting as dark: the mirror image */
	nscss_customprops_set_dark_mode(true);
	chk("dark UA: :root.dark is ours",
		":root{--bar:#ffffff}:root.dark{--bar:#242731}",
		"var(--bar)", "#242731");
	chk("dark UA: :root.light is dropped",
		":root{--bar:#242731}:root.light{--bar:#ffffff}",
		"var(--bar)", "#242731");
	nscss_customprops_set_dark_mode(false);

	printf("\n%d failure(s)\n", fails);
	return fails ? 1 : 0;
}
