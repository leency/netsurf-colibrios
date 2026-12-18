/* vtprobe.c -- does an unknown functional pseudo-element rule leak onto the
 * element? worldometers.info: @layer astro { ::view-transition-old(x) {
 * opacity: 0 } } next to [data-astro-transition-scope=x] on <html>.
 * Build: ./build-vtprobe.sh */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <libcss/libcss.h>
#include "stylesheet.h"
#include "selharness.h"
static int fails;

/* One selection's results, kept until the next probe so a parent style can
 * be handed to a child's selection. */
struct probe {
	css_stylesheet *sheet;
	css_select_ctx *ctx;
	css_select_results *res;
};

static void probe_free(struct probe *p)
{
	if (p->res != NULL)
		css_select_results_destroy(p->res);
	if (p->ctx != NULL)
		css_select_ctx_destroy(p->ctx);
	if (p->sheet != NULL)
		css_stylesheet_destroy(p->sheet);
	memset(p, 0, sizeof(*p));
}

static const css_computed_style *probe(struct probe *p, const char *sheet_text,
		const css_computed_style *parent, css_pseudo_element pe)
{
	css_stylesheet_params params;
	css_media media;
	css_unit_ctx unit_ctx;

	probe_free(p);

	memset(&params, 0, sizeof(params));
	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_DEFAULT;
	params.url = "http://test/";
	params.resolve = resolve_url;

	if (css_stylesheet_create(&params, &p->sheet) != CSS_OK)
		return NULL;
	css_stylesheet_append_data(p->sheet, (const uint8_t *) sheet_text,
			strlen(sheet_text));
	if (css_stylesheet_data_done(p->sheet) != CSS_OK)
		return NULL;

	if (css_select_ctx_create(&p->ctx) != CSS_OK)
		return NULL;
	css_select_ctx_append_sheet(p->ctx, p->sheet, CSS_ORIGIN_AUTHOR, NULL);

	memset(&media, 0, sizeof(media));
	media.type = CSS_MEDIA_SCREEN;
	media.width = INTTOFIX(997);
	media.height = INTTOFIX(768);

	memset(&unit_ctx, 0, sizeof(unit_ctx));
	unit_ctx.viewport_width = INTTOFIX(997);
	unit_ctx.viewport_height = INTTOFIX(768);
	unit_ctx.font_size_default = INTTOFIX(16);
	unit_ctx.font_size_minimum = INTTOFIX(6);
	unit_ctx.device_dpi = INTTOFIX(96);
	unit_ctx.root_style = NULL;

	g_parent_style = parent;

	if (css_select_style(p->ctx, (void *) 1, &unit_ctx, &media, NULL,
			&handler, NULL, &p->res) != CSS_OK)
		return NULL;

	return p->res->styles[pe];
}


int main(void)
{
	struct probe p; const css_computed_style *s; css_fixed op = 0;
	memset(&p, 0, sizeof(p));
	elem("html"); atr("data-astro-transition-scope", "astro-s7reefwf-2");
	s = probe(&p, "[data-astro-transition-scope=\"astro-s7reefwf-2\"] { view-transition-name: astro-s7reefwf-2; }@layer astro { ::view-transition-old(astro-s7reefwf-2) { animation: none; opacity: 0; mix-blend-mode: normal; }::view-transition-new(astro-s7reefwf-2) { animation: none; mix-blend-mode: normal; } } p { color: red }", NULL, CSS_PSEUDO_ELEMENT_NONE);
	if (s == NULL) { printf("no style
"); return 1; }
	css_computed_opacity(s, &op);
	printf("html opacity = %d/1024 (%s)
", (int) op, op == INTTOFIX(1) ? "ok" : "LEAKED");
	probe_free(&p);
	memset(&p, 0, sizeof(p));
	elem("p");
	s = probe(&p, "@layer astro { ::view-transition-old(a) { opacity: 0 } } p { color: red }", NULL, CSS_PSEUDO_ELEMENT_NONE);
	css_computed_opacity(s, &op);
	printf("p opacity = %d/1024 (%s)
", (int) op, op == INTTOFIX(1) ? "ok" : "LEAKED");
	return 0;
}
