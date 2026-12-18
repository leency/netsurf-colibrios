/*
 * Copyright 2026 NetSurf KolibriOS port developers
 *
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * NetSurf is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; version 2 of the License.
 *
 * NetSurf is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

/**
 * \file
 * Minimal XML to libdom document parser.
 *
 * Grammar subset: prolog (XML decl, PIs, comments, one DOCTYPE -- all
 * skipped), one root element, elements with quoted attributes,
 * self-closing tags, text, CDATA, predefined and numeric character
 * references. Namespace declarations are tracked so elements get their
 * resolved namespace URI; attributes are set by literal qname only.
 * Well-formedness violations (mismatched tags, EOF inside markup, a
 * second root) surface as NSERROR_INVALID -- Acid3's xhtml.2 relies on
 * a malformed document being distinguishable from a parsed one.
 */

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include <dom/dom.h>

#include "utils/corestrings.h"
#include "utils/errors.h"
#include "utils/utils.h"
#include <strings.h>
#include "netsurf/content.h"
#include "content/content.h"
#include "content/hlcache.h"
#include <dom/bindings/hubbub/parser.h>

#include "html/private.h"
#include "html/xml_doc.h"

#define XD_MAX_DEPTH 512

/** Growable byte buffer for decoded text and attribute values. */
struct xdbuf {
	uint8_t *data;
	size_t len;
	size_t cap;
};

/** One in-scope namespace declaration. */
struct xdns {
	char *prefix;		/**< NULL for the default namespace */
	char *uri;		/**< empty string undeclares */
	unsigned depth;		/**< element depth that declared it */
	struct xdns *next;	/**< innermost first */
};

/** Parse state. */
struct xdctx {
	const uint8_t *p;
	const uint8_t *end;
	dom_document *doc;
	struct xdns *ns;
	unsigned depth;
};

/** One parsed attribute, value already reference-decoded. */
struct xdattr {
	char *name;
	struct xdbuf value;
};


static nserror xdbuf_append(struct xdbuf *buf, const uint8_t *data, size_t len)
{
	if (buf->len + len > buf->cap) {
		size_t ncap = buf->cap == 0 ? 128 : buf->cap;
		uint8_t *ndata;

		while (buf->len + len > ncap)
			ncap *= 2;
		ndata = realloc(buf->data, ncap);
		if (ndata == NULL)
			return NSERROR_NOMEM;
		buf->data = ndata;
		buf->cap = ncap;
	}
	memcpy(buf->data + buf->len, data, len);
	buf->len += len;
	return NSERROR_OK;
}

static nserror xdbuf_append_utf8(struct xdbuf *buf, uint32_t cp)
{
	uint8_t enc[4];
	size_t len;

	if (cp < 0x80) {
		enc[0] = cp;
		len = 1;
	} else if (cp < 0x800) {
		enc[0] = 0xC0 | (cp >> 6);
		enc[1] = 0x80 | (cp & 0x3F);
		len = 2;
	} else if (cp < 0x10000) {
		enc[0] = 0xE0 | (cp >> 12);
		enc[1] = 0x80 | ((cp >> 6) & 0x3F);
		enc[2] = 0x80 | (cp & 0x3F);
		len = 3;
	} else {
		enc[0] = 0xF0 | (cp >> 18);
		enc[1] = 0x80 | ((cp >> 12) & 0x3F);
		enc[2] = 0x80 | ((cp >> 6) & 0x3F);
		enc[3] = 0x80 | (cp & 0x3F);
		len = 4;
	}
	return xdbuf_append(buf, enc, len);
}

static void xdbuf_free(struct xdbuf *buf)
{
	free(buf->data);
	buf->data = NULL;
	buf->len = buf->cap = 0;
}


static bool xd_is_ws(uint8_t c)
{
	return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static void xd_skip_ws(struct xdctx *ctx)
{
	while (ctx->p < ctx->end && xd_is_ws(*ctx->p))
		ctx->p++;
}

static bool xd_starts(struct xdctx *ctx, const char *s)
{
	size_t len = strlen(s);

	return (size_t) (ctx->end - ctx->p) >= len &&
			memcmp(ctx->p, s, len) == 0;
}

/**
 * Read a Name: everything up to a delimiter. Deliberately lax about the
 * exact Name production; the delimiters are what the surrounding
 * grammar needs to stay unambiguous.
 */
static nserror xd_read_name(struct xdctx *ctx, const uint8_t **name,
		size_t *name_len)
{
	const uint8_t *start = ctx->p;

	while (ctx->p < ctx->end && !xd_is_ws(*ctx->p) &&
			*ctx->p != '/' && *ctx->p != '>' && *ctx->p != '=' &&
			*ctx->p != '<' && *ctx->p != '"' && *ctx->p != '\'')
		ctx->p++;

	if (ctx->p == start)
		return NSERROR_INVALID;

	*name = start;
	*name_len = ctx->p - start;
	return NSERROR_OK;
}


/**
 * Decode one reference at ctx->p (== '&') into \a buf.
 *
 * Unknown named entities pass through literally rather than failing:
 * scripts never see a difference for the documents this backs, and the
 * lenience keeps hand-written SVG with stray HTML entities usable.
 * Malformed numeric references are hard errors.
 */
static nserror xd_entity(struct xdctx *ctx, struct xdbuf *buf)
{
	const uint8_t *p = ctx->p + 1;
	const uint8_t *scan_end = p + 32 < ctx->end ? p + 32 : ctx->end;
	const uint8_t *semi = NULL;
	const uint8_t *s;
	size_t len;

	for (s = p; s < scan_end; s++) {
		if (*s == ';') {
			semi = s;
			break;
		}
	}
	if (semi == NULL) {
		ctx->p++;
		return xdbuf_append(buf, (const uint8_t *) "&", 1);
	}
	len = semi - p;

	if (len == 2 && memcmp(p, "lt", 2) == 0) {
		xdbuf_append(buf, (const uint8_t *) "<", 1);
	} else if (len == 2 && memcmp(p, "gt", 2) == 0) {
		xdbuf_append(buf, (const uint8_t *) ">", 1);
	} else if (len == 3 && memcmp(p, "amp", 3) == 0) {
		xdbuf_append(buf, (const uint8_t *) "&", 1);
	} else if (len == 4 && memcmp(p, "quot", 4) == 0) {
		xdbuf_append(buf, (const uint8_t *) "\"", 1);
	} else if (len == 4 && memcmp(p, "apos", 4) == 0) {
		xdbuf_append(buf, (const uint8_t *) "'", 1);
	} else if (len > 1 && p[0] == '#') {
		uint32_t cp = 0;
		const uint8_t *d = p + 1;
		bool hex = (*d == 'x' || *d == 'X');

		if (hex)
			d++;
		if (d == semi)
			return NSERROR_INVALID;
		for (; d < semi; d++) {
			uint32_t v;

			if (*d >= '0' && *d <= '9')
				v = *d - '0';
			else if (hex && *d >= 'a' && *d <= 'f')
				v = *d - 'a' + 10;
			else if (hex && *d >= 'A' && *d <= 'F')
				v = *d - 'A' + 10;
			else
				return NSERROR_INVALID;
			cp = cp * (hex ? 16 : 10) + v;
			if (cp > 0x10FFFF)
				return NSERROR_INVALID;
		}
		if (cp == 0 || (cp >= 0xD800 && cp <= 0xDFFF))
			return NSERROR_INVALID;
		if (xdbuf_append_utf8(buf, cp) != NSERROR_OK)
			return NSERROR_NOMEM;
	} else {
		/* Unknown named entity: literal passthrough */
		ctx->p++;
		return xdbuf_append(buf, (const uint8_t *) "&", 1);
	}

	ctx->p = semi + 1;
	return NSERROR_OK;
}


static nserror xd_ns_push(struct xdctx *ctx, const uint8_t *prefix,
		size_t prefix_len, const uint8_t *uri, size_t uri_len)
{
	struct xdns *entry = malloc(sizeof(*entry));

	if (entry == NULL)
		return NSERROR_NOMEM;
	if (prefix != NULL) {
		entry->prefix = malloc(prefix_len + 1);
		if (entry->prefix == NULL) {
			free(entry);
			return NSERROR_NOMEM;
		}
		memcpy(entry->prefix, prefix, prefix_len);
		entry->prefix[prefix_len] = '\0';
	} else {
		entry->prefix = NULL;
	}
	entry->uri = malloc(uri_len + 1);
	if (entry->uri == NULL) {
		free(entry->prefix);
		free(entry);
		return NSERROR_NOMEM;
	}
	if (uri_len > 0)
		memcpy(entry->uri, uri, uri_len);
	entry->uri[uri_len] = '\0';
	entry->depth = ctx->depth;
	entry->next = ctx->ns;
	ctx->ns = entry;
	return NSERROR_OK;
}

static void xd_ns_pop(struct xdctx *ctx, unsigned depth)
{
	while (ctx->ns != NULL && ctx->ns->depth >= depth) {
		struct xdns *victim = ctx->ns;

		ctx->ns = victim->next;
		free(victim->prefix);
		free(victim->uri);
		free(victim);
	}
}

/**
 * Resolve \a prefix (NULL for the default namespace) to a URI.
 *
 * \return URI string, empty string for "declared as none", or NULL when
 *         nothing is in scope.
 */
static const char *xd_ns_lookup(struct xdctx *ctx, const uint8_t *prefix,
		size_t prefix_len)
{
	struct xdns *cur;

	if (prefix != NULL && prefix_len == 3 &&
			memcmp(prefix, "xml", 3) == 0)
		return "http://www.w3.org/XML/1998/namespace";

	for (cur = ctx->ns; cur != NULL; cur = cur->next) {
		if (prefix == NULL) {
			if (cur->prefix == NULL)
				return cur->uri;
		} else if (cur->prefix != NULL &&
				strlen(cur->prefix) == prefix_len &&
				memcmp(cur->prefix, prefix, prefix_len) == 0) {
			return cur->uri;
		}
	}
	return NULL;
}


/** Skip a comment; ctx->p at "<!--". */
static nserror xd_skip_comment(struct xdctx *ctx)
{
	ctx->p += 4;
	while (ctx->p + 3 <= ctx->end) {
		if (memcmp(ctx->p, "-->", 3) == 0) {
			ctx->p += 3;
			return NSERROR_OK;
		}
		ctx->p++;
	}
	return NSERROR_INVALID;
}

/** Skip a processing instruction (or the XML decl); ctx->p at "<?". */
static nserror xd_skip_pi(struct xdctx *ctx)
{
	ctx->p += 2;
	while (ctx->p + 2 <= ctx->end) {
		if (ctx->p[0] == '?' && ctx->p[1] == '>') {
			ctx->p += 2;
			return NSERROR_OK;
		}
		ctx->p++;
	}
	return NSERROR_INVALID;
}

/**
 * Skip a DOCTYPE, internal subset included; ctx->p at "<!".
 */
static nserror xd_skip_doctype(struct xdctx *ctx)
{
	int bracket = 0;
	uint8_t quote = 0;

	ctx->p += 2;
	while (ctx->p < ctx->end) {
		uint8_t c = *ctx->p++;

		if (quote != 0) {
			if (c == quote)
				quote = 0;
		} else if (c == '"' || c == '\'') {
			quote = c;
		} else if (c == '[') {
			bracket++;
		} else if (c == ']') {
			bracket--;
		} else if (c == '>' && bracket <= 0) {
			return NSERROR_OK;
		}
	}
	return NSERROR_INVALID;
}


/** Create a text node from \a buf and append it to \a parent. */
static nserror xd_flush_text(struct xdctx *ctx, dom_node *parent,
		struct xdbuf *buf)
{
	dom_string *str = NULL;
	dom_text *text = NULL;
	dom_node *spare = NULL;
	dom_exception exc;

	if (buf->len == 0)
		return NSERROR_OK;

	exc = dom_string_create(buf->data, buf->len, &str);
	if (exc != DOM_NO_ERR)
		return NSERROR_NOMEM;
	buf->len = 0;

	exc = dom_document_create_text_node(ctx->doc, str, &text);
	dom_string_unref(str);
	if (exc != DOM_NO_ERR)
		return NSERROR_DOM;

	exc = dom_node_append_child(parent, text, &spare);
	if (spare != NULL)
		dom_node_unref(spare);
	dom_node_unref(text);
	if (exc != DOM_NO_ERR)
		return NSERROR_DOM;

	return NSERROR_OK;
}


static void xd_free_attrs(struct xdattr *attrs, size_t n)
{
	size_t i;

	for (i = 0; i < n; i++) {
		free(attrs[i].name);
		xdbuf_free(&attrs[i].value);
	}
	free(attrs);
}

/**
 * Parse the attribute list of a start tag into a malloc'd array.
 *
 * On return ctx->p sits at '/' or '>' (or the error is reported).
 */
static nserror xd_parse_attrs(struct xdctx *ctx, struct xdattr **attrs_out,
		size_t *nattrs_out)
{
	struct xdattr *attrs = NULL;
	size_t nattrs = 0, cap = 0;
	nserror err = NSERROR_OK;

	*attrs_out = NULL;
	*nattrs_out = 0;

	while (true) {
		const uint8_t *name;
		size_t name_len;
		uint8_t quote;
		struct xdattr *attr;

		xd_skip_ws(ctx);
		if (ctx->p >= ctx->end) {
			err = NSERROR_INVALID;
			break;
		}
		if (*ctx->p == '/' || *ctx->p == '>')
			break;

		err = xd_read_name(ctx, &name, &name_len);
		if (err != NSERROR_OK)
			break;

		xd_skip_ws(ctx);
		if (ctx->p >= ctx->end || *ctx->p != '=') {
			err = NSERROR_INVALID;
			break;
		}
		ctx->p++;
		xd_skip_ws(ctx);
		if (ctx->p >= ctx->end ||
				(*ctx->p != '"' && *ctx->p != '\'')) {
			err = NSERROR_INVALID;
			break;
		}
		quote = *ctx->p++;

		if (nattrs == cap) {
			size_t ncap = cap == 0 ? 8 : cap * 2;
			struct xdattr *n = realloc(attrs,
					ncap * sizeof(*attrs));

			if (n == NULL) {
				err = NSERROR_NOMEM;
				break;
			}
			attrs = n;
			cap = ncap;
		}
		attr = &attrs[nattrs];
		attr->value.data = NULL;
		attr->value.len = attr->value.cap = 0;
		attr->name = malloc(name_len + 1);
		if (attr->name == NULL) {
			err = NSERROR_NOMEM;
			break;
		}
		memcpy(attr->name, name, name_len);
		attr->name[name_len] = '\0';
		nattrs++;

		/* Decode the value up to the closing quote */
		err = NSERROR_OK;
		while (ctx->p < ctx->end && *ctx->p != quote) {
			if (*ctx->p == '<') {
				err = NSERROR_INVALID;
				break;
			}
			if (*ctx->p == '&') {
				err = xd_entity(ctx, &attr->value);
			} else {
				err = xdbuf_append(&attr->value, ctx->p, 1);
				ctx->p++;
			}
			if (err != NSERROR_OK)
				break;
		}
		if (err != NSERROR_OK)
			break;
		if (ctx->p >= ctx->end) {
			err = NSERROR_INVALID;
			break;
		}
		ctx->p++; /* closing quote */
	}

	if (err != NSERROR_OK) {
		xd_free_attrs(attrs, nattrs);
		return err;
	}
	*attrs_out = attrs;
	*nattrs_out = nattrs;
	return NSERROR_OK;
}


/**
 * Parse one element (ctx->p at '<' of its start tag) and append the
 * subtree to \a parent.
 */
static nserror xd_parse_element(struct xdctx *ctx, dom_node *parent)
{
	const uint8_t *qname;
	size_t qname_len;
	struct xdattr *attrs = NULL;
	size_t nattrs = 0, i;
	const uint8_t *colon;
	const char *ns_uri;
	dom_string *qname_str = NULL, *ns_str = NULL;
	dom_element *el = NULL;
	dom_node *spare = NULL;
	struct xdbuf text = { NULL, 0, 0 };
	bool self_closing = false;
	dom_exception exc;
	nserror err;

	if (ctx->depth >= XD_MAX_DEPTH)
		return NSERROR_INVALID;
	ctx->depth++;

	ctx->p++; /* '<' */
	err = xd_read_name(ctx, &qname, &qname_len);
	if (err != NSERROR_OK)
		goto out_depth;

	err = xd_parse_attrs(ctx, &attrs, &nattrs);
	if (err != NSERROR_OK)
		goto out_depth;

	if (*ctx->p == '/') {
		if (ctx->p + 1 >= ctx->end || ctx->p[1] != '>') {
			err = NSERROR_INVALID;
			goto out;
		}
		ctx->p += 2;
		self_closing = true;
	} else {
		ctx->p++; /* '>' */
	}

	/* Bring this tag's namespace declarations into scope before
	 * resolving its own name */
	for (i = 0; i < nattrs; i++) {
		const char *an = attrs[i].name;

		if (strcmp(an, "xmlns") == 0) {
			err = xd_ns_push(ctx, NULL, 0,
					attrs[i].value.data,
					attrs[i].value.len);
		} else if (strncmp(an, "xmlns:", 6) == 0 && an[6] != '\0') {
			err = xd_ns_push(ctx,
					(const uint8_t *) an + 6,
					strlen(an) - 6,
					attrs[i].value.data,
					attrs[i].value.len);
		}
		if (err != NSERROR_OK)
			goto out;
	}

	colon = memchr(qname, ':', qname_len);
	if (colon != NULL) {
		ns_uri = xd_ns_lookup(ctx, qname, colon - qname);
		if (ns_uri == NULL) {
			/* Undeclared prefix is a namespace error */
			err = NSERROR_INVALID;
			goto out;
		}
	} else {
		ns_uri = xd_ns_lookup(ctx, NULL, 0);
	}
	if (ns_uri != NULL && ns_uri[0] == '\0')
		ns_uri = NULL;

	exc = dom_string_create(qname, qname_len, &qname_str);
	if (exc != DOM_NO_ERR) {
		err = NSERROR_NOMEM;
		goto out;
	}
	if (ns_uri != NULL) {
		exc = dom_string_create((const uint8_t *) ns_uri,
				strlen(ns_uri), &ns_str);
		if (exc != DOM_NO_ERR) {
			err = NSERROR_NOMEM;
			goto out;
		}
	}

	/* HTML-class document: this builds a dom_html_element whatever
	 * the namespace, which the JS binding layer requires, and keeps
	 * the case of foreign-namespace names */
	exc = dom_document_create_element_ns(ctx->doc, ns_str, qname_str,
			&el);
	if (exc != DOM_NO_ERR) {
		err = NSERROR_DOM;
		goto out;
	}

	for (i = 0; i < nattrs; i++) {
		dom_string *aname = NULL, *avalue = NULL;

		exc = dom_string_create((const uint8_t *) attrs[i].name,
				strlen(attrs[i].name), &aname);
		if (exc != DOM_NO_ERR) {
			err = NSERROR_NOMEM;
			goto out;
		}
		exc = dom_string_create(attrs[i].value.data != NULL ?
				attrs[i].value.data : (const uint8_t *) "",
				attrs[i].value.len, &avalue);
		if (exc != DOM_NO_ERR) {
			dom_string_unref(aname);
			err = NSERROR_NOMEM;
			goto out;
		}
		exc = dom_element_set_attribute(el, aname, avalue);
		dom_string_unref(aname);
		dom_string_unref(avalue);
		if (exc != DOM_NO_ERR) {
			err = NSERROR_DOM;
			goto out;
		}
	}

	exc = dom_node_append_child(parent, el, &spare);
	if (spare != NULL) {
		dom_node_unref(spare);
		spare = NULL;
	}
	if (exc != DOM_NO_ERR) {
		err = NSERROR_DOM;
		goto out;
	}

	if (self_closing) {
		err = NSERROR_OK;
		goto out;
	}

	/* Content until the matching end tag */
	while (true) {
		if (ctx->p >= ctx->end) {
			err = NSERROR_INVALID;
			goto out;
		}

		if (*ctx->p == '<') {
			if (xd_starts(ctx, "</")) {
				const uint8_t *cname;
				size_t cname_len;

				err = xd_flush_text(ctx, (dom_node *) el,
						&text);
				if (err != NSERROR_OK)
					goto out;

				ctx->p += 2;
				err = xd_read_name(ctx, &cname, &cname_len);
				if (err != NSERROR_OK)
					goto out;
				xd_skip_ws(ctx);
				if (ctx->p >= ctx->end || *ctx->p != '>' ||
						cname_len != qname_len ||
						memcmp(cname, qname,
							qname_len) != 0) {
					err = NSERROR_INVALID;
					goto out;
				}
				ctx->p++;
				err = NSERROR_OK;
				goto out;
			} else if (xd_starts(ctx, "<!--")) {
				err = xd_skip_comment(ctx);
				if (err != NSERROR_OK)
					goto out;
			} else if (xd_starts(ctx, "<![CDATA[")) {
				const uint8_t *s;

				ctx->p += 9;
				s = ctx->p;
				while (ctx->p + 3 <= ctx->end &&
						memcmp(ctx->p, "]]>", 3) != 0)
					ctx->p++;
				if (ctx->p + 3 > ctx->end) {
					err = NSERROR_INVALID;
					goto out;
				}
				err = xdbuf_append(&text, s, ctx->p - s);
				if (err != NSERROR_OK)
					goto out;
				ctx->p += 3;
			} else if (xd_starts(ctx, "<?")) {
				err = xd_skip_pi(ctx);
				if (err != NSERROR_OK)
					goto out;
			} else if (xd_starts(ctx, "<!")) {
				err = NSERROR_INVALID;
				goto out;
			} else {
				err = xd_flush_text(ctx, (dom_node *) el,
						&text);
				if (err != NSERROR_OK)
					goto out;
				err = xd_parse_element(ctx, (dom_node *) el);
				if (err != NSERROR_OK)
					goto out;
			}
		} else if (*ctx->p == '&') {
			err = xd_entity(ctx, &text);
			if (err != NSERROR_OK)
				goto out;
		} else {
			const uint8_t *s = ctx->p;

			while (ctx->p < ctx->end && *ctx->p != '<' &&
					*ctx->p != '&')
				ctx->p++;
			err = xdbuf_append(&text, s, ctx->p - s);
			if (err != NSERROR_OK)
				goto out;
		}
	}

out:
	xd_ns_pop(ctx, ctx->depth);
out_depth:
	ctx->depth--;
	xdbuf_free(&text);
	if (el != NULL)
		dom_node_unref(el);
	if (qname_str != NULL)
		dom_string_unref(qname_str);
	if (ns_str != NULL)
		dom_string_unref(ns_str);
	xd_free_attrs(attrs, nattrs);
	return err;
}


/* exported interface documented in html/xml_doc.h */
nserror nsk_xml_parse_doc(const uint8_t *data, size_t len,
		struct dom_document **doc_out)
{
	struct xdctx ctx;
	dom_document *doc = NULL;
	bool have_root = false;
	dom_exception exc;
	nserror err = NSERROR_OK;

	*doc_out = NULL;

	exc = dom_implementation_create_document(DOM_IMPLEMENTATION_HTML,
			NULL, NULL, NULL, NULL, NULL, &doc);
	if (exc != DOM_NO_ERR)
		return NSERROR_DOM;

	ctx.p = data;
	ctx.end = data + len;
	ctx.doc = doc;
	ctx.ns = NULL;
	ctx.depth = 0;

	/* UTF-8 BOM */
	if (len >= 3 && data[0] == 0xEF && data[1] == 0xBB &&
			data[2] == 0xBF)
		ctx.p += 3;

	/* Prolog and epilog: whitespace, comments, PIs, DOCTYPE; exactly
	 * one element between them */
	while (err == NSERROR_OK) {
		xd_skip_ws(&ctx);
		if (ctx.p >= ctx.end)
			break;

		if (xd_starts(&ctx, "<!--")) {
			err = xd_skip_comment(&ctx);
		} else if (xd_starts(&ctx, "<?")) {
			err = xd_skip_pi(&ctx);
		} else if (xd_starts(&ctx, "<![CDATA[")) {
			err = NSERROR_INVALID;
		} else if (xd_starts(&ctx, "<!")) {
			/* DOCTYPE after the root is misc junk */
			err = have_root ? NSERROR_INVALID
					: xd_skip_doctype(&ctx);
		} else if (*ctx.p == '<' && ctx.p + 1 < ctx.end &&
				ctx.p[1] != '/') {
			if (have_root) {
				/* Second root element */
				err = NSERROR_INVALID;
			} else {
				err = xd_parse_element(&ctx,
						(dom_node *) doc);
				have_root = (err == NSERROR_OK);
			}
		} else {
			/* Stray end tag or bare text outside the root */
			err = NSERROR_INVALID;
		}
	}

	if (err == NSERROR_OK && have_root == false)
		err = NSERROR_INVALID;

	xd_ns_pop(&ctx, 0);

	if (err != NSERROR_OK) {
		dom_node_unref(doc);
		return err;
	}
	*doc_out = doc;
	return NSERROR_OK;
}


/* ------------------------------------------------------------------ *
 * Per-element cache of the parsed document.
 */

struct nsk_xml_doc_cache {
	struct hlcache_handle *handle;	/**< identity of the parsed content */
	dom_document *doc;		/**< owned; NULL records a failure */
};

static void nsk_xml_doc_user_data_handler(dom_node_operation operation,
		dom_string *key, void *data, struct dom_node *src,
		struct dom_node *dst)
{
	struct nsk_xml_doc_cache *entry = data;

	(void) src;
	(void) dst;

	if (dom_string_isequal(corestring_dom___ns_key_xml_doc_node_data,
			key) == false || entry == NULL)
		return;

	/* Not carried across clones/imports; only tidy up when the
	 * owning element goes away */
	if (operation == DOM_NODE_DELETED) {
		if (entry->doc != NULL)
			dom_node_unref(entry->doc);
		free(entry);
	}
}

/* exported interface documented in html/xml_doc.h */
struct dom_document *nsk_xml_doc_for_handle(struct hlcache_handle *h,
		struct dom_node *element)
{
	struct nsk_xml_doc_cache *entry = NULL;
	const uint8_t *data;
	const uint8_t *p, *end;
	size_t size;
	dom_document *doc = NULL;
	void *old = NULL;

	if (h == NULL || element == NULL)
		return NULL;

	/* HTML content carries a live document already */
	if (content_get_type(h) == CONTENT_HTML) {
		struct content *c = hlcache_handle_get_content(h);

		if (c == NULL)
			return NULL;
		return ((html_content *) c)->document;
	}

	if (dom_node_get_user_data(element,
			corestring_dom___ns_key_xml_doc_node_data,
			&entry) == DOM_NO_ERR && entry != NULL &&
			entry->handle == h)
		return entry->doc;

	/* Only a settled content: parsing a half-arrived body would cache
	 * a truncated (hence failed) document forever */
	if (content_get_status(h) != CONTENT_STATUS_DONE)
		return NULL;

	/* Only XML-flavoured media types get a parsed document. Sniffing
	 * the bytes alone turned a text/plain resource that happens to
	 * start with '<' into a DOM, which Acid3 test 15 checks must NOT
	 * happen. */
	{
		lwc_string *mime = content_get_mime_type(h);
		bool is_xml = false;

		if (mime != NULL) {
			const char *m = lwc_string_data(mime);
			size_t ml = lwc_string_length(mime);

			is_xml = (ml >= 4 &&
				  memcmp(m + ml - 4, "+xml", 4) == 0) ||
				 (ml == SLEN("text/xml") &&
				  strncasecmp(m, "text/xml", ml) == 0) ||
				 (ml == SLEN("application/xml") &&
				  strncasecmp(m, "application/xml", ml) == 0);
			lwc_string_unref(mime);
		}
		if (!is_xml)
			return NULL;
	}

	data = content_get_source_data(h, &size);
	if (data == NULL || size == 0)
		return NULL;

	/* Optional BOM/whitespace then '<', or it is not XML */
	p = data;
	end = data + size;
	if (end - p >= 3 && p[0] == 0xEF && p[1] == 0xBB && p[2] == 0xBF)
		p += 3;
	while (p < end && xd_is_ws(*p))
		p++;
	if (p >= end || *p != '<')
		return NULL;

	if (nsk_xml_parse_doc(data, size, &doc) != NSERROR_OK)
		doc = NULL;

	entry = malloc(sizeof(*entry));
	if (entry == NULL) {
		if (doc != NULL)
			dom_node_unref(doc);
		return NULL;
	}
	entry->handle = h;
	entry->doc = doc;

	if (dom_node_set_user_data(element,
			corestring_dom___ns_key_xml_doc_node_data,
			entry, nsk_xml_doc_user_data_handler,
			&old) != DOM_NO_ERR) {
		if (doc != NULL)
			dom_node_unref(doc);
		free(entry);
		return NULL;
	}
	if (old != NULL) {
		struct nsk_xml_doc_cache *stale = old;

		if (stale->doc != NULL)
			dom_node_unref(stale->doc);
		free(stale);
	}

	return doc;
}

/* exported interface documented in html/xml_doc.h */
nserror nsk_html_parse_doc(const uint8_t *data, size_t len,
		struct dom_document **doc_out)
{
	dom_hubbub_parser_params params;
	dom_hubbub_parser *parser = NULL;
	dom_document *doc = NULL;
	dom_hubbub_error err;

	memset(&params, 0, sizeof(params));
	params.enc = "UTF-8";
	params.fix_enc = true;
	params.enable_script = false;

	err = dom_hubbub_parser_create(&params, &parser, &doc);
	if (err != DOM_HUBBUB_OK)
		return NSERROR_NOMEM;

	err = dom_hubbub_parser_parse_chunk(parser, data, len);
	if (err == DOM_HUBBUB_OK)
		err = dom_hubbub_parser_completed(parser);

	dom_hubbub_parser_destroy(parser);

	if (err != DOM_HUBBUB_OK) {
		dom_node_unref(doc);
		return NSERROR_INVALID;
	}

	*doc_out = doc;
	return NSERROR_OK;
}
