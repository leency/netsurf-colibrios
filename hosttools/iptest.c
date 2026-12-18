/* Host harness: the per-element custom property cascade.
 *
 * Feeds a stylesheet through the author-sheet pipeline (as html/css.c does),
 * then replays elements through nscss_inlineprops_augment() and prints the
 * inline style each one ends up with. Build with tcc, run with no arguments.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "content/handlers/css/customprops.h"

static const char *sheet =
	":root{--pageBg:#fff;--brand:#1d1d1b;--fgPrimary:#02282C;"
		"--fgOnInverse:#FFFFFF;--lightGray:#7F9799FF;"
		"--bgActionPrimary:#02282C;--bgPrimary:#FFFFFF}\n"
	/* (a) rule with no default at all: token must come from the element */
	".Bey1v{color:var(--nexusHeadingColor);font-size:22px}\n"
	/* (b) rule that defines its own default AND uses it (OLX .FxCMd) */
	".FxCMd{--nexusTextColor:var(--fgPrimary,inherit);color:var(--nexusTextColor)}\n"
	/* (c) token overridden by a more specific rule, no inline style */
	".btn{--bg:var(--bgActionPrimary);--fg:var(--fgOnInverse);"
		"--h:48px;background:var(--bg);color:var(--fg);height:var(--h)}\n"
	".btn[data-variant='primary'][data-background='inverse']"
		"{--bg:var(--bgPrimary);--fg:var(--fgPrimary)}\n"
	".btn[data-size='small']{--h:40px}\n"
	/* (d) descendant selector + id */
	".card .title{color:var(--cardTitleFg)}\n"
	"#hero{background-color:var(--heroBg)}\n"
	/* (e) must not fire */
	".btn:hover{color:var(--hoverFg)}\n"
	".lay{display:var(--layoutDisplay)}\n"
	".global{color:var(--brand)}\n"
	;

/* Element attributes for the harness: a flat "name=value" list. */
static const char **g_attrs;

static int attr_match(void *ctx, const char *name, size_t nlen, char op,
		const char *val, size_t vlen)
{
	const char **a = ctx;
	int i;

	if (a == NULL)
		return 0;
	for (i = 0; a[i] != NULL; i++) {
		const char *eq = strchr(a[i], '=');
		size_t anlen = eq ? (size_t)(eq - a[i]) : strlen(a[i]);
		if (anlen != nlen || memcmp(a[i], name, nlen) != 0)
			continue;
		if (op == 0)
			return 1;
		if (op == '=' && eq != NULL)
			return strlen(eq + 1) == vlen &&
				memcmp(eq + 1, val, vlen) == 0;
		return 0;
	}
	return 0;
}

static void show(const char *what, const char *tag, const char *id,
		const char *cls, const char *style, const char **attrs)
{
	struct nscss_elt_ident e;
	size_t n = 0;
	char *r;

	memset(&e, 0, sizeof(e));
	e.tag = tag; e.taglen = tag ? strlen(tag) : 0;
	e.id = id; e.idlen = id ? strlen(id) : 0;
	e.cls = cls; e.clslen = cls ? strlen(cls) : 0;
	e.ctx = (void *) attrs;
	e.attr_match = attr_match;

	r = nscss_inlineprops_augment(&e, style, style ? strlen(style) : 0, &n);
	printf("%-30s -> %s\n", what, r ? r : "(unchanged)");
	free(r);
}

/* Rule text copied verbatim off olx.ua (emotion output, complete with the
 * newlines inside var()), so the scanners are exercised on the real thing. */
static const char *olx =
	":root {\n--colorsBackgroundPrimary: #FFFFFFFF;\n"
	"--colorsBackgroundInverse: #02282CFF;\n"
	"--colorsForegroundPrimary: #02282CFF;\n"
	"--colorsForegroundOnInverse: #FFFFFFFF;\n"
	"--colorsForegroundActionPrimary: #02282CFF;\n"
	"--colorsBackgroundActionPrimary: #02282CFF;\n"
	"--primitivesColorsLightGray05Gray: #7F9799FF;\n"
	"--radiusMedium: 4px;\n--spacing500: 48px;\n--spacing400: 40px;\n}\n"
	".FxCMd{--nexusTextColor:var(--colorsForegroundPrimary,inherit);"
		"color:var(--nexusTextColor);margin:0;padding:0}\n"
	".Bey1v{color:var(--nexusHeadingColor);margin:0;padding:0}\n"
	".css-pfpq61{--backgroundColor:var(\n"
	"        --colorsBackgroundActionPrimary,\n"
	"        #02282C\n"
	"    );--borderColor:transparent;"
		"--textColor:var(--colorsForegroundOnInverse, #FFFFFF);"
		"--buttonHeight:var(--spacing500, 48px);"
		"background:var(--backgroundColor);color:var(--textColor);"
		"border-radius:var(--radiusMedium, 4px);"
		"height:var(--buttonHeight);}\n"
	".css-pfpq61[data-button-variant='primary']"
		"[data-button-background='inverse']{"
		"--textColor:var( --colorsForegroundActionPrimary, #02282C );"
		"--backgroundColor:var( --colorsBackgroundPrimary, #FFFFFF );}\n"
	".css-pfpq61[data-button-size='small']{"
		"--buttonHeight:var(--spacing400, 40px);}\n"
	;

static void run_olx(void)
{
	size_t len = strlen(olx), n = 0;
	char *out;
	static const char *banner_btn[] = {
		"data-button-variant=primary",
		"data-button-background=inverse",
		"data-button-size=small", NULL
	};

	nscss_customprops_reset();
	nscss_customprops_collect(olx, len, 1063);
	out = nscss_resolve_custom_properties(olx, len, &n);
	free(out);

	printf("--- olx.ua banner (verbatim rules) ---\n");

	nscss_inlineprops_truncate(0);
	nscss_inlineprops_push(NULL, 0);
	nscss_inlineprops_push(
		"--nexusTextColor:var(--primitivesColorsLightGray05Gray);"
		"--lineClamp:0", 68);
	show("span NexusText (caption)", "SPAN", NULL, "FxCMd t9B-P dyXOU",
			"--nexusTextColor:var(--primitivesColorsLightGray05Gray);"
			"--lineClamp:0", NULL);

	nscss_inlineprops_truncate(0);
	nscss_inlineprops_push(NULL, 0);
	nscss_inlineprops_push(
		"--nexusHeadingColor:var(--colorsForegroundOnInverse);"
		"--lineClamp:0", 65);
	show("h4 NexusHeading", "H4", NULL, "Bey1v _6Q9oO pt-50",
			"--nexusHeadingColor:var(--colorsForegroundOnInverse);"
			"--lineClamp:0", NULL);

	nscss_inlineprops_truncate(0);
	nscss_inlineprops_push(NULL, 0);
	show("a banner-btn (inverse)", "A", NULL, "no-underline css-pfpq61",
			NULL, banner_btn);
}

int main(void)
{
	size_t len = strlen(sheet), n = 0;
	char *out;
	static const char *btn_attrs[] = {
		"data-variant=primary", "data-background=inverse",
		"data-size=small", NULL
	};
	static const char *btn_plain[] = { "data-variant=primary", NULL };

	(void) g_attrs;

	nscss_customprops_reset();
	nscss_customprops_collect(sheet, len, 1063);
	out = nscss_resolve_custom_properties(sheet, len, &n);
	printf("--- resolved sheet ---\n%.*s\n", (int)n, out ? out : sheet);
	free(out);

	printf("--- elements ---\n");

	/* (a) token defined inline on the consuming element */
	nscss_inlineprops_truncate(0);
	nscss_inlineprops_push(NULL, 0);
	nscss_inlineprops_push("--nexusHeadingColor:var(--fgOnInverse)", 38);
	show("h4.Bey1v inline token", "H4", NULL, "Bey1v pt-50", NULL, NULL);

	/* (b) inline beats the rule's OWN default (the OLX span) */
	nscss_inlineprops_truncate(0);
	nscss_inlineprops_push("--nexusTextColor:var(--lightGray)", 33);
	show("span.FxCMd beats default", "SPAN", NULL, "FxCMd t9B-P", NULL,
			NULL);

	/* ...and without the inline override it must stay silent */
	nscss_inlineprops_truncate(0);
	nscss_inlineprops_push(NULL, 0);
	show("span.FxCMd plain", "SPAN", NULL, "FxCMd", NULL, NULL);

	/* (c) cross-rule override via attribute selectors, no inline style */
	nscss_inlineprops_truncate(0);
	nscss_inlineprops_push(NULL, 0);
	show("a.btn inverse small", "A", NULL, "no-underline btn", NULL,
			btn_attrs);

	nscss_inlineprops_truncate(0);
	nscss_inlineprops_push(NULL, 0);
	show("a.btn default variant", "A", NULL, "btn", NULL, btn_plain);

	/* nearest inline scope wins */
	nscss_inlineprops_truncate(0);
	nscss_inlineprops_push("--nexusTextColor:red", 20);
	nscss_inlineprops_push("--nexusTextColor:lime", 21);
	show("span.FxCMd nearest wins", "SPAN", NULL, "FxCMd", NULL, NULL);

	/* (d) descendant selector, id selector */
	nscss_inlineprops_truncate(0);
	nscss_inlineprops_push("--cardTitleFg:#0057b7", 21);
	show("div.title in .card", "DIV", NULL, "title", NULL, NULL);

	nscss_inlineprops_truncate(0);
	nscss_inlineprops_push("--heroBg:#ffe08a", 16);
	show("div#hero", "DIV", "hero", NULL, NULL, NULL);

	/* (e) things that must not fire */
	nscss_inlineprops_truncate(0);
	nscss_inlineprops_push(NULL, 0);
	show("h4.Bey1v no token", "H4", NULL, "Bey1v", NULL, NULL);

	nscss_inlineprops_truncate(0);
	nscss_inlineprops_push("--nexusHeadingColor:#fff", 24);
	show("div.other with token", "DIV", NULL, "other", NULL, NULL);

	nscss_inlineprops_truncate(0);
	nscss_inlineprops_push("--hoverFg:#fff", 14);
	show("a.btn (hover rule)", "A", NULL, "btn", NULL, NULL);

	nscss_inlineprops_truncate(0);
	nscss_inlineprops_push("--layoutDisplay:flex", 20);
	show("div.lay (display)", "DIV", NULL, "lay", NULL, NULL);

	/* inline var() usage against the document palette */
	nscss_inlineprops_truncate(0);
	nscss_inlineprops_push("background:var(--pageBg)", 24);
	show("inline var() global", "DIV", NULL, NULL,
			"background:var(--pageBg);padding:4px", NULL);

	/* an explicit inline declaration outranks the deferred one */
	nscss_inlineprops_truncate(0);
	nscss_inlineprops_push("--nexusHeadingColor:#fff;color:magenta", 38);
	show("inline color beats defer", "H4", NULL, "Bey1v",
			"--nexusHeadingColor:#fff;color:magenta", NULL);

	nscss_inlineprops_truncate(0);
	run_olx();
	nscss_inlineprops_truncate(0);
	return 0;
}
