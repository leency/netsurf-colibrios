/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 *
 * CSS custom properties (CSS Variables, css-variables-1).
 *
 * A custom property (`--name: <token stream>`) has no grammar of its own: its
 * value is retained as tokens and only acquires meaning when substituted into
 * a real declaration by var(). A declaration that references var() therefore
 * cannot be parsed when the sheet is parsed -- what it means depends on the
 * element it ends up on. Both are handled here:
 *
 *   parse time   a `--name` declaration, and any declaration whose value
 *                mentions var(), is stored as a token blob and emitted as one
 *                of the two synthetic opcodes below.
 *   select time  the custom properties of an element are cascaded (they
 *                cascade like any other property) on top of the ones it
 *                inherits, giving the element's substitution environment; the
 *                declarations awaiting substitution are then expanded against
 *                it, parsed for real, and cascaded at the position in the
 *                cascade they originally held.
 */

#ifndef css_customprop_h_
#define css_customprop_h_

#include <stdbool.h>
#include <stdint.h>

#include <libwapcaplet/libwapcaplet.h>
#include <parserutils/utils/vector.h>

#include <libcss/errors.h>
#include <libcss/types.h>

#include "lex/lex.h"

struct css_stylesheet;
struct css_style;

/**
 * Synthetic opcodes for the two declaration kinds that survive parsing as
 * tokens. The opcode field of an OPV is 10 bits and real property opcodes
 * (css_properties_e) occupy the bottom of that space, so these sit well clear
 * of it and are recognised by cascade_style() before the property dispatch
 * table is consulted.
 */
#define CSS_PROP_CUSTOM_DEF ((uint16_t) 0x380)
#define CSS_PROP_PENDING    ((uint16_t) 0x381)

/**
 * One token of a retained value.
 *
 * css_token's `data` points into the input buffer, which is gone by the time
 * we need the value, so only the type and the interned text are kept. Every
 * token type that carries text interns it (see CSS_TOKEN_LAST_INTERN), and
 * the property parsers only ever read `idata`, so this is lossless for our
 * purposes.
 */
typedef struct css_ptoken {
	uint16_t type;			/**< css_token_type */
	lwc_string *idata;		/**< Owned ref, or NULL */
} css_ptoken;

/**
 * Marker written into every live blob, zeroed on the way to free().
 *
 * Blobs are reference counted (below), so nothing should ever reach a dead
 * one; the marker exists to turn any hole in that reasoning into a dropped
 * declaration instead of a page fault, and to make the hole visible in the
 * debug log.
 */
#define CSS_CUSTOM_BLOB_MAGIC 0xc50b10bau

/**
 * A declaration whose value is retained as tokens.
 *
 * A blob is created by the sheet that parsed it, but pointers to it travel a
 * long way from there: into the pending-declaration list of a selection, and
 * into the interned environments hanging off computed styles. The latter
 * outlive the sheet -- a dynamic DOM change rebuilds the author sheets and
 * the selection context while the box tree still carries the old computed
 * styles, whose environments resolve var() for children selected against the
 * new context. So blobs are reference counted: the sheet holds one reference,
 * each environment entry holds one, and the blob lives until the last of
 * them goes (observed on wordpress.com: switching the footer language faulted
 * in css__custom_substitute_d() reading tokens of a blob whose sheet had been
 * rebuilt).
 */
typedef struct css_custom_blob {
	uint32_t magic;			/**< CSS_CUSTOM_BLOB_MAGIC while live */
	uint32_t refs;			/**< Reference count */
	lwc_string *name;		/**< `--name` for a definition,
					 *   NULL for a pending declaration */
	uint16_t prop;			/**< Pending: propstrings index of
					 *   the property being declared */
	uint32_t n_tokens;		/**< Number of value tokens */
	css_ptoken *tokens;		/**< Value tokens */
	struct css_stylesheet *sheet;	/**< Sheet the blob belongs to, NULL
					 *   once that sheet is destroyed */
} css_custom_blob;

/**
 * An element's custom properties: immutable, reference counted and interned,
 * so that the common case -- a subtree that inherits one environment
 * unchanged -- costs one pointer per computed style, and so that computed
 * styles carrying identical environments still compare equal.
 */
typedef struct css_custom_props css_custom_props;

/**
 * One definition being cascaded onto an element, with the cascade rank of
 * the declaration that supplied it. The rank fields mirror prop_state; the
 * comparison itself lives with the rest of the cascade, in select.c.
 */
/**
 * Sentinel value for a definition that is exactly `inherit` or `unset`: the
 * element takes whatever it inherits, even though a less specific rule of
 * its own defined the property (CSS Variables 1, defaulting keywords).
 */
#define CSS_CUSTOM_INHERIT ((const css_custom_blob *) 1)

typedef struct css_custom_entry {
	lwc_string *name;		/**< Property name (not owned) */
	const css_custom_blob *value;	/**< Value tokens (not owned), NULL
					 * for a guaranteed-invalid value
					 * (`--x: initial`), or
					 * CSS_CUSTOM_INHERIT */
	uint32_t specificity;		/**< Specificity of the declaration */
	uint32_t seq;			/**< Cascade position */
	uint8_t origin;			/**< css_origin */
	uint8_t important;		/**< Declaration was !important */
	uint8_t layer;			/**< Cascade layer of the declaration */
	uint8_t scoped;			/**< Declaration came from a shadow
					 * tree's own sheet */
} css_custom_entry;

/**
 * Builder for the above: the definitions cascaded onto one element.
 */
typedef struct css_custom_env {
	css_custom_entry *entries;
	uint32_t count;
	uint32_t alloc;
	/**
	 * Open-addressing index over entries, by interned-name hash: slot
	 * holds entry position + 1, 0 = empty. Built once count crosses a
	 * threshold (css__custom_env_set); NULL below it, and lookups fall
	 * back to the linear scan. index_mask = slot count - 1.
	 */
	uint32_t *index;
	uint32_t index_mask;
} css_custom_env;

/* ---- blobs (parse time) -------------------------------------------------- */

/**
 * Does a declaration value reference var()?
 *
 * \param vector  Value token vector
 * \param ctx     Vector context to scan from (not modified)
 * \return true if a var() function token appears in the value
 */
bool css__custom_value_has_var(const parserutils_vector *vector, int32_t ctx);

/**
 * Retain a declaration value as a token blob owned by \a sheet.
 *
 * \param sheet   Sheet to own the blob
 * \param name    `--name` for a definition, NULL for a pending declaration
 * \param prop    propstrings index of the property (pending only)
 * \param vector  Value token vector
 * \param ctx     Index of the first value token
 * \param count   Number of value tokens to retain
 * \param index   Updated to the blob's index within the sheet
 */
css_error css__custom_blob_add(struct css_stylesheet *sheet, lwc_string *name,
		uint16_t prop, const parserutils_vector *vector, int32_t ctx,
		uint32_t count, uint32_t *index);

/**
 * Resolve the CSS-wide defaulting keywords a custom property value may be.
 *
 * \param blob  Definition to inspect
 * \return \a blob, NULL if the value is guaranteed-invalid (`initial`), or
 *         CSS_CUSTOM_INHERIT for `inherit`/`unset`
 */
const css_custom_blob *css__custom_defaulting(const css_custom_blob *blob);

/**
 * Look a blob up by the index stored in bytecode (one-based; 0 is "none").
 */
const css_custom_blob *css__custom_blob_get(const struct css_stylesheet *sheet,
		uint32_t index);

/**
 * Is a blob pointer still safe to read?
 *
 * CSS_CUSTOM_INHERIT is a sentinel, not a blob, and never valid here: callers
 * that accept it must test for it first.
 */
static inline bool css__custom_blob_ok(const css_custom_blob *blob)
{
	return blob != NULL && blob != CSS_CUSTOM_INHERIT &&
			blob->magic == CSS_CUSTOM_BLOB_MAGIC &&
			(blob->n_tokens == 0 || blob->tokens != NULL);
}

/**
 * Release the sheet's references on its blobs. A blob still referenced by an
 * environment survives (with \a sheet cleared); the rest are freed.
 */
void css__custom_blobs_destroy(struct css_stylesheet *sheet);

/**
 * Take / drop a reference on a blob. Both tolerate NULL and the
 * CSS_CUSTOM_INHERIT sentinel, which makes the environment code that deals
 * in "blob or sentinel" values uniform.
 */
const css_custom_blob *css__custom_blob_ref(const css_custom_blob *blob);
void css__custom_blob_unref(const css_custom_blob *blob);

/* ---- environments (select time) ------------------------------------------ */

css_custom_props *css__custom_props_ref(css_custom_props *props);
void css__custom_props_unref(css_custom_props *props);

/**
 * Look a custom property up in an element's environment.
 *
 * \param props  Environment to search, may be NULL.
 * \param name   Interned name, including the leading `--`.
 * eturn the definition, NULL when absent, CSS_CUSTOM_INHERIT when it
 *         defers to the parent.
 */
const css_custom_blob *css__custom_props_get(const css_custom_props *props,
		lwc_string *name);

/**
 * Render a retained value back to text.
 *
 * \param blob  Definition to render.
 * eturn malloc()ed NUL-terminated text owned by the caller, or NULL.
 */
char *css__custom_blob_text(const css_custom_blob *blob);

/**
 * Compare two environments. Interned, so this is a pointer comparison.
 */
static inline bool css__custom_props_equal(const css_custom_props *a,
		const css_custom_props *b)
{
	return a == b;
}

uint32_t css__custom_props_hash(const css_custom_props *props);

/**
 * Record one definition in a builder. The most recently recorded definition
 * of a name wins; the caller is responsible for offering them in cascade
 * order (see css__outranks_custom()).
 */
css_error css__custom_env_set(css_custom_env *env,
		const css_custom_entry *entry);

/**
 * Find the entry a builder holds for \a name, or NULL.
 */
css_custom_entry *css__custom_env_find(css_custom_env *env, lwc_string *name);

/**
 * Produce the interned environment for an element: \a parent's entries with
 * the builder's own on top.
 */
css_error css__custom_env_finalise(css_custom_env *env,
		const css_custom_props *parent, css_custom_props **result);

void css__custom_env_clear(css_custom_env *env);

/* ---- substitution -------------------------------------------------------- */

/**
 * Expand the var() references in a token stream.
 *
 * \param props   Environment to resolve against (may be NULL)
 * \param tokens  Tokens to expand
 * \param n       Number of tokens
 * \param out     Vector of css_token to append the expansion to
 * \return CSS_OK, or CSS_INVALID if the value is invalid at computed-value
 *         time (an unknown property with no fallback, or a cycle)
 */
css_error css__custom_substitute(const css_custom_props *props,
		const css_ptoken *tokens, uint32_t n, parserutils_vector *out);

/**
 * Expand a pending declaration and parse the result.
 *
 * \param blob   Pending declaration
 * \param props  Environment to expand against
 * \param style  Updated to the parsed style, owned by the blob's sheet
 * \return CSS_OK, or CSS_INVALID if the declaration is invalid at
 *         computed-value time (which makes it behave as if absent)
 */
css_error css__custom_resolve(const css_custom_blob *blob,
		const css_custom_props *props, struct css_style **style);

/**
 * Build the `unset` style a pending declaration computes to when it is
 * invalid at computed-value time.
 *
 * A declaration that fails substitution is NOT dropped: CSS Variables 1
 * section 3 says it still wins the cascade and its value becomes `unset`.
 * Running the property's own handler over a single `unset` ident is what
 * makes that true for shorthands too -- each expands to its own longhands.
 *
 * \param blob   Pending declaration
 * \param style  Updated to the parsed style, owned by the blob's sheet
 * \return CSS_OK, or CSS_INVALID if the property's handler will not take
 *         `unset` (in which case the caller has no choice but to drop it)
 */
css_error css__custom_unset(const css_custom_blob *blob,
		struct css_style **style);

#endif
