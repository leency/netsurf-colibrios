/* Host harness: select a real element, with a real class list, against a real
 * sheet, and report its background.
 *
 * The other CSS harnesses each answer for a synthetic one-class <div>, which
 * is no use when the question is "why is this page's hero white?": a Tailwind
 * element carries a dozen classes and its value comes out of a var() chain
 * spread over as many rules. This one takes the sheet on the command line and
 * the class list with it.
 *
 *   ./build-xesel.sh
 *   ./xesel.exe sheet.css "from-blue-850 bg-linear-to-l to-blue-700"
 *
 * The tree is <html><body><div class=..>, so :root rules (Tailwind's whole
 * theme palette) apply to the root and inherit down as they do in the page.
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include <libcss/libcss.h>
#include <libcss/gradient.h>
#include "stylesheet.h"

static css_error resolve_url(void *pw, const char *base,
		lwc_string *rel, lwc_string **abs)
{
	(void) pw; (void) base;
	*abs = lwc_string_ref(rel);
	return CSS_OK;
}

/* --- the tree: <html><body><div class="..."> ------------------------------ */

#define MAX_CLASSES 32

struct tnode {
	const char *tag;
	int parent;
	int first_child;
	int next_sibling;
	lwc_string *i_tag;
	lwc_string *i_cls[MAX_CLASSES];
	uint32_t n_cls;
};

static struct tnode tree[] = {
	{ NULL,   0, 0, 0, NULL, { NULL }, 0 },
	{ "html", 0, 2, 0, NULL, { NULL }, 0 },
	{ "body", 1, 3, 0, NULL, { NULL }, 0 },
	{ "div",  2, 0, 0, NULL, { NULL }, 0 },
};
#define N_NODES ((int) (sizeof(tree) / sizeof(tree[0])))
#define SUBJECT 3

#define NODE(i)  ((void *) (size_t) (i))
#define INDEX(n) ((int) (size_t) (n))

static int prev_sibling(int i)
{
	int p = tree[i].parent, c;

	if (p == 0)
		return 0;
	for (c = tree[p].first_child; c != 0; c = tree[c].next_sibling) {
		if (tree[c].next_sibling == i)
			return c;
	}
	return 0;
}

static css_error node_classes(void *pw, void *n,
		lwc_string ***classes, uint32_t *n_classes)
{
	struct tnode *t = &tree[INDEX(n)];
	lwc_string **c;
	uint32_t i;

	(void) pw;
	*classes = NULL;
	*n_classes = 0;
	if (t->n_cls == 0)
		return CSS_OK;

	c = malloc(t->n_cls * sizeof(*c));
	for (i = 0; i < t->n_cls; i++)
		c[i] = lwc_string_ref(t->i_cls[i]);
	*classes = c;
	*n_classes = t->n_cls;
	return CSS_OK;
}

static css_error node_has_class(void *pw, void *n,
		lwc_string *name, bool *match)
{
	struct tnode *t = &tree[INDEX(n)];
	uint32_t i;

	(void) pw;
	*match = false;
	for (i = 0; i < t->n_cls; i++) {
		bool m = false;

		if (lwc_string_caseless_isequal(name, t->i_cls[i], &m) !=
				lwc_error_ok)
			return CSS_NOMEM;
		if (m) {
			*match = true;
			break;
		}
	}
	return CSS_OK;
}

#include "_xesel_handler.inc"

/* --- driver --------------------------------------------------------------- */

static char *readall(const char *path, size_t *n)
{
	FILE *f = fopen(path, "rb");
	char *b;
	long sz;

	if (f == NULL)
		return NULL;
	fseek(f, 0, SEEK_END);
	sz = ftell(f);
	fseek(f, 0, SEEK_SET);
	b = malloc(sz + 1);
	*n = fread(b, 1, sz, f);
	b[*n] = 0;
	fclose(f);
	return b;
}

static const char *sidename(int s)
{
	switch (s) {
	case CSS_GRADIENT_SIDE_NONE:		return "none";
	case CSS_GRADIENT_SIDE_TOP:		return "top";
	case CSS_GRADIENT_SIDE_BOTTOM:		return "bottom";
	case CSS_GRADIENT_SIDE_LEFT:		return "left";
	case CSS_GRADIENT_SIDE_RIGHT:		return "right";
	case CSS_GRADIENT_SIDE_TOP_LEFT:	return "top-left";
	case CSS_GRADIENT_SIDE_TOP_RIGHT:	return "top-right";
	case CSS_GRADIENT_SIDE_BOTTOM_LEFT:	return "bottom-left";
	case CSS_GRADIENT_SIDE_BOTTOM_RIGHT:	return "bottom-right";
	}
	return "?";
}

int main(int argc, char **argv)
{
	css_stylesheet_params params;
	css_stylesheet *sheet;
	css_select_ctx *ctx;
	css_select_results *res, *rootres;
	css_media media;
	css_unit_ctx unit_ctx;
	css_computed_style *st;
	lwc_string *url = NULL;
	const css_gradient *g = NULL;
	css_color col = 0;
	char *sheet_text;
	size_t slen = 0;
	uint32_t idx;
	int i, viewport = 1253;
	uint8_t t;

	if (argc < 3) {
		fprintf(stderr, "usage: xesel <sheet.css> <classes> "
				"[viewport]\n");
		return 1;
	}
	if (argc > 3)
		viewport = atoi(argv[3]);

	sheet_text = readall(argv[1], &slen);
	if (sheet_text == NULL) {
		fprintf(stderr, "cannot read %s\n", argv[1]);
		return 1;
	}

	for (i = 1; i < N_NODES; i++)
		lwc_intern_string(tree[i].tag, strlen(tree[i].tag),
				&tree[i].i_tag);

	{	/* split the class list */
		char *p = argv[2];

		while (*p != '\0' && tree[SUBJECT].n_cls < MAX_CLASSES) {
			char *e;

			while (*p == ' ')
				p++;
			if (*p == '\0')
				break;
			e = p;
			while (*e != '\0' && *e != ' ')
				e++;
			lwc_intern_string(p, (size_t) (e - p),
				&tree[SUBJECT].i_cls[tree[SUBJECT].n_cls++]);
			p = e;
		}
	}

	memset(&params, 0, sizeof(params));
	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_DEFAULT;
	params.url = "http://test/";
	params.resolve = resolve_url;

	if (css_stylesheet_create(&params, &sheet) != CSS_OK)
		return 2;
	css_stylesheet_append_data(sheet, (const uint8_t *) sheet_text, slen);
	if (css_stylesheet_data_done(sheet) != CSS_OK) {
		fprintf(stderr, "sheet parse failed\n");
		return 2;
	}
	if (css_select_ctx_create(&ctx) != CSS_OK)
		return 2;
	css_select_ctx_append_sheet(ctx, sheet, CSS_ORIGIN_AUTHOR, NULL);

	memset(&media, 0, sizeof(media));
	media.type = CSS_MEDIA_SCREEN;
	media.width = INTTOFIX(viewport);
	media.height = INTTOFIX(743);
	memset(&unit_ctx, 0, sizeof(unit_ctx));
	unit_ctx.viewport_width = media.width;
	unit_ctx.viewport_height = media.height;
	unit_ctx.device_dpi = INTTOFIX(96);
	unit_ctx.font_size_default = INTTOFIX(16);
	unit_ctx.font_size_minimum = INTTOFIX(6);

	/* Root first: its computed style carries the custom-property
	 * environment every descendant inherits. */
	g_parent_style = NULL;
	if (css_select_style(ctx, NODE(1), &unit_ctx, &media, NULL,
			&handler, NULL, &rootres) != CSS_OK) {
		fprintf(stderr, "root select failed\n");
		return 2;
	}
	g_parent_style = rootres->styles[CSS_PSEUDO_ELEMENT_NONE];

	if (css_select_style(ctx, NODE(SUBJECT), &unit_ctx, &media, NULL,
			&handler, NULL, &res) != CSS_OK) {
		fprintf(stderr, "select failed\n");
		return 2;
	}
	st = res->styles[CSS_PSEUDO_ELEMENT_NONE];

	/* NetSurf never uses the selected style directly: nscss_get_style()
	 * composes it with the parent's first, and that is where a pointer-
	 * valued property can be lost. Compose here too, so the harness
	 * answers for the style the layout actually sees. */
	{
		css_computed_style *composed = NULL;

		if (css_computed_style_compose(g_parent_style, st,
				&unit_ctx, &composed) == CSS_OK &&
				composed != NULL) {
			printf("(composed style)\n");
			st = composed;
		} else {
			printf("(compose FAILED -- uncomposed style)\n");
		}
	}

	{	/* the layout properties a "why is this stacked?" question
		 * actually turns on */
		css_fixed len = 0;
		css_unit unit = CSS_UNIT_PX;
		css_color fg = 0;
		uint8_t ty;

		{
			const css_computed_transform_item *it = NULL;

			if (css_computed_transform(st, &it) ==
					CSS_TRANSFORM_SET && it != NULL) {
				printf("transform=");
				for (; it->type != CSS_TRANSFORM_FN_END; it++) {
					unsigned k;

					printf(" fn%u(", (unsigned) it->type);
					for (k = 0; k < it->n_args; k++)
						printf("%s%d.%03u/u%u",
							k ? "," : "",
							FIXTOINT(it->args[k]),
							(unsigned) ((it->args[k]
							  & 0x3ff) * 1000/1024),
							(unsigned) it->units[k]);
					printf(")");
				}
				printf("\n");
			} else {
				printf("transform=none\n");
			}
		}

		{
			css_fixed o = 0;
			uint8_t ot = css_computed_opacity(st, &o);

			printf("opacity=t%u %d.%03u\n", (unsigned) ot,
				FIXTOINT(o),
				(unsigned) ((o & 0x3ff) * 1000 / 1024));
		}
		printf("display=%d flex-direction=%d flex-wrap=%d\n",
			css_computed_display_static(st),
			css_computed_flex_direction(st),
			css_computed_flex_wrap(st));

		{
			const css_computed_counter *ct = NULL;
			uint8_t cv = css_computed_counter_reset(st, &ct);
			unsigned k;

			printf("counter-reset=t%u [", (unsigned) cv);
			for (k = 0; ct != NULL && ct[k].name != NULL; k++)
				printf("%s%.*s=%d", k ? " " : "",
					(int) lwc_string_length(ct[k].name),
					lwc_string_data(ct[k].name),
					FIXTOINT(ct[k].value));
			printf("]\n");

			ct = NULL;
			cv = css_computed_counter_increment(st, &ct);
			printf("counter-increment=t%u [", (unsigned) cv);
			for (k = 0; ct != NULL && ct[k].name != NULL; k++)
				printf("%s%.*s=%d", k ? " " : "",
					(int) lwc_string_length(ct[k].name),
					lwc_string_data(ct[k].name),
					FIXTOINT(ct[k].value));
			printf("]\n");
		}

		/* Track lists are pointer-valued, so a dump of the computed
		 * style never shows them -- and the number of tracks is the
		 * whole answer when a grid comes out the wrong width. */
		{
			const css_computed_grid_track *tr = NULL;
			uint8_t gt = css_computed_grid_template_columns(st, &tr);
			unsigned k = 0;

			printf("grid-template-columns=t%u [", (unsigned) gt);
			while (tr != NULL &&
				tr[k].min_type != CSS_GRID_TRACK_END) {
				printf("%s%u/%u", k ? " " : "",
					(unsigned) tr[k].min_type,
					(unsigned) tr[k].max_type);
				if (tr[k].max_type == CSS_GRID_TRACK_FR ||
					tr[k].max_type == CSS_GRID_TRACK_LENGTH)
					printf(":%d", FIXTOINT(tr[k].max_value));
				k++;
			}
			printf("] tracks=%u\n", k);
		}

		printf("text-align=%d justify-content=%d (ta: 2=left 4=center 6=start/default 10=end)\n",
			css_computed_text_align(st),
			css_computed_justify_content(st));

		ty = css_computed_width(st, &len, &unit);
		printf("width=t%d %d u%d", ty, FIXTOINT(len), unit);
		ty = css_computed_max_width(st, &len, &unit);
		printf("  max-width=t%d %d u%d", ty, FIXTOINT(len), unit);
		ty = css_computed_min_width(st, &len, &unit);
		printf("  min-width=t%d %d u%d\n", ty, FIXTOINT(len), unit);

		ty = css_computed_height(st, &len, &unit);
		printf("height=t%d %d u%d", ty, FIXTOINT(len), unit);
		ty = css_computed_max_height(st, &len, &unit);
		printf("  max-height=t%d %d u%d", ty, FIXTOINT(len), unit);
		ty = css_computed_min_height(st, &len, &unit);
		printf("  min-height=t%d %d u%d\n", ty, FIXTOINT(len), unit);

		css_computed_color(st, &fg);
		printf("color=%08x\n", (unsigned) fg);
	}

	css_computed_background_color(st, &col);
	t = css_computed_background_image(st, &url);
	idx = css_computed_background_gradient(st);

	printf("bg-color=%08x img-type=%d img=%s gradient=%u\n",
		(unsigned) col, t,
		(t == CSS_BACKGROUND_IMAGE_IMAGE && url != NULL) ?
			lwc_string_data(url) : "none", idx);

	{
		css_fixed hl = 0, vl = 0;
		css_unit hu = CSS_UNIT_PX, vu = CSS_UNIT_PX;
		uint8_t bpt = css_computed_background_position(st,
				&hl, &hu, &vl, &vu);
		printf("bg-position type=%d h=%d u%d v=%d u%d\n", bpt,
			FIXTOINT(hl), hu, FIXTOINT(vl), vu);
	}

	if (idx != 0 && css_gradient_get(idx, &g) == CSS_OK) {
		unsigned k;

		printf("  kind=%d side=%s stops=%u [", g->kind,
			sidename(g->side), g->n_stops);
		for (k = 0; k < g->n_stops; k++)
			printf("%s%08x@%d", k ? " " : "",
				(unsigned) g->stops[k].color,
				g->stops[k].has_position ?
					FIXTOINT(g->stops[k].position) : -1);
		printf("]\n");
	}

	return 0;
}
