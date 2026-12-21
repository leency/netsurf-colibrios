/*
 * Copyright 2026 NetSurf KolibriOS port
 *
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * Inline SVG rendering -- see svg_inline.h.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <nsutils/base64.h>
#include <stdlib.h>
#include <ctype.h>
#include <string.h>
#include <strings.h>

#include <dom/dom.h>

#include "utils/corestrings.h"
#include "utils/nsurl.h"
#include "utils/errors.h"
#include "netsurf/content_type.h"
#include "content/handlers/css/utils.h"
#include "content/handlers/css/select.h"
#include "content/handlers/css/hints.h"
#include "content/handlers/css/customprops.h"

#include "html/box.h"
#include "html/box_construct.h"
#include "html/private.h"
#include "html/object.h"
#include "html/svg_inline.h"
#include "html/interaction.h"
#include "html/dom_event.h"
#include "html/css.h"
#include "kolibrios/kolibri_debug.h"

/* Don't attempt to serialise absurdly large inline SVGs.
 *
 * 512 KiB was too mean for a lottie player: duolingo.com's splash animation
 * builds its <svg> out of thousands of <g>/<path> nodes, and the serialisation
 * ran past the cap on every attempt (`SVGSER empty err=1 len=524289` -- the
 * trip point, not the real size), so the hero illustration was a 0x0 box that
 * painted nothing while the rest of the page came out right. */
#define SVG_MAX_SERIALISED (2u * 1024u * 1024u)

/* ---- growable string buffer -------------------------------------------- */

struct sbuf {
	char *data;
	size_t len;
	size_t cap;
	bool err;
	bool over;	/* Past the cap: `len` keeps counting and nothing more
			 * is stored, so a log can name the size that was
			 * really wanted rather than the cap + 1. */
};

static void sbuf_add(struct sbuf *b, const char *s, size_t n)
{
	if (b->over) {
		/* Count what we are refusing to store, and nothing else. */
		b->len += n;
		return;
	}
	if (b->err)
		return;
	if (b->len + n + 1 > b->cap) {
		size_t nc = b->cap ? b->cap : 256;
		char *nd;
		while (nc < b->len + n + 1)
			nc *= 2;
		nd = realloc(b->data, nc);
		if (nd == NULL) {
			b->err = true;
			return;
		}
		b->data = nd;
		b->cap = nc;
	}
	memcpy(b->data + b->len, s, n);
	b->len += n;
	b->data[b->len] = '\0';
	if (b->len > SVG_MAX_SERIALISED) {
		b->err = true;
		b->over = true;
	}
}

static void sbuf_str(struct sbuf *b, const char *s)
{
	sbuf_add(b, s, strlen(s));
}

static void sbuf_ch(struct sbuf *b, char c)
{
	sbuf_add(b, &c, 1);
}

/* Emit text with XML metacharacters escaped. */
static void sbuf_esc(struct sbuf *b, const char *s, size_t n, bool attr)
{
	size_t i;
	for (i = 0; i < n; i++) {
		char c = s[i];
		if (c == '&')
			sbuf_str(b, "&amp;");
		else if (c == '<')
			sbuf_str(b, "&lt;");
		else if (c == '>')
			sbuf_str(b, "&gt;");
		else if (attr && c == '"')
			sbuf_str(b, "&quot;");
		else
			sbuf_ch(b, c);
	}
}

/* ---- base64 ------------------------------------------------------------ */

/* NUL-terminated base64 of [in, in+len), malloc'd; libnsutils does the
 * encoding (the table it replaced was a third copy in the tree). */
static char *b64_encode(const char *in, size_t len, size_t *outlen)
{
	size_t ol = 4 * ((len + 2) / 3);
	char *out = malloc(ol + 1);

	if (out == NULL)
		return NULL;
	if (nsu_base64_encode((const uint8_t *) in, len, (uint8_t *) out,
			&ol) != NSUERROR_OK) {
		free(out);
		return NULL;
	}
	out[ol] = '\0';
	if (outlen != NULL)
		*outlen = ol;
	return out;
}

/* ---- DOM subtree -> SVG text ------------------------------------------- */

/* SVG is case-sensitive, but SVG injected into the page as non-foreign content
 * (e.g. Gitea's material file icons) comes back from libdom with upper-cased
 * element names and lower-cased attribute names — svgtiny then fails to
 * recognise <PATH> or viewbox and draws nothing. Map names back to canonical
 * SVG casing. Element names are otherwise lowercase; a handful are camelCase. */
static const char *svg_norm_element(const char *name, size_t n,
		char *buf, size_t bufsz)
{
	static const char *cc[] = {
		"clipPath", "linearGradient", "radialGradient", "textPath",
		"foreignObject", "feGaussianBlur", "feColorMatrix", "feBlend",
		"feOffset", "feMerge", "feMergeNode", "feFlood", "feComposite",
		"feImage", "feTile", "feTurbulence", "feDisplacementMap",
		"feMorphology", "feDropShadow", NULL };
	size_t i;

	for (i = 0; cc[i] != NULL; i++)
		if (strlen(cc[i]) == n && strncasecmp(cc[i], name, n) == 0)
			return cc[i];

	if (n >= bufsz)
		n = bufsz - 1;
	for (i = 0; i < n; i++)
		buf[i] = (name[i] >= 'A' && name[i] <= 'Z') ?
				(char)(name[i] + 32) : name[i];
	buf[n] = '\0';
	return buf;
}

/* Canonical camelCase form of an SVG attribute name, or NULL to emit as-is. */
/**
 * Is \a name something an XML parser will accept as an attribute name?
 *
 * The serialised subtree is handed to svgtiny, which parses it as XML -- and
 * XML has no error recovery: ONE malformed name and the whole document is
 * rejected, so a stray attribute costs the entire icon rather than itself.
 *
 * That is not hypothetical. lit-html's spread directive is written as a
 * binding on a placeholder attribute literally named `...`:
 *
 *	svg`<svg ... fill="currentColor" ...="${spread(attrs)}" ...>`
 *
 * lit removes it while instantiating the template; where anything goes wrong
 * before that, the placeholder is left on the element for good. `.` is not an
 * XML NameStartChar, so ibm.com's two leadspace CTAs serialised to
 * `<svg ... ...="," ...>` and svgtiny answered svgtiny_LIBDOM_ERROR: both
 * arrow icons were simply absent, with the box laid out at its full 18x18.
 *
 * Approximated on the ASCII range only; every byte with the top bit set is
 * accepted, since XML's NameStartChar covers most of what UTF-8 encodes there
 * and refusing a real name would lose the attribute for nothing.
 */
static bool svg_attr_name_ok(const char *name, size_t n)
{
	size_t i;

	if (n == 0)
		return false;

	for (i = 0; i < n; i++) {
		unsigned char c = (unsigned char) name[i];

		if (c >= 0x80)
			continue;
		if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
				c == '_' || c == ':')
			continue;
		/* Digits, '-' and '.' are name characters, but may not start
		 * a name. */
		if (i > 0 && ((c >= '0' && c <= '9') || c == '-' || c == '.'))
			continue;
		return false;
	}

	return true;
}


static const char *svg_norm_attr(const char *name, size_t n)
{
	static const char *cc[] = {
		"viewBox", "preserveAspectRatio", "gradientUnits",
		"gradientTransform", "clipPathUnits", "patternUnits",
		"patternContentUnits", "patternTransform", "spreadMethod",
		"stdDeviation", "textLength", "lengthAdjust", "baseFrequency",
		"numOctaves", "stitchTiles", "surfaceScale", "edgeMode", NULL };
	size_t i;

	for (i = 0; cc[i] != NULL; i++)
		if (strlen(cc[i]) == n && strncasecmp(cc[i], name, n) == 0)
			return cc[i];
	return NULL;
}

/* Get an attribute value by exact name, or NULL. Caller unrefs. */
static dom_string *svg_get_attr(dom_node *el, const char *name)
{
	dom_string *an = NULL, *av = NULL;
	if (dom_string_create((const uint8_t *)name, strlen(name), &an)
			== DOM_NO_ERR && an != NULL) {
		dom_element_get_attribute(el, an, &av);
		dom_string_unref(an);
	}
	return av;
}

/* Value of the href attribute of `use`, however it is spelled.
 *
 * dom_element_get_attribute() matches an attribute only when BOTH its
 * namespace is NULL and its whole name is the one asked for -- but hubbub
 * parses `xlink:href` inside an SVG subtree into the xlink namespace with the
 * local name "href", so neither "href" nor "xlink:href" ever finds it. Walk
 * the attribute map instead, and take anything named href or *:href.
 *
 * Caller unrefs. */
static dom_string *svg_href_attr(dom_node *el)
{
	dom_namednodemap *attrs = NULL;
	dom_string *value = NULL;
	uint32_t count = 0, i;

	if (dom_node_get_attributes(el, &attrs) != DOM_NO_ERR || attrs == NULL)
		return NULL;

	dom_namednodemap_get_length(attrs, &count);
	for (i = 0; i < count && value == NULL; i++) {
		dom_node *a = NULL;
		dom_string *an = NULL;

		if (dom_namednodemap_item(attrs, i, &a) != DOM_NO_ERR ||
				a == NULL)
			continue;

		if (dom_node_get_node_name(a, &an) == DOM_NO_ERR &&
				an != NULL) {
			const char *nm = dom_string_data(an);
			size_t nl = dom_string_byte_length(an);

			if ((nl == 4 && strncasecmp(nm, "href", 4) == 0) ||
			    (nl > 5 && nm[nl - 5] == ':' &&
			     strncasecmp(nm + nl - 4, "href", 4) == 0))
				dom_node_get_node_value(a, &value);

			dom_string_unref(an);
		}
		dom_node_unref(a);
	}

	dom_namednodemap_unref(attrs);
	return value;
}

/* Does this element establish an SVG viewport, i.e. is its `viewBox` an
 * attribute the renderer must honour? <symbol> and a nested <svg> do; a <g>
 * (or anything else a <use> may point at) does not, whatever attribute the
 * author wrote on it. */
static bool svg_is_viewport_el(dom_node *n)
{
	dom_string *nm = NULL;
	bool viewport = false;

	if (n == NULL)
		return false;

	dom_node_get_node_name(n, &nm);
	if (nm != NULL) {
		size_t l = dom_string_byte_length(nm);
		const char *d = dom_string_data(nm);

		viewport = (l == 3 && strncasecmp(d, "svg", 3) == 0) ||
			   (l == 6 && strncasecmp(d, "symbol", 6) == 0);
		dom_string_unref(nm);
	}

	return viewport;
}

/* Resolve <use href="#id"> / <use xlink:href="#id"> to the referenced element
 * in the owning document (SVG sprite instancing), or NULL. Caller unrefs. */
static dom_node *svg_use_target(dom_node *use)
{
	dom_node *target = NULL;

	{
		dom_string *av = svg_href_attr(use);
		if (av == NULL)
			return NULL;
		{
			const char *s = dom_string_data(av);
			size_t n = dom_string_byte_length(av);
			if (n > 1 && s[0] == '#') {
				dom_document *doc = NULL;
				dom_node_get_owner_document(use, &doc);
				if (doc != NULL) {
					dom_string *ids = NULL;
					if (dom_string_create(
						(const uint8_t *)(s + 1), n - 1,
						&ids) == DOM_NO_ERR &&
							ids != NULL) {
						dom_document_get_element_by_id(
							doc, ids, &target);
						dom_string_unref(ids);
					}
					dom_node_unref(doc);
				}
			}
		}
		dom_string_unref(av);
	}
	return target;
}

/* href/xlink:href of `use` that points OUTSIDE this document -- a sprite file
 * plus a fragment, as in `<use xlink:href="/img/megazord.svg#counter-rating">`.
 * Same-document references (a bare "#id") are handled by inlining instead, so
 * they return NULL here. Caller unrefs. */
static dom_string *svg_use_external_href(dom_node *use)
{
	dom_string *av = svg_href_attr(use);
	const char *s;
	size_t n;

	if (av == NULL)
		return NULL;

	s = dom_string_data(av);
	n = dom_string_byte_length(av);
	if (n > 1 && s[0] != '#' && memchr(s, '#', n) != NULL)
		return av;

	dom_string_unref(av);
	return NULL;
}

/* Does any element below (or at) \a node carry a `fill` attribute?
 *
 * Distinguishes an icon that leaves every shape's colour to the cascade from
 * a logo that paints its shapes itself -- see the root-fill injection in
 * svg_serialise(). */
static bool svg_subtree_has_fill(dom_node *node, unsigned depth)
{
	dom_node *child = NULL;
	bool found = false;

	if (depth > 64)
		return false;

	{
		dom_string *f = svg_get_attr(node, "fill");
		if (f != NULL) {
			dom_string_unref(f);
			return true;
		}
	}

	dom_node_get_first_child(node, &child);
	while (child != NULL && !found) {
		dom_node *next = NULL;
		dom_node_type t;

		if (dom_node_get_node_type(child, &t) == DOM_NO_ERR &&
				t == DOM_ELEMENT_NODE)
			found = svg_subtree_has_fill(child, depth + 1);

		dom_node_get_next_sibling(child, &next);
		dom_node_unref(child);
		child = next;
	}
	if (child != NULL)
		dom_node_unref(child);

	return found;
}

/**
 * Fetch a sprite symbol as this box's image object.
 *
 * `href` is the raw attribute value, "<file>#<symbol>". The box's colour is
 * appended to the fragment (percent-encoded, since a second '#' would not
 * survive) so that image/svg.c can resolve `currentColor` when it cuts the
 * symbol out. Keeping the colour in the URL also keeps the content cache
 * honest: two boxes wanting the same icon in different colours are two
 * contents, while the sprite itself is fetched once (llcache defragments).
 *
 * \return true if the object fetch was started (or is not worth retrying).
 */
/* Hold the declared size while the object is still being fetched.
 *
 * Layout decides "this box is replaced" by `box->object != NULL`, and every
 * inline <svg> here becomes an object fetched asynchronously -- so between
 * box construction and the fetch completing the box is laid out as an
 * ordinary inline, and CSS width does not apply to a non-replaced inline.
 * That is exactly what a freshly inserted `<svg width=42 height=42>`
 * measured: 0 wide by 42 high, the height from the style and the width the
 * width of an empty inline box. A second later, with the object in hand, the
 * same markup measured 42x42 -- which is how the html5test `svg.inline`
 * probe, and any script that inserts an icon and measures it, saw a zero.
 *
 * REPLACE_DIM is the flag that already exists for this: box_image() sets it
 * on an <img> whose width and height are both known up front, for the same
 * reason. Percentages are excluded because they are not known up front --
 * they resolve against a containing block layout has yet to size.
 */
static void svg_mark_declared_dims(struct box *box)
{
	enum css_width_e wtype;
	enum css_height_e htype;
	css_fixed value = 0;
	css_unit wunit = CSS_UNIT_PX, hunit = CSS_UNIT_PX;

	if (box->style == NULL)
		return;

	wtype = css_computed_width(box->style, &value, &wunit);
	htype = css_computed_height(box->style, &value, &hunit);

	if (wtype == CSS_WIDTH_SET &&
	    nscss_len_is_relative_to_box(wunit) == false &&
	    htype == CSS_HEIGHT_SET &&
	    nscss_len_is_relative_to_box(hunit) == false) {
		box->flags |= REPLACE_DIM;
	}
}

/* Is \a n an out-of-flow or zero-size <svg> whose element children are all
 * never rendered (a sprite)? samsung.com's 1776-node symbol sprite
 * (position:absolute, 0x0) was serialised on every <BODY> re-box: an
 * 838 KB data: URL and a style selection per node, doubling the
 * selections of each rebuild -- for a picture with nothing in it. */
static bool svg_is_invisible_sprite(dom_node *n, const struct box *box)
{
	static const char *const quiet[] = {
		"defs", "symbol", "title", "desc", "metadata", "style",
		"script", "linearGradient", "radialGradient", "pattern",
		"clipPath", "mask", "filter", "marker"
	};
	dom_node *child = NULL;
	bool any = false;

	if (box->style == NULL)
		return false;
	{
		css_fixed w = 0, h = 0;
		css_unit wu = CSS_UNIT_PX, hu = CSS_UNIT_PX;
		uint8_t pos = css_computed_position(box->style);
		bool zero =
			css_computed_width(box->style, &w, &wu) ==
				CSS_WIDTH_SET && w == 0 &&
			css_computed_height(box->style, &h, &hu) ==
				CSS_HEIGHT_SET && h == 0;

		if (zero == false && pos != CSS_POSITION_ABSOLUTE &&
		    pos != CSS_POSITION_FIXED)
			return false;
	}

	if (dom_node_get_first_child(n, &child) != DOM_NO_ERR)
		return false;
	while (child != NULL) {
		dom_node *next = NULL;
		dom_node_type t;

		if (dom_node_get_node_type(child, &t) == DOM_NO_ERR &&
		    t == DOM_ELEMENT_NODE) {
			dom_string *nm = NULL;
			bool ok = false;
			size_t i;

			if (dom_node_get_node_name(child, &nm) == DOM_NO_ERR &&
			    nm != NULL) {
				for (i = 0; i < sizeof(quiet) / sizeof(*quiet);
						i++) {
					if (strcasecmp(dom_string_data(nm),
						       quiet[i]) == 0) {
						ok = true;
						break;
					}
				}
				dom_string_unref(nm);
			}
			if (ok == false) {
				dom_node_unref(child);
				return false;
			}
			any = true;
		}
		if (dom_node_get_next_sibling(child, &next) != DOM_NO_ERR)
			next = NULL;
		dom_node_unref(child);
		child = next;
	}
	return any;
}

static bool svg_fetch_sprite(html_content *content, struct box *box,
		dom_string *href, const char *fgcolor, dom_string *viewbox,
		dom_string *rootfill)
{
	const char *h = dom_string_data(href);
	size_t hlen = dom_string_byte_length(href);
	size_t vlen = (viewbox != NULL) ? dom_string_byte_length(viewbox) : 0;
	size_t flen = (rootfill != NULL) ? dom_string_byte_length(rootfill) : 0;
	char *rel;
	size_t rlen;
	nsurl *url = NULL;
	bool ok;

	/* "<href>;fill=%23rrggbb[;vb=<viewBox>][;rf=<fill>]" */
	rel = malloc(hlen + vlen + flen * 3 + 32);
	if (rel == NULL)
		return false;
	memcpy(rel, h, hlen);
	rlen = hlen + (size_t) snprintf(rel + hlen, 16, ";fill=%%23%s",
			fgcolor + 1);
	if (vlen > 0) {
		size_t i;

		memcpy(rel + rlen, ";vb=", 4);
		rlen += 4;
		/* Spaces and commas would not survive the URL, and the
		 * viewBox is only ever four numbers: '_' stands in for both
		 * separators and svg_sprite_extract() puts spaces back. */
		for (i = 0; i < vlen; i++) {
			char ch = dom_string_data(viewbox)[i];

			rel[rlen++] = (ch == ' ' || ch == '	' || ch == ',') ?
					'_' : ch;
		}
		rel[rlen] = '\0';
	}
	if (flen > 0) {
		size_t i;

		memcpy(rel + rlen, ";rf=", 4);
		rlen += 4;
		for (i = 0; i < flen; i++) {
			char ch = dom_string_data(rootfill)[i];

			if (ch == '#') {
				memcpy(rel + rlen, "%23", 3);
				rlen += 3;
			} else if (ch == ';' || ch == ' ') {
				/* Neither can appear in a colour keyword or a hex
				 * triple; a fill this port cannot spell (a url(),
				 * an rgb()) is simply not carried. */
				break;
			} else {
				rel[rlen++] = ch;
			}
		}
		rel[rlen] = '\0';
	}

	if (nsurl_join(content->base_url, rel, &url) != NSERROR_OK) {
		free(rel);
		return false;
	}
	free(rel);

	{ char b[160];
	  snprintf(b, sizeof(b), "SPRITE %.140s\n", nsurl_access(url));
	  nsk_log(b); }

	box->flags |= IS_REPLACED | INLINE_SVG;
	svg_mark_declared_dims(box);
	ok = html_fetch_object(content, url, box, CONTENT_IMAGE,
			HTML_OBJECT_CONTENT);
	nsurl_unref(url);

	return ok;
}

/* First direct <use> child of node (Gitea wraps one <use> per icon), or NULL.
 * Transfers its reference to the caller. */
static dom_node *svg_first_use_child(dom_node *node)
{
	dom_node *c = NULL;

	dom_node_get_first_child(node, &c);
	while (c != NULL) {
		dom_node *next = NULL;
		dom_node_type t;
		bool is_use = false;

		if (dom_node_get_node_type(c, &t) == DOM_NO_ERR &&
				t == DOM_ELEMENT_NODE) {
			dom_string *cn = NULL;
			dom_node_get_node_name(c, &cn);
			if (cn != NULL) {
				is_use = (dom_string_byte_length(cn) == 3 &&
					strncasecmp(dom_string_data(cn),
						"use", 3) == 0);
				dom_string_unref(cn);
			}
		}
		if (is_use)
			return c;	/* transfer ref to caller */

		dom_node_get_next_sibling(c, &next);
		dom_node_unref(c);
		c = next;
	}
	return NULL;
}

/**
 * What the CASCADE says an element's `fill`/`stroke` is, as an SVG attribute
 * value, or NULL when it says nothing.
 *
 * The subtree is handed to libsvgtiny as a standalone document, so the
 * document's own stylesheets can never reach it; only what is written in the
 * markup survives. That loses the ordinary way an icon set is coloured --
 * `.social-icons__link path { fill: #999 }` over a `<path fill="#000">` --
 * because SVG 1.1 6.4 gives a presentation attribute the weight of an author
 * rule of specificity 0, so any real declaration beats it, but the
 * serialisation kept only the attribute. Resolving the paint here and
 * emitting it in the attribute's place restores that order; where the cascade
 * says nothing (CSS_FILL_UNSET) the markup is left exactly as it was.
 */
struct svg_paint {
	char fill[16];		/**< "" when the cascade is silent */
	char stroke[16];
	/* The alpha the colour above lost, as an SVG opacity value ("" when the
	 * paint is opaque and nothing need be emitted). `fill` and `stroke` are
	 * `#rrggbb` strings because that is all SVG paint syntax has room for;
	 * an rgba() colour's alpha rides alongside as
	 * `fill-opacity`/`stroke-opacity`, which svgtiny reads into
	 * svgtiny_shape::fill_opacity. */
	char fill_op[8];
	char stroke_op[8];
};

static void svg_paint_str(uint8_t type, css_color colour,
		const css_computed_style *style, char *out, size_t outlen,
		char *opout, size_t opoutlen)
{
	css_color c = colour;
	unsigned alpha;

	out[0] = '\0';
	opout[0] = '\0';

	switch (type) {
	case CSS_FILL_NONE:
		snprintf(out, outlen, "none");
		return;
	case CSS_FILL_CURRENT_COLOR:
		css_computed_color(style, &c);
		break;
	case CSS_FILL_COLOR:
		break;
	default:		/* UNSET / INHERIT: nothing was declared */
		return;
	}

	/* A fully transparent paint is nothing painted at all, and svgtiny has
	 * no alpha to give it. */
	if ((c >> 24) == 0) {
		snprintf(out, outlen, "none");
		return;
	}

	snprintf(out, outlen, "#%02x%02x%02x",
			(unsigned) ((c >> 16) & 0xff),
			(unsigned) ((c >> 8) & 0xff),
			(unsigned) (c & 0xff));

	/* libcss colours are 0xAARRGGBB with 0xff opaque. A partly transparent
	 * paint used to be flattened to its RGB here and painted solid:
	 * apple.com draws its whole global nav as inline SVG whose
	 * `fill: currentColor` resolves to rgba(0, 0, 0, .8), so every label came
	 * out full black instead of the #333 the page asks for -- the "heavy"
	 * nav that reads as a coarse font but is not text at all. */
	alpha = (c >> 24) & 0xff;
	if (alpha < 255) {
		unsigned milli = (alpha * 1000u + 127u) / 255u;

		snprintf(opout, opoutlen, "%u.%03u",
				milli / 1000u, milli % 1000u);
	}
}

/** Read a computed style's paint into  paint. */
static void svg_paint_read(const css_computed_style *style,
		struct svg_paint *paint)
{
	css_color colour = 0;
	uint8_t type;

	paint->fill[0] = paint->stroke[0] = '\0';
	paint->fill_op[0] = paint->stroke_op[0] = '\0';
	if (style == NULL)
		return;

	/* One call per statement: the accessor writes the colour through an
	 * out-parameter, and C does not order that against the evaluation of
	 * the other argument -- gcc reads the (still zero) colour first and
	 * passes a transparent paint, which turned every icon into
	 * fill="none". */
	type = css_computed_fill(style, &colour);
	svg_paint_str(type, colour, style, paint->fill, sizeof(paint->fill),
			paint->fill_op, sizeof(paint->fill_op));

	colour = 0;
	type = css_computed_stroke(style, &colour);
	svg_paint_str(type, colour, style, paint->stroke,
			sizeof(paint->stroke),
			paint->stroke_op, sizeof(paint->stroke_op));
}

/**
 * True if EL carries NAME and the cascade never saw the value.
 *
 * A `fill`/`stroke` presentation attribute reaches the cascade as a hint
 * (css_hint_svg_paint()), so for every value nscss_parse_svg_paint() can read
 * the computed paint already IS the attribute unless a real declaration beat
 * it -- and then the computed value is the answer. What the hint cannot
 * carry -- `url(#grad)`, a var() reference, a syntax the parser does not
 * know -- is invisible to the cascade, and there an inherited computed value
 * must not be allowed to displace the attribute.
 */
static bool svg_attr_outside_cascade(dom_node *el, const char *name)
{
	dom_string *v = svg_get_attr(el, name);
	css_color colour;
	uint8_t type;
	bool outside;

	if (v == NULL)
		return false;

	outside = (nscss_parse_svg_paint((const char *) dom_string_data(v),
			&type, &colour) == false);
	dom_string_unref(v);

	return outside;
}

/**
 * Let an element's own fill/stroke attribute outrank an inherited value.
 *
 * `fill` and `stroke` inherit, and libcss hands back the inherited value with
 * no sign that it was not declared here -- but svg_emit_attrs() drops the
 * element's presentation attribute whenever the paint is set, assuming the
 * cascade overrode it. Inheritance does not override a presentation
 * attribute; only a declaration for this element does.
 *
 * A computed paint equal to the parent's is taken as inherited, so the
 * attribute stands -- but only for a value the cascade never saw. Anything
 * nscss_parse_svg_paint() can read is a presentational hint by the time the
 * style is selected, so inheritance can no longer be confused with a rule
 * that happens to name the parent's colour: vimeo.com paints group and path
 * alike with `fill-current`, and the path's own `fill="rgb(0,0,0)"` used to
 * look inherited and stand, blacking out every navigation glyph. Netflix's
 * footer icons -- `.Hawkins-Icon{fill:currentColor}` on the <svg> with a
 * `<path fill="none">` bounding box in front of the glyph -- are now settled
 * by the cascade too, the hinted "none" outranking the inherited white that
 * once made each icon a solid white square.
 */
static void svg_keep_own_paint(dom_node *el,
		const css_computed_style *parent_style,
		struct svg_paint *paint)
{
	struct svg_paint inherited;

	svg_paint_read(parent_style, &inherited);

	if (paint->fill[0] != '\0' &&
			strcmp(paint->fill, inherited.fill) == 0 &&
			svg_attr_outside_cascade(el, "fill")) {
		paint->fill[0] = paint->fill_op[0] = '\0';
	}

	if (paint->stroke[0] != '\0' &&
			strcmp(paint->stroke, inherited.stroke) == 0 &&
			svg_attr_outside_cascade(el, "stroke")) {
		paint->stroke[0] = paint->stroke_op[0] = '\0';
	}
}

/**
 * Select an element's style and read its paint out of it.
 *
 * Goes through html_box_get_style() with the per-element style cache ON,
 * the same cache the box tree uses. An inline <svg> has no boxes below its
 * root, so nothing else ever caches its descendants -- and every re-box of
 * the <svg> (any mutation inside it climbs to it: a fresh <g> has no box to
 * splice under, APPNO r=7) re-selected the whole subtree from scratch.
 * speedtest.net's four 34x34 "loading dots" icons are ~250 elements each,
 * re-rendered by React every animation frame: 86 re-boxes, 85,590
 * selections, 58.5 s of a 2-minute run at 0.68 ms per selection through
 * Tailwind + MUI sheets (NSDBG 2026-09-02). With the cache a frame
 * re-selects only the nodes React actually replaced.
 *
 * The cache's invalidation already covers boxless nodes: dom_event.c drops
 * an entry on a style write, rechecks it on a class/attribute change, and
 * a parent whose computed style really changes gets a new interned pointer,
 * which fails the children's parent_style identity test. Presentation
 * attributes (fill="", stroke="") are read straight off the DOM by
 * svg_keep_own_paint(), not from the cached style, so they stay fresh.
 *
 * \param parent_style  computed style of the element above, for inheritance
 * \return the selection result, which owns  parent_style for the children
 *         and must be destroyed by the caller, or NULL
 */
static css_select_results *svg_paint_of(html_content *c, dom_node *el,
		const css_computed_style *parent_style,
		struct svg_paint *paint)
{
	css_select_results *styles;

	paint->fill[0] = paint->stroke[0] = '\0';
	paint->fill_op[0] = paint->stroke_op[0] = '\0';

	if (c == NULL || c->select_ctx == NULL)
		return NULL;

	styles = html_box_get_style(c, parent_style,
			c->unit_len_ctx.root_style, el, true);
	if (styles == NULL)
		return NULL;

	if (styles->styles[CSS_PSEUDO_ELEMENT_NONE] == NULL) {
		css_select_results_destroy(styles);
		return NULL;
	}

	svg_paint_read(styles->styles[CSS_PSEUDO_ELEMENT_NONE], paint);

	return styles;
}

/**
 * Substitute a `var(--name[, fallback])` attribute value.
 *
 * An inline <svg> is serialised to a standalone data: URL, so libsvgtiny sees
 * the attributes as plain text with no CSS context -- and a presentation
 * attribute written as a custom property reference is dropped, leaving the
 * paint at its initial black. theguardian.com's masthead wordmark is
 * `fill="var(--masthead-nav-link-text)"` on a dark blue bar, so the logo came
 * out black on blue.
 *
 * The reference is resolved here, against the element's own computed style,
 * while that style is still to hand. Only the whole-value form is handled:
 * a var() spliced into a larger value (a transform, a path) would need the
 * token-level substitution libcss does for real declarations.
 *
 * \param style  computed style of the element carrying the attribute
 * \param val    attribute value
 * \param len    its length in bytes
 * \param out    receives the substitution, to be freed by the caller
 * 
eturn true if  out was set
 */
/*
 * A custom property routinely names another one. nike.com's search magnifier
 * is `fill="var(--podium-cds-color-text-primary, #111111)"`, and `:root` says
 * `--podium-cds-color-text-primary: var(--podium-cds-color-black)`; libcss
 * hands back that definition's text unresolved, so a single substitution
 * emitted `fill="var(--podium-cds-color-black)"` -- which svgtiny cannot read,
 * leaving the path on the root <svg>'s `fill="none"`, i.e. invisible. And it
 * threw away the author's own `#111111` fallback to do it. So follow the
 * chain, taking the fallback at whichever level first fails to resolve.
 */
static bool svg_expand_var(const css_computed_style *style,
		const char *val, size_t len, char **out)
{
	char *owned = NULL;	/* the current value, once we allocated it */
	unsigned hops;

	*out = NULL;

	if (style == NULL)
		return false;

	/* Each pass consumes one var(); the cap stops a definition that
	 * refers back to itself from spinning. */
	for (hops = 0; hops < 8; hops++) {
		const char *name, *fallback = NULL;
		size_t name_len, fallback_len = 0, i;
		lwc_string *lname;
		char *value = NULL;
		bool resolved = false;

		if (len < 6 || strncasecmp(val, "var(", 4) != 0 ||
				val[len - 1] != ')')
			break;		/* not (or no longer) a reference */

		name = val + 4;
		name_len = len - 5;

		/* Split off the fallback at the first top-level comma. */
		for (i = 0; i < name_len; i++) {
			if (name[i] == ',') {
				fallback = name + i + 1;
				fallback_len = name_len - i - 1;
				name_len = i;
				break;
			}
		}

		while (name_len > 0 &&
				isspace((unsigned char) name[name_len - 1]))
			name_len--;
		while (name_len > 0 && isspace((unsigned char) *name)) {
			name++;
			name_len--;
		}

		if (name_len < 3 || name[0] != '-' || name[1] != '-')
			break;

		if (lwc_intern_string(name, name_len, &lname) != lwc_error_ok)
			break;

		if (css_computed_custom_property(style, lname, &value) ==
				CSS_OK && value != NULL && value[0] != '\0') {
			resolved = true;
		} else {
			free(value);
			value = NULL;
		}
		lwc_string_unref(lname);

		if (resolved == false) {
			/* Undefined: the author's fallback is the answer, and
			 * it may itself be a var(). */
			while (fallback_len > 0 &&
					isspace((unsigned char) *fallback)) {
				fallback++;
				fallback_len--;
			}
			while (fallback_len > 0 && isspace((unsigned char)
					fallback[fallback_len - 1]))
				fallback_len--;

			if (fallback == NULL || fallback_len == 0)
				break;	/* nothing left to try */

			value = malloc(fallback_len + 1);
			if (value == NULL)
				break;
			memcpy(value, fallback, fallback_len);
			value[fallback_len] = '\0';
		}

		/* `fallback` points into the buffer being freed here, so it
		 * must not be read past this point. */
		free(owned);
		owned = value;
		val = owned;
		len = strlen(owned);
	}

	if (owned == NULL)
		return false;	/* nothing was substituted */

	/* The chain ran out while still naming a property (undefined, and no
	 * fallback anywhere along it). Emitting that is worse than emitting
	 * nothing: report failure and let the caller fall back. */
	len = strlen(owned);
	if (len >= 6 && strncasecmp(owned, "var(", 4) == 0 &&
			owned[len - 1] == ')') {
		free(owned);
		return false;
	}

	*out = owned;
	return true;
}

/* ---- stroke geometry from the cascade ------------------------------------
 *
 * The paint above is a real CSS property; the stroke GEOMETRY is not. libcss
 * has no stroke-width, stroke-dasharray, stroke-dashoffset, stroke-linecap or
 * stroke-linejoin, so a declaration in a stylesheet was dropped at parse time
 * and never reached anything -- while the same declaration in a `style`
 * attribute did, because that attribute is serialised into the picture as it
 * stands and svgtiny reads all five out of it.
 *
 * css.c's rewrite pass now mirrors each into a `--ns-stroke-*` custom
 * property beside it (nscss_rewrite_svg_stroke), and they are read back here
 * and emitted as presentation attributes. apple.com's inline-video progress
 * ring is styled entirely from the sheet -- `stroke-width: 6px`,
 * `stroke-linecap: round` on `.play-progress-circle` -- so it drew at the SVG
 * initial 1px until this (2026-09-10).
 *
 * Custom properties inherit, so an element sees its ancestor's carrier as its
 * own. That is what these five do in SVG too, and svgtiny copies its parse
 * state down the tree the same way, so only a value that DIFFERS from the
 * parent's is emitted. Which also settles the precedence question the paint
 * code needs svg_keep_own_paint() for: an element whose carrier is merely
 * inherited keeps its own presentation attribute, and one the cascade really
 * names has that attribute replaced -- the order SVG 1.1 6.4 asks for.
 */

#define SVG_STROKE_MAX 5	/* nscss_svg_presentation_count() */
#define SVG_STROKE_VALUE 96

struct svg_stroke {
	char v[SVG_STROKE_MAX][SVG_STROKE_VALUE];	/**< "" = nothing */
};

/** Index of a stroke-geometry property by name, or -1. */
static int svg_stroke_index(const char *name, size_t len)
{
	uint32_t i, n = nscss_svg_presentation_count();

	if (n > SVG_STROKE_MAX)
		n = SVG_STROKE_MAX;

	for (i = 0; i != n; i++) {
		const char *p = nscss_svg_presentation_name(i);

		if (strlen(p) == len && strncasecmp(name, p, len) == 0)
			return (int) i;
	}

	return -1;
}

/**
 * Read the five carriers out of a computed style.
 *
 * The value is validated again on the way out: `--ns-stroke-width` is an
 * ordinary custom property that any page can also set for itself, and what
 * comes back here is emitted into the picture. Anything the renderer cannot
 * act on is dropped rather than handed over as a length it will read as 0.
 */
static void svg_stroke_read(const css_computed_style *style,
		struct svg_stroke *out)
{
	static lwc_string *carrier[SVG_STROKE_MAX];
	uint32_t i, n = nscss_svg_presentation_count();

	memset(out, 0, sizeof(*out));

	/* Nothing in this process has ever carried one: five interned lookups
	 * per element per serialisation, for a page that cannot have them. */
	if (style == NULL || nscss_svg_carrier_minted() == false)
		return;
	if (n > SVG_STROKE_MAX)
		n = SVG_STROKE_MAX;

	for (i = 0; i != n; i++) {
		char *value = NULL, *expanded = NULL;
		const char *v;
		size_t len;

		if (carrier[i] == NULL) {
			const char *name = nscss_svg_carrier_name(i);

			if (lwc_intern_string(name, strlen(name),
					&carrier[i]) != lwc_error_ok)
				continue;
		}

		if (css_computed_custom_property(style, carrier[i],
				&value) != CSS_OK || value == NULL)
			continue;

		v = value;
		if (svg_expand_var(style, value, strlen(value), &expanded))
			v = expanded;

		while (*v != '\0' && isspace((unsigned char) *v))
			v++;
		len = strlen(v);
		/* None of the five has a `!` in any value it can take, so
		 * anything from one on is a priority marker riding along in
		 * the text. svgtiny would read it as another dash length. */
		if (memchr(v, '!', len) != NULL)
			len = (size_t) ((const char *) memchr(v, '!', len) - v);
		while (len > 0 && isspace((unsigned char) v[len - 1]))
			len--;

		if (len > 0 && len < sizeof(out->v[i])) {
			memcpy(out->v[i], v, len);
			out->v[i][len] = '\0';
			if (nscss_svg_presentation_supports(
					nscss_svg_presentation_name(i),
					out->v[i]) == false)
				out->v[i][0] = '\0';
		}

		free(expanded);
		free(value);
	}
}

/** Keep only what this element's cascade says that its parent's did not. */
static void svg_stroke_own(struct svg_stroke *stroke,
		const struct svg_stroke *parent)
{
	uint32_t i, n = nscss_svg_presentation_count();

	if (parent == NULL)
		return;
	if (n > SVG_STROKE_MAX)
		n = SVG_STROKE_MAX;

	for (i = 0; i != n; i++) {
		if (stroke->v[i][0] != '\0' &&
				strcmp(stroke->v[i], parent->v[i]) == 0)
			stroke->v[i][0] = '\0';
	}
}

/** Emit what is left as presentation attributes. */
static void svg_stroke_emit(struct sbuf *b, const struct svg_stroke *stroke)
{
	uint32_t i, n = nscss_svg_presentation_count();

	if (n > SVG_STROKE_MAX)
		n = SVG_STROKE_MAX;

	for (i = 0; i != n; i++) {
		const char *name;

		if (stroke->v[i][0] == '\0')
			continue;
		name = nscss_svg_presentation_name(i);
		sbuf_ch(b, ' ');
		sbuf_str(b, name);
		sbuf_str(b, "=\"");
		sbuf_esc(b, stroke->v[i], strlen(stroke->v[i]), true);
		sbuf_ch(b, '"');
	}
}

/**
 * Is  name a paint attribute -- one whose value is a colour?
 *
 * Only these get the currentColor rescue below; a var() left in a `d` or a
 * `transform` is not a colour and must be handed to svgtiny unchanged.
 */
static bool svg_is_paint_attr(const char *name, size_t len)
{
	return (len == 4 && strncasecmp(name, "fill", 4) == 0) ||
		(len == 6 && strncasecmp(name, "stroke", 6) == 0) ||
		(len == 4 && strncasecmp(name, "stop", 4) == 0) ||
		(len == 10 && strncasecmp(name, "stop-color", 10) == 0) ||
		(len == 5 && strncasecmp(name, "color", 5) == 0);
}

/** Is  val a whole-value `var(...)` reference? */
static bool svg_is_var_ref(const char *val, size_t len)
{
	return len >= 6 && strncasecmp(val, "var(", 4) == 0 &&
			val[len - 1] == ')';
}

static void svg_emit_attrs(dom_node *el, struct sbuf *b, const char *fgcolor,
		const struct svg_paint *paint,
		const struct svg_stroke *stroke,
		const css_computed_style *style)
{
	dom_namednodemap *attrs = NULL;
	uint32_t count = 0, i;

	if (dom_node_get_attributes(el, &attrs) != DOM_NO_ERR || attrs == NULL)
		return;

	dom_namednodemap_get_length(attrs, &count);
	for (i = 0; i < count; i++) {
		dom_node *a = NULL;
		dom_string *an = NULL, *av = NULL;

		if (dom_namednodemap_item(attrs, i, &a) != DOM_NO_ERR ||
				a == NULL)
			continue;

		dom_node_get_node_name(a, &an);
		dom_node_get_node_value(a, &av);

		if (an != NULL) {
			const char *anm = dom_string_data(an);
			size_t anl = dom_string_byte_length(an);

			/* We emit our own namespace declarations on the root,
			 * so drop any xmlns* attributes to avoid duplicates. */
			/* Drop the presentation attribute the cascade has
			 * overridden; it is emitted from the computed value
			 * by the caller. */
			if (paint != NULL && ((anl == 4 &&
					strncasecmp(anm, "fill", 4) == 0 &&
					paint->fill[0] != '\0') ||
					(anl == 6 &&
					strncasecmp(anm, "stroke", 6) == 0 &&
					paint->stroke[0] != '\0') ||
					/* Same for the opacity that goes with
					 * an emitted paint: two `fill-opacity`
					 * attributes on one element is not
					 * XML, and an ill-formed document
					 * loses the whole graphic. */
					(anl == 12 &&
					strncasecmp(anm, "fill-opacity",
							12) == 0 &&
					paint->fill_op[0] != '\0') ||
					(anl == 14 &&
					strncasecmp(anm, "stroke-opacity",
							14) == 0 &&
					paint->stroke_op[0] != '\0'))) {
				/* skip */
			} else if (stroke != NULL &&
					svg_stroke_index(anm, anl) >= 0 &&
					stroke->v[svg_stroke_index(anm,
							anl)][0] != '\0') {
				/* The cascade named this one for this
				 * element, and it is emitted from the
				 * computed value below. Two attributes of
				 * one name is not XML, and an ill-formed
				 * document loses the whole graphic. */
			} else if (svg_attr_name_ok(anm, anl) == false) {
				/* Would make the serialised document
				 * ill-formed, and XML has no error recovery:
				 * emitting it loses the whole graphic. */
			} else if (anl < 5 || strncasecmp(anm, "xmlns", 5) != 0) {
				const char *canon = svg_norm_attr(anm, anl);
				sbuf_ch(b, ' ');
				if (canon != NULL)
					sbuf_str(b, canon);
				else
					sbuf_esc(b, anm, anl, true);
				sbuf_str(b, "=\"");
				if (av != NULL) {
					const char *avm = dom_string_data(av);
					size_t avl = dom_string_byte_length(av);
					char *expanded = NULL;


					if (fgcolor != NULL && avl == 12 &&
					    strncasecmp(avm, "currentColor",
							12) == 0)
						sbuf_str(b, fgcolor);
					else if (svg_expand_var(style, avm, avl,
							&expanded)) {
						sbuf_esc(b, expanded,
							strlen(expanded), true);
						free(expanded);
					} else if (fgcolor != NULL &&
							svg_is_paint_attr(anm,
								anl) &&
							svg_is_var_ref(avm,
								avl))
						sbuf_str(b, fgcolor);
					else
						sbuf_esc(b, avm, avl, true);
				}
				sbuf_ch(b, '"');
			}
		}

		if (an != NULL)
			dom_string_unref(an);
		if (av != NULL)
			dom_string_unref(av);
		dom_node_unref(a);
	}

	dom_namednodemap_unref(attrs);
}

static void svg_serialise(dom_node *node, struct sbuf *b,
		const char *fgcolor, bool root, unsigned depth,
		html_content *content, const css_computed_style *parent_style,
		const struct svg_stroke *parent_stroke)
{
	struct svg_paint paint;
	struct svg_stroke stroke;
	css_select_results *styles = NULL;
	const css_computed_style *style = parent_style;
	dom_node_type type;
	dom_string *nm = NULL;
	const char *tag;
	size_t tagl;
	const char *ename;
	size_t enamel;
	char namebuf[64];
	dom_node *child = NULL;

	if (b->err)
		return;
	if (depth > 64) {	/* guard against pathologically nested SVG */
		b->err = true;
		return;
	}
	if (dom_node_get_node_type(node, &type) != DOM_NO_ERR)
		return;

	if (type == DOM_TEXT_NODE || type == DOM_CDATA_SECTION_NODE) {
		dom_string *v = NULL;
		dom_node_get_node_value(node, &v);
		if (v != NULL) {
			sbuf_esc(b, dom_string_data(v),
				 dom_string_byte_length(v), false);
			dom_string_unref(v);
		}
		return;
	}
	if (type != DOM_ELEMENT_NODE)
		return;

	if (dom_node_get_node_name(node, &nm) != DOM_NO_ERR || nm == NULL)
		return;
	tag = dom_string_data(nm);
	tagl = dom_string_byte_length(nm);
	ename = svg_norm_element(tag, tagl, namebuf, sizeof namebuf);
	enamel = strlen(ename);

	if (root) {
		/* The <svg> element itself already went through box
		 * construction, so its computed style is to hand -- and is
		 * what the subtree inherits from. */
		svg_paint_read(parent_style, &paint);
		svg_stroke_read(parent_style, &stroke);
	} else {
		styles = svg_paint_of(content, node, parent_style, &paint);
		if (styles != NULL)
			style = styles->styles[CSS_PSEUDO_ELEMENT_NONE];
		svg_keep_own_paint(node, parent_style, &paint);
		svg_stroke_read(style, &stroke);
	}
	/* Only what this element's own cascade added: svgtiny inherits the
	 * rest down its parse state, and an inherited value must not displace
	 * a presentation attribute. */
	svg_stroke_own(&stroke, parent_stroke);

	/* <use href="#id"> instances a sprite symbol defined elsewhere in the
	 * document; svgtiny can't follow the reference across our per-icon
	 * serialisation, so resolve it here by inlining the target's content
	 * (a <symbol>/<svg> wrapper contributes its children; any other target
	 * is emitted whole). */
	if (enamel == 3 && strncmp(ename, "use", 3) == 0) {
		dom_node *target = svg_use_target(node);
		if (target == NULL && content != NULL) {
			/* Names a symbol this document does not have YET: the
			 * sprite is still in flight. Say so, so nsk_box_svg()
			 * can register the icon for a retry. */
			dom_string *av = svg_href_attr(node);

			if (av != NULL) {
				if (dom_string_byte_length(av) > 1 &&
				    dom_string_data(av)[0] == '#')
					content->kos_svg_use_missed = true;
				dom_string_unref(av);
			}
		}
		if (target != NULL) {
			bool wrapper = svg_is_viewport_el(target);
			if (wrapper) {
				dom_node *tc = NULL;
				dom_node_get_first_child(target, &tc);
				while (tc != NULL) {
					dom_node *tnext = NULL;
					svg_serialise(tc, b, fgcolor, false,
							depth + 1, content,
							parent_style,
							parent_stroke);
					dom_node_get_next_sibling(tc, &tnext);
					dom_node_unref(tc);
					tc = tnext;
				}
			} else {
				svg_serialise(target, b, fgcolor, false,
						depth + 1, content,
						parent_style, parent_stroke);
			}
			dom_node_unref(target);
		}
		if (styles != NULL)
			css_select_results_destroy(styles);
		dom_string_unref(nm);
		return;
	}

	sbuf_ch(b, '<');
	sbuf_add(b, ename, enamel);
	if (root) {
		sbuf_str(b, " xmlns=\"http://www.w3.org/2000/svg\""
			    " xmlns:xlink=\"http://www.w3.org/1999/xlink\"");
		/* A sprite icon is <svg><use href="#sym"></svg> with the sizing
		 * viewBox living on the referenced symbol, not the visible <svg>.
		 * Adopt the target's viewBox so the inlined coordinates scale to
		 * the icon box instead of overflowing it. */
		{
			dom_string *vb = svg_get_attr(node, "viewBox");
			if (vb == NULL)
				vb = svg_get_attr(node, "viewbox");
			if (vb == NULL) {
				dom_node *u = svg_first_use_child(node);
				if (u != NULL) {
					dom_node *t = svg_use_target(u);
					/* ...but ONLY from a target that
					 * establishes a viewport. `viewBox` has
					 * no meaning on a <g> (SVG 1.1 7.7:
					 * only svg, symbol, image, marker,
					 * pattern and view carry one), so a
					 * sprite that keeps its shapes in
					 * `<g id=... viewBox="0 0 92 12">`
					 * hands out a box its own drawing does
					 * not fit in, and adopting it scaled
					 * the icon to a viewport smaller than
					 * the paths -- the overflow then being
					 * clipped away. cbsnews.com's "THE
					 * FREE PRESS" logo is 16 units tall in
					 * a <g> claiming 12, so the bottom
					 * quarter of every letter was cut off;
					 * Chrome ignores the attribute and
					 * draws the group 1:1. */
					if (t != NULL &&
					    svg_is_viewport_el(t) == false) {
						dom_node_unref(t);
						t = NULL;
					}
					if (t != NULL) {
						dom_string *tvb =
							svg_get_attr(t, "viewBox");
						if (tvb == NULL)
							tvb = svg_get_attr(t,
								"viewbox");
						if (tvb != NULL) {
							sbuf_str(b,
								" viewBox=\"");
							sbuf_esc(b,
								dom_string_data(tvb),
								dom_string_byte_length(tvb),
								true);
							sbuf_ch(b, '"');
							dom_string_unref(tvb);
						}
						dom_node_unref(t);
					}
					dom_node_unref(u);
				}
			} else {
				dom_string_unref(vb);
			}
		}
		/* Icon fonts like Octicons colour their glyphs via CSS
		 * `fill: currentColor` on the .octicon class; the <path>s carry
		 * no fill attribute of their own, so svgtiny would default them to
		 * black. Inject the box's colour as the root fill (svgtiny copies
		 * parse state down, so fill-less children inherit it).
		 *
		 * Only when the subtree names no fill at all, though. A logo
		 * that paints its own shapes has made its colour decisions
		 * already, and a shape it deliberately left unfilled means the
		 * SVG initial value -- black. Injecting there turned the band
		 * of the Red Hat logo (a fill-less <path> drawn over the red
		 * hat) into the link colour. */
		if (fgcolor != NULL && style == NULL) {
			/* ...and ONLY where the cascade could not be consulted at
			 * all. `fill` is a real CSS property here
			 * (svg_paint_read()), so a sheet that says
			 * `fill: currentColor` already lands in paint.fill below,
			 * resolved against this box's colour -- which is the case
			 * the injection was written for.
			 *
			 * Injecting whenever nobody named a fill is a different
			 * thing, and wrong: SVG's initial fill is black, so a bare
			 * <svg class="icon"> inside an <a> was painted in the UA
			 * LINK colour. samsung.com's header came out with a blue
			 * cart -- the only utility that is an <a>, the rest being
			 * <button>s, hence black -- and a purple wordmark, that
			 * link having been visited. Chrome paints both black. */
			/* Not when the cascade named a fill for the root:
			 * that one is emitted below, and two fill
			 * attributes on one element is not XML. */
			if (!svg_subtree_has_fill(node, 0) &&
					paint.fill[0] == 0) {
				sbuf_str(b, " fill=\"");
				sbuf_str(b, fgcolor);
				sbuf_ch(b, '"');
			}
		}
	}
	svg_emit_attrs(node, b, fgcolor, &paint, &stroke, style);
	if (paint.fill[0] != '\0') {
		sbuf_str(b, " fill=\"");
		sbuf_str(b, paint.fill);
		sbuf_ch(b, '"');
		if (paint.fill_op[0] != '\0') {
			sbuf_str(b, " fill-opacity=\"");
			sbuf_str(b, paint.fill_op);
			sbuf_ch(b, '"');
		}
	}
	if (paint.stroke[0] != '\0') {
		sbuf_str(b, " stroke=\"");
		sbuf_str(b, paint.stroke);
		sbuf_ch(b, '"');
		if (paint.stroke_op[0] != '\0') {
			sbuf_str(b, " stroke-opacity=\"");
			sbuf_str(b, paint.stroke_op);
			sbuf_ch(b, '"');
		}
	}
	svg_stroke_emit(b, &stroke);
	sbuf_ch(b, '>');

	dom_node_get_first_child(node, &child);
	while (child != NULL) {
		dom_node *next = NULL;
		svg_serialise(child, b, fgcolor, false, depth + 1,
				content, style, &stroke);
		dom_node_get_next_sibling(child, &next);
		dom_node_unref(child);
		child = next;
	}

	sbuf_str(b, "</");
	sbuf_add(b, ename, enamel);
	sbuf_ch(b, '>');

	if (styles != NULL)
		css_select_results_destroy(styles);
	dom_string_unref(nm);
}

/* ---- entry point ------------------------------------------------------- */

/* ---- sprite symbols that arrive late ----------------------------------- */

/* exported interface documented in html/svg_inline.h */
void nsk_svg_use_pending(html_content *c, dom_node *svg)
{
	int i;

	if (c == NULL || svg == NULL)
		return;

	for (i = 0; i < c->kos_svg_use_n; i++) {
		if (c->kos_svg_use[i] == svg)
			return;
	}
	if (c->kos_svg_use_n == NSK_KOS_SVGUSE_CAP) {
		/* Past the cap the icon is dropped and can never be woken.
		 * Say so once: a page whose whole icon set is one <use> per
		 * icon runs past 64 easily, and the symptom -- some icons
		 * come back on the retry and the rest never do -- is
		 * otherwise indistinguishable from a sprite that never
		 * arrived. */
		{
		  static int said = 0;
		  if (said == 0) { said = 1;
			nsk_log("SVGUSE cap reached, further icons dropped\n");
		  } }
		return;
	}

	c->kos_svg_use[c->kos_svg_use_n++] = dom_node_ref(svg);

	{
	  static int budget = 40;
	  if (budget > 0) { budget--; char b[80];
		snprintf(b, sizeof(b), "SVGUSE pending n=%d\n",
			 c->kos_svg_use_n);
		nsk_log(b); } }
}

/* Does this freshly inserted subtree define sprite symbols?
 *
 * A sprite is `<svg style="display:none"><symbol id="bars">...</symbol>...`,
 * inserted whole -- sometimes as that <svg>, sometimes inside the wrapper a
 * script put it in. An ICON is `<svg><use href="#bars"></svg>` and pages
 * insert those by the hundred, so the test has to tell them apart or the
 * retry fires on every icon: look for a <symbol>, bounded, and stop at the
 * first one.
 */
static bool svg_subtree_has_symbol(dom_node *n, int *budget)
{
	dom_node *child = NULL;
	dom_node_type type;
	bool found = false;

	if (--(*budget) < 0)
		return false;
	if (dom_node_get_node_type(n, &type) != DOM_NO_ERR ||
	    type != DOM_ELEMENT_NODE)
		return false;

	{
		dom_string *nm = NULL;

		if (dom_node_get_node_name(n, &nm) == DOM_NO_ERR &&
		    nm != NULL) {
			found = dom_string_byte_length(nm) == 6 &&
				strncasecmp(dom_string_data(nm),
					    "symbol", 6) == 0;
			dom_string_unref(nm);
		}
	}
	if (found)
		return true;

	if (dom_node_get_first_child(n, &child) != DOM_NO_ERR)
		return false;
	while (child != NULL) {
		dom_node *next = NULL;

		if (svg_subtree_has_symbol(child, budget)) {
			dom_node_unref(child);
			return true;
		}
		if (dom_node_get_next_sibling(child, &next) != DOM_NO_ERR)
			next = NULL;
		dom_node_unref(child);
		child = next;
	}
	return false;
}

/* exported interface documented in html/svg_inline.h */
void nsk_svg_use_symbols_arrived(html_content *c, dom_node *inserted)
{
	/* Nodes the scan may visit before giving up. Only ever walked while
	 * icons are actually parked, so the cost is bounded to the window
	 * between an unresolved <use> and its sprite. 64 was too tight for
	 * the common shape where a script drops the sprite inside a wrapper
	 * that already holds other markup -- the <symbol>s sit at the end of
	 * it and the walk ran out before reaching them, which reads exactly
	 * like a sprite that never came. */
	int budget = 256;
	int i, n;

	if (c == NULL || c->kos_svg_use_n == 0)
		return;
	if (inserted != NULL &&
	    svg_subtree_has_symbol(inserted, &budget) == false)
		return;

	n = c->kos_svg_use_n;
	c->kos_svg_use_n = 0;

	/* Note each icon for the re-box and hand the ref back. The retry
	 * re-registers whatever still cannot resolve, so a sprite that
	 * defines half the symbols does not lose the other half. */
	for (i = 0; i < n; i++) {
		html_kos_schedule_style_reconvert_noted(c, c->kos_svg_use[i],
							NULL);
		html_style_cache_drop(c->kos_svg_use[i]);
		dom_node_unref(c->kos_svg_use[i]);
		c->kos_svg_use[i] = NULL;
	}

	{
	  static int say = 20;
	  if (say > 0) { say--; char b[80];
		snprintf(b, sizeof(b), "SVGUSE retry n=%d %s\n", n,
			 inserted == NULL ? "final" : "symbol");
		nsk_log(b); } }
}

bool nsk_box_svg(dom_node *n, html_content *content, struct box *box,
		bool *convert_children)
{
	struct sbuf b = { NULL, 0, 0, false };
	char fg[8];
	css_color col = 0;
	char *b64 = NULL, *urlstr = NULL;
	size_t b64len = 0, urllen;
	static const char pre[] = "data:image/svg+xml;base64,";
	nsurl *url = NULL;
	bool ok = true;

	/* The SVG subtree is drawn by the image object, not as HTML boxes. */
	*convert_children = false;

	if (box->style != NULL &&
	    ns_computed_display(box->style, false) == CSS_DISPLAY_NONE)
		return true;

	/* Nothing to draw: leave a bare box, as the empty case below does.
	 * <use> elsewhere reads the symbols from the DOM, not from this. */
	if (svg_is_invisible_sprite(n, box))
		return true;

	/* Resolve currentColor to the box's CSS colour (libcss 0x00RRGGBB). */
	if (box->style != NULL)
		css_computed_color(box->style, &col);
	snprintf(fg, sizeof(fg), "#%02x%02x%02x",
		 (unsigned)((col >> 16) & 0xff),
		 (unsigned)((col >> 8) & 0xff),
		 (unsigned)(col & 0xff));

	/* An icon pulled out of a sprite file cannot be serialised: the shapes
	 * live in a document we have not fetched. Fetch the sprite instead and
	 * let the SVG handler cut the wanted symbol out of it, carrying the
	 * box's colour along in the fragment for `currentColor`. */
	{
		dom_node *use = svg_first_use_child(n);
		dom_string *href = NULL;

		if (use != NULL) {
			href = svg_use_external_href(use);
			dom_node_unref(use);
		}
		if (href != NULL) {
			/* A sprite <symbol> usually carries no viewBox of its own
			 * (investing.com's icon.svg: 113 of 151 do not). SVG then
			 * places its content in the user space of the referring
			 * <svg>, so THAT element's viewBox is what maps the symbol
			 * onto the box, and without it the symbol is drawn at 1:1
			 * -- a 28-unit social icon overflowing a 26px box, a
			 * 31-unit QR code lost in a 110px one. */
			dom_string *vb = svg_get_attr(n, "viewBox");
			dom_string *rf = svg_get_attr(n, "fill");
			bool done = svg_fetch_sprite(content, box, href, fg, vb,
					rf);

			if (vb != NULL)
				dom_string_unref(vb);
			if (rf != NULL)
				dom_string_unref(rf);
			dom_string_unref(href);
			if (done)
				return true;
		}
	}

	content->kos_svg_use_missed = false;
	svg_serialise(n, &b, fg, true, 0, content,
			box->style != NULL ? box->style : NULL, NULL);
	if (content->kos_svg_use_missed) {
		content->kos_svg_use_missed = false;
		nsk_svg_use_pending(content, n);
	}

	if (b.err || b.data == NULL || b.len == 0) {
		/* Nothing to draw: an <svg> that was still empty when its box
		 * was built, or one whose serialisation ran past
		 * SVG_MAX_SERIALISED. Both leave the box a bare inline with no
		 * object -- 0x0, painting nothing -- and the two are
		 * indistinguishable in a box dump, so say which.
		 *
		 * duolingo.com's splash illustration is the open case: a
		 * lottie player appends its <svg> to the page empty and then
		 * builds the drawing inside it, and the box that came out was
		 * `<svg> INLINE` with no object at all. */
		{ static int budget = 200;
		  if (budget > 0) { budget--;
			char blog[160];
			dom_string *cls = svg_get_attr(n, "class");

			snprintf(blog, sizeof(blog),
				 "SVGSER empty err=%d over=%d len=%u "
				 "<svg.%.60s>\n",
				 (int) b.err, (int) b.over, (unsigned) b.len,
				 cls != NULL ? dom_string_data(cls) : "");
			if (cls != NULL)
				dom_string_unref(cls);
			nsk_log(blog); } }
		free(b.data);
		return true;
	}

	b64 = b64_encode(b.data, b.len, &b64len);
	free(b.data);
	if (b64 == NULL)
		return true;

	urllen = sizeof(pre) - 1 + b64len;
	urlstr = malloc(urllen + 1);
	if (urlstr == NULL) {
		free(b64);
		return true;
	}
	memcpy(urlstr, pre, sizeof(pre) - 1);
	memcpy(urlstr + sizeof(pre) - 1, b64, b64len);
	urlstr[urllen] = '\0';
	free(b64);

	if (nsurl_create(urlstr, &url) != NSERROR_OK) {
		free(urlstr);
		return true;
	}
	free(urlstr);

	box->flags |= IS_REPLACED | INLINE_SVG;
	svg_mark_declared_dims(box);

	/* No width and no height on the element: SVG2 says both `auto`
	 * compute to 100%, so the box fills its containing block and takes
	 * the height from the viewBox ratio rather than the 300x150 default
	 * object size. Only when the attributes are absent -- an
	 * <svg width="512"> is a presentation attribute and keeps its size. */
	{
		dom_string *w = svg_get_attr(n, "width");
		dom_string *h = svg_get_attr(n, "height");

		if (w == NULL && h == NULL)
			box->flags |= SVG_AUTO_SIZE;

		if (w != NULL)
			dom_string_unref(w);
		if (h != NULL)
			dom_string_unref(h);
	}

	ok = html_fetch_object(content, url, box, CONTENT_IMAGE, HTML_OBJECT_CONTENT);
	nsurl_unref(url);

	/* The other half of the SVGSER empty note: how big the serialisation
	 * was and whether an object came back, so a re-box of a mutating
	 * <svg> can be seen happening (or not happening) at all. Only the big
	 * ones -- every icon on every page would drown the log, and the
	 * question is always about the ones near the cap. */
	{ static int budget = 60;
	  if (budget > 0 && b.len > 64u * 1024u) { budget--;
		char blog[160];
		dom_string *cls = svg_get_attr(n, "class");

		snprintf(blog, sizeof(blog),
			 "SVGSER ok=%d len=%u obj=%d <svg.%.60s>\n",
			 (int) ok, (unsigned) b.len,
			 box->object != NULL ? 1 : 0,
			 cls != NULL ? dom_string_data(cls) : "");
		if (cls != NULL)
			dom_string_unref(cls);
		nsk_log(blog); } }

	/* The serialisation changes with every mutation inside the <svg>, so
	 * a re-box of an animated icon is a pool miss and a fresh data: fetch
	 * -- and until it lands the box has no object: it lays out at width 0
	 * and paints nothing, once per frame. Keep showing the old picture. */
	if (ok && box->object == NULL)
		html_object_adopt_interim(content, box, n);

	return ok;
}
