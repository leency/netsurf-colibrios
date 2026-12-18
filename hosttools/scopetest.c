/* Host harness: shadow tree stylesheet scoping (nscss_scope_shadow_sheet).
 *
 * Build & run with tcc:
 *   tcc -Ishimh -I../netsurf-all-3.11/netsurf -o scopetest.exe scopetest.c \
 *       ../netsurf-all-3.11/netsurf/content/handlers/css/customprops.c
 *   ./scopetest.exe [sheet.css]
 *
 * Exists because the rewrite has to survive real component CSS -- redhat.com's
 * `<rh-cta>` sheet is one line of :host/::slotted/@container/@keyframes -- and
 * a mangled sheet is indistinguishable from an unstyled one once it is inside
 * ColibriOS.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "content/handlers/css/customprops.h"

/* What `:host` becomes. It used to be the host's own
 * `[data-ns-shadow="7"]` tag -- the tree id written into the sheet TEXT,
 * which made two copies of one component sheet compile to two different
 * stylesheets. The marker names no tree, so every copy rewrites to the
 * same bytes and compiles once. */
#define SCOPE ":-ns-host"

static int fails;

static void chk(const char *in, const char *want)
{
	size_t n = 0;
	char *got = nscss_scope_shadow_sheet(in, strlen(in), &n);
	const char *g = got ? got : "(null)";

	printf("%-46s -> %s%s\n", in, g,
		strcmp(g, want) == 0 ? "" : "   <-- FAIL");
	if (strcmp(g, want) != 0) {
		printf("%-46s    want %s\n", "", want);
		fails++;
	}
	free(got);
}

int main(int argc, char **argv)
{
	if (argc > 1) {
		/* Scope a real sheet and print it, so a component's CSS can be
		 * eyeballed for damage. */
		FILE *f = fopen(argv[1], "rb");
		char *src;
		long sz;
		size_t n, outn = 0;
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

		out = nscss_scope_shadow_sheet(src, n, &outn);
		printf("%s: %u -> %u bytes\n%s\n", argv[1], (unsigned) n,
			(unsigned) outn, out ? out : "(null)");
		free(out);
		free(src);
		return 0;
	}

	printf("--- plain selectors pass through untouched ---\n");
	/* Encapsulation is libcss's job now: the sheet is bound to a tree
	 * scope, so only the forms that name something outside the shadow
	 * tree are still rewritten here. */
	chk("#container{color:red}", "#container{color:red}");
	chk("a,b{x:y}", "a,b{x:y}");
	chk("#c details summary{x:y}", "#c details summary{x:y}");

	printf("--- :host addresses the host itself ---\n");
	chk(":host{display:block}", SCOPE "{display:block}");
	chk(":host([hide-at]){display:none}", SCOPE "[hide-at]{display:none}");
	chk(":host(:hover) #c{x:y}", SCOPE ":hover #c{x:y}");
	chk(":host(:is(:focus,:focus-visible)){outline:none}",
		SCOPE ":is(:focus,:focus-visible){outline:none}");
	/* A TYPE selector in the argument has to lead the compound:
	 * `:-ns-host x-a` would be a descendant and
	 * `[data-ns-shadow]x-a` (the older stand-in) a parse error. */
	chk(":host(x-a){background:green}", "x-a" SCOPE "{background:green}");
	chk(":host(x-a) span{x:y}", "x-a" SCOPE " span{x:y}");
	chk(":host(x-a.b){x:y}", "x-a" SCOPE ".b{x:y}");
	/* an ancestor test has no equivalent; the guard is dropped */
	chk(":host-context(.dark) #c{x:y}", SCOPE " #c{x:y}");

	printf("--- ::slotted() becomes a marked flat-tree slot child ---\n");
	/* The component's rules match slotted nodes through the flat tree,
	 * where a slotted node's parent is the <slot> that renders it. The
	 * `:-ns-slotted` marker is what entitles the rule to a slotted
	 * subject once the scope gate admits the sheet (slotted_only). */
	chk("::slotted(a){x:y}", "slot > a:-ns-slotted{x:y}");
	chk("::slotted(:is(a,button)){x:y}", "slot > :is(a,button):-ns-slotted{x:y}");
	chk("#c ::slotted(p){x:y}", "#c slot > p:-ns-slotted{x:y}");
	chk("slot[name=x]::slotted(a){x:y}", "slot[name=x] > a:-ns-slotted{x:y}");
	chk("::slotted(a):hover{x:y}", "slot > a:-ns-slotted:hover{x:y}");
	chk("::slotted(){x:y}", "slot > *:-ns-slotted{x:y}");

	printf("--- ::part() passes through: libcss matches it natively ---\n");
	/* It used to be rewritten as a shadow selector, and since there was no
	 * stand-in for it the rewrite gave up and deleted the rule with its
	 * block -- so every part rule on a page was silently gone. */
	chk("::part(label){x:y}", "::part(label){x:y}");
	chk("x-card::part(label){x:y}", "x-card::part(label){x:y}");
	chk("::part(a b):hover{x:y}", "::part(a b):hover{x:y}");
	chk(".c ::part(x),.d{x:y}", ".c ::part(x),.d{x:y}");
	/* mixed with a form that IS rewritten */
	chk(":host::part(label){x:y}", SCOPE "::part(label){x:y}");
	chk(":host(.a)::part(label){x:y}", SCOPE ".a::part(label){x:y}");

	printf("--- at-rules ---\n");
	/* rule-bearing: descend */
	chk("@media screen{#c{x:y}}",
		"@media screen{#c{x:y}}");
	chk("@container (width>=320px){:host{display:block}}",
		"@container (width>=320px){" SCOPE "{display:block}}");
	chk("@supports (display:grid){a{x:y}}",
		"@supports (display:grid){a{x:y}}");
	/* not rule-bearing: verbatim, or `from`/`50%` would be scoped as if
	 * they were selectors */
	chk("@keyframes spin{from{a:b}to{c:d}}",
		"@keyframes spin{from{a:b}to{c:d}}");
	chk("@font-face{font-family:X;src:url(y)}",
		"@font-face{font-family:X;src:url(y)}");
	chk("@property --x{syntax:\"<color>\"}",
		"@property --x{syntax:\"<color>\"}");

	printf("--- things that must not be mistaken for selectors ---\n");
	chk("a{content:\"}\"}", "a{content:\"}\"}");
	chk("/* c{x} */a{x:y}", "/* c{x} */a{x:y}");
	chk("@import url(x);a{x:y}", "@import url(x);a{x:y}");

	printf("\n%s (%d failure%s)\n", fails ? "FAILED" : "ok", fails,
		fails == 1 ? "" : "s");
	return fails != 0;
}
