static bool element_migrate_children(struct dom_node *parent,
				     struct dom_node *before,
				     struct dom_node *from)
{
	struct dom_node *child = NULL;
	bool ok = false;

	if (dom_node_get_first_child(from, &child) != DOM_NO_ERR) {
		return false;
	}


	while (child != NULL) {
		struct dom_node *cref = NULL;


		if (dom_node_remove_child(from, child, &cref) != DOM_NO_ERR) {
			goto out;
		}
		dom_node_unref(cref);

		cref = NULL;
		if (before == NULL) {
			if (dom_node_append_child(parent, child, &cref) !=
					DOM_NO_ERR) {
				goto out;
			}
		} else {
			if (dom_node_insert_before(parent, child, before,
						   &cref) != DOM_NO_ERR) {
				goto out;
			}
		}
		dom_node_unref(cref);

		dom_node_unref(child);
		child = NULL;
		if (dom_node_get_first_child(from, &child) != DOM_NO_ERR) {
			goto out;
		}
	}
	ok = true;

out:
	if (child != NULL) {
		dom_node_unref(child);
	}
	return ok;
}

/* Decode the character references a tag-free innerHTML string may hold, for
 * the fast path below. Only the handful every page actually writes -- the
 * five XML ones, nbsp, and numeric -- anything else returns false and the
 * caller hands the string to the real parser, which knows all 2231. `out`
 * must have room for `len` + 1 bytes: no decoded reference is longer than
 * its source. */
static bool element_decode_simple_refs(const char *s, size_t len,
		char *out, size_t *outlen)
{
	size_t i = 0, o = 0;

	while (i < len) {
		const char *amp;
		size_t k;
		uint32_t cp = 0;

		if (s[i] != '&') {
			out[o++] = s[i++];
			continue;
		}

		amp = s + i;
		/* Find the ';' within a sane distance. */
		for (k = 1; k < 12 && i + k < len && amp[k] != ';'; k++)
			;
		if (i + k >= len || amp[k] != ';')
			return false;

		if (amp[1] == '#') {
			const char *d = amp + 2;
			size_t n = k - 2;
			size_t j;

			if (n == 0)
				return false;
			if (*d == 'x' || *d == 'X') {
				d++;
				n--;
				if (n == 0 || n > 6)
					return false;
				for (j = 0; j < n; j++) {
					char c = d[j];
					cp <<= 4;
					if (c >= '0' && c <= '9')
						cp |= c - '0';
					else if (c >= 'a' && c <= 'f')
						cp |= c - 'a' + 10;
					else if (c >= 'A' && c <= 'F')
						cp |= c - 'A' + 10;
					else
						return false;
				}
			} else {
				if (n > 7)
					return false;
				for (j = 0; j < n; j++) {
					if (d[j] < '0' || d[j] > '9')
						return false;
					cp = cp * 10 + (d[j] - '0');
				}
			}
			/* The parser has replacement rules for these; let it. */
			if (cp == 0 || cp > 0x10ffff ||
			    (cp >= 0xd800 && cp <= 0xdfff) ||
			    (cp >= 0x80 && cp <= 0x9f))
				return false;
		} else {
#define REF(name, code) \
	if (k - 1 == sizeof(name) - 1 && \
	    memcmp(amp + 1, name, sizeof(name) - 1) == 0) cp = (code)
			REF("nbsp", 0xa0);
			else REF("amp", '&');
			else REF("lt", '<');
			else REF("gt", '>');
			else REF("quot", '"');
			else REF("apos", '\'');
			else return false;
#undef REF
		}

		/* UTF-8 encode. */
		if (cp < 0x80) {
			out[o++] = (char) cp;
		} else if (cp < 0x800) {
			out[o++] = (char) (0xc0 | (cp >> 6));
			out[o++] = (char) (0x80 | (cp & 0x3f));
		} else if (cp < 0x10000) {
			out[o++] = (char) (0xe0 | (cp >> 12));
			out[o++] = (char) (0x80 | ((cp >> 6) & 0x3f));
			out[o++] = (char) (0x80 | (cp & 0x3f));
		} else {
			out[o++] = (char) (0xf0 | (cp >> 18));
			out[o++] = (char) (0x80 | ((cp >> 12) & 0x3f));
			out[o++] = (char) (0x80 | ((cp >> 6) & 0x3f));
			out[o++] = (char) (0x80 | (cp & 0x3f));
		}
		i += k + 1;
	}

	out[o] = '\0';
	*outlen = o;
	return true;
}

/* innerHTML of plain text: one Text node, no parser.
 *
 * gameLive's TableRender writes `td.innerHTML = '&nbsp;'` into each of its
 * 10000 cells, and every one of those spun up a hubbub fragment parser --
 * context lookup, tokeniser, tree builder, the <html> root it manufactures
 * and the migration out of it -- to produce a single text node: 355 us a
 * cell against 55 us for the same node written through textContent, and the
 * single largest item in an 8-second table build. A string with no '<' can
 * only ever be text (plus character references), so it needs none of that.
 *
 * Refused, and left to the parser, wherever the answer would not be a plain
 * text child: raw-text elements (script/style: no reference decoding), the
 * table-structure elements (text there is foster-parented out of the table),
 * a reference the small decoder does not know, and CR/NUL (the tokeniser
 * normalises those). Returns false when the caller must take the full path.
 */
static bool element_insert_text_fast(struct dom_node *parent,
		struct dom_node *before,
		const char *html, size_t len)
{
	struct dom_document *doc = NULL;
	struct dom_node *text = NULL, *inserted = NULL;
	dom_string *str = NULL, *tag = NULL;
	dom_node_type type;
	char *buf = NULL;
	size_t i, outlen = len;
	bool has_ref = false, ok = false;

	for (i = 0; i < len; i++) {
		unsigned char c = (unsigned char) html[i];

		if (c == '<' || c == '\r' || c == '\0')
			return false;
		if (c == '&')
			has_ref = true;
	}

	if (dom_node_get_node_type(parent, &type) != DOM_NO_ERR)
		return false;
	if (type == DOM_ELEMENT_NODE) {
		dom_html_element_type tt;

		if (dom_html_element_get_tag_type(
				(dom_html_element *) parent, &tt) != DOM_NO_ERR)
			return false;
		switch (tt) {
		case DOM_HTML_ELEMENT_TYPE_SCRIPT:
		case DOM_HTML_ELEMENT_TYPE_STYLE:
		case DOM_HTML_ELEMENT_TYPE_TEXTAREA:
		case DOM_HTML_ELEMENT_TYPE_TITLE:
		case DOM_HTML_ELEMENT_TYPE_IFRAME:
		case DOM_HTML_ELEMENT_TYPE_NOSCRIPT:
		case DOM_HTML_ELEMENT_TYPE_TABLE:
		case DOM_HTML_ELEMENT_TYPE_THEAD:
		case DOM_HTML_ELEMENT_TYPE_TBODY:
		case DOM_HTML_ELEMENT_TYPE_TFOOT:
		case DOM_HTML_ELEMENT_TYPE_TR:
		case DOM_HTML_ELEMENT_TYPE_COLGROUP:
		case DOM_HTML_ELEMENT_TYPE_HTML:
		case DOM_HTML_ELEMENT_TYPE_HEAD:
		case DOM_HTML_ELEMENT_TYPE_FRAMESET:
		case DOM_HTML_ELEMENT_TYPE_SELECT:
		case DOM_HTML_ELEMENT_TYPE_OPTGROUP:
			return false;
		default:
			break;
		}
		/* xmp and plaintext are raw-text too but have no enum entry, so
		 * the two names are checked by hand. */
		if (tt == DOM_HTML_ELEMENT_TYPE__UNKNOWN &&
		    dom_node_get_node_name(parent, &tag) == DOM_NO_ERR &&
		    tag != NULL) {
			const char *tn = dom_string_data(tag);
			size_t tl = dom_string_byte_length(tag);
			bool raw = (tl == 3 && strncasecmp(tn, "xmp", 3) == 0) ||
				   (tl == 9 && strncasecmp(tn, "plaintext", 9) == 0) ||
				   (tl == 8 && strncasecmp(tn, "noframes", 8) == 0);

			dom_string_unref(tag);
			if (raw)
				return false;
		}
	} else if (type != DOM_DOCUMENT_FRAGMENT_NODE) {
		return false;
	}

	if (len == 0)
		return true;	/* nothing to insert: emptied already */

	if (has_ref) {
		buf = malloc(len + 1);
		if (buf == NULL)
			return false;
		if (!element_decode_simple_refs(html, len, buf, &outlen)) {
			free(buf);
			return false;
		}
		html = buf;
	}

	if (dom_node_get_owner_document(parent, &doc) != DOM_NO_ERR ||
	    doc == NULL)
		goto out;
	if (dom_string_create((const uint8_t *) html, outlen, &str) !=
			DOM_NO_ERR)
		goto out;
	if (dom_document_create_text_node(doc, str, (dom_text **) &text) !=
			DOM_NO_ERR)
		goto out;
	if (before != NULL) {
		if (dom_node_insert_before(parent, text, before, &inserted) !=
				DOM_NO_ERR)
			goto out;
	} else {
		if (dom_node_append_child(parent, text, &inserted) != DOM_NO_ERR)
			goto out;
	}
	ok = true;

out:
	if (inserted != NULL)
		dom_node_unref(inserted);
	if (text != NULL)
		dom_node_unref(text);
	if (str != NULL)
		dom_string_unref(str);
	if (doc != NULL)
		dom_node_unref(doc);
	free(buf);
	return ok;
}

/* Parse `html` as a fragment and insert the resulting nodes into `parent`,
 * before `before` (or at the end when `before` is NULL).
 *
 * This is the seven-step dance the innerHTML setter has always done -- create
 * a fragment parser, feed it, then dig past the <html> and <body> that hubbub
 * inevitably wraps a fragment in and migrate their children out. outerHTML
 * needs it verbatim, only inserting at a different point, so it lives here
 * rather than being written twice.
 *
 * Both <head> and <body> are drained, in that order. There is no context
 * element here, so hubbub parses the fragment as a whole document, and its
 * insertion modes route anything legal in a head -- script, style, link,
 * meta, title, base -- into <head> when it leads the input. Taking only
 * <body> silently dropped all of it: `d.innerHTML = "<script>...<\/script>"`
 * left an element with no children at all, which is why the idiom of parsing
 * markup and re-appending its scripts (bing.com's sj_appHTML is one, and
 * every "insert this HTML blob and run what's in it" helper is another) came
 * away with nothing to run. Browsers keep those nodes -- they just do not
 * execute the scripts, and neither does this parser (enable_script is off).
 *
 * An input that parses to nothing (html = "") is a success with nothing
 * inserted -- there is no <html> node at all in that case, and the stock code
 * page-faulted passing that NULL back into libdom. */
static bool element_insert_html(struct dom_node *parent,
				struct dom_node *before,
				struct dom_node *ctx_node,
				const char *html, size_t len)
{
	dom_hubbub_parser_params parse_params;
	dom_hubbub_error error;
	dom_hubbub_parser *parser = NULL;
	struct dom_document *doc = NULL;
	struct dom_document_fragment *fragment = NULL;
	struct dom_node *html_node = NULL, *section = NULL;
	dom_string *ctx_name = NULL, *ctx_ns = NULL;
	bool ok = false;

	/* Plain text needs no parser: see element_insert_text_fast(). */
	if (element_insert_text_fast(parent, before, html, len)) {
		return true;
	}

	if (dom_node_get_owner_document(parent, &doc) != DOM_NO_ERR) {
		return false;
	}

	parse_params.enc = "UTF-8";
	parse_params.fix_enc = true;
	parse_params.enable_script = false;
	parse_params.msg = NULL;
	parse_params.script = NULL;
	parse_params.ctx = NULL;
	parse_params.daf = NULL;

	/* innerHTML parses "as if" the markup were inside `parent`, and that
	 * context picks both the tokeniser's content model and the insertion
	 * mode. Parsing without one processed everything "in body", so
	 * `tbody.innerHTML = "<tr><td>x"` came back as a bare text node with
	 * the row and the cell thrown away -- which is how most pages build a
	 * table. */
	if (ctx_node == NULL) {
		ctx_node = parent;
	}
	if (dom_node_get_node_name(ctx_node, &ctx_name) != DOM_NO_ERR) {
		ctx_name = NULL;
	}

	if (dom_node_get_namespace(ctx_node, &ctx_ns) != DOM_NO_ERR) {
		ctx_ns = NULL;
	}

	error = dom_hubbub_fragment_parser_create_in_context_ns(&parse_params,
						  doc, ctx_name, ctx_ns,
						  &parser, &fragment);
	if (ctx_ns != NULL) {
		dom_string_unref(ctx_ns);
	}
	if (error != DOM_HUBBUB_OK) {
		NSLOG(netsurf, ERROR, "Unable to create fragment parser!");
		goto out;
	}

	error = dom_hubbub_parser_parse_chunk(parser, (const uint8_t *)html,
					      len);
	if (error != DOM_HUBBUB_OK) {
		NSLOG(netsurf, ERROR, "Unable to parse HTML chunk");
		goto out;
	}
	error = dom_hubbub_parser_completed(parser);
	if (error != DOM_HUBBUB_OK) {
		NSLOG(netsurf, ERROR, "Unable to complete parser");
		goto out;
	}

	if (dom_node_get_first_child(fragment, &html_node) != DOM_NO_ERR) {
		goto out;
	}
	if (html_node == NULL) {
		ok = true;
		goto out;
	}

	/* The fragment algorithm puts the content straight into the root it
	 * manufactures, so its children ARE the result. Only the context-less
	 * path (no node name to hand over) still produces the <head>/<body>
	 * pair a document parse builds, and that one has to be flattened a
	 * level deeper. */
	if (ctx_name != NULL) {
		ok = element_migrate_children(parent, before, html_node);
		goto out;
	}

	/* <head> then <body>, taking them off the parse tree in document
	 * order rather than by tag lookup -- the order the caller wrote the
	 * markup in is the order the nodes have to arrive in. */
	if (dom_node_get_first_child(html_node, &section) != DOM_NO_ERR) {
		goto out;
	}
	while (section != NULL) {
		struct dom_node *next = NULL;

		if (element_migrate_children(parent, before, section) == false) {
			goto out;
		}

		if (dom_node_get_next_sibling(section, &next) != DOM_NO_ERR) {
			next = NULL;
		}
		dom_node_unref(section);
		section = next;
	}
	ok = true;

out:
	if (ctx_name != NULL) {
		dom_string_unref(ctx_name);
	}
	if (section != NULL) {
		dom_node_unref(section);
	}
	if (parser != NULL) {
		dom_hubbub_parser_destroy(parser);
	}
	if (html_node != NULL) {
		dom_node_unref(html_node);
	}
	if (fragment != NULL) {
		dom_node_unref(fragment);
	}
	if (doc != NULL) {
		dom_node_unref(doc);
	}
	return ok;
}


