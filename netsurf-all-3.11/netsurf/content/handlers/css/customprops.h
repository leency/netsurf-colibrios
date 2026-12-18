/*
 * Copyright 2026 NetSurf KolibriOS port
 *
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * Minimal CSS Custom Properties (CSS variables) support.
 *
 * libcss has no notion of custom properties or the var() function, so
 * modern sites (whose whole colour/border theme is expressed with
 * `var(--foo)`) lose every colour, background and border.  As a pragmatic
 * approximation we pre-process the stylesheet source before it reaches
 * libcss: collect the `--name: value` definitions (overwhelmingly on
 * :root) and textually substitute `var(--name[, fallback])` references.
 */

#ifndef netsurf_css_customprops_h_
#define netsurf_css_customprops_h_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/**
 * Tokens a single scan of a stylesheet found, one bit per rewrite pass.
 *
 * Every pass in the author-rewrite pipeline (html_css_rewrite_sheet()) opens
 * with a substring fast-reject of its own, so a sheet that has no @layer, no
 * var() and no :is() still gets walked end to end by each of them -- around
 * thirty full passes over the text before any work happens. These flags let
 * the caller do that scanning once and skip the calls outright.
 *
 * The bits are a SUPERSET of what each pass acts on (they are matched
 * case-insensitively and without regard to context), so gating on them can
 * only ever skip a pass that would have rejected itself. The passes keep
 * their own guards: they are also called from the host harnesses.
 */
#define NSCSS_SCAN_LAYER	(1u << 0)	/* @layer */
#define NSCSS_SCAN_SHADOW	(1u << 1)	/* :host, ::slotted */
#define NSCSS_SCAN_SUPPORTS	(1u << 2)	/* @supports */
#define NSCSS_SCAN_CONTAINER	(1u << 3)	/* @container */
#define NSCSS_SCAN_MEDIA	(1u << 4)	/* @media inside a block */
#define NSCSS_SCAN_NESTING	(1u << 5)	/* a rule inside a rule, or & */
#define NSCSS_SCAN_COLOR_SCHEME	(1u << 6)	/* color-scheme */
#define NSCSS_SCAN_MODERN_SEL	(1u << 7)	/* :any-link, :focus-visible */
#define NSCSS_SCAN_SEL_COMPAT	(1u << 8)	/* :not( :is( :where( ... */
#define NSCSS_SCAN_CONTENT	(1u << 9)	/* content */
#define NSCSS_SCAN_PADDING_TB	(1u << 10)	/* padding-top/-bottom */
#define NSCSS_SCAN_ASPECT	(1u << 11)	/* CONTENT and PADDING_TB */
#define NSCSS_SCAN_VAR		(1u << 12)	/* var( */
#define NSCSS_SCAN_CUSTOMPROP	(1u << 13)	/* a -- name */
#define NSCSS_SCAN_INVERT	(1u << 14)	/* invert */
#define NSCSS_SCAN_TEXTFILL	(1u << 15)	/* -webkit-text-fill-color */
/* bit 16 was NSCSS_SCAN_TRANSLATE: translate/scale/rotate are libcss's own
 * properties now (CSS Transforms 2), composed onto the transform list. */
#define NSCSS_SCAN_GRADIENT	(1u << 17)	/* gradient( */
#define NSCSS_SCAN_LOGICAL	(1u << 18)	/* -inline, -block, ... */
#define NSCSS_SCAN_INSET	(1u << 19)	/* inset */
#define NSCSS_SCAN_INTRINSIC	(1u << 20)	/* -content */
#define NSCSS_SCAN_HIDDEN	(1u << 21)	/* scale, fixed, clip, opacity */
#define NSCSS_SCAN_SUBGRID	(1u << 22)	/* subgrid */
#define NSCSS_SCAN_MEDIA_TOP	(1u << 23)	/* @media at top level */
#define NSCSS_SCAN_ATPROPERTY	(1u << 24)	/* @property */
#define NSCSS_SCAN_TEXTSHADOW	(1u << 25)	/* text-shadow */
#define NSCSS_SCAN_SVGSTROKE	(1u << 26)	/* stroke-width, stroke-... */
#define NSCSS_SCAN_WKSCROLLBAR	(1u << 27)	/* ::-webkit-scrollbar */

/**
 * Scan a stylesheet source once for every token the rewrite passes look for.
 *
 * Comments and quoted strings are skipped, so a token mentioned in a comment
 * does not arm a pass. Must be re-run after a pass rewrites the text: a
 * rewrite can introduce tokens a later pass reacts to (var() substitution
 * pasting in a translate(), @layer flattening exposing a nested rule).
 *
 * \param src  Stylesheet source bytes (need not be NUL-terminated)
 * \param len  Number of bytes in \a src
 * \return NSCSS_SCAN_* bitmask
 */
unsigned int nscss_prescan_sheet(const char *src, size_t len);

/**
 * Evaluate a media condition against the current viewport.
 *
 * Understands what this port can answer for: min-width/max-width (px/em/rem)
 * and prefers-color-scheme (against the scheme we present as);
 * comma-separated groups are OR'd, terms within a group AND'd, and anything
 * else is permissive. Used both for @media preludes in the stylesheet
 * pre-processor and for the `media` attribute of `<source>` inside
 * `<picture>`.
 *
 * \param cond         Condition text (need not be NUL-terminated)
 * \param len          Number of bytes in \a cond
 * \param viewport_px  Viewport width in CSS px (<= 0 = unknown, matches all)
 * \return true if the condition matches
 */
bool nscss_media_condition_matches(const char *cond, size_t len,
		int viewport_px);

/**
 * Does a full media QUERY match this UA?
 *
 * Like nscss_media_condition_matches(), but the text may lead with a media
 * TYPE (`print`, `screen`, `all`, optionally behind `not`/`only`) and that
 * type is honoured. This is what the `media` attribute of `<link>` and
 * `<style>` contains, and what an `@media` prelude contains.
 *
 * A group naming a feature only IE ever implemented (`-ms-high-contrast`)
 * never matches, per MQ4's rule that an unknown feature falsifies the query.
 *
 * \param query        Query text (need not be NUL-terminated)
 * \param len          Number of bytes in \a query
 * \param viewport_px  Viewport width in CSS px (<= 0 = unknown, matches all)
 * \return true if the query matches
 */
bool nscss_media_query_matches(const char *query, size_t len,
		int viewport_px);

/**
 * Register any `--name: value` custom property definitions found in a
 * stylesheet source into the document-wide map, without substituting.
 *
 * The map is document-global because a site's colour palette is commonly
 * defined in a dedicated theme stylesheet (often inside
 * @media(prefers-color-scheme: ...)) and used from a *different*, earlier
 * stylesheet. First definition of a given name wins, which keeps the light
 * palette (listed first) in preference to a later dark override.
 *
 * \param src  Stylesheet source bytes (need not be NUL-terminated)
 * \param len  Number of bytes in \a src
 */
void nscss_customprops_collect(const char *src, size_t len, int viewport_px);

/**
 * Tell the @media evaluator the viewport HEIGHT, so min-height/max-height
 * conditions can be decided instead of matching permissively. Responsive
 * heroes pick their size and their <picture> source from height features.
 *
 * \param viewport_px  Viewport height in CSS px (<= 0 = unknown)
 */
void nscss_customprops_set_viewport_height(int viewport_px);

/**
 * Tell the @media evaluator whether scripting is enabled, so `(scripting:
 * none)` can be decided. A site's no-JS branch typically hides the
 * interactive variant of a component and reveals a static one, so guessing
 * wrong loses whichever of the two should have been shown.
 *
 * \param enabled  true if JavaScript is enabled for this document
 */
void nscss_customprops_set_scripting(bool enabled);

/**
 * Tell the CSS text passes which colour scheme this UA presents as, so
 * `(prefers-color-scheme: dark|light)` in an @media prelude, the `light dark`
 * half of `color-scheme` (light-dark() resolution) and the theme-scope rank
 * all follow nsoption prefer_dark_mode. Call once at startup and whenever the
 * option changes; defaults to light.
 *
 * \param dark  true if the user asked for a dark UI
 */
void nscss_customprops_set_dark_mode(bool dark);

/**
 * \return true if the CSS text passes are presenting as a dark UA.
 */
bool nscss_customprops_dark_mode(void);

/**
 * Tell the collector which colour scheme the document itself declares on its
 * root (`<html data-theme="dark">`, `data-mui-color-scheme`, `class="dark"`
 * ...). It overrides the UA preference for the theme-scope rank alone: the
 * definitions under the page's declared theme scope win over the other
 * theme's. Media queries and light-dark() are untouched.
 *
 * \param scheme  0 = not declared (follow the UA), 1 = light, 2 = dark
 */
void nscss_customprops_set_document_scheme(int scheme);

/**
 * Tell the collector the class attributes of <html> and <body> (NULL =
 * none/unknown). A document-wide palette qualified by a class the element
 * lacks -- `html.skin-theme-clientpref-night{...}` -- is then dropped.
 *
 * \return true if the change flips a class the collector already judged a
 *         definition by: the caller must reset the map and re-collect.
 */
bool nscss_customprops_set_root_classes(const char *html_cls,
		const char *body_cls);

/**
 * Reset the document-wide custom property map. Call at the start of a new
 * top-level document conversion so palettes don't leak between pages.
 */
void nscss_customprops_reset(void);

/**
 * Number of resets the map has seen.
 *
 * The map is global but the reset is per-content, and an iframe's creation
 * resets its parent's palette. A caller that collects into the map
 * incrementally must therefore re-collect everything whenever this changes,
 * or it would skip sheets whose definitions were just thrown away.
 *
 * \return a counter that changes on every nscss_customprops_reset()
 */
unsigned nscss_customprops_generation(void);

/**
 * Restore every definition to the text it was collected from, undoing the
 * in-place var() substitution performed by the resolver.
 *
 * Collection is incremental: a stylesheet is scanned once, not once per
 * selection-context build. Without this, a definition that referenced a name
 * nothing had defined yet would keep the fallback it resolved to on the first
 * build, even after a later sheet supplies the real value -- and the palette
 * fingerprint, which the compiled-sheet cache keys on, would differ between a
 * build that had resolved and one that had not.
 */
void nscss_customprops_unresolve(void);

/**
 * Number of definitions currently in the map. Diagnostic; see
 * nscss_customprops_debug_get().
 */
unsigned nscss_customprops_debug_count(void);

/**
 * Read one definition out of the map, for harnesses that need to compare two
 * ways of building it rather than trust a fingerprint.
 *
 * \param i      index, 0 .. nscss_customprops_debug_count() - 1
 * \param name   receives the property name, or NULL
 * \param val    receives the current (possibly resolved) value, or NULL
 * \param raw    receives the value as collected, or NULL
 * \param flags  receives weak | rank<<1 | scoped<<4 | conflict<<5, or NULL
 * \return false if \a i is out of range
 */
bool nscss_customprops_debug_get(unsigned i, const char **name,
		const char **val, const char **raw, int *flags);

/**
 * Give every fallback-less `var()` naming an `@property`-registered custom
 * property that property's `initial-value` as its fallback.
 *
 * Registration is what makes `var(--x)` well defined on an element that never
 * declares `--x`, and Tailwind v4's whole utility layer depends on it
 * (`content: var(--tw-content)`, `border-style: var(--tw-border-style)`).
 * Without it those declarations are invalid at computed-value time and the
 * utility does nothing at all.
 *
 * The registry is document-wide and accumulates across sheets; reset it with
 * nscss_atprop_reset() between documents.
 *
 * \param src      Stylesheet source
 * \param len      Length of \a src
 * \param out_len  Receives the length of the rewritten sheet
 * \return the rewritten sheet, or NULL if there was nothing to do
 */
char *nscss_rewrite_at_property(const char *src, size_t len, size_t *out_len);

/**
 * Register the `@property` initial values a sheet declares, without rewriting
 * anything. The substitution half runs inside nscss_rewrite_prevar()'s walk,
 * and needs the registry complete before it starts.
 *
 * \param src  Stylesheet source
 * \param len  Length of \a src
 */
void nscss_atprop_collect(const char *src, size_t len);

/**
 * Drop every registered `@property` initial value. See
 * nscss_rewrite_at_property().
 */
void nscss_atprop_reset(void);

/**
 * Fingerprint of the document-wide custom property map as it stands, plus the
 * viewport height it was collected against.
 *
 * Two documents whose collected palettes are identical produce the same value
 * regardless of definition order (per-entry hashes are combined with XOR).
 * Used as part of the compiled-sheet cache key: var() substitution reads this
 * map, so a rebuilt sheet may only be reused under the palette it was
 * resolved against.
 *
 * \return 64-bit fingerprint; an empty map yields a stable constant
 */
uint64_t nscss_customprops_fingerprint(void);

/**
 * Resolve CSS custom properties (var()) in a stylesheet source.
 *
 * This also registers \a src's own definitions (see collect()), then
 * substitutes `var(--name[, fallback])` references using the document-wide
 * map.
 *
 * \param src      Stylesheet source bytes (need not be NUL-terminated)
 * \param len      Number of bytes in \a src
 * \param out_len  Receives the length of the returned buffer
 * \return newly malloc()'d, NUL-terminated buffer with var() references
 *         substituted (caller frees), or NULL if there is nothing to do
 *         or on allocation failure -- in which case the caller should use
 *         the original source unchanged.
 */
char *nscss_resolve_custom_properties(const char *src, size_t len,
		size_t *out_len);

/**
 * Substitute var() references in a single component value, against the
 * document-wide palette gathered by nscss_customprops_collect().
 *
 * Stylesheet text as a whole must NOT go through this: libcss resolves var()
 * itself, per element and with the real cascade behind it, which a global
 * text pass cannot match. This exists for the values libcss can never resolve
 * because it cannot represent them at all -- currently the argument list of
 * linear-gradient(), which the port decodes itself (see html/gradient.h).
 * Substitution follows CSS Variables 1 3: a reference takes the property's
 * value if it has one, otherwise the reference's own fallback; a
 * guaranteed-invalid definition (`--x: initial`) counts as absent. A
 * reference that resolves to neither becomes `initial`, which makes the
 * gradient unparseable and so leaves the declaration untouched -- the same
 * outcome as before this pass existed.
 *
 * \param src      Value bytes (need not be NUL-terminated)
 * \param len      Number of bytes in \a src
 * \param out_len  Receives the length of the returned buffer
 * \return newly malloc()'d, NUL-terminated expansion (caller frees), or NULL
 *         if \a src holds no var() reference at all, or on failure -- in
 *         which case the caller should use \a src unchanged.
 */
char *nscss_customprops_expand_value(const char *src, size_t len,
		size_t *out_len);

/**
 * Expand the Box Alignment shorthands (place-self / place-items /
 * place-content) into their two longhands, which libcss knows; the shorthand
 * it predates. The flow-relative (logical) properties this pass once renamed
 * are parsed by libcss itself now and resolved against the element's
 * writing-mode and direction, so they must NOT be touched here.
 *
 * \param src      Stylesheet source bytes (need not be NUL-terminated)
 * \param len      Number of bytes in \a src
 * \param out_len  Receives the length of the returned buffer
 * \return newly malloc()'d, NUL-terminated rewritten buffer (caller frees),
 *         or NULL if there is nothing to rewrite / on allocation failure.
 */
/**
 * Expand the `inset` shorthand into
 * top/right/bottom/left. libcss predates it, so `position:absolute;inset:0`
 * otherwise leaves all four offsets auto and the box sits at its static
 * position instead of filling its container.
 */
char *nscss_rewrite_inset(const char *src, size_t len, size_t *out_len);

char *nscss_rewrite_logical_props(const char *src, size_t len,
		size_t *out_len);

/**
 * Fold the flexbox/grid `gap` shorthand (and `row-gap`) into the `column-gap`
 * property. libcss only implements multicol `column-gap`; it drops `gap` and
 * `row-gap` entirely, so flex/grid items pack with no spacing. layout_flex.c
 * reads `column-gap` and applies it on both axes.
 *
 * \param src      Stylesheet source bytes (need not be NUL-terminated)
 * \param len      Number of bytes in \a src
 * \param out_len  Receives the length of the returned buffer
 * \return newly malloc()'d, NUL-terminated rewritten buffer (caller frees),
 *         or NULL if there is nothing to rewrite / on allocation failure.
 */

/**
 * Approximate an intrinsic `max-width` by stopping a flex item stretching.
 *
 * libcss has no max-content/min-content/fit-content keywords (max-width is
 * only INHERIT/SET/NONE), so `max-width:max-content` is dropped and the
 * element keeps whatever width its container gives it. In a flex container
 * that means the default `align-items:stretch` runs it to the full cross
 * size: brave.com's Leo card carries `max-w-max` on its "Leo AI" pill, which
 * therefore spanned the whole card instead of hugging its label.
 *
 * `align-self:flex-start` is understood by libcss AND by layout_flex, and for
 * a flex item it produces exactly the wanted result -- size to content. On a
 * non-flex box align-self is ignored, so inserting it is a no-op there. The
 * original declaration is left in place (libcss discards it as before).
 *
 * \param src      Stylesheet source bytes (need not be NUL-terminated)
 * \param len      Number of bytes in \a src
 * \param out_len  Receives the length of the returned buffer
 * \return newly malloc()'d, NUL-terminated rewritten buffer (caller frees),
 *         or NULL if there is nothing to rewrite / on allocation failure.
 */
char *nscss_rewrite_intrinsic_max(const char *src, size_t len,
		size_t *out_len);


/**
 * `filter: invert(N)` amount, carried through `column-rule-color` under the
 * sentinel #4e54<amount> (<amount> = inversion 0..255). The idiom this serves
 * is a dark header recolouring a black icon with `filter: invert(100%)`
 * (webkit.org's menu chevron); any other filter function is left alone.
 * `column-rule-color` is parsed by libcss, never read as a colour by NetSurf
 * (no multicol rendering), and -- like the real `filter` -- not inherited.
 */

/** Carrier colour (0xAARRGGBB) for an invert amount \a a (0..255). */
#define NSCSS_INVERT_CARRIER(a) (0xff4e5400u | ((unsigned) (a) & 0xffu))

/** True if css_color \a c is an invert carrier rather than a real colour. */
#define NSCSS_INVERT_IS_CARRIER(c) \
		((((unsigned) (c)) & 0xffffff00u) == 0xff4e5400u)

/** The invert amount (0..255) a carrier colour \a c encodes. */
#define NSCSS_INVERT_OF_CARRIER(c) ((int) (((unsigned) (c)) & 0xffu))

/**
 * A second sentinel, #4e55<0>, for `filter: invert(var(--x))`.
 *
 * The amount cannot be baked into the carrier there: this pass runs over the
 * sheet's TEXT, and var() is resolved per element by libcss much later, with
 * the cascade behind it. So the reference is re-emitted as a custom property
 * of our own (NSCSS_INVERT_VAR_PROP) -- which libcss does resolve per element
 * -- and the colour carrier merely says "the amount is over there". Keeping
 * that behind a sentinel matters for cost: html_filter_invert() runs for
 * every box painted, and the custom-property read allocates.
 *
 * photopea.com is the case: `.gsicon { filter: invert(var(--gs-invert)) }`
 * with the theme setting `--gs-invert: .78` on the root, which is what makes
 * one set of black icons legible on all eight of its themes.
 */
#define NSCSS_INVERT_VAR_CARRIER 0xff4e5500u

/** True if css_color \a c defers the amount to NSCSS_INVERT_VAR_PROP. */
#define NSCSS_INVERT_IS_VAR_CARRIER(c) \
		((((unsigned) (c)) & 0xffffff00u) == 0xff4e5500u)

/** Custom property holding the invert amount for a var() carrier. */
#define NSCSS_INVERT_VAR_PROP "--ns-invert"

/**
 * A third sentinel, #4e5600, for `backdrop-filter`.
 *
 * libcss has no backdrop-filter, so the declaration is kept and its value is
 * re-emitted as NSCSS_BDF_PROP, which libcss resolves per element like any
 * custom property; the colour carrier marks the elements that declared one,
 * so paint reads the (allocating) custom property only for those. The carrier
 * is not inherited, which is what keeps an inherited --ns-bdf off the
 * element's descendants. It shares column-rule-color with the invert carrier:
 * an element with both a `filter: invert()` and a backdrop-filter keeps the
 * later one.
 */
#define NSCSS_BDF_CARRIER 0xff4e5600u

/** True if css_color \a c marks an element with a backdrop-filter. */
#define NSCSS_BDF_IS_CARRIER(c) (((unsigned) (c)) == NSCSS_BDF_CARRIER)

/** Custom property holding a backdrop-filter's value. */
#define NSCSS_BDF_PROP "--ns-bdf"

/**
 * Rewrite `filter: invert(N)` declarations, appending a `column-rule-color`
 * carrier so background painting can invert the layer.
 *
 * \param src      Source CSS text
 * \param len      Length of src
 * \param out_len  Updated to the length of the returned text
 * \return rewritten NUL-terminated text (caller frees), or NULL if unchanged
 */
char *nscss_rewrite_filter_invert(const char *src, size_t len,
		size_t *out_len);

/**
 * Rewrite `-webkit-text-fill-color` declarations to `color`.
 *
 * The two differ only where both are set, and the reason to care is the
 * gradient-text idiom:
 *
 *     background: linear-gradient(...);
 *     -webkit-background-clip: text;
 *     -webkit-text-fill-color: transparent;
 *
 * `background-clip: text` hands its paint to the text under it (see
 * nsk_textclip in html/redraw.c), but only for text that is transparent --
 * otherwise shopify.com's white heading comes out painted in its own hover
 * gradient. Sites that write the idiom above never touch `color`, so without
 * this the fill colour would be the one thing the engine never learns.
 *
 * Only declarations are rewritten, never selector text: the property name also
 * turns up escaped inside Tailwind arbitrary-variant selectors
 * (`.[&_input]:autofill:![-webkit-text-fill-color:white]`), which must be left
 * byte for byte alone. Where a rule sets both, source order decides, so a
 * `color` written *after* the fill wins -- the reverse of what a browser does,
 * and not worth a second cascade dimension to model.
 *
 * \param src      Source CSS text
 * \param len      Length of src
 * \param out_len  Updated to the length of the returned text
 * \return rewritten NUL-terminated text (caller frees), or NULL if unchanged
 */
char *nscss_rewrite_text_fill_color(const char *src, size_t len,
		size_t *out_len);


/**
 * Rewrite or drop the shadow-DOM selectors libcss cannot take (`:host`,
 * `:host()`, `:host-context()`, `::slotted()`) in selector lists.
 *
 * `::part()` is deliberately not among them: libcss matches it natively, so
 * it must pass through untouched.
 *
 * The rest name things outside the tree their sheet belongs to, so the text is
 * the only place they can be resolved, and the rest of the
 * selector list is what matters. Tailwind v4 declares a site's whole palette
 * as one `:host,:root{--...}` rule, and on the device that rule was being lost
 * outright -- olx.ua's masthead came out with no background because the theme
 * tokens were never defined. Rewriting the list to plain `:root{...}` restores
 * it. A rule whose list is entirely shadow selectors is removed, block and all.
 *
 * Run before anything that reads declarations.
 *
 * `:host` gets its `:-ns-host` stand-in ONLY in a sheet that is itself
 * in a shadow tree. In a document sheet it must match nothing, as it does in
 * every real browser -- and it turns up there constantly, because build
 * pipelines concatenate a component's shadow CSS into the page bundle as well.
 * ibm.com ships Carbon that way: `:host(c4d-button-group){
 * --c4d--button-group--item-count:3;
 * grid-template-columns:repeat(var(--c4d--button-group--item-count),1fr)}`
 * sits in a top-level <link>. Given the stand-in, that dead rule matched the
 * host at (0,1,1) and beat the page's own
 * `.leadspace-expanded__action--button-group{grid-template-columns:repeat(2,1fr)}`
 * -- three grid columns instead of two, and both CTA buttons wrapped onto
 * three lines apiece.
 *
 * \param src        Stylesheet source bytes (need not be NUL-terminated)
 * \param len        Number of bytes in \a src
 * \param out_len    Receives the length of the returned buffer
 * \param in_shadow  Sheet belongs to a shadow tree (non-zero tree scope)
 * \return newly malloc()'d, NUL-terminated rewritten buffer (caller frees),
 *         or NULL if there is nothing to drop / on allocation failure.
 */
char *nscss_drop_shadow_selectors_scoped(const char *src, size_t len,
		size_t *out_len, bool in_shadow);

/**
 * nscss_drop_shadow_selectors_scoped() for a document sheet.
 *
 * The three-argument spelling the pass tables and the host harnesses use.
 */
char *nscss_drop_shadow_selectors(const char *src, size_t len,
		size_t *out_len);

/**
 * Append `visibility: hidden` to rulesets that a real browser hides with a
 * zeroing scale transform (`transform: scaleY(0)` etc.), which netsurf's front
 * end cannot render. Such collapsed UI chrome (dropdowns, off-canvas panels)
 * otherwise paints at full size as big empty boxes over the page. (Note: we do
 * not key off `opacity: 0` -- it is used for lazy-image fade-ins.)
 *
 * \param src      Stylesheet source bytes (need not be NUL-terminated)
 * \param len      Number of bytes in \a src
 * \param out_len  Receives the length of the returned buffer
 * \return newly malloc()'d, NUL-terminated rewritten buffer (caller frees),
 *         or NULL if there is nothing to rewrite / on allocation failure.
 */
char *nscss_rewrite_hidden_idioms(const char *src, size_t len, size_t *out_len);

/**
 * All seven declaration/block rewrites above, in one walk of the sheet.
 *
 * nscss_rewrite_filter_invert(),
 * nscss_rewrite_gradients(), nscss_rewrite_logical_props(),
 * nscss_rewrite_inset(), nscss_rewrite_intrinsic_max() and
 * nscss_rewrite_hidden_idioms() applied in that order, byte for byte as
 * running them in sequence would -- but scanning and copying the sheet once
 * instead of seven times, which is what a 3MB stylesheet actually pays for.
 * The standalone entry points remain for the per-rewrite host harnesses.
 *
 * \param src      Stylesheet source bytes (need not be NUL-terminated)
 * \param len      Number of bytes in \a src
 * \param scan     Prescan flags for \a src (see nscss_prescan_sheet); only the
 *                 rewrites whose token is present are armed
 * \param out_len  Receives the length of the returned buffer
 * \return newly malloc()'d, NUL-terminated rewritten buffer (caller frees),
 *         or NULL if there is nothing to rewrite / on allocation failure.
 */
char *nscss_rewrite_decls(const char *src, size_t len, unsigned int scan,
		size_t *out_len);

/**
 * The five rewrites that run before var() resolution, in one walk.
 *
 * nscss_rewrite_color_scheme(), nscss_rewrite_subgrid(),
 * nscss_rewrite_modern_selectors(), nscss_rewrite_selector_compat() and
 * nscss_rewrite_aspect_spacers() applied in that order, byte for byte as
 * running them in sequence would. See nscss_rewrite_decls() for the other
 * half of the pipeline; the two cannot be one walk because var() resolution
 * has to happen between them.
 *
 * \param src      Stylesheet source bytes (need not be NUL-terminated)
 * \param len      Number of bytes in \a src
 * \param scan     Prescan flags for \a src (see nscss_prescan_sheet); only the
 *                 rewrites whose token is present are armed
 * \param out_len  Receives the length of the returned buffer
 * \return newly malloc()'d, NUL-terminated rewritten buffer (caller frees),
 *         or NULL if there is nothing to rewrite / on allocation failure.
 */
char *nscss_rewrite_prevar(const char *src, size_t len, unsigned int scan,
		size_t *out_len);

/**
 * RETIRED -- no longer called from css.c. libcss evaluates @supports itself
 * now (src/parse/supports.c), and this pass's substring test said yes to
 * `(grid-template-rows: subgrid)`, which unwrapped eBay's whole "Today's
 * Deals" carousel into a subgrid layout the engine cannot lay out. Kept for
 * reference only.
 *
 * Unwrap `@supports (<feature>) { ... }` blocks whose condition names a feature
 * this port emulates (a positive `display: grid` / `display: flex` test),
 * promoting their contents to the top level. libcss knows nothing of @supports
 * and per the CSS spec discards the whole block, which throws away the real
 * grid/flex layout of sites that gate it behind a feature query (e.g. BBC's
 * "More top stories" card rows live entirely inside `@supports (display:grid)`).
 * Negated (`not (...)`) and non-emulated conditions are left untouched (still
 * discarded by libcss, matching a non-supporting UA). Should run early (after
 * @layer flattening) so the grid->flex rewrites and libcss see top-level rules.
 *
 * \param src      Stylesheet source bytes (need not be NUL-terminated)
 * \param len      Number of bytes in \a src
 * \param out_len  Receives the length of the returned buffer
 * \return newly malloc()'d, NUL-terminated rewritten buffer (caller frees),
 *         or NULL if there is nothing to unwrap / on allocation failure.
 */
char *nscss_unwrap_supports(const char *src, size_t len, size_t *out_len);

/**
 * Promote the contents of matching `@container` blocks to top level.
 *
 * libcss has no container queries and discards the whole at-rule body, which
 * on container-query-heavy sites (CNN) throws away much of the layout. The
 * condition is evaluated against the viewport -- the query container of the
 * outermost blocks -- and only matching blocks are unwrapped; the rest are
 * left for libcss to discard.
 *
 * \param src          Stylesheet source bytes (need not be NUL-terminated)
 * \param len          Number of bytes in \a src
 * \param viewport_px  Viewport width in CSS px (<= 0: unknown, permissive)
 * \param out_len      Receives the length of the returned buffer
 * \return newly malloc()'d, NUL-terminated rewritten buffer (caller frees),
 *         or NULL if there is nothing to unwrap / on allocation failure.
 */
char *nscss_unwrap_container(const char *src, size_t len, int viewport_px,
		size_t *out_len);

/**
 * Flatten `@media` blocks nested inside another `@media`.
 *
 * libcss accepts `@media` only as a top-level statement: nested, its prelude
 * is read as a selector and the body is dropped, silently, while the nested
 * block's siblings survive. bbc.com wraps its whole responsive padding scale
 * in one, so wrappers lost their horizontal padding.
 *
 * The inner condition is evaluated against the viewport; a matching block is
 * spliced into its parent's body and a non-matching one removed.
 *
 * \param src          Stylesheet source bytes (need not be NUL-terminated)
 * \param len          Number of bytes in \a src
 * \param viewport_px  Viewport width in CSS px (<= 0: unknown, permissive)
 * \param out_len      Receives the length of the returned buffer
 * \return newly malloc()'d, NUL-terminated rewritten buffer (caller frees),
 *         or NULL if there is nothing nested / on allocation failure.
 */
char *nscss_flatten_nested_media(const char *src, size_t len, int viewport_px,
		size_t *out_len);

/**
 * Drop TOP-LEVEL @media blocks that cannot apply at this viewport.
 *
 * libcss parses these blocks in full and only then ignores them when
 * selecting, so a responsive sheet pays for every breakpoint it ships:
 * discord.com's 2.5MB stylesheet is 47% mobile and wide-desktop blocks, and
 * removing them halves both the parse and the bytecode it produces.
 *
 * Dropping is keyed on the same matcher the nested-@media pass already
 * trusts, and every verdict was cross-checked against libcss's own
 * evaluator over a corpus of real sheets: no block libcss would apply is
 * ever dropped. Preludes using `not` are kept regardless -- libcss negates
 * only the media TYPE there, so agreeing with it today would freeze that
 * behaviour into the text if libcss is ever fixed.
 *
 * Like the container and nested-media passes, the result is specific to
 * \a viewport_px: a resize needs a fresh rebuild.
 *
 * \param src          Stylesheet source bytes (need not be NUL-terminated)
 * \param len          Number of bytes in \a src
 * \param viewport_px  Viewport width in CSS px
 * \param out_len      Receives the length of the returned buffer
 * \return newly malloc()'d, NUL-terminated buffer (caller frees), or NULL if
 *         nothing was dropped / on allocation failure.
 */
char *nscss_prune_media(const char *src, size_t len, int viewport_px,
		size_t *out_len);

/**
 * Rewrite modern selector pseudo-classes libcss doesn't know, so it stops
 * dropping whole rules: `:any-link` is removed from its compound (bare form
 * becomes `*`), `:focus-visible` becomes `:focus`. Without this BBC's footer
 * links lost their `color/text-decoration` (styled via `.X:any-link{...}`)
 * and every `:hover, :focus-visible` list lost its hover styling too.
 *
 * \param src      Stylesheet source bytes (need not be NUL-terminated)
 * \param len      Number of bytes in \a src
 * \param out_len  Receives the length of the returned buffer
 * \return newly malloc()'d, NUL-terminated rewritten buffer (caller frees),
 *         or NULL if there is nothing to rewrite / on allocation failure.
 */
/**
 * Rewrite ::before/::after empty aspect-ratio spacers (display:block;
 * content:""; padding-top:N%) into padding on the base selector itself.
 * NetSurf has no generated content, so without this the container collapses
 * to 0px and absolutely-positioned image layers inside it never render
 * (OLX listing photos). Length-preserving. Returns NULL if unchanged.
 */
char *nscss_rewrite_aspect_spacers(const char *src, size_t len,
		size_t *out_len);

/**
 * Bring Selectors level 4 constructs down to what libcss (level 3) parses.
 *
 * `:not()` with anything other than a simple selector, and `:is()`/`:where()`/
 * `:matches()`, make libcss drop the whole rule. Compound `:not()` guards are
 * removed (the rule then applies where the site excluded it, which for the
 * exclusions sites actually use -- edit modes, mobile layout variants -- is
 * the right answer), and `:is()` lists are expanded into separate selectors.
 * `:has()` is left alone; it cannot be emulated.
 *
 * \param src      Stylesheet source bytes (need not be NUL-terminated)
 * \param len      Number of bytes in \a src
 * \param out_len  Receives the length of the returned buffer
 * \return newly malloc()'d, NUL-terminated rewritten buffer (caller frees),
 *         or NULL if the sheet is already level 3 / on allocation failure.
 */
char *nscss_rewrite_selector_compat(const char *src, size_t len,
		size_t *out_len);

char *nscss_rewrite_modern_selectors(const char *src, size_t len,
		size_t *out_len);

/**
 * Translate a shadow tree's stylesheet into selectors libcss can match.
 *
 * Encapsulation itself is no longer done here: the sheet is bound to a tree
 * scope with css_select_ctx_append_sheet_scoped() and libcss skips it for
 * nodes outside that tree. What remains are the two selector forms that name
 * things outside the shadow tree proper, which have no libcss equivalent:
 *
 *   #container     -> #container   (unchanged; scope binding keeps it in)
 *   :host          -> :-ns-host
 *   :host([open])  -> :-ns-host[open]
 *   ::slotted(a)   -> a
 *
 * `:host` becomes a marker libcss answers by asking whether the node hosts
 * the tree the sheet is bound to, because the host lives in the outer tree;
 * the scope check admits the sheet for the host as well so that these rules
 * are reached. `::slotted()` is unwrapped because the port's declarative
 * shadow trees are already flat -- slotted light DOM sits under the host
 * either way.
 *
 * NOTHING here depends on WHICH shadow tree the sheet was found in, and that
 * is the point: the same component CSS shipped into thirty shadow roots
 * rewrites to the same bytes, so it compiles once and the compiled-sheet
 * cache hands that one copy to all of them. Naming the tree in the text (the
 * old `[data-ns-shadow="7"]`) cost ibm.com thirteen separate parses of one
 * 716KB masthead sheet, 1.4MB of compiled rules apiece.
 *
 * Two approximations remain. `:host-context()` tests an ancestor of the host
 * and its guard is simply dropped, erring towards applying the rule. And
 * admitting the whole sheet for the host means a rule that is not a :host
 * form is eligible on the host too -- `*` in a component sheet reaches it.
 * Both need per-rule scoping in libcss to fix properly.
 *
 * At-rules that contain rules (`@media`, `@supports`, `@container`, `@layer`,
 * `@scope`) are descended into; ones whose body is not a rule list
 * (`@keyframes`, `@font-face`, `@property`, ...) are copied verbatim.
 *
 * \param src      Stylesheet source bytes (need not be NUL-terminated)
 * \param len      Number of bytes in \a src
 * \param out_len  Receives the length of the returned buffer
 * \return newly malloc()'d, NUL-terminated buffer (caller frees), or NULL on
 *         allocation failure or if there is nothing to scope.
 */
char *nscss_scope_shadow_sheet(const char *src, size_t len,
		size_t *out_len);

/**
 * Flatten CSS Nesting into top-level rules.
 *
 * libcss parses Selectors 3 / CSS 2.1: a ruleset nested inside a ruleset is
 * read as a malformed declaration, and the rest of the enclosing block goes
 * with it. Rewrite each nested rule as a top-level one, substituting the
 * parent selector for `&` and treating a nested selector without `&` as a
 * descendant of the parent:
 *
 *   a{c:1;& > b{c:2}}     -> a{c:1}a > b{c:2}
 *   a{c:1;p{c:2}}         -> a{c:1}a p{c:2}
 *   a,b{&:hover{c:1}}     -> a:hover,b:hover{c:1}
 *   a{@media X{c:1}}      -> @media X{a{c:1}}
 *
 * Parent declarations are emitted before the nested rules, so cascade order is
 * preserved. At-rules that hold rules are descended into; ones that do not
 * (`@keyframes`, `@font-face`) are copied verbatim, so keyframe stops are not
 * mistaken for nested rules. A block that cannot be represented flat is left
 * exactly as it was.
 *
 * Run before nscss_rewrite_selector_compat(), so the Selectors 4 constructs a
 * resolved selector may contain are still expanded.
 *
 * \param src      Stylesheet source bytes (need not be NUL-terminated)
 * \param len      Number of bytes in \a src
 * \param out_len  Receives the length of the returned buffer
 * \return newly malloc()'d, NUL-terminated buffer (caller frees), or NULL if
 *         the sheet has no nesting or on allocation failure.
 */
char *nscss_flatten_css_nesting(const char *src, size_t len, size_t *out_len);

/**
 * Mirror every `color-scheme` declaration into `--ns-color-scheme`.
 *
 * `light-dark(A, B)` resolves against the element's used color scheme, and
 * libcss has no `color-scheme` property to read. Custom properties inherit
 * exactly as `color-scheme` does and are already resolved per element during
 * var() substitution, so carrying the scheme as one puts the answer where
 * light-dark() is expanded (libcss/src/customprop.c).
 *
 *   color-scheme:only dark   -> color-scheme:only dark;--ns-color-scheme:dark
 *   color-scheme:light dark  -> ...;--ns-color-scheme:light
 *
 * A page offering both schemes gets whichever one we present as.
 * `prefers-color-scheme` in an @media prelude is left alone.
 *
 * \param src      Stylesheet source bytes (need not be NUL-terminated)
 * \param len      Number of bytes in \a src
 * \param out_len  Receives the length of the returned buffer
 * \return newly malloc()'d, NUL-terminated buffer (caller frees), or NULL if
 *         the sheet sets no color-scheme or on allocation failure.
 */
char *nscss_rewrite_color_scheme(const char *src, size_t len, size_t *out_len);

/**
 * Mark `grid-template-columns: subgrid` with `--ns-subgrid-cols: 1`.
 *
 * `subgrid` is not a track list, so libcss drops the whole declaration and
 * layout sees a grid with no template: its items stack in one column. The
 * carrier survives because custom properties take any token stream, and
 * layout_grid() then borrows the parent grid's column tracks.
 *
 *   grid-template-columns:subgrid  ->  ...;--ns-subgrid-cols:1
 *
 * `grid-template-rows: subgrid` is marked the same way (`--ns-subgrid-rows`)
 * so the two are told apart; layout_grid.c reads both carriers.
 *
 * \param src      Stylesheet source bytes (need not be NUL-terminated)
 * \param len      Number of bytes in \a src
 * \param out_len  Receives the length of the returned buffer
 * \return newly malloc()'d, NUL-terminated buffer (caller frees), or NULL if
 *         the sheet has no subgrid or on allocation failure.
 */
char *nscss_rewrite_subgrid(const char *src, size_t len, size_t *out_len);

/**
 * Carry the SVG stroke geometry a stylesheet declares.
 *
 * libcss implements none of stroke-width, stroke-dasharray,
 * stroke-dashoffset, stroke-linecap or stroke-linejoin, so it drops these
 * declarations while parsing and the cascade never has them -- while an
 * inline <svg> is serialised out of the DOM for libsvgtiny, which reads all
 * five. Each one is mirrored into a custom property beside it, the way
 * subgrid is:
 *
 *   stroke-width:6px  ->  stroke-width:6px;--ns-stroke-width:6px
 *
 * Custom properties inherit, which is what these five do in SVG too, and
 * svg_inline.c reads them off the computed style as it serialises. Only
 * values nscss_svg_presentation_supports() accepts are carried.
 *
 * \param src      Stylesheet source bytes (need not be NUL-terminated)
 * \param len      Number of bytes in  src
 * \param out_len  Receives the length of the returned buffer
 * eturn newly malloc()'d, NUL-terminated buffer (caller frees), or NULL if
 *         the sheet declares none of them or on allocation failure.
 */
char *nscss_rewrite_svg_stroke(const char *src, size_t len, size_t *out_len);

/**
 * Does a declaration libcss rejects nevertheless take effect here?
 *
 * The port's answer to "is this supported" is normally libcss's own -- set
 * the declaration and see whether the parser keeps it (css_supports(), and
 * kos_style_valid() in CSSStyleDeclaration.bnd on top of it). That rule has
 * one exception, and it is this file's doing: the rewrite passes above turn
 * a declaration libcss cannot parse into a carrier custom property that
 * layout DOES act on, so for those the parser is no longer where the answer
 * lives.
 *
 * Only `grid-template-columns/rows: subgrid` qualifies today:
 * nscss_rewrite_subgrid() mints `--ns-subgrid-cols/rows: 1` and
 * layout_grid.c borrows the parent's track list from it.
 *
 * Deliberately NOT consulted for an `@supports` prelude in a sheet. There
 * the answer gates a whole block, and letting subgrid through collapsed
 * eBay's "Today's Deals" carousel -- six `minmax(0, auto)` rows all sized to
 * 0 -- where the site's own `display: flex` fallback renders fine. See
 * css.c, "Step 0.5 RETIRED". Only the CSSOM question, about this one
 * declaration, is answered yes.
 *
 * \param name   Property name, NUL-terminated (not a custom property)
 * \param value  Declaration value, NUL-terminated
 * \return true if a carrier makes this declaration effective
 */
bool nscss_carrier_supports(const char *name, const char *value);

/**
 * Is `name: value` an SVG presentation declaration the renderer will act on?
 *
 * libcss knows a handful of the SVG properties and none of the stroke
 * geometry, but an inline <svg> is serialised out of the DOM and decoded by
 * libsvgtiny, which reads these out of the element's `style` attribute --
 * so a declaration that lands there lands in the picture, cascade or no
 * cascade. Both CSSOM gates (element.style and CSS.supports) have to say yes
 * to them, and to the same values. See the note above the table in
 * customprops.c for what the value grammar is and why.
 *
 * \param name   Property name, NUL-terminated
 * \param value  Declaration value, NUL-terminated, `!important` allowed
 * \return true if this engine would apply the declaration
 */
bool nscss_svg_presentation_supports(const char *name, const char *value);

/**
 * How many properties nscss_svg_presentation_supports() knows.
 *
 * element.style publishes its property names from libcss's list, so these
 * have to be appended to it or `style.strokeDasharray` is not an accessor at
 * all and an assignment to it is a plain JS property that never reaches
 * setProperty(). See kos_style_publish_properties().
 */
uint32_t nscss_svg_presentation_count(void);

/**
 * Name of the idx'th of them, in the CSS spelling, or NULL past the end.
 */
const char *nscss_svg_presentation_name(uint32_t idx);

/**
 * Name of the custom property the idx'th one is carried in.
 *
 * Paired with nscss_svg_presentation_name() by index: `stroke-width` is
 * carried as `--ns-stroke-width`. Minted by nscss_rewrite_svg_stroke(),
 * read by svg_inline.c.
 */
const char *nscss_svg_carrier_name(uint32_t idx);

/**
 * Has any sheet in this process actually carried one?
 *
 * Reading the five carriers costs an intern and a lookup per SVG element per
 * serialisation, and almost no page styles an SVG stroke from a sheet. False
 * means the reads can be skipped outright. One-way: never goes back to false.
 */
bool nscss_svg_carrier_minted(void);

/**
 * Split `name: value` into its two halves, trimmed.
 *
 * The one piece of CSSOM's `CSS.supports()` that is pure text handling: its
 * one-argument form is a <supports-condition> or, failing that, a bare
 * <declaration>, and telling the two apart is a question about where the
 * colons are. A colon inside brackets or a string does not separate anything
 * -- `not (display: grid)` is a condition, not a property called
 * "not (display" -- so the split is on the first TOP-LEVEL colon or nowhere.
 *
 * Here rather than in CSS.bnd so it can be exercised on the host
 * (hosttools/declsplit.c); a wrong answer here is invisible until a page
 * feature-tests itself into its fallback.
 *
 * \param text  NUL-terminated declaration text
 * \param ns    Receives the offset of the first byte of the name
 * \param ne    Receives the offset one past its last byte
 * \param vs    Receives the offset of the first byte of the value
 * \param ve    Receives the offset one past its last byte
 * \return true if \a text splits into a non-empty name and value
 */
bool nscss_decl_split(const char *text, size_t *ns, size_t *ne,
		size_t *vs, size_t *ve);

/**
 * The same, for a condition that is nothing but ONE bracketed declaration.
 *
 * `(grid-template-rows: subgrid)` and `aspect-ratio: 1` ask the same thing,
 * and this engine has one declaration whose answer libcss cannot give (see
 * nscss_carrier_supports()), so the caller must be able to recognise the
 * bracketed spelling and ask about the declaration inside it.
 *
 * Only a LONE declaration qualifies: `not (x: y)` and `(x: y) or (a: b)` are
 * conditions whose grammar does work this cannot reproduce, and they keep
 * libcss's answer. `(a: b) or (c: d)` also starts with '(' and ends with
 * ')', so the opening bracket must be the one the LAST byte closes.
 *
 * \return true if \a text is `( <name> : <value> )` and nothing else
 */
bool nscss_paren_decl_split(const char *text, size_t *ns, size_t *ne,
		size_t *vs, size_t *ve);

#endif
