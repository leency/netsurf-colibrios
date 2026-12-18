/*
 * Copyright 2026 NetSurf KolibriOS port
 *
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * SVG sprite symbol extraction -- see svg_sprite.h.
 */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "image/svg_sprite.h"

/* strdup of [s, s+n). */
static char *svg_dupn(const char *s, size_t n)
{
	char *d = malloc(n + 1);

	if (d != NULL) {
		memcpy(d, s, n);
		d[n] = '\0';
	}
	return d;
}

/* First occurrence of NUL-terminated `needle` in [s, s+n). */
static const char *svg_memstr(const char *s, size_t n, const char *needle)
{
	size_t nl = strlen(needle);

	while (n >= nl) {
		const char *p = memchr(s, needle[0], n - nl + 1);

		if (p == NULL)
			return NULL;
		if (memcmp(p, needle, nl) == 0)
			return p;
		n -= (size_t) (p - s) + 1;
		s = p + 1;
	}

	return NULL;
}

/* Value of attribute `attr` in the element start tag [tag, end), or NULL. */
static char *svg_tag_attr(const char *tag, const char *end, const char *attr)
{
	size_t alen = strlen(attr);
	const char *p;

	for (p = tag; p + alen + 2 < end; p++) {
		const char *v;
		char quote;

		if ((p != tag && p[-1] != ' ' && p[-1] != '\t' &&
				p[-1] != '\n' && p[-1] != '\r') ||
				strncasecmp(p, attr, alen) != 0)
			continue;
		v = p + alen;
		while (v < end && (*v == ' ' || *v == '\t'))
			v++;
		if (v >= end || *v != '=')
			continue;
		v++;
		while (v < end && (*v == ' ' || *v == '\t'))
			v++;
		if (v >= end || (*v != '"' && *v != '\''))
			continue;
		quote = *v++;
		{
			const char *e = memchr(v, quote, (size_t) (end - v));
			if (e == NULL)
				return NULL;
			return svg_dupn(v, (size_t) (e - v));
		}
	}

	return NULL;
}

/* Append [s, s+n) to the buffer, rewriting `currentColor` to `fill`. */
static void svg_append_recoloured(char *out, size_t *len, const char *s,
		size_t n, const char *fill)
{
	static const char cc[] = "currentColor";
	size_t i = 0;

	while (i < n) {
		if (n - i >= sizeof(cc) - 1 &&
				strncasecmp(s + i, cc, sizeof(cc) - 1) == 0) {
			size_t fl = strlen(fill);

			memcpy(out + *len, fill, fl);
			*len += fl;
			i += sizeof(cc) - 1;
			continue;
		}
		out[(*len)++] = s[i++];
	}
}

/* Append [s, s+n) recoloured, if it fits. `currentColor` can grow to a longer
 * literal, so the worst case is twice the source. */
static size_t svg_put(char *out, size_t len, size_t cap, const char *s,
		size_t n, const char *fill)
{
	if (len + n * 2 + 1 >= cap)
		return len;
	svg_append_recoloured(out, &len, s, n, fill);
	return len;
}

/* Append every `<name ...>...</name>` block of [src, src+srclen) that starts
 * outside [skip0, skip1) to the buffer, and return the new length. A block
 * that would not fit is dropped rather than truncated.
 *
 * Used for the document's <style> sheets: a themed icon says which of its
 * variants is which with a rule (`#dark { fill: ... }`), and svgtiny matches
 * `#id`/`.class`/tag selectors, so the sheet has to travel with the cut.
 */
static size_t svg_append_blocks(char *out, size_t len, size_t cap,
		const char *src, size_t srclen, const char *name,
		const char *skip0, const char *skip1)
{
	size_t nl = strlen(name);
	char open[24], close[24];
	const char *p = src;
	const char *end = src + srclen;

	snprintf(open, sizeof(open), "<%s", name);
	snprintf(close, sizeof(close), "</%s", name);

	while (p < end) {
		const char *s, *gt, *ce, *stop;

		s = svg_memstr(p, (size_t) (end - p), open);
		if (s == NULL)
			break;
		p = s + nl + 1;
		if (p >= end)
			break;
		/* `<style` must not match `<styleSheet` */
		if (*p != '>' && *p != ' ' && *p != '\t' && *p != '\n' &&
				*p != '\r' && *p != '/')
			continue;
		gt = memchr(s, '>', (size_t) (end - s));
		if (gt == NULL)
			break;
		if (gt[-1] == '/') {
			/* Empty element: nothing to carry. */
			p = gt + 1;
			continue;
		}
		ce = svg_memstr(gt, (size_t) (end - gt), close);
		if (ce == NULL)
			break;
		stop = memchr(ce, '>', (size_t) (end - ce));
		if (stop == NULL)
			break;
		stop++;
		p = stop;

		if (s >= skip0 && s < skip1)
			continue;	/* already inside the fragment */
		if (len + (size_t) (stop - s) + 1 >= cap)
			continue;
		memcpy(out + len, s, (size_t) (stop - s));
		len += (size_t) (stop - s);
	}

	return len;
}

/* Locate the element carrying `id="<id>"` in [src, src+srclen).
 *
 * On success *tag is its '<', *tagend its '>', *name its malloc'd tag name and
 * *close the '<' of its matching close tag -- NULL for a self-closing element,
 * which has no content of its own. False if there is no such element.
 */
static bool svg_find_element(const char *src, size_t srclen, const char *id,
		const char **tag_out, const char **tagend_out,
		const char **close_out, char **name_out)
{
	char pattern[136];
	const char *p, *tag, *tagend, *close;
	char *name;

	if (id == NULL || id[0] == '\0' || strlen(id) > 127)
		return false;

	/* Find `id="<id>"`. The sprite is machine-generated, so the plain
	 * double-quoted spelling is the only one worth chasing. */
	snprintf(pattern, sizeof(pattern), "id=\"%s\"", id);
	for (p = src; (p = memchr(p, 'i', srclen - (size_t) (p - src))) != NULL;
			p++) {
		size_t left = srclen - (size_t) (p - src);

		if (left >= strlen(pattern) &&
				strncmp(p, pattern, strlen(pattern)) == 0)
			break;
	}
	if (p == NULL)
		return false;

	/* Back up to the start of the element, and find the end of its tag. */
	for (tag = p; tag > src && *tag != '<'; tag--)
		;
	if (*tag != '<')
		return false;
	tagend = memchr(tag, '>', srclen - (size_t) (tag - src));
	if (tagend == NULL)
		return false;

	/* Element name, so we can find the matching close tag. */
	{
		const char *e = tag + 1;
		while (e < tagend && *e != ' ' && *e != '\t' && *e != '\n' &&
				*e != '\r' && *e != '/')
			e++;
		name = svg_dupn(tag + 1, (size_t) (e - tag - 1));
	}
	if (name == NULL)
		return false;

	if (tagend[-1] == '/') {
		/* Self-closing: no content. */
		*tag_out = tag;
		*tagend_out = tagend;
		*close_out = NULL;
		*name_out = name;
		return true;
	}

	/* Matching close tag. The name must end there ("</g" must not match
	 * "</glyph>"), and a nested same-name child pushes the match out. */
	{
		char endtag[64];
		size_t nl = strlen(name);
		size_t after = srclen - (size_t) (tagend + 1 - src);
		const char *scan = tagend + 1;
		int depth = 0;

		snprintf(endtag, sizeof(endtag), "</%s", name);
		for (close = NULL; after > 0; ) {
			const char *hit = svg_memstr(scan, after, "<");
			size_t left;

			if (hit == NULL)
				break;
			left = srclen - (size_t) (hit - src);

			if (left > nl + 2 &&
					strncmp(hit, endtag, nl + 2) == 0 &&
					(hit[nl + 2] == '>' ||
					 hit[nl + 2] == ' ' ||
					 hit[nl + 2] == '\t' ||
					 hit[nl + 2] == '\n' ||
					 hit[nl + 2] == '\r')) {
				if (depth == 0) {
					close = hit;
					break;
				}
				depth--;
			} else if (left > nl + 1 && hit[1] != '/' &&
					strncmp(hit + 1, name, nl) == 0 &&
					(hit[nl + 1] == '>' ||
					 hit[nl + 1] == ' ' ||
					 hit[nl + 1] == '\t' ||
					 hit[nl + 1] == '\n' ||
					 hit[nl + 1] == '\r' ||
					 hit[nl + 1] == '/')) {
				/* Same-name child opens (unless self-closing,
				 * which its own '/>' immediately undoes -- but
				 * that still parses as open+close around the
				 * '>' search below, so count it open only if
				 * the tag is not self-closing). */
				const char *gt = svg_memstr(hit, left, ">");

				if (gt != NULL && gt[-1] != '/')
					depth++;
			}

			after -= (size_t) (hit + 1 - scan);
			scan = hit + 1;
		}
	}
	if (close == NULL) {
		free(name);
		return false;
	}

	*tag_out = tag;
	*tagend_out = tagend;
	*close_out = close;
	*name_out = name;
	return true;
}


/* Copy the elements [frag, frag+fraglen) names by `#id` -- `<use href="#x">`,
 * `fill="url(#g)"`, `clip-path="url(#c)"` -- out of the sheet and into the
 * cut, and recurse into what was copied.
 *
 * The fragment has to bring its definitions with it: svgtiny resolves those
 * references against the document it is handed, and only that. webkit.org's
 * search glyph is `<g id="dark"><use href="#glyph"></g>` over one <symbol> in
 * <defs>, so the extracted <g> alone parsed to ZERO shapes and the site menu
 * got a blank slot where the magnifier goes. Copying the whole <defs> instead
 * would drag the other 137 symbols of a sprite sheet along with it.
 */
static size_t svg_append_refs(char *out, size_t len, size_t cap,
		const char *src, size_t srclen, const char *frag,
		size_t fraglen, const char *fill, unsigned depth)
{
	const char *p = frag;
	const char *end = frag + fraglen;

	if (depth > 3)
		return len;

	while (p < end) {
		const char *h = memchr(p, '#', (size_t) (end - p));
		const char *v, *tag, *tagend, *close;
		char want[136];
		char *name = NULL;
		size_t n;
		size_t before = len;

		if (h == NULL)
			break;
		p = h + 1;
		/* Only a reference: `href="#x"`, `url(#x)`. */
		if (h == frag || (h[-1] != '"' && h[-1] != '\'' &&
				h[-1] != '('))
			continue;
		for (v = h + 1; v < end && *v != '"' && *v != '\'' &&
				*v != ')' && *v != ' ' && *v != '>'; v++)
			;
		n = (size_t) (v - (h + 1));
		if (n == 0 || n > 127)
			continue;
		memcpy(want, h + 1, n);
		want[n] = '\0';

		/* Already carried (or being carried): nothing more to do, and
		 * a cycle cannot spin. */
		{
			char idpat[136];

			snprintf(idpat, sizeof(idpat), "id=\"%s\"", want);
			if (svg_memstr(out, len, idpat) != NULL)
				continue;
		}

		if (!svg_find_element(src, srclen, want, &tag, &tagend,
				&close, &name))
			continue;

		if (close == NULL) {
			len = svg_put(out, len, cap, tag,
					(size_t) (tagend + 1 - tag), fill);
		} else {
			const char *stop = memchr(close, '>',
					(size_t) (src + srclen - close));

			if (stop != NULL)
				len = svg_put(out, len, cap, tag,
						(size_t) (stop + 1 - tag),
						fill);
		}
		free(name);

		/* Whatever the definition itself references. */
		if (len != before)
			len = svg_append_refs(out, len, cap, src, srclen,
					out + before, len - before, fill,
					depth + 1);
	}

	return len;
}


/* exported function documented in image/svg_sprite.h */
char *svg_sprite_extract(const char *src, size_t srclen, const char *id,
		const char *fillin, const char *vbin, const char *rootfill,
		size_t *out_len)
{
	char fill[16];
	const char *root;
	const char *tag, *tagend, *close;
	char *name = NULL, *view_box = NULL, *own_fill = NULL, *out = NULL;
	size_t len = 0;
	bool had_own_vb = false;

	if (id == NULL || id[0] == '\0' || strlen(id) > 127)
		return NULL;
	snprintf(fill, sizeof(fill), "%s",
			(fillin != NULL && fillin[0] != '\0') ?
			fillin : "#000000");

	/* Fill-less shapes inherit the root fill, and the element's text
	 * colour is only the last resort for it: investing.com's tool icons
	 * are stroked paths under a `fill="none"` symbol, so painting them
	 * with the text colour filled every outline solid -- a blue slab
	 * where Chrome shows a briefcase. The symbol's own fill wins, then
	 * the referring <svg>'s; `currentColor` in either resolves to the
	 * text colour, which is why it is carried here at all. */
	root = fill;

	if (!svg_find_element(src, srclen, id, &tag, &tagend, &close, &name))
		return NULL;
	if (close == NULL) {
		/* Self-closing: nothing inside to draw. */
		free(name);
		return NULL;
	}

	view_box = svg_tag_attr(tag, tagend, "viewBox");
	had_own_vb = view_box != NULL;
	own_fill = svg_tag_attr(tag, tagend, "fill");
	if (own_fill != NULL) {
		if (strcasecmp(own_fill, "currentColor") != 0)
			root = own_fill;
	} else if (rootfill != NULL && rootfill[0] != (char) 0 &&
			strcasecmp(rootfill, "currentColor") != 0) {
		root = rootfill;
	}
	if (view_box == NULL && vbin != NULL && vbin[0] != '\0') {
		/* A symbol with no viewBox establishes no coordinate system of
		 * its own: its content is placed in the user space of the
		 * <use>, which the referring <svg>'s viewBox defines (113 of
		 * the 151 symbols in investing.com's icon.svg are like this).
		 * Standing alone here that mapping would be lost and the
		 * symbol drawn at 1:1 -- 28-unit social icons spilling out of
		 * their 26px boxes, a 31-unit QR code adrift in a 110px one. */
		view_box = svg_dupn(vbin, strlen(vbin));
	}
	if (view_box == NULL && strcasecmp(name, "symbol") != 0) {
		/* Still none: the element's coordinates are in the user space
		 * its OWN document set up, so the root <svg>'s viewBox is what
		 * maps them onto the icon box. webkit.org's search glyph is a
		 * <g> inside `<svg viewBox="0 0 23 22">`; standing alone
		 * without it, a 23-unit magnifier was measured as an 800x600
		 * picture and the menu got a blank slot.
		 *
		 * Not for a <symbol>: a sprite sheet's root viewBox spans all
		 * hundred-odd icons, and one symbol is not drawn in it. */
		const char *rs = svg_memstr(src, srclen, "<svg");

		if (rs != NULL) {
			const char *rgt = memchr(rs, '>',
					srclen - (size_t) (rs - src));

			if (rgt != NULL)
				view_box = svg_tag_attr(rs, rgt, "viewBox");
		}
	}

	/* <svg viewBox=".." fill="..">inner</svg>: a <symbol>'s viewBox is
	 * what maps its coordinates onto the icon box, and the fill carries
	 * the referring element's colour down to fill-less children. */
	{
		size_t inner = (size_t) (close - (tagend + 1));
		size_t taglen = (size_t) (tagend + 1 - tag);
		size_t extras = srclen < 65536 ? srclen * 2 : 131072;
		size_t cap = inner * 2 + taglen + extras + 512 +
				(view_box != NULL ? strlen(view_box) : 0);
		/* A <g>/<a> travels with its own start tag, so its id (which
		 * is what a sheet rule for a themed variant selects on), its
		 * transform and its paint attributes survive the cut. A
		 * <symbol> cannot: svgtiny renders one only through a <use>,
		 * so its content still has to be unwrapped, and a plain <g>
		 * carries the id in its place. */
		bool verbatim = !had_own_vb &&
				(strcasecmp(name, "g") == 0 ||
				 strcasecmp(name, "a") == 0);
		bool wrap = !verbatim && id[strcspn(id, "\"'<>&")] == '\0';

		out = malloc(cap);
		if (out == NULL) {
			free(name);
			free(view_box);
			free(own_fill);
			return NULL;
		}

		len = (size_t) snprintf(out, cap,
				"<svg xmlns=\"http://www.w3.org/2000/svg\""
				" fill=\"%s\"", root);
		if (view_box != NULL)
			len += (size_t) snprintf(out + len, cap - len,
					" viewBox=\"%s\"", view_box);
		out[len++] = '>';

		len = svg_append_blocks(out, len, cap, src, srclen, "style",
				tag, close);
		{
			/* The definitions this fragment points at, wrapped so
			 * svgtiny finds them by id without painting them where
			 * they stand. */
			size_t at = len;

			len += (size_t) snprintf(out + len, cap - len,
					"<defs>");
			len = svg_append_refs(out, len, cap, src, srclen,
					tag, (size_t) (close - tag), fill, 0);
			if (len == at + 6)
				len = at;	/* nothing referenced */
			else
				len += (size_t) snprintf(out + len, cap - len,
						"</defs>");
		}

		if (verbatim)
			svg_append_recoloured(out, &len, tag, taglen, fill);
		else if (wrap)
			len += (size_t) snprintf(out + len, cap - len,
					"<g id=\"%s\">", id);
		svg_append_recoloured(out, &len, tagend + 1, inner, fill);
		if (verbatim)
			len += (size_t) snprintf(out + len, cap - len,
					"</%s>", name);
		else if (wrap)
			len += (size_t) snprintf(out + len, cap - len, "</g>");

		len += (size_t) snprintf(out + len, cap - len, "</svg>");
	}

	free(name);
	free(view_box);
	free(own_fill);
	*out_len = len;
	return out;
}
