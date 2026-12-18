/* Host harness: media-query level 4 range conditions + @container unwrapping.
 * Build & run with tcc:
 *   tcc -Ishimh -I../netsurf-all-3.11/netsurf -o mqtest.exe mqtest.c \
 *       ../netsurf-all-3.11/netsurf/content/handlers/css/customprops.c
 *   ./mqtest.exe [sheet.css]
 *
 * Sites have moved wholesale from `min-width:` to the range syntax
 * (`(width >= 960px)`); this asserts the pre-processor agrees with what the
 * viewport actually is, and that container queries get unwrapped only when
 * their condition holds.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "content/handlers/css/customprops.h"

static int fails;

static void chk(const char *cond, int vw, int expect)
{
	int got = nscss_media_condition_matches(cond, strlen(cond), vw) ? 1 : 0;

	printf("%-46s vw=%-5d -> %d (want %d)%s\n", cond, vw, got, expect,
		got == expect ? "" : "   <-- FAIL");
	if (got != expect)
		fails++;
}

/* \a want == NULL means "the pass must decline to rewrite". */
static void chk_flat(const char *what, const char *sheet, const char *want)
{
	size_t outlen = 0;
	char *got = nscss_flatten_nested_media(sheet, strlen(sheet), 997,
			&outlen);
	int ok = want == NULL ? (got == NULL) :
			(got != NULL && strcmp(got, want) == 0);

	printf("%-34s %s\n", what, ok ? "ok" : "FAIL");
	if (!ok) {
		printf("    got:  %s\n", got ? got : "(NO-OP)");
		printf("    want: %s\n", want ? want : "(NO-OP)");
		fails++;
	}
	free(got);
}

/* \a want == NULL means "the pass must decline to rewrite". */
static void chk_cq(const char *what, const char *sheet, const char *want)
{
	size_t outlen = 0;
	char *got = nscss_unwrap_container(sheet, strlen(sheet), 997, &outlen);
	int ok = want == NULL ? (got == NULL) :
			(got != NULL && strcmp(got, want) == 0);

	printf("%-34s %s\n", what, ok ? "ok" : "FAIL");
	if (!ok) {
		printf("    got:  %s\n", got ? got : "(NO-OP)");
		printf("    want: %s\n", want ? want : "(NO-OP)");
		fails++;
	}
	free(got);
}


int main(int argc, char **argv)
{
	/* the desktop branch of a 997px-wide window */
	chk("screen and (width>=960px)", 997, 1);
	chk("screen and (width>=1280px)", 997, 0);
	chk("screen and (width<=959px)", 997, 0);
	chk("screen and (width<=1279px)", 997, 1);
	chk("(width >= 960px) and (width <= 1279px)", 997, 1);
	chk("(width>=960px) and (width<=1279px)", 1400, 0);
	chk("(width>960px)", 960, 0);
	chk("(width>=960px)", 960, 1);
	chk("(width<960px)", 960, 0);
	chk("(width<=960px)", 960, 1);
	/* value-first spelling */
	chk("(960px<=width)", 997, 1);
	chk("(1280px<=width)", 997, 0);
	chk("(400px <= width <= 900px)", 997, 0);
	chk("(400px <= width <= 1200px)", 997, 1);
	/* legacy spelling must keep working, and must not be eaten by the
	 * range scanner (min-width contains "width") */
	chk("screen and (min-width:960px)", 997, 1);
	chk("screen and (max-width:959px)", 997, 0);
	chk("(min-width:60em)", 997, 1);		/* 960px */
	chk("(min-width:64rem)", 997, 0);		/* 1024px */
	/* comma-separated groups are OR'd */
	chk("(width<=479px),(width>=960px)", 997, 1);
	chk("(width<=479px),(width>=1600px)", 997, 0);
	/* features we cannot answer stay permissive */
	chk("screen and (orientation:landscape)", 997, 1);
	chk("(hover:hover) and (pointer:fine)", 997, 1);
	/* ...but we do know we are a mouse: the touch branch must not match.
	 * bbc.com/sport hides its nav scrollbar in `(pointer: coarse)`. */
	chk("(pointer:coarse)", 997, 0);
	chk("(any-pointer:coarse)", 997, 0);
	chk("(hover:none)", 997, 0);
	chk("(any-hover:none)", 997, 0);
	chk("screen and (min-width:960px) and (pointer:coarse)", 997, 0);
	/* unknown viewport: everything matches */
	chk("(width>=960px)", 0, 1);

	/* A rem in a media query is 16px, whatever the reader's preferred text
	 * size -- Media Queries 4 s1.3 resolves font-relative units against the
	 * INITIAL font size, and 16 is what every responsive sheet is authored
	 * for. css_unit_len2px_mq() hard-codes the same number; the two MUST
	 * agree or nscss_prune_media deletes the block libcss was about to
	 * match (that cost bbc.com/sport's promo cards their `order: 2`, and
	 * the "Football" strip printed above the photo).
	 *
	 * Sizing a rem by the port's 11pt default instead made 64rem worth
	 * 938px, so a 997px window took the DESKTOP branch of a breakpoint
	 * Chrome resolves as mobile: paypal.com's app panel served its QR-code
	 * row -- a 118px placeholder over a transparent tertiary link --
	 * instead of the black `Get the App` pill. */
	printf("
--- rem in a media query is 16px, not the port font size ---
");
	chk("(min-width:64rem)", 997, 0);		/* 1024px */
	chk("(min-width:64rem)", 1024, 1);
	chk("(min-width:65em)", 997, 0);		/* 1040px */
	chk("(min-width:56.25rem) and (max-width:62.99875rem)", 997, 1);
	chk("(min-width:63rem) and (max-width:79.99875rem)", 997, 0);

	/* @media nested inside @media. libcss only takes it at top level, so
	 * the pre-pass has to splice a matching inner block into its parent
	 * and delete a non-matching one -- leaving it would let libcss's
	 * recovery apply the inner rules unconditionally. */
	printf("\n--- nested @media flattening (vw=997) ---\n");
	chk_flat("bbc Wrap padding",
		"@media (min-width:0){.w{padding:0 8px}"
		"@media (min-width:25rem){.w{padding:0 16px}}}",
		"@media (min-width:0){.w{padding:0 8px}"
		".w{padding:0 16px}}");
	chk_flat("inner does not match",
		"@media (min-width:0){.w{padding:0 8px}"
		"@media (min-width:2000px){.w{padding:0 16px}}}",
		"@media (min-width:0){.w{padding:0 8px}}");
	chk_flat("sibling after inner survives",
		"@media screen{@media (min-width:25rem){.a{color:red}}"
		".b{color:blue}}",
		"@media screen{.a{color:red}.b{color:blue}}");
	chk_flat("two levels deep",
		"@media screen{@media (min-width:25rem){"
		"@media (max-width:2000px){.a{color:red}}}}",
		"@media screen{.a{color:red}}");
	/* olx.ua: the bootstrap print reset lives inside `@layer base`, so it
	 * reaches this pass as a NESTED @media. Splicing it in put
	 * `a[href]:after{content:" (" attr(href) ")"}` and
	 * `*{background:0 0!important}` on the screen. A media TYPE we are not
	 * must drop the block, not unwrap it. */
	chk_flat("@media print inside @layer is dropped",
		"@layer base{textarea{resize:vertical}"
		"@media print{a[href]:after{content:\"x\"}}"
		"html{box-sizing:border-box}}",
		"@layer base{textarea{resize:vertical}"
		"html{box-sizing:border-box}}");
	chk_flat("nested @media screen still splices",
		"@layer base{@media screen{.a{color:red}}}",
		"@layer base{.a{color:red}}");
	chk_flat("nested `not print` splices",
		"@layer base{@media not print{.a{color:red}}}",
		"@layer base{.a{color:red}}");
	chk_flat("nested `only screen and (min-width)` splices",
		"@layer base{@media only screen and (min-width:25rem){"
		".a{color:red}}}",
		"@layer base{.a{color:red}}");
	chk_flat("nested @media speech is dropped",
		"@layer base{@media speech{.a{color:red}}.b{color:blue}}",
		"@layer base{.b{color:blue}}");
	chk_flat("comma list keeps the screen member",
		"@layer base{@media print,screen{.a{color:red}}}",
		"@layer base{.a{color:red}}");
	/* Tailwind v4's `max-*` variants. `not all and <width terms>` is
	 * decidable -- we know the viewport -- so it must be honoured rather
	 * than waved through, or every small-screen utility applies at every
	 * width (shopify.com's header lost "Log in" to `.max-sm\:hidden`).
	 * The window here is 997px. */
	chk_flat("`not all and (width>=640px)` drops",
		"@layer utilities{@media not all and (width>=640px){"
		".max-sm\\:hidden{display:none}}.a{color:red}}",
		"@layer utilities{.a{color:red}}");
	chk_flat("`not all and (width>=1280px)` splices",
		"@layer utilities{@media not all and (width>=1280px){"
		".max-xl\\:hidden{display:none}}}",
		"@layer utilities{.max-xl\\:hidden{display:none}}");
	chk_flat("`not screen and (min-width)` drops",
		"@layer u{@media not screen and (min-width:640px){"
		".a{color:red}}.b{color:blue}}",
		"@layer u{.b{color:blue}}");
	chk_flat("`not all and (max-width)` splices",
		"@layer u{@media not all and (max-width:640px){"
		".a{color:red}}}",
		"@layer u{.a{color:red}}");
	/* A negated condition we cannot decide stays permissive: guessing and
	 * then inverting the guess is worse than applying it. */
	chk_flat("`not all and (hover)` still splices",
		"@layer u{@media not all and (hover:hover){.a{color:red}}}",
		"@layer u{.a{color:red}}");
	chk_flat("`not all and (width),(pointer)` permissive member",
		"@layer u{@media not all and (width>=640px),(pointer:fine){"
		".a{color:red}}}",
		"@layer u{.a{color:red}}");

	/* We run no CSS animations, so we are `no-preference`; and scripting
	 * defaults to enabled. Both blocks live in @layer utilities on
	 * shopify.com, so the nested-media pass is what decides them --
	 * waving them through hid BOTH variants of the hero headline. */
	/* We are `reduce`: this port moves nothing, and `reduce` is the branch
	 * an author writes for a UA that will not. The `motion-safe:` entry
	 * states (opacity 0, waiting for a scroll observer to transition them
	 * in) must NOT reach us -- shopify.com's photos sat invisible. */
	chk_flat("prefers-reduced-motion:reduce splices",
		"@layer u{@media (prefers-reduced-motion:reduce){"
		".motion-reduce\\:not-sr-only{position:static}}}",
		"@layer u{.motion-reduce\\:not-sr-only{position:static}}");
	chk_flat("prefers-reduced-motion:no-preference drops",
		"@layer u{@media (prefers-reduced-motion:no-preference){"
		".motion-safe\\:opacity-0{opacity:0}}.a{color:red}}",
		"@layer u{.a{color:red}}");
	chk_flat("scripting:none drops (JS on)",
		"@layer u{@media (scripting:none){"
		".js-disabled\\:hidden{display:none}}.a{color:red}}",
		"@layer u{.a{color:red}}");
	chk_flat("scripting:enabled splices (JS on)",
		"@layer u{@media (scripting:enabled){.a{color:red}}}",
		"@layer u{.a{color:red}}");
	chk_flat("bare (scripting) splices (JS on)",
		"@layer u{@media (scripting){.a{color:red}}}",
		"@layer u{.a{color:red}}");
	nscss_customprops_set_scripting(false);
	chk_flat("scripting:none splices (JS off)",
		"@layer u{@media (scripting:none){.a{color:red}}}",
		"@layer u{.a{color:red}}");
	chk_flat("scripting:enabled drops (JS off)",
		"@layer u{@media (scripting:enabled){.a{color:red}}"
		".b{color:blue}}",
		"@layer u{.b{color:blue}}");
	nscss_customprops_set_scripting(true);
	/* A name that merely CONTAINS one of them is not it. */
	chk_flat("scripting-ish name untouched",
		"@layer u{@media (min-scripting:none){.a{color:red}}}",
		"@layer u{.a{color:red}}");

	chk("print", 997, 1);		/* condition-only view stays permissive */
	chk_flat("top-level @media untouched",
		"@media (min-width:25rem){.a{color:red}}", NULL);
	chk_flat("no @media at all", ".a{color:red}", NULL);
	/* @container unwrapping. Everything below 997px matches at once, so a
	 * component's ladder has to collapse to its NARROWEST step -- the
	 * query container is always narrower than the viewport. */
	printf("\n--- @container unwrapping (vw=997) ---\n");
	chk_cq("hello badge ladder",
		"@container parent (min-width:160px){.b{--w:45px}}"
		"@container parent (min-width:442px){.b{--xy:16px}.b{--w:125px}}"
		"@container parent (min-width:960px){.b{--w:273px}}",
		".b{--w:45px}"
		"@container parent (min-width:442px){.b{--xy:16px}.b{--w:125px}}"
		"@container parent (min-width:960px){.b{--w:273px}}");
	chk_cq("disjoint components both unwrap",
		"@container (min-width:160px){.card{color:red}}"
		"@container (min-width:640px){.rail{color:blue}}",
		".card{color:red}"
		".rail{color:blue}");
	chk_cq("different container names are independent",
		"@container card (min-width:160px){.b{--w:45px}}"
		"@container page (min-width:640px){.b{--w:181px}}",
		".b{--w:45px}"
		".b{--w:181px}");
	chk_cq("range spelling ladders too",
		"@container parent (width >= 160px){.b{--w:45px}}"
		"@container parent (width >= 960px){.b{--w:273px}}",
		".b{--w:45px}"
		"@container parent (width >= 960px){.b{--w:273px}}");
	chk_cq("value-first range spelling",
		"@container parent (160px <= width){.b{--w:45px}}"
		"@container parent (960px <= width){.b{--w:273px}}",
		".b{--w:45px}"
		"@container parent (960px <= width){.b{--w:273px}}");
	chk_cq("selector lists overlap on one entry",
		"@container (min-width:160px){.a,.b{--w:45px}}"
		"@container (min-width:640px){.b,.c{--w:181px}}",
		".a,.b{--w:45px}"
		"@container (min-width:640px){.b,.c{--w:181px}}");
	chk_cq("non-matching step still left in place",
		"@container (min-width:160px){.b{--w:45px}}"
		"@container (min-width:2000px){.b{--w:999px}}",
		".b{--w:45px}"
		"@container (min-width:2000px){.b{--w:999px}}");
	chk_cq("max-width-only block is not a ladder step",
		"@container (min-width:160px){.b{--w:45px}}"
		"@container (max-width:2000px){.b{color:red}}",
		".b{--w:45px}"
		".b{color:red}");
	chk_cq("style() query left alone",
		"@container style(--m:1){.b{color:red}}", NULL);
	chk_cq("no @container at all", ".a{color:red}", NULL);


	/* A brace inside a string must not be counted as nesting. */
	chk_flat("brace in string",
		"@media screen{.a::after{content:\"{\"}"
		"@media (min-width:25rem){.b{color:red}}}",
		"@media screen{.a::after{content:\"{\"}.b{color:red}}");

	if (argc > 1) {
		FILE *f = fopen(argv[1], "rb");
		char *src;
		long sz;
		size_t n, outlen = 0;
		char *out;

		if (f == NULL) {
			perror(argv[1]);
			return 2;
		}
		fseek(f, 0, SEEK_END);
		sz = ftell(f);
		fseek(f, 0, SEEK_SET);
		src = malloc(sz + 1);
		n = fread(src, 1, sz, f);
		src[n] = 0;
		fclose(f);

		{
			size_t flen = 0;
			char *fl = nscss_flatten_nested_media(src, n, 997,
					&flen);
			printf("\nnested @media flatten on %s: "
				"%u -> %u bytes (%s)\n", argv[1],
				(unsigned) n, (unsigned) flen,
				fl ? "rewrote" : "NO-OP");
			if (fl != NULL) {
				const char *p;
				int d = 0, nested = 0;
				for (p = fl; *p; p++) {
					if (*p == '@' && strncasecmp(p,
							"@media", 6) == 0 &&
							d > 0)
						nested++;
					else if (*p == '{') d++;
					else if (*p == '}') d--;
				}
				printf("nested @media left: %d\n", nested);
				/* leave the result on disk so the rewritten
				 * cascade can be grepped */
				{
					FILE *o = fopen("flat.out.css", "wb");
					if (o != NULL) {
						fwrite(fl, 1, flen, o);
						fclose(o);
						printf("wrote flat.out.css\n");
					}
				}
				free(fl);
			}
		}

		out = nscss_unwrap_container(src, n, 997, &outlen);
		printf("\n@container unwrap on %s: %u -> %u bytes (%s)\n",
			argv[1], (unsigned) n, (unsigned) outlen,
			out ? "rewrote" : "NO-OP");
		if (out != NULL) {
			const char *p;
			int left = 0;
			for (p = out; (p = strstr(p, "@container")) != NULL; p++)
				left++;
			printf("@container blocks left in place: %d\n", left);
			free(out);
		}
		free(src);
	}

	printf("\n%s (%d failures)\n", fails ? "FAILED" : "ok", fails);
	return fails != 0;
}
