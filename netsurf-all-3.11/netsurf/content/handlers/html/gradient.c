/*
 * Copyright 2026 NetSurf KolibriOS port
 *
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * Minimal CSS linear-gradient() support -- see gradient.h for the rationale.
 */

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <math.h>

#include "utils/errors.h"
#include "utils/log.h"
#include "utils/nsoption.h"
#include "utils/talloc.h"
#include "netsurf/types.h"
#include "netsurf/plotters.h"
#include "netsurf/plot_style.h"

#include <libcss/gradient.h>

#include "css/customprops.h"
#include "html/gradient.h"

/* Pre-blend a translucent NetSurf colour over an opaque one (defined in
 * redraw.c). NetSurf colours are 0xAABBGGRR with an *inverse* alpha byte. */
extern colour nsk_blend_bg(colour fg, colour bg);

#define NSK_GRAD_MAX_STOPS 8

enum nsk_grad_dir {
	NSK_DIR_BOTTOM = 0,	/* to bottom (default) / 180deg */
	NSK_DIR_TOP,		/* to top / 0deg */
	NSK_DIR_RIGHT,		/* to right / 90deg */
	NSK_DIR_LEFT,		/* to left / 270deg */
	/* Last resort: a gradient whose direction could not be worked out at
	 * all. Filled flat with the first stop rather than dropped, because a
	 * missing background is worse than an approximate one. */
	NSK_DIR_FLAT,
	/* Off-axis: `angle` holds the CSS angle in degrees (0 = to top,
	 * clockwise), and the renderer walks the real gradient line.
	 *
	 * These used to be NSK_DIR_FLAT as well, which meant a whole box
	 * flooded with the FIRST stop's colour. For an opaque banner that is
	 * merely inexact, but for a scrim it is a disaster: bing.com darkens
	 * its masthead with `.topLeft/.topRight { linear-gradient(to left
	 * bottom, rgba(0,0,0,.5) -20%, rgba(0,0,0,0) 30%) }`, and two boxes
	 * flat-filled at 50% black turned the top of the page into a solid
	 * black band instead of a fade. */
	NSK_DIR_ANGLE,
	/* `to <corner>`: dir_arg is one of NSK_CORNER_*. The angle depends on
	 * the box's aspect ratio (CSS Images 3 "magic corner"), so it can only
	 * be resolved at paint time. */
	NSK_DIR_CORNER,
	/* A real radial: `dir_arg` and `angle` hold the centre as percentages
	 * of the box (x and y). The ramp runs outwards in every direction, so
	 * unlike every other member the colour at a point is not a function of
	 * one axis.
	 *
	 * radial-gradient() used to be flattened onto the diagonal to the
	 * farthest corner. That is fine for a scrim, but it is wrong for the
	 * idiom radials are actually used for -- a soft glow whose last stop
	 * is the container's own background colour, so that the blob has no
	 * edge. Along one diagonal the ramp reaches that last colour at ONE
	 * corner and nowhere else, so the box painted as a hard-edged
	 * rectangle sitting on the container: shopify.com's product cards each
	 * carry two or three `bg-[radial-gradient(#1c4e50,...,#061a1c)]`
	 * glows, and every one of them read as a slab. */
	NSK_DIR_RADIAL
};

enum nsk_grad_corner {
	NSK_CORNER_TL = 0,
	NSK_CORNER_TR,
	NSK_CORNER_BL,
	NSK_CORNER_BR
};

enum nsk_pos_kind {
	NSK_POS_NONE = 0,
	NSK_POS_PCT,
	NSK_POS_PX
};

struct nsk_stop {
	uint8_t r, g, b, a;	/* a: 255 = opaque */
	uint8_t kind;		/* enum nsk_pos_kind */
	int32_t pos;		/* percent or CSS px; MAY BE NEGATIVE --
				 * `rgba(0,0,0,.5) -20%` starts the ramp
				 * off the near end of the gradient line, so
				 * clamping it to 0 makes the visible end
				 * darker than the author asked for */
};

struct nsk_gradient {
	uint8_t dir;
	uint8_t nstops;
	uint8_t dir_arg;	/* enum nsk_grad_corner, for NSK_DIR_CORNER */
	int16_t angle;		/* CSS degrees, for NSK_DIR_ANGLE */
	struct nsk_stop stops[NSK_GRAD_MAX_STOPS];

	/* Resolved colour ramp; see nsk_lut(). Rebuilt when the key changes,
	 * NULL until the gradient is first painted. */
	colour *lut;
	int lut_key_l;
	float lut_key_scale;
	uint8_t lut_sq;
};

/* ------------------------------------------------------------------ */
/* small helpers                                                       */
/* ------------------------------------------------------------------ */

static int nsk_hexval(int c)
{
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

/* growable byte buffer */
struct nsk_buf {
	char *data;
	size_t len;
	size_t cap;
	int oom;
};

static void nsk_buf_add(struct nsk_buf *b, const char *s, size_t n)
{
	if (b->oom)
		return;
	if (b->len + n + 1 > b->cap) {
		size_t nc = b->cap ? b->cap * 2 : 256;
		char *nd;
		while (nc < b->len + n + 1)
			nc *= 2;
		nd = realloc(b->data, nc);
		if (nd == NULL) {
			b->oom = 1;
			return;
		}
		b->data = nd;
		b->cap = nc;
	}
	memcpy(b->data + b->len, s, n);
	b->len += n;
	b->data[b->len] = '\0';
}

/* ------------------------------------------------------------------ */
/* colour parsing                                                      */
/* ------------------------------------------------------------------ */

struct nsk_named { const char *name; uint8_t r, g, b, a; };

static const struct nsk_named nsk_named_colours[] = {
	{ "transparent", 0,   0,   0,   0   },
	{ "black",       0,   0,   0,   255 },
	{ "white",       255, 255, 255, 255 },
	{ "red",         255, 0,   0,   255 },
	{ "green",       0,   128, 0,   255 },
	{ "blue",        0,   0,   255, 255 },
	{ "gray",        128, 128, 128, 255 },
	{ "grey",        128, 128, 128, 255 },
	{ "silver",      192, 192, 192, 255 },
};

/* Parse an integer (optionally with a trailing '%'); returns bytes consumed. */
static size_t nsk_parse_num(const char *s, size_t n, double *out, int *is_pct)
{
	size_t i = 0;
	double v = 0.0, frac = 0.0, scale = 1.0;
	int seen = 0, neg = 0;

	*is_pct = 0;

	/* A sign is legal on both things this parses: the angle
	 * (`linear-gradient(-40deg, ...)`, sublimetext.com's masthead) and a
	 * stop position. Without it the angle branch found no number at all,
	 * so the whole declaration was rejected as an unparseable colour stop
	 * -- not, as it looked, by the axis-alignment check further down. */
	if (i < n && (s[i] == '+' || s[i] == '-')) {
		neg = (s[i] == '-');
		i++;
	}

	while (i < n && s[i] >= '0' && s[i] <= '9') {
		v = v * 10 + (s[i] - '0');
		i++; seen = 1;
	}
	if (i < n && s[i] == '.') {
		i++;
		while (i < n && s[i] >= '0' && s[i] <= '9') {
			scale *= 0.1;
			frac += (s[i] - '0') * scale;
			i++; seen = 1;
		}
	}
	if (!seen)
		return 0;
	if (i < n && s[i] == '%') {
		*is_pct = 1;
		i++;
	}
	*out = neg ? -(v + frac) : (v + frac);
	return i;
}

/* Parse a single colour token. Returns bytes consumed, 0 on failure. */
static size_t nsk_parse_colour(const char *s, size_t n, struct nsk_stop *st)
{
	size_t i;

	/* skip leading spaces */
	i = 0;
	while (i < n && isspace((unsigned char)s[i])) i++;
	s += i; n -= i;

	if (n == 0)
		return 0;

	if (s[0] == '#') {
		size_t h = 1;
		int d[8], nd = 0;
		while (h < n && nd < 8) {
			int v = nsk_hexval((unsigned char)s[h]);
			if (v < 0) break;
			d[nd++] = v;
			h++;
		}
		if (nd == 3 || nd == 4) {
			st->r = d[0] * 17;
			st->g = d[1] * 17;
			st->b = d[2] * 17;
			st->a = (nd == 4) ? d[3] * 17 : 255;
		} else if (nd == 6 || nd == 8) {
			st->r = d[0] * 16 + d[1];
			st->g = d[2] * 16 + d[3];
			st->b = d[4] * 16 + d[5];
			st->a = (nd == 8) ? d[6] * 16 + d[7] : 255;
		} else {
			return 0;
		}
		return i + h;
	}

	/* rgb( ) / rgba( ) */
	if ((n >= 4 && strncasecmp(s, "rgb(", 4) == 0) ||
	    (n >= 5 && strncasecmp(s, "rgba(", 5) == 0)) {
		size_t j = (s[3] == '(') ? 4 : 5;
		double comp[4] = { 0, 0, 0, 1.0 };
		int nc = 0;
		while (j < n && s[j] != ')' && nc < 4) {
			double v; int pct;
			size_t used;
			while (j < n && (isspace((unsigned char)s[j]) ||
					s[j] == ',' || s[j] == '/')) j++;
			used = nsk_parse_num(s + j, n - j, &v, &pct);
			if (used == 0)
				break;
			j += used;
			if (nc == 3) {
				/* alpha: 0..1, or 0..100% */
				comp[3] = pct ? v / 100.0 : v;
			} else {
				comp[nc] = pct ? v * 255.0 / 100.0 : v;
			}
			nc++;
		}
		while (j < n && s[j] != ')') j++;
		if (j < n && s[j] == ')') j++;
		if (nc < 3)
			return 0;
		st->r = comp[0] < 0 ? 0 : comp[0] > 255 ? 255 : (uint8_t)comp[0];
		st->g = comp[1] < 0 ? 0 : comp[1] > 255 ? 255 : (uint8_t)comp[1];
		st->b = comp[2] < 0 ? 0 : comp[2] > 255 ? 255 : (uint8_t)comp[2];
		st->a = comp[3] <= 0 ? 0 : comp[3] >= 1.0 ? 255 :
				(uint8_t)(comp[3] * 255.0 + 0.5);
		return i + j;
	}

	/* named colour */
	{
		size_t w = 0;
		size_t k;
		while (w < n && (isalpha((unsigned char)s[w]))) w++;
		for (k = 0; k < sizeof(nsk_named_colours) /
				sizeof(nsk_named_colours[0]); k++) {
			const char *nm = nsk_named_colours[k].name;
			if (strlen(nm) == w &&
					strncasecmp(s, nm, w) == 0) {
				st->r = nsk_named_colours[k].r;
				st->g = nsk_named_colours[k].g;
				st->b = nsk_named_colours[k].b;
				st->a = nsk_named_colours[k].a;
				return i + w;
			}
		}
	}

	return 0;
}

/* ------------------------------------------------------------------ */
/* gradient text parsing                                               */
/* ------------------------------------------------------------------ */

static int nsk_parse_stops(const char *s, size_t n, size_t i,
		struct nsk_gradient *g);

/* Parse the interior of linear-gradient( ... ) (without the parens).
 * Returns 1 on success (axis-aligned, at least 2 stops). */
static int nsk_parse_gradient(const char *s, size_t n, struct nsk_gradient *g,
		int legacy)
{
	size_t i = 0;
	int have_dir = 0;

	memset(g, 0, sizeof(*g));
	g->dir = NSK_DIR_BOTTOM;

	/* leading whitespace */
	while (i < n && isspace((unsigned char)s[i])) i++;

	/* optional direction: "to <side>" or "<angle>deg" */
	if (i + 2 < n && strncasecmp(s + i, "to", 2) == 0 &&
			(i + 2 >= n || isspace((unsigned char)s[i + 2]))) {
		size_t j = i + 2;
		int vert = -1, horz = -1;
		while (j < n && s[j] != ',') {
			while (j < n && isspace((unsigned char)s[j])) j++;
			if (j >= n || s[j] == ',') break;
			if (strncasecmp(s + j, "bottom", 6) == 0) {
				if (vert >= 0) return 0;
				vert = NSK_DIR_BOTTOM;
				j += 6;
			} else if (strncasecmp(s + j, "top", 3) == 0) {
				if (vert >= 0) return 0;
				vert = NSK_DIR_TOP;
				j += 3;
			} else if (strncasecmp(s + j, "right", 5) == 0) {
				if (horz >= 0) return 0;
				horz = NSK_DIR_RIGHT;
				j += 5;
			} else if (strncasecmp(s + j, "left", 4) == 0) {
				if (horz >= 0) return 0;
				horz = NSK_DIR_LEFT;
				j += 4;
			} else {
				return 0; /* unknown token */
			}
		}
		if (vert < 0 && horz < 0)
			return 0;
		if (vert >= 0 && horz >= 0) {
			/* A corner: the gradient line's angle follows the box
			 * aspect ratio, so only the corner is recorded here. */
			g->dir = NSK_DIR_CORNER;
			if (vert == NSK_DIR_TOP) {
				g->dir_arg = (horz == NSK_DIR_LEFT) ?
					NSK_CORNER_TL : NSK_CORNER_TR;
			} else {
				g->dir_arg = (horz == NSK_DIR_LEFT) ?
					NSK_CORNER_BL : NSK_CORNER_BR;
			}
		} else {
			g->dir = (uint8_t)(vert >= 0 ? vert : horz);
		}
		have_dir = 1;
		i = j;
	} else {
		/* maybe an angle */
		double v; int pct;
		size_t used = nsk_parse_num(s + i, n - i, &v, &pct);
		if (used > 0 && !pct) {
			size_t j = i + used;
			int ang = -1;
			if (j + 3 <= n && strncasecmp(s + j, "deg", 3) == 0) {
				j += 3;
				ang = ((int)v % 360 + 360) % 360;
			} else if (j + 4 <= n &&
					strncasecmp(s + j, "turn", 4) == 0) {
				j += 4;
				ang = ((int)(v * 360) % 360 + 360) % 360;
			}
			if (ang < 0)
				return 0;
			/* The prefixed syntax measures the angle the other
			 * way round: 0deg points RIGHT and the angle grows
			 * anticlockwise, where the standard 0deg points up
			 * and grows clockwise. */
			if (legacy)
				ang = ((90 - ang) % 360 + 360) % 360;
			switch (ang) {
			case 0:   g->dir = NSK_DIR_TOP;    break;
			case 90:  g->dir = NSK_DIR_RIGHT;  break;
			case 180: g->dir = NSK_DIR_BOTTOM; break;
			case 270: g->dir = NSK_DIR_LEFT;   break;
			default:
				g->dir = NSK_DIR_ANGLE;
				g->angle = (int16_t) ang;
				break;
			}
			have_dir = 1;
			i = j;
		}
	}

	/* Legacy side keyword with no `to`: the prefixed syntax names the
	 * side the gradient starts FROM, so it is the opposite of the
	 * standard one. slashdot.org's pager buttons are
	 * `linear-gradient(bottom, #014444 37%, #026666 71%)` -- invalid
	 * unprefixed, but the same declaration follows four more times with
	 * vendor prefixes, and every engine draws the -webkit- one. Without
	 * this the whole set was dropped and the buttons came out flat. */
	if (!have_dir) {
		size_t j = i;
		int vert = -1, horz = -1;

		while (j < n && s[j] != ',') {
			while (j < n && isspace((unsigned char)s[j])) j++;
			if (j >= n || s[j] == ',') break;
			if (strncasecmp(s + j, "bottom", 6) == 0 &&
					vert < 0) {
				vert = NSK_DIR_TOP;	/* from bottom */
				j += 6;
			} else if (strncasecmp(s + j, "top", 3) == 0 &&
					vert < 0) {
				vert = NSK_DIR_BOTTOM;
				j += 3;
			} else if (strncasecmp(s + j, "right", 5) == 0 &&
					horz < 0) {
				horz = NSK_DIR_LEFT;
				j += 5;
			} else if (strncasecmp(s + j, "left", 4) == 0 &&
					horz < 0) {
				horz = NSK_DIR_RIGHT;
				j += 4;
			} else {
				vert = horz = -1;	/* not a direction */
				break;
			}
		}

		if (vert >= 0 || horz >= 0) {
			if (vert >= 0 && horz >= 0) {
				g->dir = NSK_DIR_CORNER;
				if (vert == NSK_DIR_TOP) {
					g->dir_arg = (horz == NSK_DIR_LEFT) ?
						NSK_CORNER_TL : NSK_CORNER_TR;
				} else {
					g->dir_arg = (horz == NSK_DIR_LEFT) ?
						NSK_CORNER_BL : NSK_CORNER_BR;
				}
			} else {
				g->dir = (uint8_t)(vert >= 0 ? vert : horz);
			}
			have_dir = 1;
			i = j;
		}
	}

	/* skip the comma after the direction */
	if (have_dir) {
		while (i < n && isspace((unsigned char)s[i])) i++;
		if (i < n && s[i] == ',')
			i++;
	}

	return nsk_parse_stops(s, n, i, g);
}

/* The colour-stop list, comma-separated at top level, appended to \a g from
 * offset \a i. Shared with radial-gradient(), whose stops read the same way;
 * only what the positions MEAN differs (distance from the centre rather than
 * along a line), and that is the caller's problem. */
static int nsk_parse_stops(const char *s, size_t n, size_t i,
		struct nsk_gradient *g)
{
	while (i < n && g->nstops < NSK_GRAD_MAX_STOPS) {
		size_t seg_start, seg_end;
		int depth = 0;
		struct nsk_stop st;
		size_t used, p;

		while (i < n && isspace((unsigned char)s[i])) i++;
		if (i >= n) break;

		/* find end of this stop segment (top-level comma) */
		seg_start = i;
		while (i < n) {
			if (s[i] == '(') depth++;
			else if (s[i] == ')') { if (depth > 0) depth--; }
			else if (s[i] == ',' && depth == 0) break;
			i++;
		}
		seg_end = i;
		if (i < n && s[i] == ',') i++;

		/* parse colour */
		memset(&st, 0, sizeof(st));
		used = nsk_parse_colour(s + seg_start, seg_end - seg_start, &st);
		if (used == 0)
			return 0;

		/* optional position after the colour */
		p = seg_start + used;
		while (p < seg_end && isspace((unsigned char)s[p])) p++;
		if (p < seg_end) {
			double v; int pct;
			size_t un = nsk_parse_num(s + p, seg_end - p, &v, &pct);
			if (un > 0) {
				size_t q = p + un;
				if (pct) {
					st.kind = NSK_POS_PCT;
					st.pos = (int32_t)(v + 0.5);
				} else if (q + 2 <= seg_end &&
					strncasecmp(s + q, "px", 2) == 0) {
					st.kind = NSK_POS_PX;
					st.pos = (int32_t)(v + 0.5);
				} else if (v == 0.0) {
					st.kind = NSK_POS_PX;
					st.pos = 0;
				}
				/* other units: ignore position */
			}
		}

		g->stops[g->nstops++] = st;
	}

	return (g->nstops >= 2) ? 1 : 0;
}

/* ------------------------------------------------------------------ */
/* radial-gradient(): flattened onto the linear renderer               */
/* ------------------------------------------------------------------ */

/* The renderer paints strips along one axis (see gradient.h), so a radial
 * fill is not something it can express. What a radial layer contributes to
 * the LOOK of a box, though, is a wash of colour at a point, and a stack of
 * them -- the "mesh gradient" idiom -- reads from a distance as one diagonal
 * wash. So each layer is reduced to (colour, centre) and the stack to a
 * two-stop `to bottom right` gradient between the two halves' average
 * colours. Averaging is what keeps it honest: fitting one stop per layer
 * gives each blob a band of its own, and brave.com's near-white blob then
 * landed between the indigo and the amber one and drew a white stripe across
 * the card.
 *
 * That mesh IS the background of brave.com's comparison cards:
 *
 *   --gradient-peachy: radial-gradient(at 2% 78%, #b8b7e1 0px, transparent 50%),
 *                      radial-gradient(at 50% 7%, #f4c071 0px, transparent 50%),
 *                      ... four more
 *
 * and libcss failed it twice over -- the function is unknown to it AND
 * background-image takes ONE url, so the comma list would have been dropped
 * as well. The cards painted nothing at all. */

/* How many layers of a background-image list are read. Well past what any
 * real stack uses; the cap is only here so the walk cannot run away. */
#define NSK_GRAD_MAX_LAYERS 12

struct nsk_layer { int kind; size_t arg, arglen; };

/* var() expansion of one layer's argument list; defined with the rewrite pass
 * below, which is the other caller. */
static const char *nsk_expand_arg(const char *arg, size_t *arglen,
		char **owned);

/* `... at <position>` -> the centre, in percent. Anything that would need the
 * box to resolve (a length, calc()) leaves that axis at the centre. */
static void nsk_parse_at(const char *s, size_t n, int *px, int *py)
{
	static const struct { const char *kw; int val, axis; } pos[] = {
		{ "center", 50,  -1 }, { "left", 0,   0 }, { "right", 100, 0 },
		{ "top",    0,    1 }, { "bottom", 100, 1 }
	};
	const size_t npos = sizeof(pos) / sizeof(pos[0]);
	size_t i = 0;
	int got;

	*px = 50;
	*py = 50;

	while (i + 2 <= n &&
	       !((s[i] | 32) == 'a' && (s[i + 1] | 32) == 't' &&
		 (i == 0 || isspace((unsigned char) s[i - 1])) &&
		 (i + 2 == n || isspace((unsigned char) s[i + 2]))))
		i++;
	if (i + 2 > n)
		return;
	i += 2;

	for (got = 0; got < 2 && i < n; got++) {
		int val, axis = -1;
		size_t k;

		while (i < n && isspace((unsigned char) s[i]))
			i++;
		for (k = 0; k < npos; k++) {
			size_t l = strlen(pos[k].kw);

			if (i + l <= n && strncasecmp(s + i, pos[k].kw, l) == 0)
				break;
		}
		if (k < npos) {
			val = pos[k].val;
			axis = pos[k].axis;
			i += strlen(pos[k].kw);
		} else {
			double v;
			int pct;
			size_t used = nsk_parse_num(s + i, n - i, &v, &pct);

			if (used == 0 || !pct)
				break;
			val = (int) (v < 0.0 ? 0.0 : v > 100.0 ? 100.0 : v + 0.5);
			i += used;
		}
		/* `at top 30%` names its axis; a bare percentage takes the
		 * horizontal one first, then the vertical. */
		if (axis == 1 || (axis < 0 && got == 1))
			*py = val;
		else
			*px = val;
	}
}

/* Parse the interior of radial-gradient( ... ): \a g takes the stop list and
 * the axis, \a px/\a py the centre. Returns 1 on success. */
static int nsk_parse_radial(const char *s, size_t n, struct nsk_gradient *g,
		int *px, int *py)
{
	size_t i = 0, seg;
	int depth = 0;
	struct nsk_stop probe;

	memset(g, 0, sizeof(*g));
	*px = 50;
	*py = 50;

	/* The first segment is either the shape/size/`at` prelude or already a
	 * colour stop. Telling those apart by keyword would mean listing every
	 * size keyword; asking whether it parses as a colour does not. */
	while (i < n) {
		if (s[i] == '(') depth++;
		else if (s[i] == ')') { if (depth > 0) depth--; }
		else if (s[i] == ',' && depth == 0) break;
		i++;
	}
	seg = i;

	memset(&probe, 0, sizeof(probe));
	if (nsk_parse_colour(s, seg, &probe) != 0) {
		i = 0;			/* no prelude: the stops start at 0 */
	} else {
		nsk_parse_at(s, seg, px, py);
		i = (seg < n) ? seg + 1 : n;
	}

	/* Carry the centre through to the painter. dir_arg is a byte and the
	 * centre is a percentage, so `at 120% 50%` (which is legal) clamps;
	 * the ellipse it names would be off the box anyway. */
	g->dir = NSK_DIR_RADIAL;
	g->dir_arg = (uint8_t) (*px < 0 ? 0 : *px > 255 ? 255 : *px);
	g->angle = (int16_t) *py;

	return nsk_parse_stops(s, n, i, g);
}

/* Flatten a stack of radial layers into one diagonal wash. */
static int nsk_mesh_wash(const char *src, const struct nsk_layer *ent, int n,
		struct nsk_gradient *g)
{
	unsigned sum[2][3];
	int cnt[2], e, half;

	memset(sum, 0, sizeof(sum));
	cnt[0] = cnt[1] = 0;

	for (e = 0; e < n; e++) {
		struct nsk_gradient tmp;
		char *owned;
		size_t alen = ent[e].arglen;
		const char *arg;
		int px, py, s;

		if (ent[e].kind != 2)
			continue;	/* no single place on the box */
		arg = nsk_expand_arg(src + ent[e].arg, &alen, &owned);
		s = nsk_parse_radial(arg, alen, &tmp, &px, &py);
		free(owned);
		if (!s)
			continue;

		/* The blob's colour is the first stop that is not
		 * see-through: the idiom writes `<colour> 0px, transparent
		 * 50%`, and the fade to transparent is what this drops. */
		for (s = 0; s < tmp.nstops && tmp.stops[s].a == 0; s++)
			;
		if (s == tmp.nstops)
			continue;

		half = ((px + py) / 2 >= 50);
		sum[half][0] += tmp.stops[s].r;
		sum[half][1] += tmp.stops[s].g;
		sum[half][2] += tmp.stops[s].b;
		cnt[half]++;
	}

	if (cnt[0] + cnt[1] == 0)
		return 0;
	if (cnt[0] == 0 || cnt[1] == 0) {
		/* everything on one side of the box: a flat wash */
		half = (cnt[0] != 0) ? 0 : 1;
		memcpy(sum[!half], sum[half], sizeof(sum[0]));
		cnt[!half] = cnt[half];
	}

	memset(g, 0, sizeof(*g));
	g->dir = NSK_DIR_CORNER;
	g->dir_arg = NSK_CORNER_BR;
	g->nstops = 2;
	for (e = 0; e < 2; e++) {
		g->stops[e].r = (uint8_t) (sum[e][0] / cnt[e]);
		g->stops[e].g = (uint8_t) (sum[e][1] / cnt[e]);
		g->stops[e].b = (uint8_t) (sum[e][2] / cnt[e]);
		g->stops[e].a = 255;
		g->stops[e].kind = NSK_POS_PCT;
		g->stops[e].pos = e * 100;
	}
	return 1;
}

/* ------------------------------------------------------------------ */
/* encode / decode to the x-grad: url                                  */
/* ------------------------------------------------------------------ */

/* Pack a gradient into "x-grad:<hex>" appended to the buffer. */
static void nsk_encode(struct nsk_buf *out, const struct nsk_gradient *g)
{
	static const char hx[] = "0123456789abcdef";
	uint8_t raw[5 + NSK_GRAD_MAX_STOPS * 7];
	size_t rn = 0, k;
	char hexbuf[8 + sizeof(raw) * 2];
	size_t hn = 0;
	int i;

	raw[rn++] = g->dir;
	raw[rn++] = g->nstops;
	raw[rn++] = g->dir_arg;
	raw[rn++] = (uint8_t)(g->angle & 0xff);
	raw[rn++] = (uint8_t)((g->angle >> 8) & 0xff);
	for (i = 0; i < g->nstops; i++) {
		const struct nsk_stop *st = &g->stops[i];
		/* Two's complement in 16 bits: positions are signed. */
		uint16_t pos = (uint16_t)(st->pos < -32768 ? -32768 :
				st->pos > 32767 ? 32767 : st->pos);
		raw[rn++] = st->r;
		raw[rn++] = st->g;
		raw[rn++] = st->b;
		raw[rn++] = st->a;
		raw[rn++] = st->kind;
		raw[rn++] = pos & 0xff;
		raw[rn++] = (pos >> 8) & 0xff;
	}

	memcpy(hexbuf, "x-grad:", 7);
	hn = 7;
	for (k = 0; k < rn; k++) {
		hexbuf[hn++] = hx[(raw[k] >> 4) & 0xf];
		hexbuf[hn++] = hx[raw[k] & 0xf];
	}
	nsk_buf_add(out, "url(\"", 5);
	nsk_buf_add(out, hexbuf, hn);
	nsk_buf_add(out, "\")", 2);
}

void *nsk_gradient_decode(const char *url, size_t len, void *tctx)
{
	struct nsk_gradient *g;
	const char *p;
	size_t remain, nbytes, i;
	uint8_t raw[5 + NSK_GRAD_MAX_STOPS * 7];

	if (len < 7 || strncmp(url, "x-grad:", 7) != 0)
		return NULL;
	p = url + 7;
	remain = len - 7;

	/* decode hex */
	nbytes = 0;
	for (i = 0; i + 1 < remain && nbytes < sizeof(raw); i += 2) {
		int hi = nsk_hexval((unsigned char)p[i]);
		int lo = nsk_hexval((unsigned char)p[i + 1]);
		if (hi < 0 || lo < 0)
			break;
		raw[nbytes++] = (uint8_t)((hi << 4) | lo);
	}
	if (nbytes < 5)
		return NULL;

	g = talloc_zero(tctx, struct nsk_gradient);
	if (g == NULL)
		return NULL;

	g->dir = raw[0];
	g->nstops = raw[1];
	g->dir_arg = raw[2];
	g->angle = (int16_t)(uint16_t)(raw[3] | (raw[4] << 8));
	if (g->nstops < 2 || g->nstops > NSK_GRAD_MAX_STOPS)
		return NULL;
	if ((size_t)(5 + g->nstops * 7) > nbytes)
		return NULL;
	for (i = 0; i < g->nstops; i++) {
		const uint8_t *b = raw + 5 + i * 7;
		g->stops[i].r = b[0];
		g->stops[i].g = b[1];
		g->stops[i].b = b[2];
		g->stops[i].a = b[3];
		g->stops[i].kind = b[4];
		g->stops[i].pos = (int16_t)(uint16_t)(b[5] | (b[6] << 8));
	}
	return g;
}

/* exported interface documented in html/gradient.h */
void *nsk_gradient_from_css(const css_gradient *cg, void *tctx)
{
	struct nsk_gradient *g;
	uint32_t i;
	uint8_t n = 0;

	if (cg == NULL || cg->kind != CSS_GRADIENT_LINEAR || cg->n_stops < 2)
		return NULL;

	g = talloc_zero(tctx, struct nsk_gradient);
	if (g == NULL)
		return NULL;

	switch (cg->side) {
	case CSS_GRADIENT_SIDE_TOP:	g->dir = NSK_DIR_TOP;	 break;
	case CSS_GRADIENT_SIDE_BOTTOM:	g->dir = NSK_DIR_BOTTOM; break;
	case CSS_GRADIENT_SIDE_LEFT:	g->dir = NSK_DIR_LEFT;	 break;
	case CSS_GRADIENT_SIDE_RIGHT:	g->dir = NSK_DIR_RIGHT;	 break;
	case CSS_GRADIENT_SIDE_TOP_LEFT:
		g->dir = NSK_DIR_CORNER; g->dir_arg = NSK_CORNER_TL; break;
	case CSS_GRADIENT_SIDE_TOP_RIGHT:
		g->dir = NSK_DIR_CORNER; g->dir_arg = NSK_CORNER_TR; break;
	case CSS_GRADIENT_SIDE_BOTTOM_LEFT:
		g->dir = NSK_DIR_CORNER; g->dir_arg = NSK_CORNER_BL; break;
	case CSS_GRADIENT_SIDE_BOTTOM_RIGHT:
		g->dir = NSK_DIR_CORNER; g->dir_arg = NSK_CORNER_BR; break;
	case CSS_GRADIENT_SIDE_NONE:
	default:
		g->dir = NSK_DIR_ANGLE;
		g->angle = (int16_t) FIXTOINT(cg->angle);
		break;
	}

	for (i = 0; i < cg->n_stops && n < NSK_GRAD_MAX_STOPS; i++) {
		const css_gradient_stop *s = &cg->stops[i];

		/* Colour hints carry no colour; the strip renderer has no
		 * use for one and skipping it leaves the ramp intact. */
		if (s->is_hint)
			continue;

		/* css_color is 0xAARRGGBB, alpha 255 = opaque -- the same
		 * sense the strip renderer wants. */
		g->stops[n].a = (s->color >> 24) & 0xff;
		g->stops[n].r = (s->color >> 16) & 0xff;
		g->stops[n].g = (s->color >> 8) & 0xff;
		g->stops[n].b = s->color & 0xff;

		if (s->has_position == false) {
			g->stops[n].kind = NSK_POS_NONE;
		} else if (s->unit == CSS_UNIT_PCT) {
			g->stops[n].kind = NSK_POS_PCT;
			g->stops[n].pos = FIXTOINT(s->position);
		} else if (s->unit == CSS_UNIT_PX) {
			g->stops[n].kind = NSK_POS_PX;
			g->stops[n].pos = FIXTOINT(s->position);
		} else {
			/* em/rem/vw positions would need the element's font
			 * and viewport here; an unpositioned stop spreads
			 * evenly, which is closer than dropping the ramp. */
			g->stops[n].kind = NSK_POS_NONE;
		}
		n++;
	}

	if (n < 2)
		return NULL;

	g->nstops = n;

	return g;
}


/* exported interface documented in html/gradient.h */
void *nsk_gradient_vertical(unsigned int top, unsigned int bottom, void *tctx)
{
	struct nsk_gradient *g = talloc_zero(tctx, struct nsk_gradient);

	if (g == NULL)
		return NULL;

	g->dir = NSK_DIR_BOTTOM;
	g->nstops = 2;

	/* Arguments are 0xRRGGBB, the way a stylesheet would write them --
	 * NOT the 0xBBGGRR a plot style carries. */
	g->stops[0].r = (top >> 16) & 0xff;
	g->stops[0].g = (top >> 8) & 0xff;
	g->stops[0].b = top & 0xff;
	g->stops[0].a = 255;
	g->stops[0].kind = NSK_POS_NONE;

	g->stops[1].r = (bottom >> 16) & 0xff;
	g->stops[1].g = (bottom >> 8) & 0xff;
	g->stops[1].b = bottom & 0xff;
	g->stops[1].a = 255;
	g->stops[1].kind = NSK_POS_NONE;

	return g;
}


/* ------------------------------------------------------------------ */
/* the rewrite pass                                                    */
/* ------------------------------------------------------------------ */

/* Does [s, s+n) contain a var() reference? Cheap enough to run over every
 * gradient argument list: one pass, and it stops at the first 'v'/'V'. */
static int nsk_has_var(const char *s, size_t n)
{
	size_t i;

	if (n < 4)
		return 0;
	for (i = 0; i + 4 <= n; i++) {
		if ((s[i] == 'v' || s[i] == 'V') &&
				strncasecmp(s + i, "var(", 4) == 0)
			return 1;
	}
	return 0;
}

/* Length of the vendor prefix immediately before offset i, or 0.
 *
 * The prefixed spellings are not dead syntax to skip: they are usually the
 * ONLY spelling that parses, because the unprefixed line next to them is
 * from the pre-`to` era and every engine drops it. Rewriting the prefixed
 * one means the prefix has to come off the output too, or libcss sees
 * `-webkit-url(data:...)` and discards the declaration in turn. */
static size_t nsk_vendor_prefix_len(const char *src, size_t i)
{
	/* Lengths carried beside the strings: taken with strlen() in the loop
	 * they were four calls that the compiler cannot fold away through an
	 * array of pointers. */
	static const struct { const char *s; size_t n; } pfx[] = {
		{ "-webkit-", 8 }, { "-moz-", 5 },
		{ "-ms-", 4 },     { "-o-", 3 }
	};
	size_t k;

	for (k = 0; k < sizeof(pfx) / sizeof(pfx[0]); k++) {
		if (i >= pfx[k].n &&
				strncasecmp(src + i - pfx[k].n, pfx[k].s,
					pfx[k].n) == 0)
			return pfx[k].n;
	}

	return 0;
}

/* Skip a quoted string starting at s[i] (the quote). Returns index past it.
 *
 * A BACKSLASH-ESCAPED quote is a literal character, not the start of a string:
 * tailwind writes class selectors like
 * `.\[mask-image\:linear-gradient\(\#000_60\%\)\]`, and reading that `'` or
 * `"` as an opener ran the scan on to the next quote in some later
 * declaration -- skipping every gradient in between. brave.com's
 * `-webkit-mask-image:linear-gradient(...)` was lost exactly that way.
 * cp_skip_string() in customprops.c carries the same rule for the same
 * reason; this pass was the one place still doing it the naive way.
 *
 * Count the run of backslashes before the quote: an ODD number escapes it. */
static size_t nsk_skip_string(const char *s, size_t len, size_t i)
{
	char q;
	size_t bs = 0;

	while (bs < i && s[i - 1 - bs] == '\\')
		bs++;
	if ((bs & 1) != 0)
		return i + 1;

	q = s[i++];
	while (i < len && s[i] != q) {
		if (s[i] == '\\' && i + 1 < len)
			i++;
		i++;
	}
	if (i < len)
		i++;	/* consume closing quote */
	return i;
}

/* Try the rewrite at src[i], writing the replacement text into \a rep (which
 * is reset first).
 *
 * Returns the offset just past the consumed source, with *back set to the
 * vendor-prefix bytes the caller must drop from whatever it has already
 * emitted ahead of \a i. Returns 0 when there is no gradient here; *skip is
 * then the offset past a gradient that was read and declined, which a caller
 * walking one offset at a time must not scan into again -- a nested
 * linear-gradient() inside a declined one is not a rewrite this pass makes.
 */
/* Is src[i] the name of a gradient function this pass reads? Returns 1 for
 * linear-gradient(, 2 for radial-gradient(, 0 otherwise, and sets \a open to
 * the index of the '(' and \a repeating for the repeating- prefix. */
static int nsk_grad_fn(const char *src, size_t len, size_t i, size_t *open,
		int *repeating)
{
	int kind;

	if (i + 16 > len)
		return 0;
	if ((src[i] == 'l' || src[i] == 'L') &&
	    strncasecmp(src + i, "linear-gradient(", 16) == 0)
		kind = 1;
	else if ((src[i] == 'r' || src[i] == 'R') &&
	    strncasecmp(src + i, "radial-gradient(", 16) == 0)
		kind = 2;
	else
		return 0;

	*open = i + 15;
	*repeating = (i >= 10 &&
			strncasecmp(src + i - 10, "repeating-", 10) == 0);
	return kind;
}

/* Design systems name their gradient stops:
 * `linear-gradient(90deg, var(--Violet-violet-600, #5c32bf) 0%,
 *                         var(--Red-red-500, #e50914) 100%)`
 * (netflix.com's free-trial banner). libcss resolves var() itself, but only
 * for values it can represent -- it has no gradient value, so if the
 * references are left here the parse fails, the declaration stays a
 * linear-gradient() libcss discards, and the box falls back to the UA style.
 * Expand against the document palette, but only inside the argument list and
 * only when there is something to expand. The caller frees *owned. */
static const char *nsk_expand_arg(const char *arg, size_t *arglen, char **owned)
{
	*owned = NULL;
	if (nsk_has_var(arg, *arglen)) {
		size_t elen = 0;
		char *e = nscss_customprops_expand_value(arg, *arglen, &elen);

		if (e != NULL) {
			*owned = e;
			*arglen = elen;
			return e;
		}
	}
	return arg;
}

static size_t nsk_grad_at(const char *src, size_t len, size_t i,
		struct nsk_buf *rep, size_t *back, size_t *skip)
{
	struct nsk_layer ent[NSK_GRAD_MAX_LAYERS];
	struct nsk_gradient g;
	size_t pfx, k = i, end = 0;
	int n = 0, nradial = 0, ok = 0;

	*back = 0;
	*skip = 0;
	rep->len = 0;
	rep->oom = 0;

	/* Cheapest possible reject, before any setup. The fused decl walk
	 * offers this function every 'l' and 'r' in the sheet -- 133k of
	 * them in ibm.com's 1.6MB bundle -- and all but a few dozen are not
	 * a gradient at all. The vendor-prefix lookback below is four
	 * strlen()s and up to four strncasecmp()s, and it used to run on
	 * every one of those probes before anything asked whether there
	 * was a gradient here: 200ms of the 610ms walk, measured on the
	 * device with css_rw_profile. Re-testing the function for the few
	 * real gradients costs nothing. */
	{
		size_t g_open;
		int g_rep;

		if (nsk_grad_fn(src, len, i, &g_open, &g_rep) == 0)
			return 0;

		/* A gradient inside a `border-image` declaration must survive
		 * to libcss: its parser interns it for
		 * css_computed_border_gradient(), and rewriting it to an
		 * x-grad url would leave the property with a url() source,
		 * which stores nothing -- so the border falls back to
		 * currentColor and paints the solid black rule this exists to
		 * avoid (speedtest.net's header line). Look back to the start
		 * of the declaration and leave the whole function alone. */
		{
			size_t p = i;

			while (p > 0 && src[p - 1] != ';' &&
					src[p - 1] != '{' && src[p - 1] != '}')
				p--;
			while (p < i && (isspace((unsigned char) src[p]) ||
					src[p] == '-'))
				p++;
			if (p < i && (src[p] == 'w' || src[p] == 'W'))
				p += 7;		/* -[webkit-]border-image */
			if (p < i && i - p >= 12 &&
					strncasecmp(src + p, "border-image",
							12) == 0) {
				size_t m = g_open + 1;
				int depth = 1;

				while (m < len && depth > 0) {
					if (src[m] == '(')
						depth++;
					else if (src[m] == ')')
						depth--;
					m++;
				}
				*skip = m;
				return 0;
			}
		}
	}

	pfx = nsk_vendor_prefix_len(src, i);

	/* Collect the comma-separated run of gradient functions starting here.
	 * One entry is the ordinary case; a background-image whose whole
	 * value is a stack of them is the mesh idiom. Anything else after a
	 * comma (a url(), a colour) simply ends the run: the layers read so
	 * far still collapse to one url, exactly as a lone gradient did
	 * before, and what follows is left as it was. */
	while (k < len) {
		size_t open, m, q;
		int depth = 1, repeating;
		int kind = nsk_grad_fn(src, len, k, &open, &repeating);

		if (kind == 0)
			break;
		if (n == NSK_GRAD_MAX_LAYERS) {
			/* More layers than the fit looks at. Declining is the
			 * honest answer: half a stack is not the stack. */
			*skip = end;
			return 0;
		}

		m = open + 1;
		while (m < len && depth > 0) {
			if (src[m] == '(') depth++;
			else if (src[m] == ')') depth--;
			m++;
		}
		if (depth != 0) {	/* unterminated: do not scan into it */
			*skip = len;
			return 0;
		}
		if (repeating) {
			/* Not a ramp this renderer can express. Decline the
			 * whole value rather than the one layer. */
			*skip = m;
			return 0;
		}

		ent[n].kind = kind;
		ent[n].arg = open + 1;
		ent[n].arglen = (m - 1) - (open + 1);
		if (kind == 2)
			nradial++;
		n++;
		end = m;

		q = m;
		while (q < len && isspace((unsigned char) src[q]))
			q++;
		if (q >= len || src[q] != ',')
			break;		/* end of the value */
		q++;
		while (q < len && isspace((unsigned char) src[q]))
			q++;
		k = q;
	}

	if (n == 0)
		return 0;

	if (nradial == 0) {
		/* All linear: rewrite THIS layer only and leave the comma and
		 * whatever follows for the next pass, so each layer keeps a
		 * url of its own. The run is still collected above, because
		 * finding a radial in it changes the answer for all of them.
		 *
		 * It used to collapse the run onto its first entry -- the one
		 * painted on top -- because background-image took a single
		 * url and a comma list would have been dropped whole. It no
		 * longer does (see css_computed_background_layers), and
		 * collapsing now loses the gradient-border idiom:
		 * `linear-gradient(#151515,#151515) padding-box,
		 *  linear-gradient(90deg,...) border-box` is two layers whose
		 * whole point is that the second one shows past the first. */
		char *owned;
		size_t alen = ent[0].arglen;
		const char *arg = nsk_expand_arg(src + ent[0].arg, &alen,
				&owned);

		ok = nsk_parse_gradient(arg, alen, &g, pfx != 0);
		free(owned);

		end = ent[0].arg + ent[0].arglen + 1;
	} else if (n == 1) {
		char *owned;
		size_t alen = ent[0].arglen;
		const char *arg = nsk_expand_arg(src + ent[0].arg, &alen,
				&owned);
		int px, py;

		ok = nsk_parse_radial(arg, alen, &g, &px, &py);
		free(owned);
	} else {
		/* A stack with a radial in it: the wash. A linear layer has
		 * no single place on the box, so it sits it out. */
		ok = nsk_mesh_wash(src, ent, n, &g);
	}

	if (ok) {
		/* The caller unwrites the vendor prefix it has already
		 * emitted ahead of this token. */
		*back = pfx;
		nsk_encode(rep, &g);
		return rep->oom ? 0 : end;
	}

	*skip = end;
	return 0;
}

/* exported interface documented in html/gradient.h */
size_t nscss_try_gradient(const char *src, size_t len, size_t i,
		const char **rep, size_t *replen, size_t *back, size_t *skip)
{
	/* One buffer for the life of the process: the replacement is a few
	 * dozen bytes and the fused pass asks for one per gradient. */
	static struct nsk_buf rbuf;
	size_t end = nsk_grad_at(src, len, i, &rbuf, back, skip);

	if (end == 0)
		return 0;
	*rep = rbuf.data;
	*replen = rbuf.len;
	return end;
}

/* exported interface documented in html/gradient.h */
bool nsk_gradient_var_args(const char *src, size_t len, uint32_t **args_out,
		uint32_t *count_out)
{
	uint32_t *args = NULL;
	uint32_t n = 0, cap = 0;
	size_t i;

	*args_out = NULL;
	*count_out = 0;
	if (src == NULL || len > UINT32_MAX)
		return false;

	/* Probe on the 'g' of "gradient(": far rarer in a sheet than the
	 * 'l'/'r' nsk_grad_fn() starts from, and the name decides the rest. */
	for (i = 7; i + 9 <= len; i++) {
		size_t open, m, arg;
		int depth = 1, repeating;

		if ((src[i] != 'g' && src[i] != 'G') ||
		    strncasecmp(src + i, "gradient(", 9) != 0 ||
		    nsk_grad_fn(src, len, i - 7, &open, &repeating) == 0)
			continue;

		/* The same bracket match nsk_grad_at() makes. */
		m = open + 1;
		while (m < len && depth > 0) {
			if (src[m] == '(') depth++;
			else if (src[m] == ')') depth--;
			m++;
		}
		if (depth != 0)
			break;		/* unterminated: the rewrite reads nothing */

		arg = open + 1;
		if (nsk_has_var(src + arg, (m - 1) - arg)) {
			if (n == cap) {
				uint32_t ncap = cap == 0 ? 16 : cap * 2;
				uint32_t *na = realloc(args,
						2 * (size_t) ncap * sizeof(*na));

				if (na == NULL) {
					free(args);
					return false;
				}
				args = na;
				cap = ncap;
			}
			args[2 * n] = (uint32_t) arg;
			args[2 * n + 1] = (uint32_t) ((m - 1) - arg);
			n++;
		}
		i = m - 1;
	}

	*args_out = args;
	*count_out = n;
	return true;
}

/* exported interface documented in html/gradient.h */
uint64_t nsk_gradient_palette_hash(const char *src, const uint32_t *args,
		uint32_t count)
{
	uint64_t h = 1469598103934665603ULL;
	uint32_t k;

	for (k = 0; k < count; k++) {
		size_t elen = 0, j;
		/* The very call nsk_expand_arg() makes: NULL when it would
		 * leave the argument as it is. */
		char *e = nscss_customprops_expand_value(src + args[2 * k],
				args[2 * k + 1], &elen);

		if (e != NULL) {
			for (j = 0; j < elen; j++)
				h = (h ^ (unsigned char) e[j]) *
						1099511628211ULL;
			free(e);
		}
		h = (h ^ (e != NULL ? 0x100u : 0x200u)) * 1099511628211ULL;
	}

	return h;
}

char *nscss_rewrite_gradients(const char *src, size_t len, size_t *out_len)
{
	struct nsk_buf out = { NULL, 0, 0, 0 };
	struct nsk_buf rep = { NULL, 0, 0, 0 };
	size_t i = 0;
	int changed = 0;

	while (i < len) {
		/* skip C-style comments */
		if (i + 1 < len && src[i] == '/' && src[i + 1] == '*') {
			size_t j = i + 2;
			while (j + 1 < len &&
					!(src[j] == '*' && src[j + 1] == '/'))
				j++;
			j = (j + 1 < len) ? j + 2 : len;
			nsk_buf_add(&out, src + i, j - i);
			i = j;
			continue;
		}
		/* skip quoted strings */
		if (src[i] == '"' || src[i] == '\'') {
			size_t j = nsk_skip_string(src, len, i);

			nsk_buf_add(&out, src + i, j - i);
			i = j;
			continue;
		}

		/* look for "linear-gradient(" / "radial-gradient(" */
		if (src[i] == 'l' || src[i] == 'L' ||
		    src[i] == 'r' || src[i] == 'R') {
			size_t back = 0, skip = 0;
			size_t end = nsk_grad_at(src, len, i, &rep, &back,
					&skip);

			if (rep.oom) {
				out.oom = 1;
				break;
			}
			if (end != 0) {
				/* Unwrite the vendor prefix already emitted
				 * ahead of this token. */
				if (back != 0 && out.len >= back)
					out.len -= back;
				nsk_buf_add(&out, rep.data, rep.len);
				changed = 1;
				i = end;
				continue;
			}
			if (skip != 0) {
				/* leave as-is */
				nsk_buf_add(&out, src + i, skip - i);
				i = skip;
				continue;
			}
		}

		nsk_buf_add(&out, src + i, 1);
		i++;
	}
	free(rep.data);

	if (out.oom || !changed) {
		free(out.data);
		return NULL;
	}
	if (out_len)
		*out_len = out.len;
	return out.data;
}

/* ------------------------------------------------------------------ */
/* rendering                                                           */
/* ------------------------------------------------------------------ */

/* Resolve stop positions to fractions [0,1] along an axis of length L (px). */
static void nsk_resolve_fracs(const struct nsk_gradient *g, double L,
		float scale, double *frac)
{
	int n = g->nstops, i;
	int has[NSK_GRAD_MAX_STOPS];
	double prev;

	if (L < 1.0) L = 1.0;

	for (i = 0; i < n; i++) {
		const struct nsk_stop *st = &g->stops[i];
		if (st->kind == NSK_POS_PCT) {
			frac[i] = st->pos / 100.0;
			has[i] = 1;
		} else if (st->kind == NSK_POS_PX) {
			frac[i] = (st->pos * scale) / L;
			has[i] = 1;
		} else {
			frac[i] = 0.0;
			has[i] = 0;
		}
	}

	if (!has[0])     { frac[0] = 0.0;     has[0] = 1; }
	if (!has[n - 1]) { frac[n - 1] = 1.0; has[n - 1] = 1; }

	/* Keep positioned stops non-decreasing. The floor is the FIRST stop's
	 * own fraction, not 0: CSS Images 3 lets a stop sit off the near end
	 * of the gradient line, and bing.com's masthead scrim
	 * (`rgba(0,0,0,.5) -20%, rgba(0,0,0,0) 30%`) relies on it -- clamping
	 * that -20% to 0 starts the visible ramp at the full 50% black
	 * instead of the 30% the author asked for, which is what turned the
	 * top of the page into a black band. */
	prev = frac[0];
	for (i = 0; i < n; i++) {
		if (has[i]) {
			if (frac[i] < prev) frac[i] = prev;
			prev = frac[i];
		}
	}

	/* distribute unpositioned runs evenly */
	i = 0;
	while (i < n) {
		if (has[i]) { i++; continue; }
		{
			int j = i;
			double lo, hi;
			int cnt, k;
			while (j < n && !has[j]) j++;
			lo = frac[i - 1];
			hi = frac[j];
			cnt = j - (i - 1);
			for (k = i; k < j; k++) {
				frac[k] = lo + (hi - lo) *
						(double)(k - (i - 1)) / cnt;
				has[k] = 1;
			}
			i = j;
		}
	}
}

/* Interpolate a *straight-alpha* RGBA colour at axis fraction t. The
 * interpolation is done in premultiplied-alpha space so that a
 * colour->transparent fade does not darken through black at the midpoint
 * (which straight-RGBA lerp would do, since transparent == rgba(0,0,0,0)).
 * The result is straight (non-premultiplied) 8-bit RGBA. */
static void nsk_stop_rgba(const struct nsk_stop *st, uint8_t out[4])
{
	out[0] = st->r; out[1] = st->g; out[2] = st->b; out[3] = st->a;
}

static void nsk_rgba_at(const struct nsk_gradient *g, const double *frac,
		double t, uint8_t out[4])
{
	int n = g->nstops, i;
	const struct nsk_stop *s0, *s1;
	double u, a0, a1, af;

	if (t <= frac[0]) {					/* clamp low */
		nsk_stop_rgba(&g->stops[0], out);
		return;
	}
	if (t >= frac[n - 1]) {					/* clamp high */
		nsk_stop_rgba(&g->stops[n - 1], out);
		return;
	}

	for (i = 0; i < n - 1; i++)
		if (t >= frac[i] && t <= frac[i + 1])
			break;
	if (i >= n - 1) {					/* not found */
		nsk_stop_rgba(&g->stops[n - 1], out);
		return;
	}
	if (frac[i + 1] <= frac[i]) {				/* zero-width span */
		nsk_stop_rgba(&g->stops[i + 1], out);
		return;
	}

	s0 = &g->stops[i];
	s1 = &g->stops[i + 1];
	u = (t - frac[i]) / (frac[i + 1] - frac[i]);
	a0 = s0->a; a1 = s1->a;
	af = a0 + (a1 - a0) * u;
	if (af < 0.5) {						/* fully transparent */
		out[0] = out[1] = out[2] = out[3] = 0;
		return;
	}
	/* premultiplied channel lerp divided back out; the 1/255 scale of the
	 * premultiply cancels against the divisor, so work in a*component. */
	out[0] = (uint8_t)((s0->r * a0 + (s1->r * a1 - s0->r * a0) * u) / af + 0.5);
	out[1] = (uint8_t)((s0->g * a0 + (s1->g * a1 - s0->g * a0) * u) / af + 0.5);
	out[2] = (uint8_t)((s0->b * a0 + (s1->b * a1 - s0->b * a0) * u) / af + 0.5);
	out[3] = (uint8_t)(af + 0.5);
}

/* Straight-RGBA gradient colour at axis fraction t, packed as a NetSurf plot
 * colour (0xAABBGGRR, top byte = *inverse* alpha). Opaque stops give inverse
 * alpha 0, so the frontend fills them with the fast opaque path; translucent
 * stops carry their alpha and are blended over the framebuffer by the
 * frontend's rectangle plotter (see fb_fill_rectangle_alpha). */
static colour nsk_nscolour_at(const struct nsk_gradient *g, const double *frac,
		double t)
{
	uint8_t px[4];
	nsk_rgba_at(g, frac, t, px);
	return (colour)px[0] | ((colour)px[1] << 8) | ((colour)px[2] << 16) |
			((colour)(255 - px[3]) << 24);
}

/* ------------------------------------------------------------------ */
/* colour ramp cache                                                   */
/* ------------------------------------------------------------------ */

/*
 * Every painter below asks for the colour at a position ONCE PER PIXEL: the
 * strip painters to find where a run ends, the angled and radial ones for
 * every x of every band. nsk_rgba_at() walks the stop list and interpolates
 * four channels each time, and the radial painter adds a sqrt() on top.
 *
 * On shopify.com's product cards -- three overlapping glows, each scaled 1.6x
 * to ~470x390 -- that was 412 thousand fills and several times as many ramp
 * evaluations per full-page raster, and the page profiled at 4.8s of raster
 * over 113 passes.
 *
 * So resolve the ramp once into a table and index it. The table hangs off the
 * gradient (one per box, decoded once and kept), and is rebuilt only if the
 * gradient line length or the display scale changes -- both of which only
 * matter to stops given in px.
 *
 * The radial painter indexes by t SQUARED, so that it never needs the sqrt at
 * all; that is a different table from the one the linear painters want, hence
 * the flag in the key. 512 entries is finer than the 8-bit channels can show
 * over any radius this port will paint.
 */
#define NSK_LUT_N 512

static const colour *nsk_lut(struct nsk_gradient *g, const double *frac,
		double L, float scale, int squared)
{
	int i;

	if (g->lut != NULL && g->lut_sq == squared &&
	    g->lut_key_l == (int) (L + 0.5) && g->lut_key_scale == scale)
		return g->lut;

	if (g->lut == NULL) {
		g->lut = talloc_array(g, colour, NSK_LUT_N + 1);
		if (g->lut == NULL)
			return NULL;
	}

	for (i = 0; i <= NSK_LUT_N; i++) {
		double u = (double) i / NSK_LUT_N;

		g->lut[i] = nsk_nscolour_at(g, frac, squared ? sqrt(u) : u);
	}

	g->lut_sq = (uint8_t) squared;
	g->lut_key_l = (int) (L + 0.5);
	g->lut_key_scale = scale;

	return g->lut;
}

/* Look a position up in a table built by nsk_lut(). \a u is t, or t squared
 * for a `squared` table; out-of-range clamps to the end colours, which is what
 * the ramp does anyway. */
static inline colour nsk_lut_at(const colour *lut, double u)
{
	int i = (int) (u * NSK_LUT_N + 0.5);

	if (i < 0)
		i = 0;
	else if (i > NSK_LUT_N)
		i = NSK_LUT_N;

	return lut[i];
}

/* The unit vector of a gradient line, CSS convention: 0deg points to the top
 * of the box and the angle grows clockwise, with y running DOWN the screen. */
static void nsk_angle_vector(double deg, double *ux, double *uy)
{
	double rad = deg * (3.14159265358979323846 / 180.0);

	*ux = sin(rad);
	*uy = -cos(rad);
}

/* The angle of `to <corner>` for a bw x bh box (CSS Images 3 7.3): the
 * gradient line is perpendicular to the diagonal between the two OTHER
 * corners, which is what makes the corner itself the last colour. */
static double nsk_corner_angle(uint8_t corner, double bw, double bh)
{
	double a;

	if (bw < 1.0) bw = 1.0;
	if (bh < 1.0) bh = 1.0;

	/* Angle to the top-right corner, then mirrored into the other three.
	 *
	 * The line is perpendicular to the top-left/bottom-right diagonal, so
	 * its direction vector is (bh, -bw) and the CSS angle (0 = to top,
	 * clockwise) is atan2(bh, bw) -- NOT atan2(bw, bh), which is the
	 * complement and only agrees on a square. On a wide, short box the
	 * true `to top right` runs almost straight UP (the diagonal it must
	 * be perpendicular to is nearly horizontal); the swapped form ran it
	 * almost straight ACROSS. bing.com's masthead scrims are 997x178, so
	 * their fade spread sideways over the full width instead of dying out
	 * within the first ~90px, leaving a dark band with a hard bottom
	 * edge at the search box. */
	a = atan2(bh, bw) * (180.0 / 3.14159265358979323846);

	switch (corner) {
	case NSK_CORNER_TR: return a;
	case NSK_CORNER_BR: return 180.0 - a;
	case NSK_CORNER_BL: return 180.0 + a;
	default:            return 360.0 - a;	/* NSK_CORNER_TL */
	}
}

/* Paint a gradient whose line is not axis-aligned.
 *
 * The plotter can only fill axis-aligned rectangles, so the box is swept in
 * horizontal bands and each band in runs of equal colour. Bands are a few
 * pixels tall (the colour is sampled at the band's middle), which is what
 * keeps the number of fills down: a smooth ramp yields a few dozen runs per
 * band rather than one per pixel. For a scrim -- the case this exists for --
 * the banding is invisible under the alpha blend.
 */
static bool nsk_gradient_plot_angled(const struct redraw_context *ctx,
		struct nsk_gradient *g, int bx, int by, int bw, int bh,
		float scale, const struct rect *clip)
{
	double frac[NSK_GRAD_MAX_STOPS];
	double ux, uy, L, cx, cy, deg;
	const colour *lut;
	int y, band;
	plot_style_t pstyle = {
		.fill_type = PLOT_OP_TYPE_SOLID,
		.fill_colour = 0,
	};

	if (bw < 1) bw = 1;
	if (bh < 1) bh = 1;

	deg = (g->dir == NSK_DIR_CORNER) ?
		nsk_corner_angle(g->dir_arg, bw, bh) : (double) g->angle;
	nsk_angle_vector(deg, &ux, &uy);

	/* Gradient line length for this box (CSS Images 3 7.1), and the box
	 * centre, which the line always passes through. */
	L = fabs((double) bw * ux) + fabs((double) bh * uy);
	if (L < 1.0) L = 1.0;
	cx = bx + bw / 2.0;
	cy = by + bh / 2.0;

	nsk_resolve_fracs(g, L, scale, frac);

	lut = nsk_lut(g, frac, L, scale, 0);
	if (lut == NULL)
		return true;

	/* Bands of 4px: fine enough that a fade reads as smooth, coarse
	 * enough to keep a full-width scrim to a few hundred fills. */
	band = 4;

	for (y = clip->y0; y < clip->y1; y += band) {
		int y1 = y + band;
		double py = (y + y1) / 2.0 - cy;
		int x = clip->x0;

		if (y1 > clip->y1)
			y1 = clip->y1;

		while (x < clip->x1) {
			double t = 0.5 + ((x + 0.5 - cx) * ux + py * uy) / L;
			colour c = nsk_lut_at(lut, t);
			struct rect strip;
			int x2 = x + 1;

			while (x2 < clip->x1) {
				double t2 = 0.5 +
					((x2 + 0.5 - cx) * ux + py * uy) / L;
				if (nsk_lut_at(lut, t2) != c)
					break;
				x2++;
			}

			strip.x0 = x;
			strip.x1 = x2;
			strip.y0 = y;
			strip.y1 = y1;
			pstyle.fill_colour = c;
			if (ctx->plot->rectangle(ctx, &pstyle, &strip) !=
					NSERROR_OK)
				return false;
			x = x2;
		}
	}

	return true;
}

/* Centre and radii of a radial in device pixels, for a box at (bx, by) of
 * (bw, bh). The shape is CSS's default `ellipse farthest-corner`: the ellipse
 * has the aspect ratio of farthest-side and passes through the farthest
 * corner, which is that ellipse scaled by sqrt(2). */
static void nsk_radial_geom(const struct nsk_gradient *g, int bx, int by,
		int bw, int bh, double *cx, double *cy, double *rx, double *ry)
{
	double fx, fy;

	*cx = bx + bw * (double) g->dir_arg / 100.0;
	*cy = by + bh * (double) g->angle / 100.0;

	fx = (*cx - bx) > (bx + bw - *cx) ? (*cx - bx) : (bx + bw - *cx);
	fy = (*cy - by) > (by + bh - *cy) ? (*cy - by) : (by + bh - *cy);

	*rx = fx * 1.41421356;
	*ry = fy * 1.41421356;

	if (*rx < 1.0) *rx = 1.0;
	if (*ry < 1.0) *ry = 1.0;
}

/* A radial painted as bands of runs, the same shape of loop as the angled
 * painter above -- the only difference is what t is a function of. */
static bool nsk_gradient_plot_radial(const struct redraw_context *ctx,
		struct nsk_gradient *g, int bx, int by, int bw, int bh,
		float scale, const struct rect *clip)
{
	double frac[NSK_GRAD_MAX_STOPS];
	double cx, cy, rx, ry;
	const colour *lut;
	int y, band;
	plot_style_t pstyle = {
		.fill_type = PLOT_OP_TYPE_SOLID,
		.fill_colour = 0,
	};

	if (bw < 1) bw = 1;
	if (bh < 1) bh = 1;

	nsk_radial_geom(g, bx, by, bw, bh, &cx, &cy, &rx, &ry);

	/* Stops given in px measure along the horizontal radius. */
	nsk_resolve_fracs(g, rx, scale, frac);

	/* Indexed by t SQUARED, so the per-pixel sqrt disappears too. */
	lut = nsk_lut(g, frac, rx, scale, 1);
	if (lut == NULL)
		return true;

	band = 4;

	for (y = clip->y0; y < clip->y1; y += band) {
		int y1 = y + band;
		double dy = ((y + y1) / 2.0 - cy) / ry;
		double dy2 = dy * dy;
		int x = clip->x0;

		if (y1 > clip->y1)
			y1 = clip->y1;

		while (x < clip->x1) {
			double dx = (x + 0.5 - cx) / rx;
			colour c = nsk_lut_at(lut, dx * dx + dy2);
			struct rect strip;
			int x2 = x + 1;

			while (x2 < clip->x1) {
				double d2 = (x2 + 0.5 - cx) / rx;

				if (nsk_lut_at(lut, d2 * d2 + dy2) != c)
					break;
				x2++;
			}

			strip.x0 = x;
			strip.x1 = x2;
			strip.y0 = y;
			strip.y1 = y1;
			pstyle.fill_colour = c;
			if (ctx->plot->rectangle(ctx, &pstyle, &strip) !=
					NSERROR_OK)
				return false;
			x = x2;
		}
	}

	return true;
}

bool nsk_gradient_plot(const struct redraw_context *ctx, void *grad,
		int bx, int by, int bw, int bh, float scale,
		unsigned int bg, const struct rect *clip)
{
	struct nsk_gradient *g = grad;
	double frac[NSK_GRAD_MAX_STOPS];
	const colour *lut;
	int horizontal, reverse;
	double L;
	plot_style_t pstyle = {
		.fill_type = PLOT_OP_TYPE_SOLID,
		.fill_colour = 0,
	};

	(void) bg;	/* compositing is done against the live framebuffer now */

	if (g == NULL || g->nstops < 2)
		return true;

	/* Fast mode: no ramp at all, one flat fill in the colour that covers
	 * the most of the box. This is the whole gradient path collapsed --
	 * no LUT to build, no per-row strip plot, and (since the flat colour
	 * carries the ramp's mean alpha, which the fill snaps to opaque or to
	 * nothing) no per-pixel blending underneath it either. See the
	 * fast_mode commentary in desktop/options.h. */
	if (nsoption_bool(fast_mode)) {
		struct rect r = *clip;

		pstyle.fill_colour = nsk_gradient_flat(g, bw, bh, scale);

		/* A ramp that is transparent throughout -- a scrim faded to
		 * nothing -- has no flat stand-in worth painting, and filling
		 * it would put a slab over whatever it was softening. */
		if (((pstyle.fill_colour >> 24) & 0xff) == 255)
			return true;

		return ctx->plot->rectangle(ctx, &pstyle, &r) == NSERROR_OK;
	}

	/* A direction the strip renderer cannot express: one flat fill in the
	 * first stop's colour. Deliberately crude -- see NSK_DIR_FLAT. */
	if (g->dir == NSK_DIR_FLAT) {
		const struct nsk_stop *st = &g->stops[0];
		struct rect r = *clip;

		pstyle.fill_colour = (colour) st->r | ((colour) st->g << 8) |
				((colour) st->b << 16) |
				((colour)(255 - st->a) << 24);

		return ctx->plot->rectangle(ctx, &pstyle, &r) == NSERROR_OK;
	}

	if (g->dir == NSK_DIR_RADIAL) {
		return nsk_gradient_plot_radial(ctx, g, bx, by, bw, bh, scale,
				clip);
	}

	/* Off-axis: walk the real gradient line instead of an edge. */
	if (g->dir == NSK_DIR_ANGLE || g->dir == NSK_DIR_CORNER) {
		return nsk_gradient_plot_angled(ctx, g, bx, by, bw, bh, scale,
				clip);
	}

	horizontal = (g->dir == NSK_DIR_LEFT || g->dir == NSK_DIR_RIGHT);
	reverse = (g->dir == NSK_DIR_TOP || g->dir == NSK_DIR_LEFT);
	L = horizontal ? bw : bh;

	nsk_resolve_fracs(g, L, scale, frac);

	lut = nsk_lut(g, frac, L, scale, 0);
	if (lut == NULL)
		return true;

	/* Paint the gradient as axis-aligned solid strips, coalescing runs of
	 * equal colour. Each strip's fill colour keeps its alpha byte, so a
	 * translucent gradient composites over whatever is already on screen
	 * (a photo, text) via the frontend's alpha-aware fill -- no bitmap
	 * allocation on the redraw path. */
	if (!horizontal) {
		int y = clip->y0;
		while (y < clip->y1) {
			double t = (double)(y - by) / (L < 1 ? 1 : L);
			colour c;
			int y2;
			struct rect strip;
			if (reverse) t = 1.0 - t;
			c = nsk_lut_at(lut, t);
			/* coalesce equal-colour rows */
			y2 = y + 1;
			while (y2 < clip->y1) {
				double t2 = (double)(y2 - by) / (L < 1 ? 1 : L);
				if (reverse) t2 = 1.0 - t2;
				if (nsk_lut_at(lut, t2) != c)
					break;
				y2++;
			}
			strip.x0 = clip->x0;
			strip.x1 = clip->x1;
			strip.y0 = y;
			strip.y1 = y2;
			pstyle.fill_colour = c;
			if (ctx->plot->rectangle(ctx, &pstyle, &strip) !=
					NSERROR_OK)
				return false;
			y = y2;
		}
	} else {
		int x = clip->x0;
		while (x < clip->x1) {
			double t = (double)(x - bx) / (L < 1 ? 1 : L);
			colour c;
			int x2;
			struct rect strip;
			if (reverse) t = 1.0 - t;
			c = nsk_lut_at(lut, t);
			x2 = x + 1;
			while (x2 < clip->x1) {
				double t2 = (double)(x2 - bx) / (L < 1 ? 1 : L);
				if (reverse) t2 = 1.0 - t2;
				if (nsk_lut_at(lut, t2) != c)
					break;
				x2++;
			}
			strip.x0 = x;
			strip.x1 = x2;
			strip.y0 = clip->y0;
			strip.y1 = clip->y1;
			pstyle.fill_colour = c;
			if (ctx->plot->rectangle(ctx, &pstyle, &strip) !=
					NSERROR_OK)
				return false;
			x = x2;
		}
	}

	return true;
}

bool nsk_gradient_is_horizontal(void *grad)
{
	const struct nsk_gradient *g = grad;

	if (g == NULL || g->dir == NSK_DIR_FLAT)
		return false;

	return (g->dir == NSK_DIR_LEFT || g->dir == NSK_DIR_RIGHT);
}

unsigned int nsk_gradient_colour_at(void *grad, int bx, int by,
		int bw, int bh, float scale, int coord)
{
	const struct nsk_gradient *g = grad;
	double frac[NSK_GRAD_MAX_STOPS];
	int horizontal, reverse;
	double L, t;

	if (g == NULL || g->nstops < 1)
		return 0;

	/* Fast mode paints one flat colour over the whole box, so that is the
	 * colour under the text too -- keep this agreeing with what
	 * nsk_gradient_plot() actually put on the screen. */
	if (nsoption_bool(fast_mode))
		return nsk_gradient_flat(grad, bw, bh, scale) & 0x00ffffffu;

	/* Degenerate cases paint one flat colour, exactly as the strip
	 * renderer does -- keep the two agreeing. */
	if (g->dir == NSK_DIR_FLAT || g->nstops < 2) {
		const struct nsk_stop *st = &g->stops[0];

		return (unsigned) st->r | ((unsigned) st->g << 8) |
				((unsigned) st->b << 16);
	}

	/* Off-axis: this asks for the colour under a text run at one
	 * coordinate along a single axis, which a diagonal has no single
	 * answer for. The average is the honest one -- and it is only a
	 * background hint for anti-aliasing. */
	if (g->dir == NSK_DIR_ANGLE || g->dir == NSK_DIR_CORNER ||
			g->dir == NSK_DIR_RADIAL) {
		return nsk_gradient_avg(grad);
	}

	horizontal = (g->dir == NSK_DIR_LEFT || g->dir == NSK_DIR_RIGHT);
	reverse = (g->dir == NSK_DIR_TOP || g->dir == NSK_DIR_LEFT);
	L = horizontal ? bw : bh;

	nsk_resolve_fracs(g, L, scale, frac);

	t = (double)(coord - (horizontal ? bx : by)) / (L < 1 ? 1 : L);
	if (reverse)
		t = 1.0 - t;

	/* Drop the inverse-alpha byte: the text plotter has no alpha, and a
	 * translucent stop would otherwise read as an opaque black glyph. */
	return nsk_nscolour_at(g, frac, t) & 0x00ffffffu;
}

bool nsk_gradient_is_translucent(void *grad)
{
	const struct nsk_gradient *g = grad;
	int i;

	if (g == NULL)
		return false;

	for (i = 0; i < g->nstops; i++)
		if (g->stops[i].a < 255)
			return true;

	return false;
}

/** how finely nsk_gradient_flat() samples the ramp */
#define NSK_FLAT_SAMPLES 32

/* exported interface documented in gradient.h */
unsigned int nsk_gradient_flat(void *grad, int bw, int bh, float scale)
{
	struct nsk_gradient *g = grad;
	double frac[NSK_GRAD_MAX_STOPS];
	double acc_r = 0.0, acc_g = 0.0, acc_b = 0.0, acc_a = 0.0, wsum = 0.0;
	double L, mean_a;
	unsigned r, gg, b, a;
	int radial, i;

	if (g == NULL || g->nstops == 0)
		return 0xff000000u;	/* inverse alpha 255: paint nothing */

	if (g->dir == NSK_DIR_FLAT || g->nstops < 2) {
		const struct nsk_stop *st = &g->stops[0];

		return (unsigned) st->r | ((unsigned) st->g << 8) |
				((unsigned) st->b << 16) |
				((unsigned)(255 - st->a) << 24);
	}

	/* A radial's rings are not equal in area: the outermost tenth of the
	 * radius is nearly a fifth of the circle. Weight by the area element
	 * (2t dt) so the answer is the colour that covers the most of the box
	 * rather than the colour halfway along the radius -- which for the
	 * glow idiom (a bright centre fading to the page's own background)
	 * would come out far brighter than the box ever looks. */
	radial = (g->dir == NSK_DIR_RADIAL);

	L = (g->dir == NSK_DIR_LEFT || g->dir == NSK_DIR_RIGHT) ? bw : bh;
	nsk_resolve_fracs(g, L, scale, frac);

	for (i = 0; i < NSK_FLAT_SAMPLES; i++) {
		double t = (i + 0.5) / NSK_FLAT_SAMPLES;
		double w = radial ? 2.0 * t : 1.0;
		uint8_t c[4];
		double av;

		nsk_rgba_at(g, frac, t, c);

		/* Accumulate premultiplied, for the same reason the ramp is
		 * interpolated premultiplied: `#fff -> transparent` is
		 * `#fff -> rgba(0,0,0,0)`, and averaging the straight RGB
		 * would drag the flat colour halfway to black over a fade
		 * that never shows a dark pixel anywhere. */
		av = c[3] / 255.0;
		acc_r += c[0] * av * w;
		acc_g += c[1] * av * w;
		acc_b += c[2] * av * w;
		acc_a += c[3] * w;
		wsum += w;
	}

	if (wsum <= 0.0)
		return 0xff000000u;

	mean_a = acc_a / wsum;
	a = (unsigned)(mean_a + 0.5);
	if (a == 0)
		return 0xff000000u;	/* the whole ramp is transparent */

	/* Undo the premultiplication against the mean alpha. */
	r = (unsigned)(acc_r * 255.0 / acc_a + 0.5);
	gg = (unsigned)(acc_g * 255.0 / acc_a + 0.5);
	b = (unsigned)(acc_b * 255.0 / acc_a + 0.5);
	if (r > 255) r = 255;
	if (gg > 255) gg = 255;
	if (b > 255) b = 255;

	return r | (gg << 8) | (b << 16) | ((255u - a) << 24);
}

unsigned int nsk_gradient_avg(void *grad)
{
	const struct nsk_gradient *g = grad;
	unsigned r = 0, gg = 0, b = 0;
	int i;

	if (g == NULL || g->nstops == 0)
		return 0;
	/* Match what nsk_gradient_plot() actually paints for these, so the
	 * two never disagree about the colour of the same box. */
	if (g->dir == NSK_DIR_FLAT)
		return (unsigned) g->stops[0].r |
				((unsigned) g->stops[0].g << 8) |
				((unsigned) g->stops[0].b << 16);
	/* Premultiplied, with the mean alpha carried out in the inverse-alpha
	 * byte for the caller to composite over what is behind. Averaging the
	 * straight RGB made `#0307120d 0, transparent 0` -- tailwindcss.com's
	 * 5% hatch in the page gutters -- a near-BLACK opaque backdrop, and the
	 * gutters' own 5% `border-x` was then blended against that and drawn
	 * as a solid black rule down both sides of the page. */
	{
		unsigned a = 0;

		for (i = 0; i < g->nstops; i++) {
			r += g->stops[i].r * g->stops[i].a;
			gg += g->stops[i].g * g->stops[i].a;
			b += g->stops[i].b * g->stops[i].a;
			a += g->stops[i].a;
		}
		if (a == 0)
			return 0xff000000u;	/* transparent throughout */
		r /= a;
		gg /= a;
		b /= a;
		a /= g->nstops;
		return (r & 0xff) | ((gg & 0xff) << 8) | ((b & 0xff) << 16) |
				((255u - a) << 24);
	}
}
