/*
 * Copyright 2026 NetSurf KolibriOS port
 *
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * Released under the terms of the MIT License.
 */

/**
 * \file
 * HTML serialisation of a libdom subtree. See htmlserialise.h for why.
 */

#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <dom/dom.h>
#include <dom/bindings/hubbub/parser.h>	/* dom_html_template_get_content */

#include "utils/log.h"

#include "javascript/htmlserialise.h"
#include "html/shadow.h"

/**
 * Growable output buffer.
 *
 * `failed` is sticky: once an allocation fails every later append is a no-op
 * and the single check at the end catches it, so the recursive walk below does
 * not have to thread an error return through every call.
 */
struct buf {
	char *data;
	size_t len;
	size_t alloc;
	bool failed;
};

static void buf_append(struct buf *b, const char *s, size_t n)
{
	if (b->failed || n == 0) {
		return;
	}

	if (b->len + n + 1 > b->alloc) {
		size_t want = (b->alloc < 256) ? 256 : b->alloc;
		char *grown;

		while (want < b->len + n + 1) {
			want *= 2;
		}
		grown = realloc(b->data, want);
		if (grown == NULL) {
			b->failed = true;
			return;
		}
		b->data = grown;
		b->alloc = want;
	}

	memcpy(b->data + b->len, s, n);
	b->len += n;
	b->data[b->len] = '\0';
}

static void buf_append_str(struct buf *b, const char *s)
{
	buf_append(b, s, strlen(s));
}

/**
 * Append text with HTML escaping.
 *
 * The spec escapes different characters in the two contexts: '<' and '>' can
 * only end a tag in text, and '"' can only end a value in an attribute, so
 * escaping the full set everywhere would be correct but would rewrite markup
 * the page never wrote. '&' is escaped in both, or a round trip would turn
 * "&amp;" into "&".
 *
 * Bytes are copied through untouched otherwise: the DOM strings are UTF-8 and
 * escaping anything above ASCII here would split multi-byte sequences.
 */
static void buf_append_escaped(struct buf *b, const char *s, size_t n,
			       bool attr)
{
	size_t i, run = 0;

	for (i = 0; i < n; i++) {
		const char *rep = NULL;

		switch (s[i]) {
		case '&':
			rep = "&amp;";
			break;
		case '"':
			rep = attr ? "&quot;" : NULL;
			break;
		case '<':
			rep = attr ? NULL : "&lt;";
			break;
		case '>':
			rep = attr ? NULL : "&gt;";
			break;
		default:
			break;
		}

		if (rep == NULL) {
			run++;
			continue;
		}

		buf_append(b, s + i - run, run);
		run = 0;
		buf_append_str(b, rep);
	}
	buf_append(b, s + n - run, run);
}

/**
 * Elements that are serialised without a closing tag or children.
 *
 * Emitting "</br>" for these is not merely redundant: reparsing the result
 * would insert a second element, so a read/write round trip would multiply
 * them.
 */
static bool is_void_element(const char *name, size_t len)
{
	static const char *const voids[] = {
		"area", "base", "basefont", "bgsound", "br", "col", "embed",
		"frame", "hr", "img", "input", "keygen", "link", "meta",
		"param", "source", "track", "wbr", NULL
	};
	int i;

	for (i = 0; voids[i] != NULL; i++) {
		if (strlen(voids[i]) == len &&
		    strncasecmp(voids[i], name, len) == 0) {
			return true;
		}
	}
	return false;
}

/** Elements whose text children are markup-free and must not be escaped. */
static bool is_raw_text_element(const char *name, size_t len)
{
	static const char *const raws[] = {
		"script", "style", "xmp", "iframe", "noembed", "noframes",
		"plaintext", "noscript", NULL
	};
	int i;

	for (i = 0; raws[i] != NULL; i++) {
		if (strlen(raws[i]) == len &&
		    strncasecmp(raws[i], name, len) == 0) {
			return true;
		}
	}
	return false;
}

static void serialise_node(struct buf *b, dom_node *node, bool outer,
			   bool raw_parent);

/** Serialise every child of `node` in order. */
static void serialise_children(struct buf *b, dom_node *node, bool raw)
{
	dom_node *child = NULL;

	if (dom_node_get_first_child(node, &child) != DOM_NO_ERR) {
		return;
	}

	while (child != NULL) {
		dom_node *next = NULL;

		/* A `<template shadowrootmode>` is a shadow ROOT, not markup.
		 * A browser consumes it while parsing, so it is not in the
		 * tree by the time anything can serialise it, and
		 * host.innerHTML answers with the light children alone. This
		 * port keeps the template as the container for the content
		 * fragment, so the skip has to be explicit -- without it the
		 * host hands back the component's entire stylesheet: 346
		 * characters where a browser gives 19 on
		 * tests/slotassign.html, and on ibm.com the whole of Carbon.
		 */
		if (html_shadow_is_root_template(child) == false) {
			serialise_node(b, child, true, raw);
		}

		if (dom_node_get_next_sibling(child, &next) != DOM_NO_ERR) {
			next = NULL;
		}
		dom_node_unref(child);
		child = next;
	}
}

static void serialise_element(struct buf *b, dom_node *node, bool outer)
{
	dom_string *tag = NULL;
	dom_namednodemap *attrs = NULL;
	dom_string *ns = NULL;
	const char *name;
	size_t name_len, n;
	uint32_t nattr = 0, i;
	bool is_void, is_raw, htmlns;
	char *lower = NULL;

	if (dom_node_get_node_name(node, &tag) != DOM_NO_ERR || tag == NULL) {
		return;
	}

	name = dom_string_data(tag);
	name_len = dom_string_byte_length(tag);

	/* libdom stores HTML element names uppercased (dom_string_toupper in
	 * _dom_html_document_create_element_internal), but serialised markup
	 * is lowercase -- "<P>" back from innerHTML is jarring and does not
	 * match what every other browser returns. So HTML names are folded
	 * back down here.
	 *
	 * Only for the HTML namespace: SVG and MathML names are
	 * case-sensitive (linearGradient, clipPath) and folding them would
	 * change which element a reparse produces. Same test as the tagName
	 * getter uses, in the opposite direction. */
	if (dom_node_get_namespace(node, &ns) != DOM_NO_ERR) {
		ns = NULL;
	}
	htmlns = (ns == NULL ||
		  (dom_string_byte_length(ns) == 28 &&
		   memcmp(dom_string_data(ns),
			  "http://www.w3.org/1999/xhtml", 28) == 0));
	if (ns != NULL) {
		dom_string_unref(ns);
	}

	if (htmlns) {
		lower = malloc(name_len + 1);
		if (lower == NULL) {
			b->failed = true;
			dom_string_unref(tag);
			return;
		}
		for (n = 0; n < name_len; n++) {
			lower[n] = (name[n] >= 'A' && name[n] <= 'Z')
				   ? (char)(name[n] - 'A' + 'a') : name[n];
		}
		lower[name_len] = '\0';
		name = lower;
	}

	is_void = is_void_element(name, name_len);
	is_raw = is_raw_text_element(name, name_len);

	if (outer) {
		buf_append_str(b, "<");
		buf_append(b, name, name_len);

		if (dom_node_get_attributes(node, &attrs) == DOM_NO_ERR &&
		    attrs != NULL) {
			dom_namednodemap_get_length(attrs, &nattr);
		}
		for (i = 0; i < nattr; i++) {
			dom_node *anode = NULL;
			dom_string *aname = NULL, *aval = NULL;

			if (dom_namednodemap_item(attrs, i, &anode) !=
					DOM_NO_ERR || anode == NULL) {
				continue;
			}
			if (dom_attr_get_name(anode, &aname) == DOM_NO_ERR &&
			    aname != NULL) {
				buf_append_str(b, " ");
				buf_append(b, dom_string_data(aname),
					   dom_string_byte_length(aname));
				dom_string_unref(aname);

				/* Value omitted only when genuinely absent;
				 * an empty value still needs ="" so that a
				 * reparse does not turn it into a boolean. */
				if (dom_attr_get_value(anode, &aval) ==
						DOM_NO_ERR && aval != NULL) {
					buf_append_str(b, "=\"");
					buf_append_escaped(b,
						dom_string_data(aval),
						dom_string_byte_length(aval),
						true);
					buf_append_str(b, "\"");
					dom_string_unref(aval);
				} else {
					buf_append_str(b, "=\"\"");
				}
			}
			dom_node_unref(anode);
		}
		if (attrs != NULL) {
			dom_namednodemap_unref(attrs);
		}
		buf_append_str(b, ">");
	}

	if (!is_void) {
		dom_node *tmpl_content = NULL;
		dom_node *kids = node;

		/* A <template>'s markup is its CONTENT fragment's: the parser
		 * puts everything between the tags there and leaves the
		 * element itself childless. The innerHTML getter already
		 * swaps them for the node it is asked about, but a template
		 * nested inside another one only ever reaches the serialiser
		 * through this walk, and without the swap it came back as an
		 * empty pair of tags.
		 *
		 * That is how browserscore.dev lost its whole feature list:
		 * Vue reads the component's markup back with
		 * `document.querySelector('#feature-component-template')
		 * .innerHTML`, and the two <template v-if>/<template v-else>
		 * blocks inside it arrived empty, so the recursive v-for that
		 * renders every spec compiled to nothing at all. The header
		 * and the sidebar, which live outside any nested template,
		 * rendered fine -- which is what made it look like a
		 * hydration failure rather than a serialisation bug.
		 *
		 * Fall back to the element's own children when the fragment
		 * is empty: a template built with createElement() and
		 * appendChild() keeps them on the element, and dropping them
		 * would be silent data loss. */
		if (dom_html_template_get_content(node, &tmpl_content) ==
				DOM_NO_ERR && tmpl_content != NULL) {
			dom_node *first = NULL;

			if (dom_node_get_first_child(tmpl_content, &first) ==
					DOM_NO_ERR && first != NULL) {
				dom_node_unref(first);
				kids = tmpl_content;
			}
		}

		serialise_children(b, kids, is_raw);

		if (tmpl_content != NULL) {
			dom_node_unref(tmpl_content);
		}

		if (outer) {
			buf_append_str(b, "</");
			buf_append(b, name, name_len);
			buf_append_str(b, ">");
		}
	}

	free(lower);
	dom_string_unref(tag);
}

static void serialise_node(struct buf *b, dom_node *node, bool outer,
			   bool raw_parent)
{
	dom_node_type type;
	dom_string *data = NULL;

	if (dom_node_get_node_type(node, &type) != DOM_NO_ERR) {
		return;
	}

	switch (type) {
	case DOM_ELEMENT_NODE:
		serialise_element(b, node, outer);
		break;

	case DOM_TEXT_NODE:
	case DOM_CDATA_SECTION_NODE:
		if (dom_characterdata_get_data(node, &data) == DOM_NO_ERR &&
		    data != NULL) {
			/* Inside <script>/<style> the text is not markup, so
			 * escaping it would corrupt the code: "a && b" must
			 * not become "a &amp;&amp; b". */
			if (raw_parent) {
				buf_append(b, dom_string_data(data),
					   dom_string_byte_length(data));
			} else {
				buf_append_escaped(b, dom_string_data(data),
					   dom_string_byte_length(data),
					   false);
			}
			dom_string_unref(data);
		}
		break;

	case DOM_COMMENT_NODE:
		if (dom_characterdata_get_data(node, &data) == DOM_NO_ERR &&
		    data != NULL) {
			buf_append_str(b, "<!--");
			buf_append(b, dom_string_data(data),
				   dom_string_byte_length(data));
			buf_append_str(b, "-->");
			dom_string_unref(data);
		}
		break;

	case DOM_DOCUMENT_TYPE_NODE:
		if (dom_node_get_node_name(node, &data) == DOM_NO_ERR &&
		    data != NULL) {
			buf_append_str(b, "<!DOCTYPE ");
			buf_append(b, dom_string_data(data),
				   dom_string_byte_length(data));
			buf_append_str(b, ">");
			dom_string_unref(data);
		}
		break;

	default:
		/* Documents and fragments have no markup of their own; their
		 * children still do. */
		serialise_children(b, node, raw_parent);
		break;
	}
}

/* exported interface documented in htmlserialise.h */
char *html_serialise(struct dom_node *node, bool outer, size_t *len_out)
{
	struct buf b = { NULL, 0, 0, false };

	if (node == NULL) {
		return NULL;
	}

	/* Seed the buffer so that a subtree serialising to nothing still
	 * yields "" rather than NULL, which callers would read as an error. */
	b.data = malloc(1);
	if (b.data == NULL) {
		return NULL;
	}
	b.data[0] = '\0';
	b.alloc = 1;

	serialise_node(&b, node, outer, false);

	if (b.failed) {
		NSLOG(netsurf, WARNING, "out of memory serialising HTML");
		free(b.data);
		return NULL;
	}

	if (len_out != NULL) {
		*len_out = b.len;
	}
	return b.data;
}
