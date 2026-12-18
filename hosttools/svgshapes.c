/* Host harness: parse an SVG with libsvgtiny and dump the shape list --
 * fill/stroke colour, the alpha each carries, and for text shapes the used
 * font size and anchor.
 *
 * Exists because shields.io badges (the README build/licence pills on
 * git.kolibrios.org) rendered as a flat grey slab with unreadable specks of
 * text, and every candidate explanation -- dropped gradient stop, unparsed
 * `font-size`, the `transform="scale(.1)"` the labels sit in -- lives in the
 * parser, where a ColibriOS boot tells you nothing. Run it on the badge and
 * read the numbers:
 *
 *   ./build-svgshapes.sh && ./svgshapes.exe badge.svg
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include <svgtiny.h>

/* The bundled tcc's msvcrt import library has no single-precision math, and
 * the mingw header's x87 inlines for them do not compile under tcc (see
 * build-svgshapes.sh). Supply the three svgtiny calls. */
float fabsf(float x) { return x < 0 ? -x : x; }
float ceilf(float x) { return (float) ceil(x); }
float sqrtf(float x) { return (float) sqrt(x); }
float floorf(float x) { return (float) floor(x); }
float fmodf(float x, float y) { return (float) fmod(x, y); }
void nsk_log(const char *s) { fputs(s, stderr); }

static char *readall(const char *p, size_t *len)
{
	FILE *f = fopen(p, "rb");
	long sz;
	char *b;

	if (f == NULL)
		return NULL;
	fseek(f, 0, SEEK_END);
	sz = ftell(f);
	fseek(f, 0, SEEK_SET);
	b = malloc(sz + 1);
	if (b == NULL) {
		fclose(f);
		return NULL;
	}
	if (fread(b, 1, sz, f) != (size_t) sz) {
		free(b);
		fclose(f);
		return NULL;
	}
	b[sz] = '\0';
	fclose(f);
	*len = sz;
	return b;
}

static const char *anchor_name(unsigned char a)
{
	switch (a) {
	case SVGTINY_TEXT_ANCHOR_MIDDLE:	return "middle";
	case SVGTINY_TEXT_ANCHOR_END:		return "end";
	default:				return "start";
	}
}

int main(int argc, char **argv)
{
	struct svgtiny_diagram *diagram;
	char *src;
	size_t len;
	svgtiny_code code;
	unsigned int i, j;
	int w = 500, h = 500;

	if (argc < 2) {
		printf("usage: svgshapes <file.svg> [width height]\n");
		return 1;
	}
	if (argc >= 4) {
		w = atoi(argv[2]);
		h = atoi(argv[3]);
	}

	src = readall(argv[1], &len);
	if (src == NULL) {
		printf("cannot read %s\n", argv[1]);
		return 1;
	}

	diagram = svgtiny_create();
	if (diagram == NULL) {
		printf("svgtiny_create failed\n");
		return 1;
	}

	code = svgtiny_parse(diagram, src, len, argv[1], w, h);
	printf("parse code=%d intrinsic=%dx%d shapes=%u\n",
			(int) code, diagram->width, diagram->height,
			diagram->shape_count);
	printf("nointr=%d noratio=%d
",
			(int) diagram->no_intrinsic_dims,
			(int) diagram->no_intrinsic_ratio);

	for (i = 0; i != diagram->shape_count; i++) {
		struct svgtiny_shape *s = &diagram->shape[i];

		printf("  [%2u] ", i);
		if (s->text != NULL) {
			printf("TEXT '%s' at %.1f,%.1f size=%.2f anchor=%s ",
					s->text, s->text_x, s->text_y,
					s->font_size, anchor_name(s->text_anchor));
		} else {
			float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
			unsigned int j;

			/* The point stream is opcode-tagged; skip the opcode
			 * and read the x,y pairs that follow it. */
			for (j = 0; j < s->path_length; ) {
				unsigned int n;

				switch ((int) s->path[j]) {
				case svgtiny_PATH_MOVE: n = 1; break;
				case svgtiny_PATH_LINE: n = 1; break;
				case svgtiny_PATH_BEZIER: n = 3; break;
				default: n = 0; break;
				}
				j++;
				for (; n > 0 && j + 1 < s->path_length + 1;
						n--, j += 2) {
					float px = s->path[j];
					float py = s->path[j + 1];

					if (px < x0) x0 = px;
					if (py < y0) y0 = py;
					if (px > x1) x1 = px;
					if (py > y1) y1 = py;
				}
			}

			static const char *caps[] = {"butt", "round", "square"};
			static const char *joins[] = {"miter", "round", "bevel"};

			printf("PATH len=%u rule=%s cap=%s join=%s "
					"bbox=%.1f,%.1f..%.1f,%.1f ",
					s->path_length,
					s->fill_even_odd ? "evenodd" :
							   "nonzero",
					caps[s->stroke_linecap % 3],
					joins[s->stroke_linejoin % 3],
					x0, y0, x1, y1);
		}
		if (s->fill == svgtiny_TRANSPARENT)
			printf("fill=none ");
		else
			printf("fill=%06x/a%u ", (unsigned) s->fill,
					s->fill_opacity);
		if (s->stroke == svgtiny_TRANSPARENT)
			printf("stroke=none");
		else
			printf("stroke=%06x/a%u w%d", (unsigned) s->stroke,
					s->stroke_opacity, s->stroke_width);
		if (s->fill_image >= 0 &&
				(unsigned) s->fill_image < diagram->image_count) {
			const char *h = diagram->image[s->fill_image].href;

			printf(" image#%d at %.1f,%.1f %.1fx%.1f href=%.40s%s",
					s->fill_image,
					s->image_x, s->image_y,
					s->image_width, s->image_height,
					h, strlen(h) > 40 ? "..." : "");
		}
		{
			static const char *kind[] = {"lin", "rad"};
			static const char *spread[] = {"pad", "reflect",
					"repeat"};
			int which;

			for (which = 0; which < 2; which++) {
				int gi = which == 0 ? s->fill_gradient :
						s->stroke_gradient;
				struct svgtiny_gradient *g;
				unsigned int k;

				if (gi < 0)
					continue;
				g = &diagram->gradient[gi];
				printf(" %sgrad#%d=%s/%s ",
						which == 0 ? "" : "stroke",
						gi, kind[g->type % 2],
						spread[g->spread % 3]);
				if (g->type == SVGTINY_GRADIENT_RADIAL)
					printf("c=%.1f,%.1f r=%.1f f=%.1f,%.1f",
							g->x0, g->y0, g->r,
							g->x1, g->y1);
				else
					printf("%.1f,%.1f..%.1f,%.1f",
							g->x0, g->y0,
							g->x1, g->y1);
				printf(" m=[%.3g %.3g %.3g %.3g %.3g %.3g]",
						g->transform[0], g->transform[1],
						g->transform[2], g->transform[3],
						g->transform[4], g->transform[5]);
				for (k = 0; k < g->stop_count; k++)
					printf(" %.2f:%06x/a%u",
							g->stop[k].offset,
							(unsigned) g->stop[k].color,
							g->stop[k].alpha);
			}
		}
		if (s->stroke_dash_count > 0) {
			unsigned int j;

			printf(" dash=");
			for (j = 0; j < s->stroke_dash_count; j++)
				printf("%s%.2f", j ? "," : "",
						s->stroke_dash[j]);
			printf("+%.2f", s->stroke_dash_offset);
		}
		for (j = 0; j < s->clip_count; j++) {
			const struct svgtiny_clip *cl =
					&diagram->clip[s->clip_idx[j]];
			float cx0 = 1e30f, cy0 = 1e30f;
			float cx1 = -1e30f, cy1 = -1e30f;
			unsigned int k;

			for (k = 0; k < cl->path_length; ) {
				unsigned int n;

				switch ((int) cl->path[k]) {
				case svgtiny_PATH_MOVE: n = 1; break;
				case svgtiny_PATH_LINE: n = 1; break;
				case svgtiny_PATH_BEZIER: n = 3; break;
				default: n = 0; break;
				}
				k++;
				for (; n > 0; n--, k += 2) {
					if (cl->path[k] < cx0) cx0 = cl->path[k];
					if (cl->path[k] > cx1) cx1 = cl->path[k];
					if (cl->path[k+1] < cy0) cy0 = cl->path[k+1];
					if (cl->path[k+1] > cy1) cy1 = cl->path[k+1];
				}
			}
			printf(" %s[%u]=%.1f,%.1f..%.1f,%.1f/%s",
					cl->subtract ? "clipout" : "clip",
					s->clip_idx[j], cx0, cy0, cx1, cy1,
					cl->even_odd ? "evenodd" : "nonzero");
		}
		printf("\n");
	}

	svgtiny_free(diagram);
	free(src);
	return 0;
}
