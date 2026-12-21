/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 *
 * CSS custom properties: retained token values, environments, substitution.
 * See src/customprop.h for the shape of the whole thing.
 */

#include <assert.h>
#include <stdlib.h>
#include <string.h>

#include <libcss/select.h>

#include "customprop.h"
#include "stylesheet.h"
#include "parse/language.h"
#include "parse/propstrings.h"
#include "parse/properties/properties.h"

/******************************************************************************
 * Token blobs                                                                *
 ******************************************************************************/

/**
 * Is a retained value exactly the given CSS-wide keyword?
 */
static bool css__custom_value_is(const css_custom_blob *blob, const char *kw,
		size_t kwlen)
{
	uint32_t i, seen = 0;
	bool match = false;

	for (i = 0; i < blob->n_tokens; i++) {
		if (blob->tokens[i].type == CSS_TOKEN_S)
			continue;

		if (++seen > 1)
			return false;

		match = blob->tokens[i].type == CSS_TOKEN_IDENT &&
			blob->tokens[i].idata != NULL &&
			lwc_string_length(blob->tokens[i].idata) == kwlen &&
			strncasecmp(lwc_string_data(blob->tokens[i].idata),
					kw, kwlen) == 0;
	}

	return seen == 1 && match;
}

/* exported function documented in customprop.h */
const css_custom_blob *css__custom_defaulting(const css_custom_blob *blob)
{
	/* `--x: initial` makes the property guaranteed-invalid: a var() that
	 * references it takes its fallback, or is invalid at computed-value
	 * time (CSS Variables 1 section 7.3). `inherit` and `unset` -- custom
	 * properties are inherited, so the two mean the same here -- hand the
	 * element whatever it inherits, over any definition of its own. */
	if (css__custom_value_is(blob, "initial", 7))
		return NULL;

	if (css__custom_value_is(blob, "inherit", 7) ||
			css__custom_value_is(blob, "unset", 5))
		return CSS_CUSTOM_INHERIT;

	return blob;
}

bool css__custom_value_has_var(const parserutils_vector *vector, int32_t ctx)
{
	const css_token *token;

	while ((token = parserutils_vector_peek(vector, ctx)) != NULL) {
		ctx++;

		if (token->type != CSS_TOKEN_FUNCTION || token->idata == NULL)
			continue;

		/* env() is substituted by the same pass, so a declaration that
		 * uses one without any var() still has to be retained rather
		 * than parsed now (it would not parse: env() is not a value
		 * any property handler knows). */
		if (lwc_string_length(token->idata) == 3 &&
				(strncasecmp(lwc_string_data(token->idata),
					"var", 3) == 0 ||
				 strncasecmp(lwc_string_data(token->idata),
					"env", 3) == 0))
			return true;

		/* light-dark() likewise: which of its two arguments applies
		 * depends on the element's color-scheme, so it cannot be
		 * resolved until the element is known. No property handler
		 * accepts it, so parsing it now would only drop the
		 * declaration. */
		if (lwc_string_length(token->idata) == 10 &&
				strncasecmp(lwc_string_data(token->idata),
					"light-dark", 10) == 0)
			return true;
	}

	return false;
}

css_error css__custom_blob_add(css_stylesheet *sheet, lwc_string *name,
		uint16_t prop, const parserutils_vector *vector, int32_t ctx,
		uint32_t count, uint32_t *index)
{
	css_custom_blob *blob;
	const css_token *token;
	uint32_t n = count, i;

	blob = calloc(1, sizeof(css_custom_blob));
	if (blob == NULL)
		return CSS_NOMEM;

	if (n > 0) {
		blob->tokens = calloc(n, sizeof(css_ptoken));
		if (blob->tokens == NULL) {
			free(blob);
			return CSS_NOMEM;
		}
	}

	for (i = 0; i < n; i++) {
		token = parserutils_vector_peek(vector, ctx + (int32_t) i);
		assert(token != NULL);

		blob->tokens[i].type = (uint16_t) token->type;
		if (token->idata != NULL)
			blob->tokens[i].idata = lwc_string_ref(token->idata);
	}

	blob->magic = CSS_CUSTOM_BLOB_MAGIC;
	blob->refs = 1;			/* the sheet's reference */
	blob->n_tokens = n;
	blob->prop = prop;
	blob->sheet = sheet;
	if (name != NULL)
		blob->name = lwc_string_ref(name);

	/* Hand the blob to the sheet, which owns it from here on */
	if (sheet->custom_vector_c >= sheet->custom_vector_l) {
		uint32_t len = sheet->custom_vector_l + 64;
		css_custom_blob **v = realloc(sheet->custom_vector,
				len * sizeof(css_custom_blob *));

		if (v == NULL) {
			css__custom_blob_unref(blob);
			return CSS_NOMEM;
		}

		sheet->custom_vector = v;
		sheet->custom_vector_l = len;
	}

	sheet->custom_vector[sheet->custom_vector_c] = blob;
	/* Index is one-based, so that zero can mean "none" */
	*index = ++sheet->custom_vector_c;

	return CSS_OK;
}

/* exported function documented in customprop.h */
const css_custom_blob *css__custom_blob_get(const css_stylesheet *sheet,
		uint32_t index)
{
	const css_custom_blob *blob;

	if (sheet == NULL || sheet->custom_vector == NULL || index == 0 ||
			index > sheet->custom_vector_c)
		return NULL;

	blob = sheet->custom_vector[index - 1];

	/* The index comes out of bytecode, which is only meaningful for the
	 * sheet that emitted it. A blob reached from the wrong sheet -- or one
	 * whose owner has been destroyed under us -- is not a blob any more. */
	if (css__custom_blob_ok(blob) == false || blob->sheet != sheet) {
		{ extern void nsk_log(const char *);
		  nsk_log("CUSTOM: stale blob from blob_get, declaration dropped\n"); }
		return NULL;
	}

	return blob;
}

/* exported function documented in customprop.h */
const css_custom_blob *css__custom_blob_ref(const css_custom_blob *blob)
{
	if (blob != NULL && blob != CSS_CUSTOM_INHERIT)
		((css_custom_blob *) blob)->refs++;

	return blob;
}

/* exported function documented in customprop.h */
void css__custom_blob_unref(const css_custom_blob *cblob)
{
	css_custom_blob *blob = (css_custom_blob *) cblob;
	uint32_t j;

	if (blob == NULL || blob == CSS_CUSTOM_INHERIT)
		return;

	if (--blob->refs > 0)
		return;

	for (j = 0; j < blob->n_tokens; j++)
		if (blob->tokens[j].idata != NULL)
			lwc_string_unref(blob->tokens[j].idata);

	if (blob->name != NULL)
		lwc_string_unref(blob->name);

	free(blob->tokens);

	/* Belt and braces: a dangling pointer that somehow escaped the
	 * refcounting reads a dead marker, not recycled heap. */
	blob->magic = 0;
	blob->tokens = NULL;
	blob->n_tokens = 0;
	blob->sheet = NULL;

	free(blob);
}

void css__custom_blobs_destroy(css_stylesheet *sheet)
{
	uint32_t i;

	for (i = 0; i < sheet->custom_vector_c; i++) {
		css_custom_blob *blob = sheet->custom_vector[i];

		/* The sheet is going away; a blob kept alive by an
		 * environment reference must not point at it. Substitution
		 * only reads the tokens, and css__custom_resolve() treats a
		 * NULL sheet as "declaration dropped". */
		blob->sheet = NULL;
		css__custom_blob_unref(blob);
	}

	free(sheet->custom_vector);
	sheet->custom_vector = NULL;
	sheet->custom_vector_c = sheet->custom_vector_l = 0;
}

/******************************************************************************
 * Environments                                                               *
 ******************************************************************************/

struct css_custom_props {
	uint32_t refcount;
	uint32_t hash;
	uint32_t count;
	css_custom_props *next;		/**< Intern table chain */

	uint8_t has_noninh;		/**< Some entry names a property
					 *   registered `inherits: false` */
	uint8_t inh_done;		/**< \a inheritable has been built */
	css_custom_props *inheritable;	/**< This environment with those
					 *   entries removed; owned ref, only
					 *   meaningful once \a inh_done */

	struct {
		lwc_string *name;	/**< Owned ref */
		const css_custom_blob *value;
		const css_custom_props *origin;
					/**< The environment the value was
					 *   DECLARED in, or NULL for this one.
					 *   Owned ref; always an ancestor's,
					 *   so the refs never form a cycle.
					 *   See css__custom_expand_var(). */
	} e[1];				/**< \a count entries, name-ordered */
};

/** The environment an entry's var() references resolve in. */
static inline const css_custom_props *cp_entry_origin(
		const css_custom_props *props, uint32_t i)
{
	return props->e[i].origin != NULL ? props->e[i].origin : props;
}

/******************************************************************************
 * Non-inheriting registered properties                                       *
 ******************************************************************************/

/*
 * `@property --x { syntax: "*"; inherits: false }` registers a custom property
 * that does NOT inherit: a child that never declares it sees the registered
 * initial value (and, with no `initial-value` descriptor, the
 * guaranteed-invalid value, so `var(--x, F)` yields F).
 *
 * Everything else here treats custom properties as inherited, which is the
 * default and was true of every property before @property existed. Tailwind
 * v4 leans on the exception hard: every typography utility emits
 *
 *   .leading-\[0\]  { --tw-leading: 0; line-height: 0 }
 *   .text-...-sm    { line-height: var(--tw-leading, var(--...--line-height)) }
 *   @property --tw-leading { syntax: "*"; inherits: false }
 *
 * so a wrapper carrying `leading-[0]` is meant to affect only itself. Inherit
 * `--tw-leading` and every descendant's line-height collapses to 0 -- which is
 * what hid the "Log in" link and blanked out the white "Start for free" pill
 * in shopify.com's header (the button also has `overflow: hidden`, so the
 * glyphs of its zero-height line box were clipped away).
 *
 * The registry is document-wide, populated from the @property blocks the
 * front end scans out of each sheet, and small (Tailwind registers ~50). It is
 * kept sorted by interned-name pointer so the per-entry test is a binary
 * search; names are interned, so pointer identity is name identity.
 */

#define CP_NONINH_MAX 256

static lwc_string *cp_noninh[CP_NONINH_MAX];	/**< Owned refs, pointer-sorted */
static uint32_t cp_noninh_n;

static bool cp_is_noninh(lwc_string *name)
{
	uint32_t lo = 0, hi = cp_noninh_n;

	while (lo < hi) {
		uint32_t mid = lo + (hi - lo) / 2;

		if (cp_noninh[mid] == name)
			return true;
		if (cp_noninh[mid] < name)
			lo = mid + 1;
		else
			hi = mid;
	}

	return false;
}

css_error css_custom_property_set_non_inheriting(const char *name, size_t len)
{
	lwc_string *s;
	uint32_t i;

	if (name == NULL || len == 0)
		return CSS_BADPARM;

	if (lwc_intern_string(name, len, &s) != lwc_error_ok)
		return CSS_NOMEM;

	if (cp_is_noninh(s)) {
		lwc_string_unref(s);
		return CSS_OK;
	}

	if (cp_noninh_n == CP_NONINH_MAX) {
		lwc_string_unref(s);
		return CSS_NOMEM;
	}

	/* Insertion sort by pointer; the registry is built once per document
	 * and read once per interned environment. */
	for (i = cp_noninh_n; i > 0 && cp_noninh[i - 1] > s; i--)
		cp_noninh[i] = cp_noninh[i - 1];
	cp_noninh[i] = s;
	cp_noninh_n++;

	return CSS_OK;
}

void css_custom_property_non_inheriting_reset(void)
{
	uint32_t i;

	for (i = 0; i < cp_noninh_n; i++)
		lwc_string_unref(cp_noninh[i]);

	cp_noninh_n = 0;
}

#define CUSTOM_INTERN_SIZE 257

static css_custom_props *custom_intern[CUSTOM_INTERN_SIZE];

static uint32_t css__custom_hash_entries(const css_custom_props *props)
{
	uint32_t h = 5381, i;

	for (i = 0; i < props->count; i++) {
		uintptr_t n = (uintptr_t) props->e[i].name;
		uintptr_t v = (uintptr_t) props->e[i].value;
		uintptr_t o = (uintptr_t) props->e[i].origin;

		h = h * 33 + (uint32_t) n;
		h = h * 33 + (uint32_t) v;
		h = h * 33 + (uint32_t) o;
	}

	return h;
}

uint32_t css__custom_props_hash(const css_custom_props *props)
{
	return props == NULL ? 0 : props->hash;
}

css_custom_props *css__custom_props_ref(css_custom_props *props)
{
	if (props != NULL)
		props->refcount++;

	return props;
}

void css__custom_props_unref(css_custom_props *props)
{
	uint32_t i;

	if (props == NULL || --props->refcount > 0)
		return;

	/* Unchain from the intern table */
	{
		css_custom_props **prev = &custom_intern[
				props->hash % CUSTOM_INTERN_SIZE];

		while (*prev != NULL && *prev != props)
			prev = &(*prev)->next;

		if (*prev == props)
			*prev = props->next;
	}

	for (i = 0; i < props->count; i++) {
		lwc_string_unref(props->e[i].name);
		css__custom_blob_unref(props->e[i].value);
		/* An origin is an ancestor's environment: releasing it can
		 * free that one, never re-enter this one. */
		css__custom_props_unref(
				(css_custom_props *) props->e[i].origin);
	}

	/* The filtered copy never carries a non-inheriting entry, so it has no
	 * `inheritable` of its own and this cannot recurse or cycle. */
	css__custom_props_unref(props->inheritable);

	free(props);
}

/**
 * Intern a freshly built environment, freeing it and returning the existing
 * one if an identical environment is already known.
 */
static css_custom_props *css__custom_props_intern(css_custom_props *props)
{
	css_custom_props *s;
	uint32_t bin;

	props->hash = css__custom_hash_entries(props);
	bin = props->hash % CUSTOM_INTERN_SIZE;

	for (s = custom_intern[bin]; s != NULL; s = s->next) {
		uint32_t i;

		if (s->hash != props->hash || s->count != props->count)
			continue;

		for (i = 0; i < props->count; i++) {
			if (s->e[i].name != props->e[i].name ||
					s->e[i].value != props->e[i].value ||
					s->e[i].origin != props->e[i].origin)
				break;
		}

		if (i == props->count) {
			/* Identical environment already interned */
			for (i = 0; i < props->count; i++) {
				lwc_string_unref(props->e[i].name);
				css__custom_blob_unref(props->e[i].value);
				css__custom_props_unref((css_custom_props *)
						props->e[i].origin);
			}
			free(props);
			s->refcount++;
			return s;
		}
	}

	{
		uint32_t i;

		for (i = 0; i < props->count; i++) {
			if (cp_is_noninh(props->e[i].name)) {
				props->has_noninh = 1;
				break;
			}
		}
	}

	props->next = custom_intern[bin];
	custom_intern[bin] = props;

	return props;
}

/**
 * The part of an environment a child inherits.
 *
 * Everything but the entries naming a property registered `inherits: false`.
 * Almost every environment has none, and answers with itself; the rest build
 * the filtered copy once and keep it, because the same parent environment is
 * asked for it by every one of its children.
 */
static const css_custom_props *cp_inheritable(const css_custom_props *cprops)
{
	css_custom_props *props = (css_custom_props *) cprops;
	css_custom_props *out;
	uint32_t i, count = 0;

	if (props == NULL || props->has_noninh == 0)
		return props;

	if (props->inh_done)
		return props->inheritable;

	/* Mark it done up front: a failed allocation below then answers
	 * "nothing inherits", which is safe, and is not retried per child. */
	props->inh_done = 1;

	out = calloc(1, sizeof(css_custom_props) +
			props->count * sizeof(out->e[0]));
	if (out == NULL)
		return NULL;

	for (i = 0; i < props->count; i++) {
		if (cp_is_noninh(props->e[i].name))
			continue;

		out->e[count].name = lwc_string_ref(props->e[i].name);
		out->e[count].value = css__custom_blob_ref(props->e[i].value);
		/* An own entry keeps NULL, i.e. "resolve in the filtered
		 * copy": pointing it back at \a props would make the two
		 * hold each other and neither would ever be freed. The only
		 * thing the copy lacks is the non-inheriting entries, so an
		 * own value that references one of THOSE resolves without it
		 * from a child -- accepted. */
		out->e[count].origin = css__custom_props_ref(
				(css_custom_props *) props->e[i].origin);
		count++;
	}

	if (count == 0) {
		free(out);
		return NULL;
	}

	/* Entries were name-ordered and filtering preserves that order. */
	out->count = count;
	out->refcount = 1;

	props->inheritable = css__custom_props_intern(out);

	return props->inheritable;
}

/* The cascade calls css__custom_env_find() once per custom declaration it
 * applies, and a Tailwind-style universal reset redeclares every variable on
 * every element: brave.com carries 1820 of them, so the linear scan turned
 * one select into ~1.6M pointer compares -- 1.86ms/select on the host
 * harness, the whole "css select 28%" of that page's profile. Past a
 * threshold the environment carries a hash index instead. Entries are only
 * ever appended (a re-set replaces the value in place), so linear probing
 * needs no tombstones; a failed index allocation just leaves the linear
 * path in charge. */
#define ENV_INDEX_THRESHOLD 32

static void css__custom_env_index_insert(css_custom_env *env, uint32_t pos)
{
	uint32_t h = lwc_string_hash_value(env->entries[pos].name) &
			env->index_mask;

	while (env->index[h] != 0)
		h = (h + 1) & env->index_mask;

	env->index[h] = pos + 1;
}

static void css__custom_env_index_build(css_custom_env *env)
{
	uint32_t slots = 64;
	uint32_t i;

	/* Keep the load factor at or below 50%. */
	while (slots < (env->count + 1) * 2)
		slots <<= 1;

	free(env->index);
	env->index = calloc(slots, sizeof(*env->index));
	if (env->index == NULL) {
		env->index_mask = 0;
		return;
	}
	env->index_mask = slots - 1;

	for (i = 0; i < env->count; i++)
		css__custom_env_index_insert(env, i);
}

css_custom_entry *css__custom_env_find(css_custom_env *env, lwc_string *name)
{
	uint32_t i;

	if (env->index != NULL) {
		uint32_t h = lwc_string_hash_value(name) & env->index_mask;

		while (env->index[h] != 0) {
			css_custom_entry *e =
					&env->entries[env->index[h] - 1];

			if (e->name == name)
				return e;
			h = (h + 1) & env->index_mask;
		}

		return NULL;
	}

	for (i = 0; i < env->count; i++)
		if (env->entries[i].name == name)
			return &env->entries[i];

	return NULL;
}

css_error css__custom_env_set(css_custom_env *env,
		const css_custom_entry *entry)
{
	css_custom_entry *existing = css__custom_env_find(env, entry->name);

	if (existing != NULL) {
		*existing = *entry;
		return CSS_OK;
	}

	if (env->count == env->alloc) {
		uint32_t alloc = env->alloc == 0 ? 8 : env->alloc * 2;
		css_custom_entry *e = realloc(env->entries,
				alloc * sizeof(css_custom_entry));

		if (e == NULL)
			return CSS_NOMEM;

		env->entries = e;
		env->alloc = alloc;
	}

	env->entries[env->count++] = *entry;

	if (env->index == NULL) {
		if (env->count >= ENV_INDEX_THRESHOLD)
			css__custom_env_index_build(env);
	} else if ((env->count + 1) * 2 > env->index_mask + 1) {
		css__custom_env_index_build(env);
	} else {
		css__custom_env_index_insert(env, env->count - 1);
	}

	return CSS_OK;
}

void css__custom_env_clear(css_custom_env *env)
{
	free(env->entries);
	free(env->index);
	env->entries = NULL;
	env->index = NULL;
	env->count = env->alloc = env->index_mask = 0;
}

/**
 * Order entries by name, so that two environments holding the same
 * definitions compare equal whatever order they were cascaded in.
 */
static int css__custom_cmp(const void *a, const void *b)
{
	const lwc_string *na = *(lwc_string * const *) a;
	const lwc_string *nb = *(lwc_string * const *) b;

	return (na < nb) ? -1 : (na > nb) ? 1 : 0;
}

static const css_custom_blob *css__custom_props_lookup(
		const css_custom_props *props, lwc_string *name);

/**
 * Memo of recent environment merges (css__custom_env_finalise): the merge is
 * a pure function of (parent props, the env's ordered (name, value) list),
 * and a page whose reset styles every element and pseudo the same way asks
 * for the same few merges hundreds of times. Slots hold references on base
 * and props; pairs are compared exactly, so a hit is a proof, not a hash
 * guess. Round-robin eviction; bounded, so the held references pin a few
 * environments at most.
 */
#define CP_FINAL_CACHE 8
#define CP_FINAL_MAX_ENV 128

struct cp_final_ent {
	css_custom_props *base;		/**< Reference held, may be NULL */
	css_custom_props *props;	/**< Reference held; NULL = empty slot */
	uint32_t n;
	struct cp_final_pair {
		lwc_string *name;
		const css_custom_blob *value;
	} *pairs;
};

static struct cp_final_ent cp_final_cache[CP_FINAL_CACHE];
static unsigned int cp_final_next;


/**
 * Pool of scratch token vectors for var() substitution.
 *
 * Every held-back declaration substitutes into a fresh vector, and
 * parserutils_vector_create() is two allocations (the header, then its item
 * chunk). On a Tailwind v4 page that is the dominant allocation in selection:
 * weather.com's sheet declares the whole `--tw-*` set on `*`, so an element
 * resolves ~12 var() declarations and pays ~23 allocations for the scratch
 * vectors alone -- 70% of the 33 allocations a select makes there.
 *
 * The vectors hold nothing between uses (a css_token carries no reference
 * this code owns; the substitution copies tokens out of blobs that outlive
 * it), so a cleared vector is indistinguishable from a new one of the same
 * item size -- which is always sizeof(css_token) here. A pooled vector keeps
 * whatever capacity it grew to, so the chunk size a caller asks for is a
 * floor that a reused vector has usually already passed.
 *
 * Depth is what sizes the pool: css__custom_substitute_d() recurses through
 * nested var() references and holds one vector per level. Eight covers any
 * real sheet; past that the pool simply stops caching and the old
 * create/destroy behaviour resumes.
 *
 * Like cp_final_cache above, the pool is never torn down -- libcss has no
 * library-wide fini, and the ceiling is eight vectors.
 */
#define CP_VEC_POOL 8

static parserutils_vector *cp_vec_pool[CP_VEC_POOL];
static unsigned int cp_vec_pooled;

/** Take a cleared token vector, from the pool if one is free. */
static parserutils_error cp_vector_get(size_t chunk_size,
		parserutils_vector **vector)
{
	if (cp_vec_pooled > 0) {
		parserutils_vector *v = cp_vec_pool[--cp_vec_pooled];

		cp_vec_pool[cp_vec_pooled] = NULL;
		parserutils_vector_clear(v);
		*vector = v;
		return PARSERUTILS_OK;
	}

	return parserutils_vector_create(sizeof(css_token), chunk_size,
			vector);
}

/** Hand a token vector back; destroys it if the pool is full. */
static void cp_vector_put(parserutils_vector *vector)
{
	if (vector == NULL)
		return;

	if (cp_vec_pooled < CP_VEC_POOL) {
		cp_vec_pool[cp_vec_pooled++] = vector;
		return;
	}

	parserutils_vector_destroy(vector);
}

css_error css__custom_env_finalise(css_custom_env *env,
		const css_custom_props *parent, css_custom_props **result)
{
	css_custom_props *props;
	uint32_t n_parent, count = 0, i, j, n_own = 0;
	__typeof__(props->e[0]) *own;

	/* A property registered `inherits: false` reaches the element only if
	 * the element itself declares it, so strip the parent's before
	 * anything below (including the memo, which is keyed on it) sees it. */
	parent = cp_inheritable(parent);
	n_parent = parent == NULL ? 0 : parent->count;

	if (env->count == 0) {
		/* Nothing of its own: the element's environment is exactly
		 * the one it inherits. */
		*result = css__custom_props_ref((css_custom_props *) parent);
		return CSS_OK;
	}

	/* A universal rule that re-declares variables puts an entry on EVERY
	 * element, with the same blob the element inherits anyway -- the merged
	 * result would be identical to the parent's environment, entry for
	 * entry. Catch that before building it: brave.com's reset re-declares
	 * three dozen --tw-* properties on every element and pseudo, which made
	 * each of 885 selects copy, sort and intern a ~2000-entry array three
	 * times only for the intern to throw it away. Pointer equality on the
	 * blob is exact: the same declaration yields the same blob, a
	 * same-text redeclaration yields a different one and misses. NULL
	 * (guaranteed-invalid, masks the inherited definition) and
	 * CSS_CUSTOM_INHERIT are conservatively treated as changes. */
	if (parent != NULL) {
		for (j = 0; j < env->count; j++) {
			const css_custom_blob *v = env->entries[j].value;

			if (v == NULL || v == CSS_CUSTOM_INHERIT)
				break;
			if (css__custom_props_lookup(parent,
					env->entries[j].name) != v)
				break;
		}
		if (j == env->count) {
			*result = css__custom_props_ref(
					(css_custom_props *) parent);
			return CSS_OK;
		}
	}

	/* One entry that genuinely differs from the inherited environment --
	 * Tailwind's `*,::before,::after` reset plus a ::before that carries
	 * `--tw-content` is the canonical case -- falls through the skip
	 * above into a full build: copy ~1856 inherited entries, sort, hash,
	 * intern, and have the intern throw the copy away as a duplicate of
	 * the previous element's. That was 70% of brave.com's whole selection
	 * cost (sel: custom env 1110 of 1590 ms, two pseudo builds per
	 * element). But the merge is a pure function of (parent, the env's
	 * (name, value) list), and consecutive elements ask for the very same
	 * merge, so a handful of memo slots answers nearly all of them.
	 *
	 * Safety of keying on POINTERS: the memo holds a reference on the
	 * parent and on the result, and only envs whose every value is a real
	 * blob are cached -- each key blob then flows into the cached result,
	 * whose reference keeps it alive, so no key pointer can be freed and
	 * reused while the entry lives. NULL / CSS_CUSTOM_INHERIT values are
	 * excluded exactly because they break that argument (their blob is
	 * not retained by the result). */
	if (env->count <= CP_FINAL_MAX_ENV) {
		struct cp_final_ent *e;
		bool cacheable = true;

		for (j = 0; j < env->count; j++) {
			const css_custom_blob *v = env->entries[j].value;

			if (v == NULL || v == CSS_CUSTOM_INHERIT) {
				cacheable = false;
				break;
			}
		}

		if (cacheable) {
			for (i = 0; i < CP_FINAL_CACHE; i++) {
				e = &cp_final_cache[i];

				if (e->props == NULL || e->base != parent ||
						e->n != env->count)
					continue;

				for (j = 0; j < env->count; j++) {
					if (e->pairs[j].name !=
							env->entries[j].name ||
					    e->pairs[j].value !=
							env->entries[j].value)
						break;
				}

				if (j == env->count) {
					*result = css__custom_props_ref(
							e->props);
					return CSS_OK;
				}
			}
		}
	}

	props = calloc(1, sizeof(css_custom_props) +
			(n_parent + env->count) * sizeof(props->e[0]));
	if (props == NULL)
		return CSS_NOMEM;

	/* The element's own definitions, sorted by name, then merged with the
	 * parent's (already name-ordered: it came out of here). The old way --
	 * copy every inherited entry, look each up in the env, qsort the lot --
	 * was half of uefa.com's CSS time: hundreds of design tokens on every
	 * element that declares even one variable. */
	own = malloc(env->count * sizeof(props->e[0]));
	if (own == NULL) {
		free(props);
		return CSS_NOMEM;
	}

	for (j = 0; j < env->count; j++) {
		const css_custom_blob *value = env->entries[j].value;
		const css_custom_props *origin = NULL;

		if (value == CSS_CUSTOM_INHERIT) {
			/* `--x: inherit`: whatever the parent had, or
			 * nothing at all. */
			value = NULL;
			for (i = 0; i < n_parent; i++) {
				if (parent->e[i].name ==
						env->entries[j].name) {
					value = parent->e[i].value;
					origin = cp_entry_origin(parent, i);
					break;
				}
			}

			if (value == NULL)
				continue;
		}

		own[n_own].name = lwc_string_ref(env->entries[j].name);
		own[n_own].value = css__custom_blob_ref(value);
		own[n_own].origin = css__custom_props_ref(
				(css_custom_props *) origin);
		n_own++;
	}

	if (n_own > 1)
		qsort(own, n_own, sizeof(own[0]), css__custom_cmp);

	for (i = 0, j = 0; i < n_parent || j < n_own; ) {
		if (j < n_own && (i == n_parent ||
				(uintptr_t) own[j].name <=
				(uintptr_t) parent->e[i].name)) {
			/* An own definition replaces the inherited one */
			if (i < n_parent && own[j].name == parent->e[i].name)
				i++;
			props->e[count++] = own[j++];
			continue;
		}

		props->e[count].name = lwc_string_ref(parent->e[i].name);
		props->e[count].value = css__custom_blob_ref(parent->e[i].value);
		/* Inherited: the value still resolves where it was declared
		 * (css-variables-1 2.3 -- the computed value of a custom
		 * property has its var()s substituted on the declaring
		 * element, and THAT is what children inherit). */
		props->e[count].origin = css__custom_props_ref(
				(css_custom_props *) cp_entry_origin(parent, i));
		count++;
		i++;
	}

	free(own);

	if (count == 0) {
		/* Everything the element said resolved to nothing */
		free(props);
		*result = css__custom_props_ref((css_custom_props *) parent);
		return CSS_OK;
	}

	props->count = count;
	props->refcount = 1;

	*result = css__custom_props_intern(props);

	/* Remember the merge for the next element asking for the same one
	 * (see the probe above for the key and the safety argument). */
	if (env->count <= CP_FINAL_MAX_ENV) {
		struct cp_final_ent *e = NULL;
		bool cacheable = true;

		for (j = 0; j < env->count; j++) {
			const css_custom_blob *v = env->entries[j].value;

			if (v == NULL || v == CSS_CUSTOM_INHERIT) {
				cacheable = false;
				break;
			}
		}

		if (cacheable) {
			e = &cp_final_cache[cp_final_next++ % CP_FINAL_CACHE];

			free(e->pairs);
			e->pairs = malloc(env->count * sizeof(e->pairs[0]));
			if (e->pairs == NULL) {
				css__custom_props_unref(e->props);
				css__custom_props_unref(e->base);
				memset(e, 0, sizeof(*e));
			} else {
				css__custom_props_unref(e->props);
				css__custom_props_unref(e->base);
				e->base = css__custom_props_ref(
						(css_custom_props *) parent);
				e->props = css__custom_props_ref(*result);
				e->n = env->count;
				for (j = 0; j < env->count; j++) {
					e->pairs[j].name =
						env->entries[j].name;
					e->pairs[j].value =
						env->entries[j].value;
				}
			}
		}
	}

	return CSS_OK;
}

/**
 * Find a definition in an environment.
 */
static int32_t css__custom_props_index(const css_custom_props *props,
		lwc_string *name)
{
	uint32_t lo = 0, hi;

	if (props == NULL || props->count == 0)
		return -1;

	hi = props->count - 1;

	while (lo <= hi) {
		uint32_t mid = lo + (hi - lo) / 2;
		lwc_string *n = props->e[mid].name;

		if (n == name)
			return (int32_t) mid;

		if (n < name) {
			lo = mid + 1;
		} else {
			if (mid == 0)
				break;
			hi = mid - 1;
		}
	}

	return -1;
}

static const css_custom_blob *css__custom_props_lookup(
		const css_custom_props *props, lwc_string *name)
{
	int32_t i = css__custom_props_index(props, name);

	return i < 0 ? NULL : props->e[i].value;
}

/******************************************************************************
 * Substitution                                                               *
 ******************************************************************************/

/** Hard cap on substitution nesting, so a broken chain cannot recurse
 * without bound whatever else goes wrong. */
#define SUBST_MAX_DEPTH 16

/** The custom properties whose VALUES are on the expansion stack right now.
 *
 * This is the dependency-cycle detector css-variables-1 3 requires: a
 * var(--n) met while --n's own value is being expanded is a cycle, every
 * property in it is guaranteed-invalid, and the FALLBACK DOES NOT RESCUE
 * IT -- edges are drawn before fallbacks are consulted. The depth cap alone
 * got that wrong in the worst way: `--x: var(--x, absolute)` (the design
 * systems' "re-declare with a default" idiom -- microsoft.com's store-icon
 * writes exactly this for --ds-icon-svg-position) recursed to the cap,
 * failed, and the unwind then took the fallback at every level -- so --x
 * computed to `absolute` where Chrome computes the guaranteed-invalid
 * value. Every carousel arrow's <svg> became position:absolute,
 * top:-12.97%, dropped out of its line, and the empty line's
 * text-align:center shift painted the glyph 9px right and 2px above its
 * box.
 *
 * Only names whose blob is being substituted are pushed; a fallback's
 * tokens expand under the names already on the stack (a fallback reference
 * is an edge of the property that CONTAINS it, which is exactly what is on
 * the stack). Sized by the recursion cap: each frame pushes at most one. */
struct css_custom_ref_stack {
	lwc_string *name[SUBST_MAX_DEPTH + 1];
	unsigned n;
	const css_custom_props *user;	/**< The element the value is being
					 *   computed FOR. Substitution may
					 *   hop to an ancestor's environment
					 *   (see css__custom_expand_var());
					 *   light-dark() is not a substitution
					 *   function and keeps following the
					 *   user's own color-scheme. */
};

static css_error css__custom_substitute_d(const css_custom_props *props,
		const css_ptoken *tokens, uint32_t n, parserutils_vector *out,
		unsigned depth, struct css_custom_ref_stack *stack);

/**
 * Append one retained token to a token vector.
 *
 * The reconstructed token points its `data` at the interned string's own
 * storage, which outlives the parse, so handlers that look at either field
 * see a consistent token.
 */
static css_error css__custom_emit(const css_ptoken *pt, parserutils_vector *out)
{
	css_token token;

	memset(&token, 0, sizeof(token));
	token.type = (css_token_type) pt->type;
	token.idata = pt->idata;

	if (pt->idata != NULL) {
		token.data.data = (uint8_t *) lwc_string_data(pt->idata);
		token.data.len = lwc_string_length(pt->idata);
	}

	if (parserutils_vector_append(out, &token) != PARSERUTILS_OK)
		return CSS_NOMEM;

	return CSS_OK;
}

static bool css__custom_is_var(const css_ptoken *pt)
{
	return pt->type == CSS_TOKEN_FUNCTION && pt->idata != NULL &&
			lwc_string_length(pt->idata) == 3 &&
			strncasecmp(lwc_string_data(pt->idata), "var", 3) == 0;
}

static bool css__custom_is_env(const css_ptoken *pt)
{
	return pt->type == CSS_TOKEN_FUNCTION && pt->idata != NULL &&
			lwc_string_length(pt->idata) == 3 &&
			strncasecmp(lwc_string_data(pt->idata), "env", 3) == 0;
}

static bool css__custom_is_light_dark(const css_ptoken *pt)
{
	return pt->type == CSS_TOKEN_FUNCTION && pt->idata != NULL &&
			lwc_string_length(pt->idata) == 10 &&
			strncasecmp(lwc_string_data(pt->idata),
					"light-dark", 10) == 0;
}

static bool css__custom_is_char(const css_ptoken *pt, char c)
{
	return pt->type == CSS_TOKEN_CHAR && pt->idata != NULL &&
			lwc_string_length(pt->idata) == 1 &&
			lwc_string_data(pt->idata)[0] == c;
}

/**
 * Find the extent of a var()/env() reference and the start of any fallback.
 *
 * \param tokens    The retained token stream
 * \param n         Number of tokens in the stream
 * \param j         Index of the first token INSIDE the function
 * \param fallback  Receives the index just past the top-level comma, or 0
 * \return Index of the closing parenthesis, or \a n if unterminated
 */
static uint32_t css__custom_ref_extent(const css_ptoken *tokens, uint32_t n,
		uint32_t j, uint32_t *fallback)
{
	unsigned nesting = 1;
	uint32_t end;

	*fallback = 0;

	for (end = j; end < n; end++) {
		if (tokens[end].type == CSS_TOKEN_FUNCTION) {
			nesting++;
		} else if (css__custom_is_char(&tokens[end], '(')) {
			nesting++;
		} else if (css__custom_is_char(&tokens[end], ')')) {
			if (--nesting == 0)
				break;
		} else if (nesting == 1 && *fallback == 0 &&
				css__custom_is_char(&tokens[end], ',')) {
			*fallback = end + 1;
		}
	}

	return end;
}

/**
 * Expand one var() reference.
 *
 * \param i  On entry, the index of the var() token; on exit, the index just
 *           past its closing parenthesis.
 */
static css_error css__custom_expand_var(const css_custom_props *props,
		const css_ptoken *tokens, uint32_t n, uint32_t *i,
		parserutils_vector *out, unsigned depth,
		struct css_custom_ref_stack *stack)
{
	uint32_t j = *i + 1, name_at, fallback = 0, end;
	unsigned k;
	int32_t at;
	const css_custom_blob *value;
	const css_custom_props *origin;

	end = css__custom_ref_extent(tokens, n, j, &fallback);

	*i = (end < n) ? end + 1 : n;

	/* First argument must be a custom property name */
	while (j < end && tokens[j].type == CSS_TOKEN_S)
		j++;
	name_at = j;

	if (name_at >= end || tokens[name_at].type != CSS_TOKEN_IDENT ||
			tokens[name_at].idata == NULL ||
			lwc_string_length(tokens[name_at].idata) < 3 ||
			strncmp(lwc_string_data(tokens[name_at].idata),
				"--", 2) != 0)
		return CSS_INVALID;

	/* A reference to a property whose own value is being expanded right
	 * now is a dependency cycle: the whole chain is guaranteed-invalid,
	 * and this var() must fail WITHOUT consulting its fallback -- see the
	 * stack's comment. The var() that referenced the cycle from OUTSIDE
	 * it (one level up, where the name was pushed) still falls through to
	 * its own fallback, which is the guaranteed-invalid semantics the
	 * paypal case below already implements. */
	for (k = 0; k < stack->n; k++) {
		bool cyclic = false;

		if (lwc_string_isequal(stack->name[k], tokens[name_at].idata,
				&cyclic) == lwc_error_ok && cyclic) {
			return CSS_INVALID;
		}
	}

	at = css__custom_props_index(props, tokens[name_at].idata);
	value = at < 0 ? NULL : props->e[at].value;
	origin = at < 0 ? props : cp_entry_origin(props, at);

	if (value != NULL && css__custom_blob_ok(value) == false) {
		/* The definition was reached through an environment that has
		 * outlived the sheet holding it: treat the property as
		 * undefined, so the fallback (if any) still gets its chance. */
		{ extern void nsk_log(const char *);
		  nsk_log("CUSTOM: stale blob in environment, var() undefined\n"); }
		value = NULL;
	}

	if (value != NULL) {
		/* A custom property whose own value holds an unresolvable
		 * var() is guaranteed-invalid at computed-value time
		 * (css-variables-1 3.1), and a var() that references a
		 * guaranteed-invalid property uses its FALLBACK -- it is not
		 * itself invalid. Propagating the failure here instead took
		 * the whole outer declaration with it: paypal.com sizes its
		 * phone mock-up with `scale(calc(var(--factor, 0) * ...))`
		 * where `--factor: var(--scroll-progress)` and the scroll
		 * progress is only ever written by script, so `transform`
		 * computed to none and a full-size white panel buried the
		 * hero.
		 *
		 * The failed attempt may have emitted tokens before it
		 * failed, so substitute into a scratch vector and only copy
		 * on success. */
		parserutils_vector *tmp = NULL;
		css_error error;

		if (cp_vector_get(16, &tmp) != PARSERUTILS_OK)
			return CSS_NOMEM;

		if (stack->n > SUBST_MAX_DEPTH) {
			cp_vector_put(tmp);
			return CSS_INVALID;
		}

		if (origin != props) {
			/* An inherited definition: its var()s mean what they
			 * meant on the element that DECLARED it, not what
			 * they mean here. music.youtube.com below 615px puts
			 * `--ytmusic-search-width: var(--ytmusic-content-width)`
			 * on html and `--ytmusic-content-width:
			 * var(--ytmusic-search-width)` on the search page;
			 * read on the search page, the html value must see
			 * html's --ytmusic-content-width (a calc()), and
			 * resolving it here instead closed a cycle that does
			 * not exist, made every result row `width: auto`,
			 * and `margin: 0 auto` then centred each one at its
			 * own text width.
			 *
			 * The ancestor's value cannot reference anything of
			 * ours, so the walk restarts with a clean stack: the
			 * only cycle it can meet is one within the ancestor's
			 * own declarations, which the name it pushes still
			 * catches. The user stays: light-dark() inside the
			 * ancestor's value is not a substitution function
			 * and follows the color-scheme in effect HERE. */
			struct css_custom_ref_stack sub;

			sub.n = 1;
			sub.name[0] = tokens[name_at].idata;
			sub.user = stack->user;
			error = css__custom_substitute_d(origin, value->tokens,
					value->n_tokens, tmp, depth + 1, &sub);
		} else {
			stack->name[stack->n++] = tokens[name_at].idata;
			error = css__custom_substitute_d(props, value->tokens,
					value->n_tokens, tmp, depth + 1, stack);
			stack->n--;
		}

		if (error == CSS_OK) {
			const css_token *t;
			int32_t it = 0;

			while ((t = parserutils_vector_iterate(tmp, &it)) !=
					NULL) {
				if (parserutils_vector_append(out,
						(void *) t) !=
						PARSERUTILS_OK) {
					error = CSS_NOMEM;
					break;
				}
			}
			cp_vector_put(tmp);
			return error;
		}

		cp_vector_put(tmp);

		if (error != CSS_INVALID)
			return error;

		/* Guaranteed-invalid: fall through to the fallback. */
	}

	if (fallback != 0) {
		/* The fallback is itself a value, var()s and all */
		return css__custom_substitute_d(props, tokens + fallback,
				(fallback <= end) ? end - fallback : 0,
				out, depth + 1, stack);
	}

	/* No definition and no fallback: invalid at computed-value time */
	return CSS_INVALID;
}

/**
 * Is this an environment variable whose value is zero on a plain,
 * non-notched, no-soft-keyboard display?
 *
 * The whole safe-area family is inset from the display's own edges, and there
 * is nothing inset about a QEMU framebuffer; the keyboard insets are zero
 * whenever no on-screen keyboard is up, which here is always.
 */
static bool css__custom_env_is_zero(const char *name, size_t len)
{
	static const char *const zero[] = {
		"safe-area-inset-top",     "safe-area-inset-right",
		"safe-area-inset-bottom",  "safe-area-inset-left",
		"safe-area-max-inset-top", "safe-area-max-inset-right",
		"safe-area-max-inset-bottom", "safe-area-max-inset-left",
		"keyboard-inset-top",      "keyboard-inset-right",
		"keyboard-inset-bottom",   "keyboard-inset-left",
		"keyboard-inset-width",    "keyboard-inset-height",
	};
	size_t k;

	for (k = 0; k < sizeof(zero) / sizeof(zero[0]); k++) {
		if (strlen(zero[k]) == len &&
				strncasecmp(zero[k], name, len) == 0)
			return true;
	}

	return false;
}

/**
 * Expand one env() reference.
 *
 * There is no UA environment to read, but the environment variables that
 * actually appear in the wild are the safe-area insets, and on a display with
 * no notch and no rounded corners those ARE zero. Dropping them instead takes
 * the whole declaration with it, which is how apple.com lost
 * `padding-inline-start: max(22px, var(--…, env(safe-area-inset-left)))` on
 * its global header: with the padding gone the nav list's `margin: 0 -8px`
 * bled 8px past the viewport and raised a horizontal scrollbar on every page.
 *
 * \param i  On entry, the index of the env() token; on exit, the index just
 *           past its closing parenthesis.
 */
static css_error css__custom_expand_env(const css_custom_props *props,
		const css_ptoken *tokens, uint32_t n, uint32_t *i,
		parserutils_vector *out, unsigned depth,
		struct css_custom_ref_stack *stack)
{
	uint32_t j = *i + 1, name_at, fallback = 0, end;

	end = css__custom_ref_extent(tokens, n, j, &fallback);

	*i = (end < n) ? end + 1 : n;

	/* First argument is the environment variable name */
	while (j < end && tokens[j].type == CSS_TOKEN_S)
		j++;
	name_at = j;

	if (name_at < end && tokens[name_at].type == CSS_TOKEN_IDENT &&
			tokens[name_at].idata != NULL &&
			css__custom_env_is_zero(
				lwc_string_data(tokens[name_at].idata),
				lwc_string_length(tokens[name_at].idata))) {
		/* css__custom_emit() borrows idata rather than taking a ref --
		 * every other token it sees is owned by the retained blob,
		 * which outlives the substitution. This one has no such owner,
		 * so hold the single interned "0px" for the life of the
		 * process instead of handing the vector a dangling pointer. */
		static lwc_string *zero;
		css_ptoken pt;

		if (zero == NULL &&
				lwc_intern_string("0px", 3, &zero) !=
					lwc_error_ok)
			return CSS_NOMEM;

		memset(&pt, 0, sizeof(pt));
		pt.type = CSS_TOKEN_DIMENSION;
		pt.idata = zero;

		return css__custom_emit(&pt, out);
	}

	if (fallback != 0) {
		/* The fallback is itself a value, var()s and env()s and all */
		return css__custom_substitute_d(props, tokens + fallback,
				(fallback <= end) ? end - fallback : 0,
				out, depth + 1, stack);
	}

	/* Unknown variable and no fallback: invalid at computed-value time */
	return CSS_INVALID;
}

/**
 * Is the element being resolved for in a dark color scheme?
 *
 * `color-scheme` is not a property this engine computes, so the front end
 * mirrors every `color-scheme` declaration into the custom property
 * `--ns-color-scheme` (nscss_rewrite_color_scheme(), content/handlers/css).
 * Custom properties inherit, which is exactly how `color-scheme` behaves, so
 * the value found here is the one in effect on this element.
 *
 * Absent -- or anything other than `dark` -- means light: this port presents
 * as a light UA, so a page that offers both schemes gets the light one.
 */
static bool css__custom_scheme_is_dark(const css_custom_props *props)
{
	static lwc_string *name;
	const css_custom_blob *value;
	uint32_t i;

	if (name == NULL && lwc_intern_string("--ns-color-scheme", 17,
			&name) != lwc_error_ok)
		return false;

	value = css__custom_props_lookup(props, name);
	if (value == NULL || css__custom_blob_ok(value) == false)
		return false;

	for (i = 0; i < value->n_tokens; i++) {
		const css_ptoken *pt = &value->tokens[i];

		if (pt->type != CSS_TOKEN_IDENT || pt->idata == NULL)
			continue;
		if (lwc_string_length(pt->idata) == 4 &&
				strncasecmp(lwc_string_data(pt->idata),
					"dark", 4) == 0)
			return true;
	}

	return false;
}

/**
 * Expand one light-dark() reference to whichever argument the element's
 * color scheme selects (CSS Color 5 section 6).
 *
 * redhat.com defines its whole palette this way -- `--rh-color-text-primary:
 * light-dark(#151515, #ffffff)` -- and marks its footer `color-scheme: only
 * dark`. Without this the substituted value is a function no colour parser
 * knows, the declaration is invalid at computed-value time, and every footer
 * link falls back to the UA's blue.
 *
 * \param i  On entry, the index of the light-dark() token; on exit, the index
 *           just past its closing parenthesis.
 */
static css_error css__custom_expand_light_dark(const css_custom_props *props,
		const css_ptoken *tokens, uint32_t n, uint32_t *i,
		parserutils_vector *out, unsigned depth,
		struct css_custom_ref_stack *stack)
{
	uint32_t j = *i + 1, split = 0, end;

	end = css__custom_ref_extent(tokens, n, j, &split);

	*i = (end < n) ? end + 1 : n;

	if (split != 0 && css__custom_scheme_is_dark(
			stack->user != NULL ? stack->user : props)) {
		j = split;		/* the dark argument */
	} else if (split != 0) {
		end = split - 1;	/* the light one, up to the comma */
	}

	if (j >= end)
		return CSS_INVALID;

	/* Each argument is itself a value, var()s and all */
	return css__custom_substitute_d(props, tokens + j, end - j,
			out, depth + 1, stack);
}

static css_error css__custom_substitute_d(const css_custom_props *props,
		const css_ptoken *tokens, uint32_t n, parserutils_vector *out,
		unsigned depth, struct css_custom_ref_stack *stack)
{
	css_error error;
	uint32_t i = 0;

	if (depth > SUBST_MAX_DEPTH)
		return CSS_INVALID;

	while (i < n) {
		if (css__custom_is_var(&tokens[i])) {
			error = css__custom_expand_var(props, tokens, n, &i,
					out, depth, stack);
			if (error != CSS_OK)
				return error;
			continue;
		}

		if (css__custom_is_env(&tokens[i])) {
			error = css__custom_expand_env(props, tokens, n, &i,
					out, depth, stack);
			if (error != CSS_OK)
				return error;
			continue;
		}

		if (css__custom_is_light_dark(&tokens[i])) {
			error = css__custom_expand_light_dark(props, tokens, n,
					&i, out, depth, stack);
			if (error != CSS_OK)
				return error;
			continue;
		}

		error = css__custom_emit(&tokens[i], out);
		if (error != CSS_OK)
			return error;

		i++;
	}

	return CSS_OK;
}

css_error css__custom_substitute(const css_custom_props *props,
		const css_ptoken *tokens, uint32_t n, parserutils_vector *out)
{
	struct css_custom_ref_stack stack;

	stack.n = 0;
	stack.user = props;

	return css__custom_substitute_d(props, tokens, n, out, 0, &stack);
}

/******************************************************************************
 * Resolution                                                                 *
 ******************************************************************************/

css_error css__custom_resolve(const css_custom_blob *blob,
		const css_custom_props *props, css_style **style)
{
	parserutils_vector *vector = NULL;
	css_language lang;
	css_prop_handler handler;
	css_style *result = NULL;
	css_error error;
	int32_t ctx = 0;

	*style = NULL;

	/* Pending declarations are collected during the cascade and resolved
	 * afterwards, so re-check the blob rather than trust the pointer the
	 * cascade recorded. */
	if (css__custom_blob_ok(blob) == false || blob->sheet == NULL) {
		{ extern void nsk_log(const char *);
		  nsk_log("CUSTOM: stale pending blob, declaration dropped\n"); }
		return CSS_INVALID;
	}

	if (blob->prop < FIRST_PROP || blob->prop > LAST_PROP)
		return CSS_INVALID;

	if (cp_vector_get(16, &vector) != PARSERUTILS_OK)
		return CSS_NOMEM;

	error = css__custom_substitute(props, blob->tokens, blob->n_tokens,
			vector);
	if (error != CSS_OK)
		goto out;

	/* The property parsers need a language context, but only for the
	 * sheet (string interning, quirks) and the property strings. The
	 * sheet's own parser frontend is long gone by now -- it is destroyed
	 * when parsing completes -- so put together the parts they use. */
	memset(&lang, 0, sizeof(lang));
	lang.sheet = blob->sheet;
	lang.strings = blob->sheet->propstrings;

	handler = property_handlers[blob->prop - FIRST_PROP];
	if (handler == NULL) {
		error = CSS_INVALID;
		goto out;
	}

	/* Property handlers expect the vector to open on the value itself: when
	 * a sheet is parsed normally the frontend has already eaten the
	 * whitespace after the colon. A substituted value must arrive the same
	 * way, and it does not by default -- `var(--x, block)` carries the
	 * space that conventionally follows the comma into the fallback, and
	 * the leading whitespace token makes an otherwise valid value fail to
	 * parse. The declaration is then invalid at computed-value time and is
	 * dropped, so the element silently falls back to whatever an earlier
	 * rule said: bbc.com writes `display:var(--nav-item-display-0, block)`
	 * on its masthead nav items, which lost to an earlier
	 * `.LinkList >*{display:none}` and took the whole top-level menu with
	 * it. */
	while (parserutils_vector_peek(vector, ctx) != NULL) {
		const css_token *t = parserutils_vector_peek(vector, ctx);

		if (t->type != CSS_TOKEN_S)
			break;

		parserutils_vector_iterate(vector, &ctx);
	}

	error = css__stylesheet_style_create(blob->sheet, &result);
	if (error != CSS_OK)
		goto out;

	error = handler(&lang, vector, &ctx, result);
	if (error != CSS_OK) {
		css__stylesheet_style_destroy(result);
		result = NULL;
		goto out;
	}

	/* Trailing junk means the substituted value did not parse: the
	 * declaration is invalid at computed-value time. */
	while (parserutils_vector_peek(vector, ctx) != NULL) {
		const css_token *t = parserutils_vector_iterate(vector, &ctx);

		if (t->type != CSS_TOKEN_S) {
			css__stylesheet_style_destroy(result);
			result = NULL;
			error = CSS_INVALID;
			goto out;
		}
	}

	*style = result;
	error = CSS_OK;

out:
	cp_vector_put(vector);

	return error;
}

/* exported interface documented in customprop.h */
css_error css__custom_unset(const css_custom_blob *blob, css_style **style)
{
	parserutils_vector *vector = NULL;
	css_language lang;
	css_prop_handler handler;
	css_style *result = NULL;
	css_token token;
	css_error error;
	int32_t ctx = 0;

	*style = NULL;

	if (css__custom_blob_ok(blob) == false || blob->sheet == NULL)
		return CSS_INVALID;

	if (blob->prop < FIRST_PROP || blob->prop > LAST_PROP)
		return CSS_INVALID;

	handler = property_handlers[blob->prop - FIRST_PROP];
	if (handler == NULL)
		return CSS_INVALID;

	if (cp_vector_get(4, &vector) != PARSERUTILS_OK)
		return CSS_NOMEM;

	memset(&token, 0, sizeof(token));
	token.type = CSS_TOKEN_IDENT;
	token.idata = blob->sheet->propstrings[UNSET];

	if (parserutils_vector_append(vector, &token) != PARSERUTILS_OK) {
		error = CSS_NOMEM;
		goto out;
	}

	memset(&lang, 0, sizeof(lang));
	lang.sheet = blob->sheet;
	lang.strings = blob->sheet->propstrings;

	error = css__stylesheet_style_create(blob->sheet, &result);
	if (error != CSS_OK)
		goto out;

	error = handler(&lang, vector, &ctx, result);
	if (error != CSS_OK) {
		css__stylesheet_style_destroy(result);
		result = NULL;
		goto out;
	}

	*style = result;

out:
	cp_vector_put(vector);

	return error;
}

/**
 * Look a custom property up in an element's environment.
 *
 * Thin wrapper over the binary search above, so that code outside this file
 * -- css_computed_custom_property(), which owns the public API but not these
 * structures -- can reach it.
 *
 * \param props  Environment to search, may be NULL.
 * \param name   Interned property name, including the leading `--`.
 * \return the definition, NULL if the element has no such property, and
 *         CSS_CUSTOM_INHERIT for one that defers to its parent.
 */
const css_custom_blob *css__custom_props_get(const css_custom_props *props,
		lwc_string *name)
{
	return css__custom_props_lookup(props, name);
}

/**
 * Render a retained value back to text.
 *
 * A custom property has no grammar, so what was stored is the token stream as
 * lexed. Serialising it means putting back the punctuation the lexer folded
 * into the token type -- `#` for a hash, `%` for a percentage, the quotes of a
 * string -- because idata carries only the text between them. A dimension is
 * the exception: its unit is part of idata already.
 *
 * The result is not guaranteed to be byte-identical to the author's source:
 * runs of whitespace collapse to one space and comments are gone. It is the
 * value, which is what getPropertyValue() asks for.
 *
 * \param blob  Definition to render.
 * \return malloc()ed NUL-terminated text, or NULL on allocation failure.
 *         The caller owns it.
 */
char *css__custom_blob_text(const css_custom_blob *blob)
{
	size_t len = 0, used = 0;
	uint32_t i;
	char *out;

	if (blob == NULL || blob == CSS_CUSTOM_INHERIT ||
	    css__custom_blob_ok(blob) == false)
		return NULL;

	/* Two passes: size, then fill. Every token contributes its text plus
	 * at most two bytes of restored punctuation. */
	for (i = 0; i < blob->n_tokens; i++) {
		const css_ptoken *t = &blob->tokens[i];

		len += (t->idata != NULL) ? lwc_string_length(t->idata) : 0;
		len += 2;
	}

	out = malloc(len + 1);
	if (out == NULL)
		return NULL;

	for (i = 0; i < blob->n_tokens; i++) {
		const css_ptoken *t = &blob->tokens[i];
		const char *text = (t->idata != NULL) ?
				lwc_string_data(t->idata) : "";
		size_t tlen = (t->idata != NULL) ?
				lwc_string_length(t->idata) : 0;

		switch (t->type) {
		case CSS_TOKEN_S:
			/* collapse: leading whitespace is dropped entirely,
			 * which is what makes `--x:  #fff ` come back as
			 * "#fff" rather than with the author's padding */
			if (used > 0)
				out[used++] = ' ';
			continue;
		case CSS_TOKEN_HASH:
			out[used++] = '#';
			break;
		case CSS_TOKEN_ATKEYWORD:
			out[used++] = '@';
			break;
		case CSS_TOKEN_STRING:
			out[used++] = '"';
			break;
		default:
			break;
		}

		memcpy(out + used, text, tlen);
		used += tlen;

		switch (t->type) {
		case CSS_TOKEN_STRING:
			out[used++] = '"';
			break;
		case CSS_TOKEN_PERCENTAGE:
			out[used++] = '%';
			break;
		case CSS_TOKEN_FUNCTION:
			out[used++] = '(';
			break;
		default:
			break;
		}
	}

	/* a trailing space from a final CSS_TOKEN_S is not part of the value */
	while (used > 0 && out[used - 1] == ' ')
		used--;

	out[used] = '\0';

	return out;
}
