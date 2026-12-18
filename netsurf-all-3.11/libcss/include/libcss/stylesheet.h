/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 * Copyright 2008 John-Mark Bell <jmb@netsurf-browser.org>
 */

#ifndef libcss_stylesheet_h_
#define libcss_stylesheet_h_

#ifdef __cplusplus
extern "C"
{
#endif

#include <libcss/errors.h>
#include <libcss/types.h>
#include <libcss/properties.h>

/**
 * Callback to resolve an URL
 *
 * \param pw    Client data
 * \param dict  String internment context
 * \param base  Base URI (absolute)
 * \param rel   URL to resolve, either absolute or relative to base
 * \param abs   Pointer to location to receive result
 * \return CSS_OK on success, appropriate error otherwise.
 */
typedef css_error (*css_url_resolution_fn)(void *pw,
		const char *base, lwc_string *rel, lwc_string **abs);

/**
 * Callback to be notified of the need for an imported stylesheet
 *
 * \param pw      Client data
 * \param parent  Stylesheet requesting the import
 * \param url     URL of the imported sheet
 * \return CSS_OK on success, appropriate error otherwise
 *
 * \note This function will be invoked for notification purposes
 *       only. The client may use this to trigger a parallel fetch
 *       of the imported stylesheet. The imported sheet must be
 *       registered with its parent using the post-parse import
 *       registration API.
 */
typedef css_error (*css_import_notification_fn)(void *pw,
		css_stylesheet *parent, lwc_string *url);

/**
 * Callback use to resolve system colour names to RGB values
 *
 * \param pw     Client data
 * \param name   System colour name
 * \param color  Pointer to location to receive color value
 * \return CSS_OK       on success,
 *         CSS_INVALID  if the name is unknown.
 */
typedef css_error (*css_color_resolution_fn)(void *pw,
		lwc_string *name, css_color *color);

/** System font callback result data. */
typedef struct css_system_font {
	enum css_font_style_e style;
	enum css_font_variant_e variant;
	enum css_font_weight_e weight;
	struct {
		css_fixed size;
		css_unit unit;
	} size;
	struct {
		css_fixed size;
		css_unit unit;
	} line_height;
	/* Note: must be a single family name only */
	lwc_string *family;
} css_system_font;

/**
 * Callback use to resolve system font names to font values
 *
 * \param pw           Client data
 * \param name         System font identifier
 * \param system_font  Pointer to system font descriptor to be filled
 * \return CSS_OK       on success,
 *         CSS_INVALID  if the name is unknown.
 */
typedef css_error (*css_font_resolution_fn)(void *pw,
		lwc_string *name, css_system_font *system_font);

typedef enum css_stylesheet_params_version {
	CSS_STYLESHEET_PARAMS_VERSION_1 = 1
} css_stylesheet_params_version;

/**
 * Parameter block for css_stylesheet_create()
 */
typedef struct css_stylesheet_params {
	/** ABI version of this structure */
	uint32_t params_version;

	/** The language level of the stylesheet */
	css_language_level level;

	/** The charset of the stylesheet data, or NULL to detect */
	const char *charset;
	/** URL of stylesheet */
	const char *url;
	/** Title of stylesheet */
	const char *title;

	/** Permit quirky parsing of stylesheet */
	bool allow_quirks;
	/** This stylesheet is an inline style */
	bool inline_style;

	/** URL resolution function */
	css_url_resolution_fn resolve;
	/** Client private data for resolve */
	void *resolve_pw;

	/** Import notification function */
	css_import_notification_fn import;
	/** Client private data for import */
	void *import_pw;

	/** Colour resolution function */
	css_color_resolution_fn color;
	/** Client private data for color */
	void *color_pw;

	/** Font resolution function */
	css_font_resolution_fn font;
	/** Client private data for font */
	void *font_pw;

	/** ColibriOS: charset above is only the referring document's
	 * encoding, not an HTTP header: a BOM or @charset rule in the
	 * sheet itself must win over it (CSS Syntax 3.2). Without this a
	 * windows-1251 page's UTF-8 stylesheet (4pda.to, @charset "utf-8")
	 * was force-decoded as cp1251 and every content: string turned to
	 * mojibake. */
	bool charset_is_fallback;
} css_stylesheet_params;

css_error css_stylesheet_create(const css_stylesheet_params *params,
		css_stylesheet **stylesheet);
css_error css_stylesheet_destroy(css_stylesheet *sheet);

css_error css_stylesheet_append_data(css_stylesheet *sheet,
		const uint8_t *data, size_t len);
css_error css_stylesheet_data_done(css_stylesheet *sheet);

css_error css_stylesheet_next_pending_import(css_stylesheet *parent,
		lwc_string **url);
css_error css_stylesheet_register_import(css_stylesheet *parent,
		css_stylesheet *child);
css_error css_stylesheet_replace_import(css_stylesheet *parent,
		uint32_t index, css_stylesheet *child);

css_error css_stylesheet_get_language_level(css_stylesheet *sheet,
		css_language_level *level);
css_error css_stylesheet_get_url(css_stylesheet *sheet, const char **url);
css_error css_stylesheet_get_title(css_stylesheet *sheet, const char **title);
css_error css_stylesheet_quirks_allowed(css_stylesheet *sheet, bool *allowed);
css_error css_stylesheet_used_quirks(css_stylesheet *sheet, bool *quirks);

css_error css_stylesheet_get_disabled(css_stylesheet *sheet, bool *disabled);
css_error css_stylesheet_set_disabled(css_stylesheet *sheet, bool disabled);

css_error css_stylesheet_size(css_stylesheet *sheet, size_t *size);

/**
 * How an attribute selector compares its pattern to an attribute's value.
 * Carried in the \a nth_a argument of the CLASS_ATTR_PATTERN features, whose
 * \a name is the pattern itself.
 */
typedef enum css_selector_attr_match {
	CSS_SELECTOR_ATTR_MATCH_EXACT,		/**< [a=v]  */
	CSS_SELECTOR_ATTR_MATCH_DASH,		/**< [a|=v] */
	CSS_SELECTOR_ATTR_MATCH_INCLUDES,	/**< [a~=v] */
	CSS_SELECTOR_ATTR_MATCH_PREFIX,		/**< [a^=v] */
	CSS_SELECTOR_ATTR_MATCH_SUFFIX,		/**< [a$=v] */
	CSS_SELECTOR_ATTR_MATCH_SUBSTRING	/**< [a*=v] */
} css_selector_attr_match;

/**
 * Selector features a stylesheet's rules depend on.
 *
 * Reported by css_stylesheet_scan_features(); the client aggregates them into
 * its equivalent of a rule feature set, which lets a DOM mutation decide how
 * much of a cached-selection universe it actually invalidates.
 */
typedef enum css_selector_feature {
	CSS_SELECTOR_FEATURE_CLASS,	 /**< .name           (name given) */
	CSS_SELECTOR_FEATURE_ID,	 /**< #name           (name given) */
	CSS_SELECTOR_FEATURE_ATTRIBUTE,	 /**< [name...]       (name given) */
	CSS_SELECTOR_FEATURE_PSEUDO_CLASS, /**< :name          (name given) */
	CSS_SELECTOR_FEATURE_SIBLING,	 /**< + or ~ combinator (name NULL) */
	/**
	 * :name (name given), where the pseudo-class is NOT on the selector's
	 * subject -- it qualifies an ancestor or an earlier sibling, or sits
	 * inside a functional pseudo-class argument. Reported in addition to
	 * CSS_SELECTOR_FEATURE_PSEUDO_CLASS, never instead of it.
	 *
	 * The distinction is what tells a client how far a change of the
	 * pseudo-class's state can reach: `a:hover` restyles the element
	 * itself, `.card:hover .title` restyles its descendants too.
	 */
	CSS_SELECTOR_FEATURE_PSEUDO_CLASS_NON_SUBJECT,
	/**
	 * .name / #name / [name...] (name given), NOT on the selector's
	 * subject -- same contract as the pseudo-class form above: reported
	 * in addition to the plain feature, never instead of it.
	 *
	 * What it buys the client is the converse: a class that is never
	 * reported non-subject can only change how its OWN element matches.
	 * A mutation of it invalidates one cached selection, not a subtree
	 * -- which on a utility-class sheet (Tailwind: thousands of class
	 * rules, none of them qualifying ancestors) is the difference
	 * between one re-select and half the page.
	 */
	CSS_SELECTOR_FEATURE_CLASS_NON_SUBJECT,
	CSS_SELECTOR_FEATURE_ID_NON_SUBJECT,
	CSS_SELECTOR_FEATURE_ATTRIBUTE_NON_SUBJECT,
	/**
	 * + or ~ whose right-hand compound is NOT the subject (name NULL):
	 * `.a + .b .c`. Then a repositioned sibling can change what its
	 * DESCENDANTS match, not just its own compound. Reported in addition
	 * to CSS_SELECTOR_FEATURE_SIBLING. `.a + .b` alone does not report
	 * it: there the reach of an insertion stops at the siblings
	 * themselves, and a client may keep their subtrees.
	 */
	CSS_SELECTOR_FEATURE_SIBLING_NON_SUBJECT,
	/**
	 * .name / #name / [name...] (name given) qualifying the LEFT operand
	 * of a + or ~ : the `.a` of `.a + .b`. Reported in addition to the
	 * plain feature, never instead of it.
	 *
	 * CSS_SELECTOR_FEATURE_SIBLING says only that the sheets use sibling
	 * combinators SOMEWHERE, which on any real-world sheet is true; a
	 * client that invalidates every following sibling on that answer
	 * alone re-selects the rest of the document for a class toggle on an
	 * element high in the body. These say WHICH names can actually
	 * change a later sibling's match, so a name absent here keeps the
	 * invalidation inside the mutated element's own subtree.
	 */
	CSS_SELECTOR_FEATURE_CLASS_SIBLING,
	CSS_SELECTOR_FEATURE_ID_SIBLING,
	CSS_SELECTOR_FEATURE_ATTRIBUTE_SIBLING,
	/**
	 * One report per `[class...]` selector, carrying that selector's own
	 * PATTERN (as \a name) and its match operator (as \a nth_a, a
	 * css_selector_attr_match). Bare `[class]` is NOT reported: presence
	 * cannot change while the attribute merely takes a new value, and the
	 * attribute arriving or leaving is a case the client excludes anyway.
	 *
	 * The three variants say where the selector sits, exactly as the
	 * CLASS/ID/ATTRIBUTE trio above does: plain, off the subject, and
	 * qualifying the left operand of a `+`/`~`.
	 *
	 * Why `class` gets its own reports when CSS_SELECTOR_FEATURE_ATTRIBUTE
	 * already names it: that one names the ATTRIBUTE, so the most a client
	 * can conclude from it is "some `[class...]` selector exists
	 * somewhere" -- true on every real page, and silent about the mutation
	 * in hand. Since `class` is also the most frequently written attribute
	 * there is, the gap is not academic: one `[class*=eyebrow]+*` in
	 * apple.com's sheet made EVERY class change in the document
	 * sibling-reaching, which sent a class toggle on a single pagination
	 * dot up to <BODY> and re-selected 1675 elements for it.
	 *
	 * With the pattern and the operator in hand the client can evaluate
	 * the selector against the old value and the new one and ask the
	 * question it actually has -- did THIS selector's answer move? --
	 * instead of assuming every one of them might have.
	 */
	CSS_SELECTOR_FEATURE_CLASS_ATTR_PATTERN,
	CSS_SELECTOR_FEATURE_CLASS_ATTR_PATTERN_NON_SUBJECT,
	CSS_SELECTOR_FEATURE_CLASS_ATTR_PATTERN_SIBLING,
	/**
	 * A name mentioned anywhere inside a `:has()` argument: an element
	 * type, class, id or attribute name (name given). `:has()` looks
	 * DOWN, so a subtree edit can change what an ANCESTOR matches --
	 * but only when the subtree could intersect the argument at all.
	 * These names are what lets a client test that: a removed subtree
	 * containing none of them cannot have participated in any `:has()`
	 * match. Reported in addition to the plain features the argument
	 * walk already emits.
	 *
	 * A NULL name is the "unbounded" report: the argument contains
	 * something no name test covers (a universal selector, `:not()`),
	 * and the client must treat every subtree as potentially matching.
	 * Dynamic-state pseudo-classes (:hover, :focus...) in an argument
	 * are reported as neither atom nor unbounded: their transitions are
	 * the state machinery's business, not a mutation's.
	 */
	CSS_SELECTOR_FEATURE_HAS_ATOM,
	/**
	 * The same, for a `:has()` whose carrying compound is NOT the
	 * selector's subject (`.x:has(a) .y`): there a subtree edit can
	 * change OTHER elements' matches through the carrier, so the client
	 * needs the two bounds separately.
	 */
	CSS_SELECTOR_FEATURE_HAS_ATOM_REACH,
	/**
	 * One report per top-level selector: a name its SUBJECT compound
	 * requires -- the same preference order the selector hash buckets by
	 * (id, else a class, else a non-universal element name). An element
	 * carrying none of a sheet's subject keys cannot newly match any of
	 * its rules, which is what lets a client that learns of a LATE sheet
	 * invalidate only the elements that might care instead of every
	 * cached selection it holds.
	 *
	 * A NULL name means the subject offers no usable key (a bare
	 * universal, attribute-only or pseudo-only subject): the client must
	 * fall back to invalidating everything for this sheet.
	 */
	CSS_SELECTOR_FEATURE_SUBJECT_KEY,
	/**
	 * A name required by a NON-SUBJECT compound that carries `:hover`
	 * (or `:active`) -- the element type, class or id of the compound the
	 * state sits on. `.card:hover .title` reports `card`.
	 *
	 * This is what BOUNDS the pointer path's work. A hover change on an
	 * element had to re-select that element's whole subtree whenever the
	 * sheets used `:hover` off a subject anywhere
	 * (CSS_SELECTOR_FEATURE_PSEUDO_CLASS_NON_SUBJECT, name `hover`): the
	 * page-wide flag cannot say WHICH ancestors the rules mean. When the
	 * two ends of an ordinary pointer move are a page's top-level
	 * containers -- header to content -- that subtree is the document.
	 *
	 * An element carrying none of these names cannot be the ancestor in
	 * any `X:hover Y`, so its hover transition changes nothing below it
	 * and the descent can be skipped.
	 *
	 * A NULL name is the "unbounded" report: the carrying compound offers
	 * no usable name (`*:hover .x`, or a bare `:hover .x`), and the client
	 * must treat every element as a possible carrier.
	 */
	CSS_SELECTOR_FEATURE_HOVER_ATOM,
	/**
	 * The same, for a carrier compound qualified by NOTHING BUT an
	 * element type (`div:hover .x`, `li:hover a`).
	 *
	 * Reported apart because it is much weaker evidence: it names a
	 * shape every page has thousands of, and the rules that use one
	 * mean a local widget -- a context menu, a list row -- not a page
	 * container. A client that treated it like a class would put every
	 * `<div>` on the pointer's path back into the unbounded case.
	 */
	CSS_SELECTOR_FEATURE_HOVER_ATOM_TAG,
	/**
	 * A dynamic-state pseudo-class mentioned inside a `:has()` argument
	 * (name given, without the colon): `:has(input:checked)` reports
	 * `checked`, `:has(button:disabled)` reports `disabled`.
	 *
	 * This answers a question the atom reports deliberately do not.
	 * CSS_SELECTOR_FEATURE_HAS_ATOM bounds which SUBTREES a `:has()`
	 * argument could match, and treats state pseudo-classes as neither
	 * atom nor unbounded because a state transition is not a mutation.
	 * But a state transition can still flip a `:has()` -- and the client
	 * that has just been told "this input's checkedness changed" needs
	 * to know whether any argument can see checkedness at all. On the
	 * many documents whose `:has()` uses are structural (`:has(> img)`,
	 * `:has([style*="display:none"])`) the answer is no, and the
	 * document-wide restyle those clients keep as a backstop is not
	 * needed.
	 *
	 * A NULL name is the "unbounded" report: the argument carries a
	 * pseudo-class this walk cannot look inside (`:not()`, or anything
	 * functional it does not know), so a state test may be hiding there
	 * and the client must assume every state reaches it.
	 */
	CSS_SELECTOR_FEATURE_HAS_STATE
} css_selector_feature;

/**
 * \param nth_a  \param nth_b  the An+B of an :nth-* pseudo-class, so a client
 * can BOUND how far the selector reaches: :nth-last-child(2) reaches two
 * elements back from the end, while :nth-last-child(n+2) reaches all of them.
 * Both zero for every feature that is not an :nth-* pseudo-class.
 */
typedef css_error (*css_selector_feature_fn)(void *pw,
		css_selector_feature feature, lwc_string *name,
		int32_t nth_a, int32_t nth_b);

css_error css_stylesheet_scan_features(css_stylesheet *sheet,
		css_selector_feature_fn cb, void *pw);

#ifdef __cplusplus
}
#endif

#endif

