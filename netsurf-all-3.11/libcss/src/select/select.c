/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 * Copyright 2009 John-Mark Bell <jmb@netsurf-browser.org>
 */

#include <assert.h>
#include <stdio.h>
#include <string.h>

#include <libwapcaplet/libwapcaplet.h>

#include <libcss/select.h>

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "stylesheet.h"
#include "customprop.h"
#include "parse/important.h"
#include "select/arena.h"
#include "select/computed.h"
#include "select/dispatch.h"
#include "select/hash.h"
#include "select/mq.h"
#include "select/propset.h"
#include "select/font_face.h"
#include "select/select.h"
#include "select/strings.h"
#include "select/unit.h"
#include "select/properties/misc.h"
#include "utils/parserutilserror.h"
#include "utils/utils.h"

/* Phase attribution hooks; documented in include/libcss/select.h. NULL until
 * a client that wants css_select_style() phase timings assigns them. */
/* Why sharing was refused, per reason, and how often it succeeded. Plain
 * counters a client can read and reset (the ColibriOS port prints them with
 * its profiler dump): the DEBUG_STYLE_SHARING trace answers the same
 * question one line per element, which is no use on a 10000-cell page. */
unsigned int css_share_stat[CSS_SHARE__COUNT];
char css_share_taint_name[CSS_SHARE_TAINT_NAMES][24];
unsigned int css_share_taint_used;

uint64_t (*css_prof_now)(void) = NULL;
void (*css_prof_note)(int phase, uint64_t t0) = NULL;

/* Exported: see include/libcss/select.h. The walk callbacks a client
 * registers get no sheet identity, and the ancestor chain of a slotted
 * node legitimately differs by sheet -- its LIGHT ancestors for the
 * document's rules, its flat-tree ones for the component's. This is the
 * channel that tells the client which is being matched. */
uint32_t css_select_active_scope = CSS_SELECT_SCOPE_NONE;

/* How often css__get_parent_bloom() had to fall back to a SATURATED filter
 * because the parent carried no bloom of its own, and how often it found a
 * real one. A saturated filter rejects nothing, so every rule with an
 * ancestor compound becomes a candidate and the class tests explode -- which
 * is what one full re-box per ibm.com load does (has_class 997/select against
 * 71 for the twelve around it). Counters, so the client can print the ratio
 * per re-box and say whether that is the cause. */
unsigned int css_bloom_stat_saturated;
unsigned int css_bloom_stat_inherited;
/* Parent blooms css__build_parent_bloom() made from the ancestors instead,
 * and how many ancestors that walked. */
unsigned int css_bloom_stat_built;
unsigned int css_bloom_stat_built_walk;

/* Candidate rules pulled out of each hash bucket and handed to
 * match_selector_chain(), by which bucket they came from.
 *
 * The per-re-box callback census says WHAT exploded (has_class 820 a select
 * against 70 for the re-box beside it); it cannot say which bucket the extra
 * candidates came out of. The universal bucket is the suspect -- a subject
 * with no id, class or element name to key on lands there and is considered
 * for every element of every admitted sheet, and ibm.com's component bundles
 * carry 197-210 such selectors apiece (hosttools/featscan.c). These four
 * counters settle it. */
/* Which bucket the chain currently being matched came out of, 1-5 by the
 * css_select_rule_source order and 0 outside the loop. The client's callback
 * census reads it, so the cost of a bucket can be told from its SIZE: the
 * universal bucket is 187 candidates of every 219 on ibm.com but a candidate
 * is not a callback -- most are refused by the chain bloom before the handler
 * is asked anything, and only the callbacks are what the device pays for. */
unsigned int css_cand_src;

unsigned int css_cand_stat_element;
unsigned int css_cand_stat_class;
unsigned int css_cand_stat_id;
unsigned int css_cand_stat_universal;
unsigned int css_cand_stat_attr;

/* Define this to enable verbose messages when matching selector chains */
#undef DEBUG_CHAIN_MATCHING

/* Define this to enable verbose messages when attempting to share styles.
 *
 * Left to the build, unlike the chain trace above: the unconditional #undef
 * that used to sit here made `-DDEBUG_STYLE_SHARING` on the command line
 * silently inert, so hosttools/build-sharetest.sh appeared to build a traced
 * libcss and produced a silent one. Nothing defines it by default. */
#ifdef DEBUG_STYLE_SHARING_OFF
#undef DEBUG_STYLE_SHARING
#endif

/**
 * Container for stylesheet selection info
 */
typedef struct css_select_sheet {
	const css_stylesheet *sheet;	/**< Stylesheet */
	css_origin origin;		/**< Stylesheet origin */
	css_mq_query *media;		/**< Applicable media */
	uint32_t scope;			/**< Tree scope, 0 for the document */
} css_select_sheet;

/**
 * CSS selection context
 */
struct css_select_ctx {
	uint32_t n_sheets;		/**< Number of sheets */

	css_select_sheet *sheets;	/**< Array of sheets */

	uint32_t n_scoped;		/**< Sheets with a non-zero scope */
	uint32_t n_part;		/**< Sheets holding a `::part()` rule */
	/** Client's count of shadow trees, NULL if it keeps none; see
	 *  css_select_ctx_set_shadow_probe() */
	const unsigned int *shadow_armed;

	void *pw;	/**< Client's private selection context */

	bool uses_revert;  /**< A sheet used revert property value */

	css_select_strings str;

	/* Interned default style */
	css_computed_style *default_style;

	/* Custom-property env entry buffers, kept between selects. Selection
	 * grows one per pseudo element from nothing every time an element
	 * carries custom-property declarations; on a page whose reset
	 * re-declares variables on `*` that is every element, and the doubling
	 * realloc chain (ColibriOS pays a kernel page op per block) dominated
	 * the selection allocation profile. state borrows these on entry and
	 * returns whatever it grew on exit. */
	css_custom_entry *env_cache[CSS_PSEUDO_ELEMENT_COUNT];
	uint32_t env_cache_alloc[CSS_PSEUDO_ELEMENT_COUNT];

	/* Same, for the held-back var() declaration list. */
	struct css_pending_decl *pending_cache;
	uint32_t pending_cache_alloc;

	/* Same, for the held-back flow-relative declaration list. */
	struct css_logical_decl *logical_cache;
	uint32_t logical_cache_alloc;

	/* Same, for the revert tracking buffer. That one is a single fixed
	 * 25 KiB block (prop_state per property per pseudo element, twice
	 * over for the UA and user origins), calloc'd and freed once per
	 * element on any page whose sheets mention `revert` even once. */
	struct revert_data *revert_cache;

	/* Every @keyframes rule the context's sheets declare, in sheet then
	 * source order, built on first use. Without it, resolving an
	 * animation-name means walking every rule of every sheet, once per
	 * animated element; with it, once per sheet change. Media conditions
	 * are NOT applied here -- they can change between selects without the
	 * sheets changing -- so the lookup re-tests them against the rule's
	 * ancestors. */
	struct css_keyframes_entry *keyframes;
	uint32_t n_keyframes;
	bool keyframes_valid;
};

/** One entry of the @keyframes index. The rule owns the name. */
struct css_keyframes_entry {
	lwc_string *name;
	const css_rule_keyframes *rule;
};

/**
 * Container for selected font faces
 */
typedef struct css_select_font_faces_list {
	const css_font_face **font_faces;
	size_t count;
} css_select_font_faces_list;

/**
 * Font face selection state
 */
typedef struct css_select_font_faces_state {
	lwc_string *font_family;
	const css_media *media;
	const css_unit_ctx *unit_ctx;

	css_select_font_faces_list ua_font_faces;
	css_select_font_faces_list user_font_faces;
	css_select_font_faces_list author_font_faces;
} css_select_font_faces_state;

/**
 * CSS rule source
 */
typedef struct css_select_rule_source {
	enum {
		CSS_SELECT_RULE_SRC_ELEMENT,
		CSS_SELECT_RULE_SRC_CLASS,
		CSS_SELECT_RULE_SRC_ID,
		CSS_SELECT_RULE_SRC_UNIVERSAL,
		CSS_SELECT_RULE_SRC_ATTR
	} source;
	uint32_t class;
	uint32_t attr;
} css_select_rule_source;


static void record_attr_gate_absent(css_select_state *state,
		lwc_string *name);
static css_error set_hint(css_select_state *state, css_hint *hint);
static css_error set_initial(css_select_state *state,
		uint32_t prop, css_pseudo_element pseudo,
		void *parent);

static css_error css__select_ctx_insert_sheet(css_select_ctx *ctx,
		const css_stylesheet *sheet, uint32_t index,
		css_origin origin, const char *media, uint32_t scope);

/**
 * Is a client's handler table one we know how to drive?
 *
 * Every entry point that takes a handler must ask this rather than testing
 * for one specific version: a table is accepted if it is any version we
 * support, and the callbacks a later version adds are guarded individually at
 * their call sites. Testing for VERSION_1 alone turned every such entry point
 * into CSS_BADPARM the moment a client moved up a version.
 */
static inline bool css__handler_version_ok(const css_select_handler *handler)
{
	return handler->handler_version == CSS_SELECT_HANDLER_VERSION_1 ||
	       handler->handler_version == CSS_SELECT_HANDLER_VERSION_2 ||
	       handler->handler_version == CSS_SELECT_HANDLER_VERSION_3 ||
	       handler->handler_version == CSS_SELECT_HANDLER_VERSION_4 ||
	       handler->handler_version == CSS_SELECT_HANDLER_VERSION_5 ||
	       handler->handler_version == CSS_SELECT_HANDLER_VERSION_6;
}

/** Can this handler answer the form and UI state questions? */
static inline bool css__handler_has_state(const css_select_handler *handler)
{
	return handler->handler_version >= CSS_SELECT_HANDLER_VERSION_5 &&
	       handler->node_is_state != NULL;
}

/** Can this handler answer the questions `::part()` asks? */
static inline bool css__handler_has_part(const css_select_handler *handler)
{
	return handler->handler_version >= CSS_SELECT_HANDLER_VERSION_4 &&
	       handler->node_shadow_host != NULL &&
	       handler->node_has_part != NULL;
}

static css_error select_from_sheet(css_select_ctx *ctx,
		const css_stylesheet *sheet, css_origin origin,
		css_select_state *state);
static css_error match_selectors_in_sheet(css_select_ctx *ctx,
		const css_stylesheet *sheet, css_select_state *state);
static css_error match_selector_chain(css_select_ctx *ctx,
		const css_selector *selector, css_select_state *state);
static css_error match_named_combinator(css_select_ctx *ctx,
		css_combinator type, const css_selector *selector,
		css_select_state *state, void *node, void **next_node);
static css_error match_universal_combinator(css_select_ctx *ctx,
		css_combinator type, const css_selector *selector,
		css_select_state *state, void *node, bool may_optimise,
		bool *rejected_by_cache, void **next_node);
static css_error match_details(css_select_ctx *ctx, void *node,
		const css_selector_detail *detail, css_select_state *state,
		bool *match, css_pseudo_element *pseudo_element);
static css_error match_selector_list(css_select_ctx *ctx, void *node,
		const css_selector_list *list, css_select_state *state,
		bool *match);
static css_error match_has(css_select_ctx *ctx, void *node,
		const css_selector_list *list, css_select_state *state,
		bool *match);
static inline void note_structure_dep(css_select_state *state,
		const void *node, css_node_flags dep);
static css_error count_siblings_structural(css_select_state *state,
		void *node, bool same_name, bool after, int32_t *count,
		css_node_flags dep);
static css_error match_detail(css_select_ctx *ctx, void *node,
		const css_selector_detail *detail, css_select_state *state,
		bool *match, css_pseudo_element *pseudo_element);
static css_error cascade_style(const css_style *style, css_select_state *state);
static css_error cascade_style_at(const css_style *style,
		css_select_state *state);
static css_error css__cascade_custom(uint32_t opv, css_style *style,
		css_select_state *state);
static css_error css__select_finalise_custom(css_select_state *state);
static css_error css__select_resolve_pending(css_select_state *state);
static bool css__outranks(prop_state *existing, bool important,
		css_select_state *state, enum flag_value explicit_default);

static css_error select_font_faces_from_sheet(
		const css_stylesheet *sheet,
		css_origin origin,
		css_select_font_faces_state *state,
		const css_select_strings *str);

#ifdef DEBUG_CHAIN_MATCHING
static void dump_chain(const css_selector *selector);
#endif


static css_error css__create_node_data(struct css_node_data **node_data)
{
	struct css_node_data *nd;

	nd = calloc(sizeof(struct css_node_data), 1);
	if (nd == NULL) {
		return CSS_NOMEM;
	}

	*node_data = nd;

	return CSS_OK;
}

static void css__destroy_node_data(struct css_node_data *node_data)
{
	int i;

	assert(node_data != NULL);

	if (node_data->bloom != NULL) {
		free(node_data->bloom);
	}

	for (i = 0; i < (int) node_data->n_attr_probe; i++) {
		if (node_data->attr_probe[i].name != NULL)
			lwc_string_unref(node_data->attr_probe[i].name);
		if (node_data->attr_probe[i].value != NULL)
			lwc_string_unref(node_data->attr_probe[i].value);
	}
	node_data->n_attr_probe = 0;
	for (i = 0; i < (int) node_data->n_attr_absent; i++) {
		if (node_data->attr_absent[i] != NULL)
			lwc_string_unref(node_data->attr_absent[i]);
	}
	node_data->n_attr_absent = 0;
	for (i = 0; i < (int) node_data->n_pseudo_probe; i++) {
		if (node_data->pseudo_probe[i].name != NULL)
			lwc_string_unref(node_data->pseudo_probe[i].name);
		if (node_data->pseudo_probe[i].value != NULL)
			lwc_string_unref(node_data->pseudo_probe[i].value);
	}
	node_data->n_pseudo_probe = 0;

	for (i = 0; i < CSS_PSEUDO_ELEMENT_COUNT; i++) {
		if (node_data->partial.styles[i] != NULL) {
			css_computed_style_destroy(
					node_data->partial.styles[i]);
		}
	}

	free(node_data);
}


/* Exported function documented in public select.h header. */
/* exported interface documented in include/libcss/select.h */
css_error css_libcss_node_data_get_taints(void *libcss_node_data,
		uint32_t *structure, bool *pseudo)
{
	const struct css_node_data *node_data = libcss_node_data;
	uint32_t out = 0;

	if (node_data == NULL || structure == NULL || pseudo == NULL)
		return CSS_BADPARM;

	if (node_data->flags & CSS_NODE_FLAGS_DEP_FIRST)
		out |= CSS_STRUCTURE_DEP_FIRST;
	if (node_data->flags & CSS_NODE_FLAGS_DEP_LAST)
		out |= CSS_STRUCTURE_DEP_LAST;
	if (node_data->flags & CSS_NODE_FLAGS_DEP_NTH)
		out |= CSS_STRUCTURE_DEP_NTH;
	if (node_data->flags & CSS_NODE_FLAGS_DEP_SIB)
		out |= CSS_STRUCTURE_DEP_SIB;

	*structure = out;
	*pseudo = (node_data->flags & CSS_NODE_FLAGS_TAINT_PSEUDO_CLASS) != 0;

	return CSS_OK;
}

css_error css_libcss_node_data_handler(css_select_handler *handler,
		css_node_data_action action, void *pw, void *node,
		void *clone_node, void *libcss_node_data)
{
	struct css_node_data *node_data = libcss_node_data;
	css_error error;

	UNUSED(clone_node);

	if (handler == NULL || libcss_node_data == NULL ||
	    css__handler_version_ok(handler) == false) {
		return CSS_BADPARM;
	}

	switch (action) {
	case CSS_NODE_DELETED:
		css__destroy_node_data(node_data);
		break;

	case CSS_NODE_MODIFIED:
	case CSS_NODE_ANCESTORS_MODIFIED:
		if (node == NULL) {
			return CSS_BADPARM;
		}

		css__destroy_node_data(node_data);

		/* Don't bother rebuilding node_data, it can be done
		 * when the node is selected for.  Just ensure the
		 * client drops its reference to the libcss_node_data. */
		error = handler->set_libcss_node_data(pw, node, NULL);
		if (error != CSS_OK) {
			return error;
		}
		break;

	case CSS_NODE_CLONED:
		/* TODO: is it worth cloning libcss data?  We only store
		 *       data on the nodes as an optimisation, which is
		 *       unlikely to be valid for most cloning cases.
		 */
		break;

	default:
		return CSS_BADPARM;
	}

	return CSS_OK;
}

/**
 * Create a selection context
 *
 * \param result  Pointer to location to receive created context
 * \return CSS_OK on success, appropriate error otherwise.
 */
css_error css_select_ctx_create(css_select_ctx **result)
{
	css_select_ctx *c;
	css_error error;

	if (result == NULL)
		return CSS_BADPARM;

	c = calloc(sizeof(css_select_ctx), 1);
	if (c == NULL)
		return CSS_NOMEM;

	error = css_select_strings_intern(&c->str);
	if (error != CSS_OK) {
		free(c);
		return error;
	}

	*result = c;

	return CSS_OK;
}

/**
 * Destroy a selection context
 *
 * \param ctx  The context to destroy
 * \return CSS_OK on success, appropriate error otherwise
 */
css_error css_select_ctx_destroy(css_select_ctx *ctx)
{
	if (ctx == NULL)
		return CSS_BADPARM;

	css_select_strings_unref(&ctx->str);

	if (ctx->default_style != NULL)
		css_computed_style_destroy(ctx->default_style);

	if (ctx->sheets != NULL) {
		for (uint32_t index = 0; index < ctx->n_sheets; index++) {
			css__mq_query_destroy(ctx->sheets[index].media);
		}
		free(ctx->sheets);
	}

	for (uint32_t index = 0; index < CSS_PSEUDO_ELEMENT_COUNT; index++) {
		free(ctx->env_cache[index]);
	}
	free(ctx->pending_cache);
	free(ctx->logical_cache);
	free(ctx->revert_cache);

	free(ctx->keyframes);

	free(ctx);

	return CSS_OK;
}

/**
 * Append a stylesheet to a selection context
 *
 * \param ctx     The context to append to
 * \param sheet   The sheet to append
 * \param origin  Origin of the sheet
 * \param media   Media string for the stylesheet
 * \return CSS_OK on success, appropriate error otherwise
 */
css_error css_select_ctx_append_sheet(css_select_ctx *ctx,
		const css_stylesheet *sheet, css_origin origin,
		const char *media)
{
	if (ctx == NULL || sheet == NULL)
		return CSS_BADPARM;

	return css_select_ctx_insert_sheet(ctx, sheet, ctx->n_sheets,
			origin, media);
}

/**
 * Insert a stylesheet into a selection context
 *
 * \param ctx    The context to insert into
 * \param sheet  Sheet to insert
 * \param index  Index in context to insert sheet
 * \param origin  Origin of the sheet
 * \param media   Media string for the stylesheet
 * \return CSS_OK on success, appropriate error otherwise
 */
css_error css_select_ctx_insert_sheet(css_select_ctx *ctx,
		const css_stylesheet *sheet, uint32_t index,
		css_origin origin, const char *media)
{
	return css__select_ctx_insert_sheet(ctx, sheet, index, origin,
			media, 0);
}

/**
 * Append a stylesheet to a selection context, bound to a tree scope
 *
 * A sheet with a non-zero \a scope is considered only for nodes whose
 * node_scope handler reports that scope (see css_select_handler). Scoping is
 * ignored for UA and user sheets, which apply to every node.
 *
 * \param ctx     The context to append to
 * \param sheet   The sheet to append
 * \param origin  Origin of the sheet
 * \param media   Media string for the stylesheet
 * \param scope   Tree scope the sheet belongs to, 0 for the document
 * \return CSS_OK on success, appropriate error otherwise
 */
css_error css_select_ctx_append_sheet_scoped(css_select_ctx *ctx,
		const css_stylesheet *sheet, css_origin origin,
		const char *media, uint32_t scope)
{
	if (ctx == NULL || sheet == NULL)
		return CSS_BADPARM;

	return css__select_ctx_insert_sheet(ctx, sheet, ctx->n_sheets,
			origin, media, scope);
}

static css_error css__select_ctx_insert_sheet(css_select_ctx *ctx,
		const css_stylesheet *sheet, uint32_t index,
		css_origin origin, const char *media, uint32_t scope)
{
	css_select_sheet *temp;
	css_mq_query *mq;
	css_error error;

	if (ctx == NULL || sheet == NULL)
		return CSS_BADPARM;

	/* Inline styles cannot be inserted into a selection context */
	if (sheet->inline_style)
		return CSS_INVALID;

	/* Index must be in the range [0, n_sheets]
	 * The latter being equivalent to append */
	if (index > ctx->n_sheets)
		return CSS_INVALID;

	temp = realloc(ctx->sheets,
			(ctx->n_sheets + 1) * sizeof(css_select_sheet));
	if (temp == NULL)
		return CSS_NOMEM;

	ctx->sheets = temp;

	if (index < ctx->n_sheets) {
		memmove(&ctx->sheets[index + 1], &ctx->sheets[index],
			(ctx->n_sheets - index) * sizeof(css_select_sheet));
	}

	error = css_parse_media_query(sheet->propstrings,
			(const uint8_t *)media,
			(media == NULL) ? 0 : strlen(media), &mq);
	if (error == CSS_NOMEM) {
		return error;
	} else if (error != CSS_OK) {
		/* Fall back to default media: "all". */
		mq = calloc(1, sizeof(*mq));
		if (mq == NULL) {
			return CSS_NOMEM;
		}
		mq->type = CSS_MEDIA_ALL;
	}

	ctx->sheets[index].sheet = sheet;
	ctx->sheets[index].origin = origin;
	ctx->sheets[index].media = mq;
	ctx->sheets[index].scope = scope;

	if (scope != 0)
		ctx->n_scoped++;

	if (sheet->uses_part)
		ctx->n_part++;

	ctx->uses_revert |= sheet->uses_revert;

	ctx->n_sheets++;

	ctx->keyframes_valid = false;

	return CSS_OK;
}

/**
 * Point a selection context at the client's shadow-tree count
 *
 * Without a scoped sheet in the context, css_select_style() never asks the
 * client for a node's scope, so every node reads as the document's and every
 * document sheet reaches it. That is only true when no shadow tree exists: a
 * tree with no <style> of its own contributes no scoped sheet, and its
 * content was then styled by document rules (tests/phshown.html: a document
 * `.lc:has(textarea:placeholder-shown) textarea` rule sized a textarea inside
 * an attachShadow() root). The count is read at selection time rather than
 * copied, because the first root is usually attached after the context has
 * been built.
 *
 * \param ctx    The context
 * \param armed  Client's count, non-zero once any shadow tree exists; NULL
 *               to go back to asking only when a sheet is scoped
 * \return CSS_OK on success, CSS_BADPARM on bad parameters
 */
css_error css_select_ctx_set_shadow_probe(css_select_ctx *ctx,
		const unsigned int *armed)
{
	if (ctx == NULL)
		return CSS_BADPARM;

	ctx->shadow_armed = armed;

	return CSS_OK;
}

/**
 * Remove a sheet from a selection context
 *
 * \param ctx    The context to remove from
 * \param sheet  Sheet to remove
 * \return CSS_OK on success, appropriate error otherwise
 */
css_error css_select_ctx_remove_sheet(css_select_ctx *ctx,
		const css_stylesheet *sheet)
{
	uint32_t index;

	if (ctx == NULL || sheet == NULL)
		return CSS_BADPARM;

	for (index = 0; index < ctx->n_sheets; index++) {
		if (ctx->sheets[index].sheet == sheet)
			break;
	}

	if (index == ctx->n_sheets)
		return CSS_INVALID;

	css__mq_query_destroy(ctx->sheets[index].media);

	if (ctx->sheets[index].scope != 0 && ctx->n_scoped > 0)
		ctx->n_scoped--;

	if (ctx->sheets[index].sheet->uses_part && ctx->n_part > 0)
		ctx->n_part--;

	ctx->n_sheets--;

	memmove(&ctx->sheets[index], &ctx->sheets[index + 1],
			(ctx->n_sheets - index) * sizeof(css_select_sheet));

	ctx->keyframes_valid = false;

	return CSS_OK;

}

/**
 * Count the number of top-level sheets in a selection context
 *
 * \param ctx    Context to consider
 * \param count  Pointer to location to receive count of sheets
 * \return CSS_OK on success, appropriate error otherwise
 */
css_error css_select_ctx_count_sheets(css_select_ctx *ctx, uint32_t *count)
{
	if (ctx == NULL || count == NULL)
		return CSS_BADPARM;

	*count = ctx->n_sheets;

	return CSS_OK;
}

/**
 * Retrieve a sheet from a selection context
 *
 * \param ctx    Context to look in
 * \param index  Index in context to look
 * \param sheet  Pointer to location to receive sheet
 * \return CSS_OK on success, appropriate error otherwise
 */
css_error css_select_ctx_get_sheet(css_select_ctx *ctx, uint32_t index,
		const css_stylesheet **sheet)
{
	if (ctx == NULL || sheet == NULL)
		return CSS_BADPARM;

	if (index > ctx->n_sheets)
		return CSS_INVALID;

	*sheet = ctx->sheets[index].sheet;

	return CSS_OK;
}


/**
 * Create a default style on the selection context
 *
 * \param ctx		Context to create default style in
 * \param handler	Dispatch table of handler functions
 * \param pw		Client-specific private data for handler functions
 * \return CSS_OK on success, appropriate error otherwise
 */
static css_error css__select_ctx_create_default_style(css_select_ctx *ctx,
		css_select_handler *handler, void *pw)
{
	css_computed_style *style;
	css_error error;

	/* Need to construct the default style */
	error = css__computed_style_create(&style);
	if (error != CSS_OK)
		return error;

	error = css__computed_style_initialise(style, handler, pw);
	if (error != CSS_OK) {
		css_computed_style_destroy(style);
		return error;
	}

	/* Neither create nor initialise intern the style, so intern it now */
	error = css__arena_intern_style(&style);
	if (error != CSS_OK)
		return error;

	/* Store it on the ctx */
	ctx->default_style = style;

	return CSS_OK;
}


/**
 * Get a default style, e.g. for an implied element's anonamous box
 *
 * \param ctx		Selection context (used to avoid recreating default)
 * \param handler	Dispatch table of handler functions
 * \param pw		Client-specific private data for handler functions
 * \param style		Pointer to location to receive default style
 * \return CSS_OK on success, appropriate error otherwise.
 */
css_error css_select_default_style(css_select_ctx *ctx,
		css_select_handler *handler, void *pw,
		css_computed_style **style)
{
	css_error error;

	if (ctx == NULL || style == NULL || handler == NULL ||
			css__handler_version_ok(handler) == false)
		return CSS_BADPARM;

	/* Ensure the ctx has a default style */
	if (ctx->default_style == NULL) {
		error = css__select_ctx_create_default_style(ctx, handler, pw);
		if (error != CSS_OK) {
			return error;
		}
	}

	/* Pass a ref back to the client */
	*style = css__computed_style_ref(ctx->default_style);
	return CSS_OK;
}


/**
 * Add a node's own name, id and classes to a bloom filter -- what
 * css__create_node_bloom() adds for a selected node, through the same
 * handler calls.
 */
static css_error css__bloom_add_node(void *node, css_select_handler *handler,
		void *pw, css_bloom bloom[CSS_BLOOM_SIZE])
{
	css_qname name = { NULL, NULL };
	lwc_string *id = NULL;
	lwc_string **classes = NULL;
	uint32_t n_classes = 0, i;
	lwc_hash hash;
	css_error error;

	error = handler->node_name(pw, node, &name);
	if (error != CSS_OK)
		return error;
	if (name.name != NULL &&
	    lwc_string_caseless_hash_value(name.name, &hash) == lwc_error_ok)
		css_bloom_add_hash(bloom, hash);
	if (name.ns != NULL)
		lwc_string_unref(name.ns);
	if (name.name != NULL)
		lwc_string_unref(name.name);

	error = handler->node_id(pw, node, &id);
	if (error != CSS_OK)
		return error;
	if (id != NULL) {
		if (lwc_string_caseless_hash_value(id, &hash) == lwc_error_ok)
			css_bloom_add_hash(bloom, hash);
		lwc_string_unref(id);
	}

	error = handler->node_classes(pw, node, &classes, &n_classes);
	if (error != CSS_OK)
		return error;
	for (i = 0; i < n_classes; i++) {
		if (lwc_string_caseless_hash_value(classes[i], &hash) ==
				lwc_error_ok)
			css_bloom_add_hash(bloom, hash);
		lwc_string_unref(classes[i]);
	}

	return CSS_OK;
}

/** Deepest ancestor walk css__build_parent_bloom() takes on. */
#define CSS_BLOOM_BUILD_MAX 512

/**
 * Give \a parent, which carries no bloom, the bloom its own selection would
 * have left: walk up to the nearest ancestor that has one (or past the
 * root), then come back down filling each node in, hanging a stub
 * css_node_data on every node that has none -- as the saturated fallback
 * below does for the parent alone.
 *
 * The saturated filter it replaces rejects nothing, and it is inherited:
 * every node selected beneath that parent merges it into its own bloom, so
 * the whole subtree loses the ancestor test. A node whose data the client
 * dropped (a DOM change) gets new children selected under it before it is
 * re-selected itself; on nba.com that made each such select try every one
 * of the page's 1134 `.space-y-N>:not(template)~:not(template)` rules --
 * 2500-4000 handler calls an element instead of ~50.
 *
 * \return CSS_OK, with *out set to the parent's bloom (owned by its node
 *         data) or left NULL when the walk ran too deep; appropriate error
 *         otherwise.
 */
static css_error css__build_parent_bloom(void *parent,
		css_select_handler *handler, void *pw, css_bloom **out)
{
	void *chain[CSS_BLOOM_BUILD_MAX];
	struct css_node_data *nd;
	const css_bloom *above = NULL;
	css_bloom *bloom = NULL;
	void *node = parent;
	uint32_t n = 0;
	css_error error;

	*out = NULL;

	/* Up: collect the nodes without a bloom, nearest first. */
	while (node != NULL) {
		nd = NULL;
		error = handler->get_libcss_node_data(pw, node,
				(void **) (void *) &nd);
		if (error != CSS_OK)
			return error;
		if (nd != NULL && nd->bloom != NULL) {
			above = nd->bloom;
			break;
		}
		if (n == CSS_BLOOM_BUILD_MAX)
			return CSS_OK;		/* caller saturates */
		chain[n++] = node;
		error = handler->parent_node(pw, node, &node);
		if (error != CSS_OK)
			return error;
	}

	css_bloom_stat_built++;
	css_bloom_stat_built_walk += n;

	/* Down: each node's bloom is its own names over its parent's. */
	while (n > 0) {
		node = chain[--n];

		bloom = calloc(sizeof(css_bloom), CSS_BLOOM_SIZE);
		if (bloom == NULL)
			return CSS_NOMEM;
		error = css__bloom_add_node(node, handler, pw, bloom);
		if (error != CSS_OK) {
			free(bloom);
			return error;
		}
		if (above != NULL)
			css_bloom_merge(above, bloom);

		nd = NULL;
		error = handler->get_libcss_node_data(pw, node,
				(void **) (void *) &nd);
		if (error != CSS_OK) {
			free(bloom);
			return error;
		}
		if (nd != NULL) {
			nd->bloom = bloom;	/* had none: checked above */
		} else {
			error = css__create_node_data(&nd);
			if (error != CSS_OK) {
				free(bloom);
				return error;
			}
			nd->bloom = bloom;
			error = handler->set_libcss_node_data(pw, node, nd);
			if (error != CSS_OK) {
				css__destroy_node_data(nd);
				return error;
			}
		}
		above = bloom;
	}

	*out = bloom;
	return CSS_OK;
}


/**
 * Get a bloom filter for the parent node
 *
 * \param parent	Parent node to get bloom filter for
 * \param handler	Dispatch table of handler functions
 * \param pw		Client-specific private data for handler functions
 * \param parent_bloom	Updated to parent bloom to use.
 *                    	Note: if there's no parent, the caller must free
 *                      the returned parent bloom, since it has no node to
 *                      own it.
 * \return CSS_OK on success, appropriate error otherwise.
 */
static css_error css__get_parent_bloom(void *parent,
		css_select_handler *handler, void *pw,
		css_bloom **parent_bloom)
{
	struct css_node_data *node_data = NULL;
	css_bloom *bloom = NULL;
	css_error error;

	/* Get parent node's bloom filter */
	if (parent != NULL) {
		/* Get parent bloom filter */
		struct css_node_data *node_data;

		/* Hideous casting to avoid warnings on all platforms
		 * we build for. */
		error = handler->get_libcss_node_data(pw, parent,
				(void **) (void *) &node_data);
		if (error != CSS_OK) {
			return error;
		}
		if (node_data != NULL) {
			bloom = node_data->bloom;
			if (bloom != NULL)
				css_bloom_stat_inherited++;
		}
	}

	if (bloom == NULL) {
		uint32_t i;
		/* Need to create parent bloom */

		if (parent != NULL) {
			/* Build the parent's bloom from its ancestors. */
			error = css__build_parent_bloom(parent, handler, pw,
					&bloom);
			if (error != CSS_OK)
				return error;
			if (bloom != NULL) {
				*parent_bloom = bloom;
				return CSS_OK;
			}

			/* Deeper than the walk will go: a fully saturated
			 * filter, which is slower but perfectly valid. */
			css_bloom_stat_saturated++;
			bloom = malloc(sizeof(css_bloom) * CSS_BLOOM_SIZE);
			if (bloom == NULL) {
				return CSS_NOMEM;
			}

			for (i = 0; i < CSS_BLOOM_SIZE; i++) {
				bloom[i] = ~0;
			}

			if (node_data == NULL) {
				error = css__create_node_data(&node_data);
				if (error != CSS_OK) {
					free(bloom);
					return error;
				}
				node_data->bloom = bloom;

				/* Set parent node bloom filter */
				error = handler->set_libcss_node_data(pw,
						parent, node_data);
				if (error != CSS_OK) {
					css__destroy_node_data(node_data);
					return error;
				}
			}
		} else {
			/* No ancestors; empty bloom filter */
			/* The parent bloom is owned by the parent node's
			 * node data.  However, for the root node, there is
			 * no parent node to own the bloom filter.
			 * As such, we just use a pointer to static storage
			 * so calling code doesn't need to worry about
			 * whether the returned parent bloom is owned
			 * by something or not.
			 * Note, parent bloom is only read from, and not
			 * written to. */
			static css_bloom empty_bloom[CSS_BLOOM_SIZE];
			bloom = empty_bloom;
		}
	}

	*parent_bloom = bloom;
	return CSS_OK;
}

static css_error css__create_node_bloom(
		css_bloom **node_bloom, css_select_state *state)
{
	css_error error;
	css_bloom *bloom;
	lwc_hash hash;

	*node_bloom = NULL;

	/* Create the node's bloom */
	bloom = calloc(sizeof(css_bloom), CSS_BLOOM_SIZE);
	if (bloom == NULL) {
		return CSS_NOMEM;
	}

	/* Add node name to bloom */
	if (lwc_string_caseless_hash_value(state->element.name,
			&hash) != lwc_error_ok) {
		error = CSS_NOMEM;
		goto cleanup;
	}
	css_bloom_add_hash(bloom, hash);

	/* Add id name to bloom */
	if (state->id != NULL) {
		if (lwc_string_caseless_hash_value(state->id,
				&hash) != lwc_error_ok) {
			error = CSS_NOMEM;
			goto cleanup;
		}
		css_bloom_add_hash(bloom, hash);
	}

	/* Add class names to bloom */
	if (state->classes != NULL) {
		for (uint32_t i = 0; i < state->n_classes; i++) {
			lwc_string *s = state->classes[i];
			if (lwc_string_caseless_hash_value(s,
					&hash) != lwc_error_ok) {
				error = CSS_NOMEM;
				goto cleanup;
			}
			css_bloom_add_hash(bloom, hash);
		}
	}

	/* Merge parent bloom into node bloom */
	css_bloom_merge(state->node_data->bloom, bloom);
	*node_bloom = bloom;

	return CSS_OK;

cleanup:
	free(bloom);

	return error;
}

/**
 * Set a node's data
 *
 * \param node     Node to set node data for
 * \param state    Selection state for node
 * \param handler  Dispatch table of handler functions
 * \param pw       Client-specific private data for handler functions
 * \return CSS_OK on success, appropriate error otherwise.
 */
static css_error css__set_node_data(void *node, css_select_state *state,
		css_select_handler *handler, void *pw)
{
	int i;
	css_error error;
	css_bloom *bloom;
	css_select_results *results;

	struct css_node_data *node_data = state->node_data;

	/* Set node bloom filter */
	error = css__create_node_bloom(&bloom, state);
	if (error != CSS_OK) {
		return error;
	}
	node_data->bloom = bloom;

	/* Set selection results */
	results = state->results;
	for (i = 0; i < CSS_PSEUDO_ELEMENT_COUNT; i++) {
		node_data->partial.styles[i] =
				css__computed_style_ref(results->styles[i]);
	}

	error = handler->set_libcss_node_data(pw, node, node_data);
	if (error != CSS_OK) {
		css__destroy_node_data(node_data);
		state->node_data = NULL;
		return error;
	}

	state->node_data = NULL;

	return CSS_OK;
}


/** The releationship of a share candidate node to the selection node. */
enum share_candidate_type {
	CANDIDATE_SIBLING,
	CANDIDATE_COUSIN,
};


static css_error css_select__id_may_match(css_select_ctx *ctx,
		css_select_state *state, lwc_string *id, bool *may);
static css_error css_select__attr_probe_ask(
		const struct css_node_attr_probe *probe,
		css_select_state *state, void *node, bool *match);
static void adopt_attr_probes(css_select_state *state,
		const struct css_node_data *from);

/** How a recorded pseudo-class test can be settled for another node; see
 * pseudo_probe_kind() for what each one means. */
enum pseudo_probe_kind {
	PSEUDO_PROBE_NONE = 0,
	PSEUDO_PROBE_IMPLIED,
	PSEUDO_PROBE_ASK
};

static enum pseudo_probe_kind pseudo_probe_kind(const css_select_ctx *ctx,
		lwc_string *name);
static int32_t state_for_pseudo(const css_select_ctx *ctx, lwc_string *name);
static inline bool match_nth(int32_t a, int32_t b, int32_t count);
static css_error css_select__pseudo_probe_ask(const css_select_ctx *ctx,
		const struct css_node_pseudo_probe *probe,
		css_select_state *state, void *node, bool *match);


/**
 * Is \a scope one of the trees this node is slotted into?
 *
 * A slottable is rendered through a CHAIN of slots when a component puts its
 * `<slot>` inside another component, and every tree in that chain styles it
 * with `::slotted()` -- so this is a list, not a value.
 */
static bool css__node_is_slotted_into(const struct css_node_data *node_data,
		uint32_t scope)
{
	uint8_t i;

	for (i = 0; i < node_data->n_slot_scope; i++) {
		if (node_data->slot_scope[i] == scope)
			return true;
	}

	return false;
}

/**
 * Get node_data for candidate node if we can reuse its style.
 *
 * \param[in]  ctx                   Selection context.
 * \param[in]  state                 The selection state for current node.
 * \param[in]  share_candidate_node  The node to test id and classes of.
 * \param[in]  type                  The candidate's relation to selection node.
 * \param[out] sharable_node_data    Returns node_data or NULL.
 * \return CSS_OK on success, appropriate error otherwise.
 */
static css_error css_select_style__get_sharable_node_data_for_candidate(
		css_select_ctx *ctx,
		css_select_state *state,
		void *share_candidate_node,
		enum share_candidate_type type,
		struct css_node_data **sharable_node_data)
{
	css_error error;
	lwc_string *share_candidate_id;
	uint32_t share_candidate_n_classes;
	lwc_string **share_candidate_classes;
	struct css_node_data *node_data;
	uint8_t i;

	*sharable_node_data = NULL;

	/* We get the candidate node data first, as if it has none, we can't
	 * share its data anyway.
	 * Hideous casting to avoid warnings on all platforms we build for. */
	error = state->handler->get_libcss_node_data(state->pw,
			share_candidate_node, (void **) (void *) &node_data);
	if (error != CSS_OK || node_data == NULL) {
		css_share_stat[CSS_SHARE_CAND_NODATA]++;
#ifdef DEBUG_STYLE_SHARING
		printf("      \t%s\tno share: no candidate node data\n",
				lwc_string_data(state->element.name));
#endif
		return error;
	}

	/* Node data with no style in it is css__get_parent_bloom()'s stub: a
	 * bloom hung on a parent that has never been selected (or whose data
	 * the client retired), so that a child could inherit a filter. It
	 * passes every test below -- no flags, no classes recorded, no id --
	 * and sharing from it hands the node NULL styles, which the compose
	 * that follows dereferences (page fault in css__copy_cursor on the
	 * ColibriOS port, the first time an element whose sibling's data had
	 * been dropped was re-selected). Not a candidate. */
	if (node_data->partial.styles[CSS_PSEUDO_ELEMENT_NONE] == NULL) {
		css_share_stat[CSS_SHARE_CAND_NOSTYLE]++;
#ifdef DEBUG_STYLE_SHARING
		printf("      \t%s\tno share: candidate has no style\n",
				lwc_string_data(state->element.name));
#endif
		return CSS_OK;
	}

	/* Nodes in different tree scopes see different sheets, so their
	 * styles cannot stand in for one another. Same for a shadow host
	 * versus a plain element: the host is additionally reachable by its
	 * own tree's :host rules. */
	if (node_data->scope != state->node_data->scope ||
			node_data->host_scope != state->node_data->host_scope ||
			node_data->n_slot_scope != state->node_data->n_slot_scope ||
			memcmp(node_data->slot_scope, state->node_data->slot_scope,
				node_data->n_slot_scope *
					sizeof(node_data->slot_scope[0])) != 0) {
		css_share_stat[CSS_SHARE_SCOPE]++;
#ifdef DEBUG_STYLE_SHARING
		printf("      \t%s\tno share: different tree scope\n",
				lwc_string_data(state->element.name));
#endif
		return CSS_OK;
	}

	/* If one node has hints and other doesn't then can't share */
	if ((node_data->flags & CSS_NODE_FLAGS_HAS_HINTS) !=
			(state->node_data->flags & CSS_NODE_FLAGS_HAS_HINTS)) {
		css_share_stat[CSS_SHARE_HINTS_FLAG]++;
#ifdef DEBUG_STYLE_SHARING
		printf("      \t%s\tno share: have hints mismatch\n",
				lwc_string_data(state->element.name));
#endif
		return CSS_OK;
	}

	/* If the node and candidate node had different pseudo classes, we
	 * can't share. */
	if ((node_data->flags & CSS_NODE_FLAGS__PSEUDO_CLASSES_MASK) !=
			(state->node_data->flags &
					CSS_NODE_FLAGS__PSEUDO_CLASSES_MASK)) {
		css_share_stat[CSS_SHARE_PSEUDO_MASK]++;
#ifdef DEBUG_STYLE_SHARING
		printf("      \t%s\tno share: different pseudo classes\n",
				lwc_string_data(state->element.name));
#endif
		return CSS_OK;

	}

	/* A COUSIN whose match consulted tree structure sits in a different
	 * child list, so the same questions can answer differently there:
	 * `li:first-child span` leaves span itself untainted for sharing
	 * (the position belongs to li), yet span under li1 and span under
	 * li2 match differently. Siblings share one structural context and
	 * stay eligible. */
	if (type == CANDIDATE_COUSIN &&
			(node_data->flags & CSS_NODE_FLAGS__DEP_STRUCTURE_MASK)) {
		css_share_stat[CSS_SHARE_TAINT]++;
		return CSS_OK;
	}

	/* If the node was affected by pseudo class rules, or had an inline
	 * style, it's not a candidate for sharing */
	if (node_data->flags & (
			CSS_NODE_FLAGS_TAINT_PSEUDO_CLASS |
			CSS_NODE_FLAGS_TAINT_SIBLING |
			CSS_NODE_FLAGS_HAS_INLINE_STYLE)) {
		css_share_stat[CSS_SHARE_TAINT]++;
		if (node_data->flags & CSS_NODE_FLAGS_TAINT_PSEUDO_CLASS)
			css_share_stat[CSS_SHARE_TAINT_PSEUDO]++;
		if (node_data->flags & CSS_NODE_FLAGS_TAINT_SIBLING)
			css_share_stat[CSS_SHARE_TAINT_SIBLING]++;
		if (node_data->flags & CSS_NODE_FLAGS_HAS_INLINE_STYLE)
			css_share_stat[CSS_SHARE_TAINT_INLINE]++;
#ifdef DEBUG_STYLE_SHARING
		printf("      \t%s\tno share: candidate flags: %s%s%s%s\n",
				lwc_string_data(state->element.name),
				(node_data->flags &
					CSS_NODE_FLAGS_TAINT_PSEUDO_CLASS) ?
						"PSEUDOCLASS" : "",
				(node_data->flags &
					CSS_NODE_FLAGS_TAINT_ATTRIBUTE) ?
						" ATTRIBUTE" : "",
				(node_data->flags &
					CSS_NODE_FLAGS_TAINT_SIBLING) ?
						" SIBLING" : "",
				(node_data->flags &
					CSS_NODE_FLAGS_HAS_INLINE_STYLE) ?
						" INLINE_STYLE" : "");
#endif
		return CSS_OK;
	}

	/* Check candidate classes don't prevent sharing */
	error = state->handler->node_classes(state->pw,
			share_candidate_node,
			&share_candidate_classes,
			&share_candidate_n_classes);
	if (error != CSS_OK) {
		return error;
	}

	if (state->n_classes != share_candidate_n_classes) {
		css_share_stat[CSS_SHARE_CLASS_COUNT]++;
#ifdef DEBUG_STYLE_SHARING
		printf("      \t%s\tno share: class count mismatch\n",
				lwc_string_data(state->element.name));
#endif
		goto cleanup;
	}

	/* TODO: no need to care about the order, but it's simpler to
	 *       have an ordered match, and authors are more likely to be
	 *       consistent than  not. */
	for (uint32_t i = 0; i < share_candidate_n_classes; i++) {
		bool match;
		if (lwc_string_caseless_isequal(
				state->classes[i],
				share_candidate_classes[i],
				&match) == lwc_error_ok &&
				match == false) {
			css_share_stat[CSS_SHARE_CLASS_MISMATCH]++;
#ifdef DEBUG_STYLE_SHARING
			printf("      \t%s\tno share: class mismatch\n",
					lwc_string_data(state->element.name));
#endif
			goto cleanup;
		}
	}

	/* After the class checks: the client answers node_id() with an
	 * interned string, i.e. a hash and a table probe per candidate,
	 * where the class array is a pointer it already holds. A candidate
	 * turned away for its class count -- 16 of them per select on a
	 * Game of Life repaint -- must not pay for the intern first. */
	/* Check candidate ID doesn't prevent sharing.
	 *
	 * As for the selection node's own id: what disqualifies the candidate
	 * is an id-keyed rule that could have styled it, not the mere
	 * presence of an id attribute. The lookup asks with THIS node's
	 * requirements, which is exact for a sibling -- same element name,
	 * same parent, so the same ancestor bloom -- and would be an
	 * approximation for a cousin, which nothing produces yet. */
	error = state->handler->node_id(state->pw,
			share_candidate_node,
			&share_candidate_id);
	if (error != CSS_OK) {
		goto cleanup;

	} else if (share_candidate_id != NULL) {
		bool may_match = true;

		error = css_select__id_may_match(ctx, state,
				share_candidate_id, &may_match);
		lwc_string_unref(share_candidate_id);
		if (error != CSS_OK) {
			goto cleanup;
		}

		if (may_match) {
			css_share_stat[CSS_SHARE_CAND_ID]++;
#ifdef DEBUG_STYLE_SHARING
			printf("      \t%s\tno share: candidate id\n",
					lwc_string_data(state->element.name));
#endif
			goto cleanup;
		}
	}


	/* Presentational hints have to MATCH, not merely be absent.
	 *
	 * Refusing outright -- which is what the TODO here used to do -- costs
	 * exactly where it hurts most. A table cell ALWAYS has hints (width,
	 * height, the table's border and cellpadding, text-align,
	 * vertical-align), they are derived from the same table for every cell,
	 * and cells come in thousands: nodes that are otherwise perfect sharing
	 * candidates, refused one by one. A 100x100 Game of Life grid spent 4.3
	 * seconds of a 5.2-second re-box on 10141 full cascades for 10141
	 * identical cells.
	 *
	 * The hash is computed where the hints are fetched, over the hint bytes
	 * themselves, so equal hashes mean equal property, status and value. */
	if ((node_data->flags & CSS_NODE_FLAGS_HAS_HINTS) != 0 &&
	    node_data->hints_hash != state->node_data->hints_hash) {
		css_share_stat[CSS_SHARE_HINTS_HASH]++;
#ifdef DEBUG_STYLE_SHARING
		printf("      \t%s\tno share: hints differ\n",
				lwc_string_data(state->element.name));
#endif
		goto cleanup;
	}

	/* The pseudo-class tests the candidate DID answer: ask them again
	 * rather than refuse for having been asked.
	 *
	 * Down here with the attribute probes, and for the same reason -- read
	 * the note below, which was written after this mistake had already been
	 * made once for attributes. Put first, this cost habr.com's CSS phase
	 * 1.9 s -> 25.4 s: 599 candidates were about to be refused on a class
	 * count or an id, and every one of them first paid a `:last-child`
	 * probe, which is a sibling WALK, not a lookup. */
	for (i = 0; i < node_data->n_pseudo_probe; i++) {
		const struct css_node_pseudo_probe *probe =
				&node_data->pseudo_probe[i];
		bool answer = false;

		if (pseudo_probe_kind(ctx, probe->name) ==
				PSEUDO_PROBE_IMPLIED) {
			/* Sound only between true siblings: a cousin is not
			 * after the candidate in its parent's child list, so
			 * nothing follows about its position. */
			if (type == CANDIDATE_SIBLING && probe->answer == 0)
				continue;

			css_share_stat[CSS_SHARE_TAINT]++;
			css_share_stat[CSS_SHARE_TAINT_PSEUDO]++;
			goto cleanup;
		}

		error = css_select__pseudo_probe_ask(ctx, probe, state,
				state->node, &answer);
		if (error != CSS_OK) {
			css_share_stat[CSS_SHARE_TAINT]++;
			css_share_stat[CSS_SHARE_TAINT_PSEUDO]++;
			/* A name nothing can ask back is a refusal, not a
			 * failure; a handler that really failed propagates. */
			if (error == CSS_BADPARM)
				error = CSS_OK;
			goto cleanup;
		}

		if (answer != (probe->answer != 0)) {
			css_share_stat[CSS_SHARE_TAINT]++;
			css_share_stat[CSS_SHARE_TAINT_PSEUDO]++;
			goto cleanup;
		}
	}

	/* Last, because it is the only test that calls back into the client
	 * (one attribute lookup per recorded name): a candidate the class
	 * check above has already turned away must not pay for it. With the
	 * probes first, a Game of Life repaint walked ~16 candidates per
	 * select and asked each of them ten attribute questions before
	 * noticing the class count differed -- 240 us of "share check" per
	 * select, more than the cascade it was meant to save. */
	/* An attribute test only disqualifies the candidate if THIS node would
	 * answer it differently: the candidate recorded which tests it ran, so
	 * ask them here rather than refuse for having been asked at all. The UA
	 * sheet's `[hidden] { display: none }` is on a universal subject, which
	 * made a flat refusal mean "no element on any page may share".
	 *
	 * Cheap by construction: a handful of recorded tests per node, each one
	 * attribute lookup, against a full cascade avoided. */
	if (node_data->attr_opaque) {
		css_share_stat[CSS_SHARE_ATTR_OPAQUE]++;
#ifdef DEBUG_STYLE_SHARING
		printf("      \t%s\tno share: candidate attr opaque\n",
				lwc_string_data(state->element.name));
#endif
		goto cleanup;
	}
	for (i = 0; i < node_data->n_attr_absent; i++) {
		css_qname qname;
		bool have = false;

		qname.ns = NULL;
		qname.name = node_data->attr_absent[i];
		error = state->handler->node_has_attribute(state->pw,
				state->node, &qname, &have);
		if (error != CSS_OK)
			goto cleanup;

		if (have) {
			css_share_stat[CSS_SHARE_ATTR_ABSENT]++;
#ifdef DEBUG_STYLE_SHARING
			printf("      \t%s\tno share: has [%s], candidate "
					"lacks it\n",
					lwc_string_data(state->element.name),
					lwc_string_data(qname.name));
#endif
			goto cleanup;
		}
	}
	for (i = 0; i < node_data->n_attr_probe; i++) {
		const struct css_node_attr_probe *probe =
				&node_data->attr_probe[i];
		bool mine = false;

		error = css_select__attr_probe_ask(probe, state, state->node,
				&mine);
		if (error != CSS_OK)
			goto cleanup;

		if (mine != (probe->answer != 0)) {
			css_share_stat[CSS_SHARE_ATTR_PROBE]++;
#ifdef DEBUG_STYLE_SHARING
			printf("      \t%s\tno share: attr [%s] differs\n",
					lwc_string_data(state->element.name),
					lwc_string_data(probe->name));
#endif
			goto cleanup;
		}
	}

	*sharable_node_data = node_data;

cleanup:
	if (share_candidate_classes != NULL) {
		for (uint32_t i = 0; i < share_candidate_n_classes; i++) {
			lwc_string_unref(share_candidate_classes[i]);
		}
	}

	/* `error` is CSS_OK on every REFUSAL path (a refusal is not an error,
	 * and each one arrives with the last handler call's success in it) and
	 * carries the failure on the two that a handler can fail. It used to be
	 * a flat CSS_OK, which was right while every failure returned directly
	 * -- moving the id and attribute checks down here past the class array
	 * turned those returns into gotos, and would have swallowed an OOM as
	 * "did not share". */
	return error;
}


/**
 * Hash a node's presentational hints.
 *
 * FNV-1a over the raw css_hint bytes, which is sound only because the client
 * hands them over zeroed (see css_hint_clean() in NetSurf's hints.c): the
 * unused half of the value union would otherwise carry whatever the previous
 * element left in it, and no two nodes would ever hash alike. Pointer-valued
 * hints hash by pointer, and interned strings make that the right comparison.
 *
 * Zero means "this node has no hints", so a real hash of zero is nudged to one.
 *
 * \param[in] hints   The hints to hash.
 * \param[in] nhints  How many there are.
 * \return the hash.
 */
static uint64_t css__hints_hash(const css_hint *hints, uint32_t nhints)
{
	const uint8_t *bytes = (const uint8_t *) hints;
	size_t len = (size_t) nhints * sizeof(*hints);
	uint64_t h = 1469598103934665603ull;
	size_t i;

	for (i = 0; i < len; i++) {
		h ^= bytes[i];
		h *= 1099511628211ull;
	}

	h ^= nhints;
	h *= 1099511628211ull;

	return (h == 0) ? 1 : h;
}


/**
 * Get previous named cousin node.
 *
 * \param[in]  state       The selection state for current node.
 * \param[in]  node        The node to get the cousin of.
 * \param[out] cousin_out  Returns a cousin node or NULL.
 * \return CSS_OK on success or appropriate error otherwise.
 */
static css_error css_select_style__get_named_cousin(
		css_select_state *state, void *node,
		void **cousin_out)
{
	/* TODO:
	 *
	 * Consider cousin nodes; Go to parent's previous sibling's last child.
	 * The parent and the parent's sibling must be "similar".
	 */
	UNUSED(state);
	UNUSED(node);

	*cousin_out = NULL;

	return CSS_OK;
}


/**
 * Is there an id-keyed rule in \a s (or a sheet it imports) that could apply?
 *
 * The requirements are the node's own: an entry comes back only if its chain
 * survives the same element-name, ancestor-bloom and media tests the ordinary
 * match would apply, so "nothing found" means the id genuinely cannot select
 * this element.
 *
 * \param[in]     s    Sheet to search, with its import prefix.
 * \param[in]     req  Selection requirements, id filled in.
 * \param[in,out] may  Set true if such a rule exists; never cleared.
 * \return CSS_OK on success or appropriate error otherwise.
 */
static css_error css_select__id_may_match_sheet(const css_stylesheet *s,
		struct css_hash_selection_requirments *req, bool *may)
{
	css_selector_hash_iterator iterator;
	const css_selector **matched = NULL;
	const css_rule *rule;
	css_error error;

	if (s == NULL || s->selectors == NULL)
		return CSS_OK;

	error = css__selector_hash_find_by_id(s->selectors, req,
			&iterator, &matched);
	if (error != CSS_OK)
		return error;

	if (matched != NULL && *matched != NULL) {
		*may = true;
		return CSS_OK;
	}

	/* Imports head the rule list, so this walk stops at the first real
	 * rule -- the same assumption select_from_sheet() makes. */
	for (rule = s->rule_list; rule != NULL; rule = rule->next) {
		const css_rule_import *import;

		if (rule->type == CSS_RULE_CHARSET)
			continue;
		if (rule->type != CSS_RULE_IMPORT)
			break;

		import = (const css_rule_import *) rule;
		error = css_select__id_may_match_sheet(import->sheet, req, may);
		if (error != CSS_OK)
			return error;
		if (*may)
			return CSS_OK;
	}

	return CSS_OK;
}


/**
 * Can \a id affect what this node matches?
 *
 * Answered against every sheet in the context rather than the subset that
 * applies to the node's tree scope: a false "yes" only costs a sharing
 * opportunity, where a false "no" would hand the node someone else's style.
 * The media test inside the hash lookup is kept because a sheet's `@media`
 * blocks are the common way for an id rule to be present but inert.
 *
 * \param[in]  ctx    Selection context.
 * \param[in]  state  The current selection state.
 * \param[in]  id     The id to ask about, or NULL.
 * \param[out] may    Returns whether an id-keyed rule could apply.
 * \return CSS_OK on success or appropriate error otherwise.
 */
static css_error css_select__id_may_match(css_select_ctx *ctx,
		css_select_state *state, lwc_string *id, bool *may)
{
	struct css_hash_selection_requirments req;
	uint32_t i;

	*may = false;

	if (id == NULL)
		return CSS_OK;

	if (ctx == NULL) {
		*may = true;
		return CSS_OK;
	}

	req.qname = state->element;
	req.class = NULL;
	req.id = id;
	req.str = &ctx->str;
	req.media = state->media;
	req.unit_ctx = state->unit_ctx;
	req.node_bloom = state->node_data->bloom;

	for (i = 0; i < ctx->n_sheets; i++) {
		const css_stylesheet *s = ctx->sheets[i].sheet;
		css_error error;

		if (s == NULL || s->disabled)
			continue;

		error = css_select__id_may_match_sheet(s, &req, may);
		if (error != CSS_OK)
			return error;
		if (*may)
			break;
	}

	return CSS_OK;
}


/**
 * Get node_data for any node that we can reuse the style for.
 *
 * This is an optimisation to needing to perform selection for a node,
 * by sharing the style for a previous node.
 *
 * \param[in]  ctx                 Selection context.
 * \param[in]  node                Node we're selecting for.
 * \param[in]  state               The current selection state.
 * \param[out] sharable_node_data  Returns node_data or NULL.
 * \return CSS_OK on success or appropriate error otherwise.
 */
static css_error css_select_style__get_sharable_node_data(
		css_select_ctx *ctx, void *node, css_select_state *state,
		struct css_node_data **sharable_node_data)
{
	css_error error;
	enum share_candidate_type type = CANDIDATE_SIBLING;

	*sharable_node_data = NULL;

	/* TODO: move this test to caller? */
	if (state->id != NULL) {
		/* An id only prevents sharing if some rule is keyed by it.
		 * Scripts hand out ids as element names -- a Game of Life
		 * grid ids every cell `cell_x_y` -- and refusing outright
		 * made those pages the worst case for selection: 10141
		 * identical table cells, 10141 full cascades, 4.3 s of a
		 * 5.2 s re-box, where one cascade and 10140 shares would
		 * do. The sheets' own ids (#render, #panelSettings) still
		 * refuse, and so does an id that is only inert here because
		 * of `@media`. */
		bool may_match = true;

		error = css_select__id_may_match(ctx, state, state->id,
				&may_match);
		if (error != CSS_OK)
			return error;

		if (may_match) {
		css_share_stat[CSS_SHARE_NODE_ID]++;
#ifdef DEBUG_STYLE_SHARING
printf("      \t%s\tno share: node id (%s)\n", lwc_string_data(state->element.name), lwc_string_data(state->id));
#endif
			return CSS_OK;
		}
	}
	if (state->node_data->flags & CSS_NODE_FLAGS_HAS_INLINE_STYLE) {
		css_share_stat[CSS_SHARE_INLINE_STYLE]++;
#ifdef DEBUG_STYLE_SHARING
/* The %s had no argument at all upstream: with the trace enabled this
 * printed whatever was next on the stack, or crashed. */
printf("      \t%s\tno share: inline style\n", lwc_string_data(state->element.name));
#endif
		return CSS_OK;
	}

	while (true) {
		void *share_candidate_node;

		/* Get previous sibling with same element name */
		error = state->handler->named_generic_sibling_node(state->pw,
				node, &state->element, &share_candidate_node);
		if (error != CSS_OK) {
			return error;
		} else {
			if (share_candidate_node == NULL) {
				error = css_select_style__get_named_cousin(
						state, node,
						&share_candidate_node);
				if (error != CSS_OK) {
					return error;
				} else {
					if (share_candidate_node == NULL) {
						break;
					}
				}
				type = CANDIDATE_COUSIN;
			}
		}

		/* Check whether we can share the candidate node's
		 * style.  We already know the element names match,
		 * check that candidate node's ID and class won't
		 * prevent sharing. */
		error = css_select_style__get_sharable_node_data_for_candidate(
				ctx, state, share_candidate_node,
				type, sharable_node_data);
		if (error != CSS_OK) {
			return error;
		}

		if (*sharable_node_data != NULL) {
			/* Found style date we can share */
			break;
		}

		/* Can't share with this; look for another */
		node = share_candidate_node;
	}

	return CSS_OK;
}


/**
 * Finalise a selection state, releasing any resources it owns
 *
 * \param[in] state  The selection state to finalise.
 */
static void css_select__finalise_selection_state(
		css_select_ctx *ctx,
		css_select_state *state)
{
	uint32_t i;

	for (i = 0; i < CSS_PSEUDO_ELEMENT_COUNT; i++) {
		/* Return the entry buffer to the context for the next select
		 * (keeping the larger of the two), rather than freeing what
		 * the very next element will grow all over again. Entries own
		 * no references, so handing the raw buffer around is safe. */
		if (ctx != NULL && state->custom[i].alloc >
				ctx->env_cache_alloc[i]) {
			free(ctx->env_cache[i]);
			ctx->env_cache[i] = state->custom[i].entries;
			ctx->env_cache_alloc[i] = state->custom[i].alloc;
			state->custom[i].entries = NULL;
			state->custom[i].count = state->custom[i].alloc = 0;
			/* The hash index describes contents the next select
			 * will not have; it is rebuilt past the threshold
			 * anyway, so it is not worth parking. */
			free(state->custom[i].index);
			state->custom[i].index = NULL;
			state->custom[i].index_mask = 0;
		} else {
			css__custom_env_clear(&state->custom[i]);
		}
	}

	if (ctx != NULL && state->pending_alloc > ctx->pending_cache_alloc) {
		free(ctx->pending_cache);
		ctx->pending_cache = state->pending;
		ctx->pending_cache_alloc = state->pending_alloc;
	} else {
		free(state->pending);
	}
	state->pending = NULL;
	state->n_pending = state->pending_alloc = 0;

	if (ctx != NULL && state->logical_alloc > ctx->logical_cache_alloc) {
		free(ctx->logical_cache);
		ctx->logical_cache = state->logical;
		ctx->logical_cache_alloc = state->logical_alloc;
	} else {
		free(state->logical);
	}
	state->logical = NULL;
	state->n_logical = state->logical_alloc = 0;

	if (state->results != NULL) {
		css_select_results_destroy(state->results);
	}

	if (state->node_data != NULL) {
		css__destroy_node_data(state->node_data);
	}

	if (state->classes != NULL) {
		for (uint32_t i = 0; i < state->n_classes; i++) {
			lwc_string_unref(state->classes[i]);
		}
	}

	if (state->id != NULL) {
		lwc_string_unref(state->id);
	}

	if (state->element.ns != NULL) {
		lwc_string_unref(state->element.ns);
	}

	if (state->element.name != NULL){
		lwc_string_unref(state->element.name);
	}

	if (state->revert != NULL) {
		for (size_t i = 0; i < CSS_ORIGIN_AUTHOR; i++) {
			for (size_t j = 0; j < CSS_PSEUDO_ELEMENT_COUNT; j++) {
				if (state->revert[i].style[j] == NULL) {
					continue;
				}
				css_computed_style_destroy(
						state->revert[i].style[j]);
			}
		}

		/* Park it for the next select rather than freeing 25 KiB that
		 * the next element will ask for again. The styles are gone
		 * (destroyed above) and the prop_state array is scalar, so
		 * zeroing on the way in is all the reuse needs -- and a memset
		 * is what calloc was doing anyway, minus the allocator. */
		if (ctx != NULL && ctx->revert_cache == NULL) {
			ctx->revert_cache = state->revert;
		} else {
			free(state->revert);
		}
		state->revert = NULL;
	}
}


/**
 * Initialise a selection state.
 *
 * \param[in]  state         The selection state to initialise
 * \param[in]  node          The node we are selecting for.
 * \param[in]  parent        The node's parent node, or NULL.
 * \param[in]  media         The media specification we're selecting for.
 * \param[in]  unit_ctx  Unit conversion context.
 * \param[in]  handler       The client selection callback table.
 * \param[in]  pw            The client private data, passsed out to callbacks.
 * \return CSS_OK or appropriate error otherwise.
 */
static css_error css_select__initialise_selection_state(
		css_select_ctx *ctx,
		css_select_state *state,
		void *node,
		void *parent,
		const css_media *media,
		const css_unit_ctx *unit_ctx,
		css_select_handler *handler,
		void *pw)
{
	css_error error;
	bool match;
	uint32_t i;

	/* Set up the selection state */
	memset(state, 0, sizeof(*state));
	state->node = node;

	/* Borrow the context's custom-env entry buffers. Ownership moves to
	 * the state (the ctx slot is cleared), so an error path that finalises
	 * early cannot leave two owners; finalise hands them back. */
	if (ctx != NULL) {
		for (i = 0; i < CSS_PSEUDO_ELEMENT_COUNT; i++) {
			state->custom[i].entries = ctx->env_cache[i];
			state->custom[i].alloc = ctx->env_cache_alloc[i];
			ctx->env_cache[i] = NULL;
			ctx->env_cache_alloc[i] = 0;
		}
		state->pending = ctx->pending_cache;
		state->pending_alloc = ctx->pending_cache_alloc;
		ctx->pending_cache = NULL;
		ctx->pending_cache_alloc = 0;
		state->logical = ctx->logical_cache;
		state->logical_alloc = ctx->logical_cache_alloc;
		ctx->logical_cache = NULL;
		ctx->logical_cache_alloc = 0;
	}
	state->media = media;
	state->unit_ctx = unit_ctx;
	state->handler = handler;
	state->pw = pw;
	state->next_reject = state->reject_cache +
			(N_ELEMENTS(state->reject_cache) - 1);

	/* Allocate the result set */
	state->results = calloc(1, sizeof(css_select_results));
	if (state->results == NULL) {
		return CSS_NOMEM;
	}

	error = css__create_node_data(&state->node_data);
	if (error != CSS_OK) {
		goto failed;
	}

	error = css__get_parent_bloom(parent, handler, pw,
			&state->node_data->bloom);
	if (error != CSS_OK) {
		goto failed;
	}

	/* Get node's name */
	error = handler->node_name(pw, node, &state->element);
	if (error != CSS_OK){
		goto failed;
	}

	/* Get node's ID, if any */
	error = handler->node_id(pw, node, &state->id);
	if (error != CSS_OK){
		goto failed;
	}

	/* Get node's classes, if any */
	error = handler->node_classes(pw, node,
			&state->classes, &state->n_classes);
	if (error != CSS_OK){
		goto failed;
	}

	/* Node pseudo classes */
	error = handler->node_is_link(pw, node, &match);
	if (error != CSS_OK){
		goto failed;
	} else if (match) {
		state->node_data->flags |= CSS_NODE_FLAGS_PSEUDO_CLASS_LINK;
	}

	error = handler->node_is_visited(pw, node, &match);
	if (error != CSS_OK){
		goto failed;
	} else if (match) {
		state->node_data->flags |= CSS_NODE_FLAGS_PSEUDO_CLASS_VISITED;
	}

	error = handler->node_is_hover(pw, node, &match);
	if (error != CSS_OK){
		goto failed;
	} else if (match) {
		state->node_data->flags |= CSS_NODE_FLAGS_PSEUDO_CLASS_HOVER;
	}

	error = handler->node_is_active(pw, node, &match);
	if (error != CSS_OK){
		goto failed;
	} else if (match) {
		state->node_data->flags |= CSS_NODE_FLAGS_PSEUDO_CLASS_ACTIVE;
	}

	error = handler->node_is_focus(pw, node, &match);
	if (error != CSS_OK){
		goto failed;
	} else if (match) {
		state->node_data->flags |= CSS_NODE_FLAGS_PSEUDO_CLASS_FOCUS;
	}

	return CSS_OK;

failed:
	css_select__finalise_selection_state(ctx, state);
	return error;
}

static css_error css__select_revert_property_to_origin(
		css_select_state *select_state,
		prop_state *prop_state,
		css_origin origin,
		enum css_pseudo_element pseudo,
		enum css_properties_e property)
{
	css_error error;

	if (select_state->results->styles[pseudo] == NULL) {
		return CSS_OK;
	}

	/* No revert snapshots were taken for this selection, so there is no
	 * UA/USER value to go back to: reverting means the initial value.
	 *
	 * This is reachable even though css_select_style() only allocates
	 * `revert` when a sheet declared `uses_revert`. That flag is decided
	 * when the sheet is PARSED, while a `revert` can appear at SELECT
	 * time, out of a var() substitution: css__custom_resolve() parses the
	 * substituted text into a fresh style and the cascade then sees a
	 * FLAG_VALUE_REVERT the sheet never contained.
	 *
	 * Without the check this indexed off a NULL base. On a hosted OS that
	 * is an instant null-pointer trap; on ColibriOS the process image
	 * starts at address zero, so the read SUCCEEDS and returns a word of
	 * our own code as a css_computed_style *. Following it is what killed
	 * seznam.cz twice, with the same nonsense pointer (0x85001A1x) once
	 * as a style in css__copy_text_align() and once as an opcode in the
	 * cascade -- and css__custom_resolve() was on the stack both times. */
	if (select_state->revert == NULL) {
		return prop_dispatch[property].initial(select_state);
	}

	if (select_state->revert[origin].style[pseudo] == NULL) {
		return prop_dispatch[property].initial(select_state);
	}

	error = prop_dispatch[property].copy(
			select_state->revert[origin].style[pseudo],
			select_state->results->styles[pseudo]);
	if (error != CSS_OK) {
		return error;
	}

	*prop_state = select_state->revert[origin].props[property][pseudo];
	return CSS_OK;
}

static css_error css__select_revert_property(
		css_select_state *select_state,
		prop_state *prop_state,
		enum css_pseudo_element pseudo,
		enum css_properties_e property)
{
	css_error error;

	switch (prop_state->origin) {
	case CSS_ORIGIN_AUTHOR:
		error = css__select_revert_property_to_origin(
				select_state, prop_state, CSS_ORIGIN_USER,
				pseudo, property);
		if (error != CSS_OK) {
			return error;
		}
		if (prop_state->explicit_default != FLAG_VALUE_REVERT) {
			break;
		}
		/* Fall-through */
	case CSS_ORIGIN_USER:
		error = css__select_revert_property_to_origin(
				select_state, prop_state, CSS_ORIGIN_UA,
				pseudo, property);
		if (error != CSS_OK) {
			return error;
		}
		if (prop_state->explicit_default != FLAG_VALUE_REVERT) {
			break;
		}
		/* Fall-through */
	case CSS_ORIGIN_UA:
		prop_state->explicit_default = FLAG_VALUE_UNSET;
		break;
	}

	return CSS_OK;
}

/**
 * Select a style for the given node
 *
 * \param ctx             Selection context to use
 * \param node            Node to select style for
 * \param unit_ctx        Context for length unit conversions.
 * \param media           Currently active media specification
 * \param inline_style    Corresponding inline style for node, or NULL
 * \param handler         Dispatch table of handler functions
 * \param pw              Client-specific private data for handler functions
 * \param result          Pointer to location to receive result set
 * \return CSS_OK on success, appropriate error otherwise.
 *
 * In computing the style, no reference is made to the parent node's
 * style. Therefore, the resultant computed style is not ready for
 * immediate use, as some properties may be marked as inherited.
 * Use css_computed_style_compose() to obtain a fully computed style.
 *
 * This two-step approach to style computation is designed to allow
 * the client to store the partially computed style and efficiently
 * update the fully computed style for a node when layout changes.
 */
/******************************************************************************
 * CSS Animations: the resting keyframe				              *
 ******************************************************************************/

/**
 * Collect every @keyframes rule a rule list declares, recursing into
 * conditional group rules and imported sheets.
 */
static css_error css__keyframes_scan(css_select_ctx *ctx, const css_rule *rule)
{
	css_error error;

	for (; rule != NULL; rule = rule->next) {
		switch (rule->type) {
		case CSS_RULE_KEYFRAMES:
		{
			const css_rule_keyframes *kf =
					(const css_rule_keyframes *) rule;
			struct css_keyframes_entry *temp;

			if (kf->name == NULL)
				break;

			temp = realloc(ctx->keyframes,
					(ctx->n_keyframes + 1) *
					sizeof(*ctx->keyframes));
			if (temp == NULL)
				return CSS_NOMEM;

			ctx->keyframes = temp;
			ctx->keyframes[ctx->n_keyframes].name = kf->name;
			ctx->keyframes[ctx->n_keyframes].rule = kf;
			ctx->n_keyframes++;
		}
			break;

		case CSS_RULE_MEDIA:
			error = css__keyframes_scan(ctx,
				((const css_rule_media *) rule)->first_child);
			if (error != CSS_OK)
				return error;
			break;

		case CSS_RULE_SUPPORTS:
			error = css__keyframes_scan(ctx,
				((const css_rule_supports *) rule)->first_child);
			if (error != CSS_OK)
				return error;
			break;

		case CSS_RULE_IMPORT:
		{
			const css_rule_import *ri =
					(const css_rule_import *) rule;

			if (ri->sheet != NULL) {
				error = css__keyframes_scan(ctx,
						ri->sheet->rule_list);
				if (error != CSS_OK)
					return error;
			}
		}
			break;

		default:
			break;
		}
	}

	return CSS_OK;
}

/**
 * Rebuild the @keyframes index if a sheet has come or gone since it was made.
 */
static css_error css__keyframes_index(css_select_ctx *ctx)
{
	uint32_t i;
	css_error error;

	if (ctx->keyframes_valid)
		return CSS_OK;

	ctx->n_keyframes = 0;

	for (i = 0; i < ctx->n_sheets; i++) {
		error = css__keyframes_scan(ctx,
				ctx->sheets[i].sheet->rule_list);
		if (error != CSS_OK) {
			ctx->n_keyframes = 0;
			return error;
		}
	}

	ctx->keyframes_valid = true;

	return CSS_OK;
}

/**
 * Resolve an animation-name to the @keyframes rule that defines it.
 *
 * Later declarations win, so the index is searched backwards; the first
 * match whose enclosing @media still applies is the answer.
 */
static const css_rule_keyframes *css__keyframes_find(css_select_ctx *ctx,
		css_select_state *state, lwc_string *name)
{
	uint32_t i;

	for (i = ctx->n_keyframes; i > 0; i--) {
		const struct css_keyframes_entry *e = &ctx->keyframes[i - 1];
		bool match = false;

		if (lwc_string_isequal(e->name, name, &match) != lwc_error_ok ||
				match == false)
			continue;

		if (mq_rule_good_for_media(&e->rule->base, state->unit_ctx,
				state->media, &ctx->str) == false)
			continue;

		return e->rule;
	}

	return NULL;
}

/**
 * Which offset of an animation's keyframes the element comes to rest on.
 *
 * With no animator, an element is only ever seen in one of two states: the
 * one the animation starts from, or the one it is left in after it ends.
 *
 *   - A paused animation has never advanced, so it shows its start.
 *   - An infinite animation never reaches an end, so it shows its start too.
 *     That is also the least surprising thing to show for the spinners and
 *     pulses that make up most infinite animations.
 *   - Otherwise the animation has finished. Whether its end value survives
 *     is animation-fill-mode's business: `forwards` and `both` keep it,
 *     `none` and `backwards` drop it and the element shows the style it
 *     cascaded without the animation.
 *
 * Which end is which is animation-direction's, together with the parity of
 * the final iteration for the alternating values.
 *
 * \param applies  Cleared if the element rests on no keyframe at all.
 * \return the offset, as a fraction of one iteration.
 */
static css_fixed css__animation_rest_offset(
		const css_computed_animation_list *list, uint32_t n,
		bool *applies)
{
	uint8_t direction = css_computed_animation_direction_at(list, n);
	uint8_t fill = css_computed_animation_fill_mode_at(list, n);
	uint8_t play = css_computed_animation_play_state_at(list, n);
	css_fixed count = css_computed_animation_iteration_count_at(list, n);
	css_fixed whole, last;
	bool reversed;

	*applies = true;

	reversed = (direction == CSS_ANIM_DIRECTION_REVERSE ||
			direction == CSS_ANIM_DIRECTION_ALTERNATE_REVERSE);

	if (play == CSS_ANIM_PLAY_STATE_PAUSED || count < 0) {
		/* The start of the first iteration. */
		return reversed ? INTTOFIX(1) : 0;
	}

	if (fill != CSS_ANIM_FILL_MODE_FORWARDS &&
			fill != CSS_ANIM_FILL_MODE_BOTH) {
		*applies = false;
		return 0;
	}

	/* Zero iterations never run, so there is no end value to keep. */
	if (count == 0) {
		*applies = false;
		return 0;
	}

	/* Where the last iteration stops. An integer count runs to the end of
	 * an iteration; a fractional one stops part way through, and there is
	 * no interpolating here, so unless a keyframe sits exactly on that
	 * fraction the caller finds nothing to apply. */
	whole = INTTOFIX(FIXTOINT(count));
	last = (count > whole) ? (count - whole) : INTTOFIX(1);

	if (direction == CSS_ANIM_DIRECTION_ALTERNATE ||
			direction == CSS_ANIM_DIRECTION_ALTERNATE_REVERSE) {
		/* Index of the final iteration; even ones run in the
		 * direction the keyword names, odd ones run backwards. */
		int32_t final = FIXTOINT(count) -
				((count > whole) ? 0 : 1);

		if ((final & 1) != 0)
			reversed = !reversed;
	}

	return reversed ? (INTTOFIX(1) - last) : last;
}

/**
 * Apply the keyframe blocks sitting exactly on \a offset.
 *
 * Several blocks may name the same offset (`0%, 50% { }` and a later
 * `50% { }`); they are applied in source order, so the later wins the
 * properties they share, as the cascade within a keyframes rule requires.
 *
 * A keyframes rule with nothing at this offset applies nothing: a missing
 * 0%/100% block is the *implicit* keyframe, whose value is the element's own
 * cascaded style, which is exactly what leaving it alone gives.
 */
static css_error css__animation_apply_offset(const css_rule_keyframes *kf,
		css_fixed offset, css_select_state *state)
{
	const css_rule *rule;
	css_error error;

	for (rule = kf->first_child; rule != NULL; rule = rule->next) {
		const css_rule_keyframe *k = (const css_rule_keyframe *) rule;
		uint32_t i;
		bool hit = false;

		if (rule->type != CSS_RULE_KEYFRAME || k->style == NULL)
			continue;

		for (i = 0; i < k->n_offsets; i++) {
			if (k->offsets[i] == offset) {
				hit = true;
				break;
			}
		}

		if (hit == false)
			continue;

		error = cascade_style(k->style, state);
		if (error != CSS_OK)
			return error;
	}

	return CSS_OK;
}

/**
 * Apply the animations the element's cascaded style asks for.
 *
 * Runs after every sheet and the inline style, because in the CSS cascade
 * animations outrank all normal declarations -- an inline `opacity: 0` does
 * not survive an animation that ends opaque -- and lose to every important
 * one. Giving the declarations the author origin, the top specificity and a
 * cascade position past everything already applied produces exactly that
 * order in css__outranks(), with no new rank to teach it.
 */
static css_error css__select_apply_animations(css_select_ctx *ctx,
		css_select_state *state)
{
	uint32_t pseudo;
	css_error error;
	bool indexed = false;

	/* Keyframes are not selector-matched, so whatever the last matched
	 * chain left behind must not restrict them. */
	state->current_visited = false;

	for (pseudo = 0; pseudo < CSS_PSEUDO_ELEMENT_COUNT; pseudo++) {
		css_computed_style *style = state->results->styles[pseudo];
		const css_computed_animation_list *list;
		uint32_t count, i;

		if (style == NULL)
			continue;

		list = css_computed_animations(style);
		count = css_computed_animation_count(list);
		if (count == 0)
			continue;

		if (indexed == false) {
			error = css__keyframes_index(ctx);
			if (error != CSS_OK)
				return error;
			indexed = true;
		}

		state->current_pseudo = (css_pseudo_element) pseudo;
		state->computed = style;
		state->current_origin = CSS_ORIGIN_AUTHOR;
		state->current_specificity = UINT32_MAX;
		state->current_layer = CSS_LAYER_UNLAYERED;
		state->current_scoped = 0;

		for (i = 0; i < count; i++) {
			const css_rule_keyframes *kf;
			lwc_string *name;
			css_fixed offset;
			bool applies = false;

			name = css_computed_animation_name_at(list, i);
			if (name == NULL)
				continue;

			offset = css__animation_rest_offset(list, i, &applies);
			if (applies == false)
				continue;

			kf = css__keyframes_find(ctx, state, name);
			if (kf == NULL)
				continue;

			error = css__animation_apply_offset(kf, offset, state);
			if (error != CSS_OK)
				return error;
		}
	}

	return CSS_OK;
}

css_error css_select_style(css_select_ctx *ctx, void *node,
		const css_unit_ctx *unit_ctx,
		const css_media *media, const css_stylesheet *inline_style,
		css_select_handler *handler, void *pw,
		css_select_results **result)
{
	css_origin origin = CSS_ORIGIN_UA;
	uint32_t i, j, nhints;
	css_error error;
	css_select_state state;
	css_hint *hints = NULL;
	void *parent = NULL;
	struct css_node_data *share;
	uint64_t sel_prof_t;

/* Attribute the time since the previous boundary to \a phase and open the
 * next one. A client that assigns css_prof_note must assign css_prof_now
 * too (see include/libcss/select.h). */
#define SELECT_PROF_NOTE(phase) do {					\
		if (css_prof_note != NULL) {				\
			css_prof_note((phase), sel_prof_t);		\
			sel_prof_t = css_prof_now();			\
		}							\
	} while (0)

	if (ctx == NULL || node == NULL || result == NULL || handler == NULL ||
	    css__handler_version_ok(handler) == false)
		return CSS_BADPARM;

	sel_prof_t = (css_prof_now != NULL) ? css_prof_now() : 0;

	error = handler->parent_node(pw, node, &parent);
	if (error != CSS_OK)
		return error;

	error = css_select__initialise_selection_state(
			ctx, &state, node, parent, media, unit_ctx, handler,
			pw);
	if (error != CSS_OK)
		return error;

	/* Only worth asking when some sheet is actually scoped, or holds a
	 * `::part()` rule that wants to cross a boundary: the handler has to
	 * walk ancestors to answer, and the overwhelming majority of
	 * documents have no shadow trees at all. Or when the client says a
	 * shadow tree exists: one without a sheet of its own scopes nothing,
	 * yet the document's sheets must still stay out of it. */
	if ((ctx->n_scoped > 0 || ctx->n_part > 0 ||
			(ctx->shadow_armed != NULL && *ctx->shadow_armed != 0)) &&
			handler->handler_version >= CSS_SELECT_HANDLER_VERSION_2 &&
			handler->node_scope != NULL) {
		uint32_t scope = 0, host_scope = 0;
		uint32_t slot_scopes[CSS_MAX_SLOT_SCOPES];
		uint32_t n_slot_scopes = 0;
		uint32_t i;

		error = handler->node_scope(pw, node, &scope, &host_scope,
				slot_scopes, &n_slot_scopes);
		if (error != CSS_OK)
			goto cleanup;

		if (n_slot_scopes > CSS_MAX_SLOT_SCOPES)
			n_slot_scopes = CSS_MAX_SLOT_SCOPES;

		state.node_data->scope = scope;
		state.node_data->host_scope = host_scope;
		state.node_data->n_slot_scope = (uint8_t) n_slot_scopes;
		for (i = 0; i < n_slot_scopes; i++)
			state.node_data->slot_scope[i] = slot_scopes[i];
	}

	/* Custom properties are inherited, so selection needs the parent's
	 * environment. The client supplies the parent's computed style, which
	 * it has already composed by the time it asks for ours. */
	if (parent != NULL && handler->parent_style != NULL) {
		const css_computed_style *parent_style = NULL;

		error = handler->parent_style(pw, node, &parent_style);
		if (error != CSS_OK)
			goto cleanup;

		if (parent_style != NULL)
			state.parent_custom = parent_style->custom;
		state.parent_style = parent_style;
	}

	/* Fetch presentational hints */
	error = handler->node_presentational_hint(pw, node, &nhints, &hints);
	if (error != CSS_OK)
		goto cleanup;
	if (nhints > 0) {
		state.node_data->flags |= CSS_NODE_FLAGS_HAS_HINTS;
		state.node_data->hints_hash = css__hints_hash(hints, nhints);
	} else {
		state.node_data->hints_hash = 0;
	}

	if (inline_style != NULL) {
		state.node_data->flags |= CSS_NODE_FLAGS_HAS_INLINE_STYLE;
	}

	SELECT_PROF_NOTE(CSS_SELECT_PROF_INIT);

	/* Check if we can share another node's style */
	error = css_select_style__get_sharable_node_data(ctx, node, &state,
			&share);
	SELECT_PROF_NOTE(CSS_SELECT_PROF_SHARING);
	if (error != CSS_OK) {
		goto cleanup;
	} else if (share != NULL) {
		css_computed_style **styles = share->partial.styles;
		for (i = 0; i < CSS_PSEUDO_ELEMENT_COUNT; i++) {
			state.results->styles[i] =
					css__computed_style_ref(styles[i]);
		}
		/* This node ran no tests of its own, so it inherits the
		 * candidate's record of them -- otherwise the next sibling
		 * would read an empty record as "nothing to ask about". */
		adopt_attr_probes(&state, share);
		/* The structure dependence rides along for the same reason:
		 * a shared style depends on whatever the candidate's match
		 * consulted, and the embedder's cache invalidation reads
		 * this bit off every node it decides to spare. */
		state.node_data->flags |= share->flags &
				CSS_NODE_FLAGS__DEP_STRUCTURE_MASK;
		css_share_stat[CSS_SHARE_SHARED]++;
#ifdef DEBUG_STYLE_SHARING
		printf("style:\t%s\tSHARED!\n",
				lwc_string_data(state.element.name));
#endif
		goto complete;
	}
	css_share_stat[CSS_SHARE_SELECTED]++;
#ifdef DEBUG_STYLE_SHARING
	printf("style:\t%s\tSELECTED\n", lwc_string_data(state.element.name));
#endif

	/* Not sharing; need to select. */
	if (ctx->uses_revert ||
			(inline_style != NULL && inline_style->uses_revert)) {
		/* Need to track UA and USER origin styles for revert.
		 *
		 * Reused between selects, and only the style pointers are
		 * cleared. The props array is 25 KiB of the 25 KiB, and its
		 * contents are unreachable until an origin boundary fills it:
		 * css__select_revert_property_to_origin() reads
		 * revert[origin].props only after finding
		 * revert[origin].style[pseudo] non-NULL, and the memcpy that
		 * fills props is in the same block that sets that pointer. So
		 * zeroing props was work no reader could observe -- 25 KiB
		 * calloc'd, memset and freed per element, on any page whose
		 * sheets mention `revert` even once. weather.com's sheet
		 * mentions it four times. */
		if (ctx->revert_cache != NULL) {
			state.revert = ctx->revert_cache;
			ctx->revert_cache = NULL;
			for (i = 0; i < CSS_ORIGIN_AUTHOR; i++) {
				memset(state.revert[i].style, 0,
				       sizeof(state.revert[i].style));
			}
		} else {
			state.revert = calloc(CSS_ORIGIN_AUTHOR,
					sizeof(*state.revert));
		}
		if (state.revert == NULL) {
			error = CSS_NOMEM;
			goto cleanup;
		}
	}

	/* Base element style is guaranteed to exist
	 */
	error = css__computed_style_create(
			&state.results->styles[CSS_PSEUDO_ELEMENT_NONE]);
	if (error != CSS_OK) {
		goto cleanup;
	}

	/* Apply any hints */
	if (nhints > 0) {
		/* Ensure that the appropriate computed style exists */
		struct css_computed_style *computed_style =
				state.results->styles[CSS_PSEUDO_ELEMENT_NONE];
		state.computed = computed_style;

		for (i = 0; i < nhints; i++) {
			error = set_hint(&state, &hints[i]);
			if (error != CSS_OK)
				goto cleanup;
		}
	}

	/* Iterate through the top-level stylesheets, selecting styles
	 * from those which apply to our current media requirements and
	 * are not disabled */
	if (ctx->n_sheets > 0) {
		origin = ctx->sheets[0].origin;
	}
	for (i = 0; i < ctx->n_sheets; i++) {
		const css_select_sheet s = ctx->sheets[i];

		if (state.revert != NULL && s.origin != origin) {
			for (j = 0; j < CSS_PSEUDO_ELEMENT_COUNT; j++) {
				if (state.results->styles[j] == NULL) {
					continue;
				}
				error = css__computed_style_clone(
						state.results->styles[j],
						&state.revert[origin].style[j]);
				if (error != CSS_OK) {
					goto cleanup;
				}
				memcpy(state.revert[origin].props,
				       state.props, sizeof(state.props));
			}
			origin = s.origin;
		}

		/* Tree scope. Author sheets only see their own tree: a
		 * component's sheet must not reach the document, and the
		 * document's must not reach inside the component. UA and user
		 * sheets are exempt -- they style everything, and the default
		 * sheet reaching shadow content is not optional.
		 *
		 * host_scope is the shadow host's second scope, so that a
		 * component's own sheet still reaches the element hosting it,
		 * and slot_scope the slotted child's, so that the trees it is
		 * rendered through can style it with `::slotted()`. Zero means
		 * "none" for either and must not be read as a scope to match
		 * against, or every document sheet (scope 0) is admitted for
		 * every node and the boundary holds in one direction only.
		 *
		 * The two are checked independently: a component slotted into
		 * another component is a host and a slotted child at once. */
		state.part_only = false;
		state.slotted_only = false;
		state.host_only = false;
		/* Which walk the client's ancestor callbacks should answer with
		 * while this sheet is being matched. UA and user sheets are
		 * scope-blind, so they keep the sentinel. */
		css_select_active_scope = (s.origin == CSS_ORIGIN_AUTHOR) ?
				s.scope : CSS_SELECT_SCOPE_NONE;
		if (s.origin == CSS_ORIGIN_AUTHOR &&
				s.scope != state.node_data->scope &&
				state.node_data->host_scope != 0 &&
				s.scope == state.node_data->host_scope) {
			/* Admitted as the HOST of this sheet's tree, and on
			 * `:host` business only -- see host_only. */
			state.host_only = true;
		} else if (s.origin == CSS_ORIGIN_AUTHOR &&
				s.scope != state.node_data->scope) {
			if (css__node_is_slotted_into(state.node_data,
					s.scope)) {
				/* Admitted through the slot rather than as
				 * the host. */
				state.slotted_only = true;
			} else if (s.sheet->uses_part == false ||
					state.node_data->scope == 0) {
				/* `::part()` is the one thing that is meant
				 * to reach across the boundary: a component
				 * exposes an inner element by name and the
				 * tree above it styles that name. Only sheets
				 * that actually contain such a rule are
				 * reconsidered, and only their part rules are
				 * let through -- see match_selector_chain(). */
				continue;
			} else {
				state.part_only = true;
			}
		}

		/* Tree-context rank of this sheet RELATIVE to this node, in
		 * shadow-including tree order: the tree the node itself lives
		 * in is rank 1; the tree it is slotted into renders below
		 * that (2); the tree it hosts hangs below the slot (3); and a
		 * sheet admitted from a tree ABOVE the node's own -- a
		 * `::part()` styler -- is rank 0, outermost. Outer beats
		 * inner for normal declarations (CSS Cascade 5 6.2), inner
		 * for `!important` -- see css__wins_on_specificity().
		 *
		 * Judged against the node's scope, not against the document:
		 * a plain "document sheets are outer, scoped sheets inner"
		 * bool was indistinguishable for a host NESTED in another
		 * component's tree -- both its own sheet and the enclosing
		 * tree's are scoped -- so source order decided, the
		 * component's own `:host` sheet is always appended later,
		 * and it beat the enclosing tree's rule it should have lost
		 * to. On microsoft.com the carousel's
		 * `.carousel__indicators-container{position:var(...absolute)}`
		 * lost to store-container's own
		 * `:host{position:var(...,static)}` and the indicator strip
		 * took its own row instead of overlaying the controls row. */
		if (s.origin != CSS_ORIGIN_AUTHOR) {
			/* UA and user sheets are scope-blind; the rank never
			 * decides against them anyway, origin does. */
			state.current_scoped = 0;
		} else if (s.scope == state.node_data->scope) {
			state.current_scoped = 1;
		} else if (state.node_data->host_scope != 0 &&
				s.scope == state.node_data->host_scope) {
			state.current_scoped = 3;
		} else if (css__node_is_slotted_into(state.node_data,
				s.scope)) {
			state.current_scoped = 2;
		} else {
			/* Admitted for its `::part()` rules: a tree above. */
			state.current_scoped = 0;
		}

		if (mq__list_match(s.media, unit_ctx, media, &ctx->str) &&
				s.sheet->disabled == false) {
			error = select_from_sheet(ctx, s.sheet,
					s.origin, &state);
			if (error != CSS_OK)
				goto cleanup;
		}
	}

	css_select_active_scope = CSS_SELECT_SCOPE_NONE;

	/* Consider any inline style for the node */
	if (inline_style != NULL) {
		css_rule_selector *sel =
				(css_rule_selector *) inline_style->rule_list;

		/* Sanity check style */
		if (inline_style->rule_count != 1 ||
			inline_style->rule_list->type != CSS_RULE_SELECTOR ||
				inline_style->rule_list->items != 0) {
			error = CSS_INVALID;
			goto cleanup;
		}

		/* No bytecode if input was empty or wholly invalid */
		if (sel->style != NULL) {
			/* Inline style applies to base element only */
			state.current_pseudo = CSS_PSEUDO_ELEMENT_NONE;
			state.computed = state.results->styles[
					CSS_PSEUDO_ELEMENT_NONE];

			/* An inline style outranks every author rule of its
			 * own tree, whatever its specificity -- important
			 * against important too. It lives in the node's own
			 * tree context (1), like the document's sheets: at 0
			 * the context test, which runs before specificity,
			 * inverted for `!important` and handed the win to any
			 * sheet's `!important` (`style="display:none
			 * !important"` lost to `[hidden]{display:block
			 * !important}`). */
			state.current_origin = CSS_ORIGIN_AUTHOR;
			state.current_specificity = UINT32_MAX;
			state.current_layer = CSS_LAYER_UNLAYERED;
			state.current_scoped = 1;
			state.current_visited = false;

			error = cascade_style(sel->style, &state);
			if (error != CSS_OK)
				goto cleanup;
		}
	}

	SELECT_PROF_NOTE(CSS_SELECT_PROF_MATCH);

	/* Animations sit above every normal declaration in the cascade, so
	 * they go on after the sheets and the inline style. */
	error = css__select_apply_animations(ctx, &state);
	if (error != CSS_OK)
		goto cleanup;

	/* The element's custom properties are now complete, so the
	 * declarations that were waiting on them can be substituted and
	 * applied at the position in the cascade they held. */
	error = css__select_finalise_custom(&state);
	if (error != CSS_OK)
		goto cleanup;

	SELECT_PROF_NOTE(CSS_SELECT_PROF_CUSTOM);

	if (state.n_pending > 0) {
		error = css__select_resolve_pending(&state);
		if (error != CSS_OK)
			goto cleanup;
	}

	/* Every declaration is in, including the ones var() held back, so
	 * the element's writing-mode and direction are final: the
	 * flow-relative declarations can now find their physical side. */
	if (state.n_logical > 0) {
		error = css__select_resolve_logical(&state);
		if (error != CSS_OK)
			goto cleanup;
	}

	SELECT_PROF_NOTE(CSS_SELECT_PROF_PENDING);

	/* Fix up any remaining unset properties. */

	/* Base element */
	state.current_pseudo = CSS_PSEUDO_ELEMENT_NONE;
	state.computed = state.results->styles[CSS_PSEUDO_ELEMENT_NONE];
	for (i = 0; i < CSS_N_PROPERTIES; i++) {
		prop_state *prop = &state.props[i][CSS_PSEUDO_ELEMENT_NONE];

		if (prop->explicit_default == FLAG_VALUE_REVERT) {
			error = css__select_revert_property(&state, prop,
					CSS_PSEUDO_ELEMENT_NONE, i);
			if (error != CSS_OK) {
				goto cleanup;
			}
		}

		if (prop->explicit_default == FLAG_VALUE_UNSET) {
			if (prop_dispatch[i].inherited == true) {
				prop->explicit_default = FLAG_VALUE_INHERIT;
			} else {
				prop->explicit_default = FLAG_VALUE_INITIAL;
			}
		}

		/* If the property is still unset or it's set to inherit
		 * and we're the root element, then set it to its initial
		 * value. */
		if (prop->explicit_default == FLAG_VALUE_INITIAL ||
				prop->set == false ||
				(parent == NULL &&
				prop->explicit_default == FLAG_VALUE_INHERIT)) {
			error = set_initial(&state, i,
					CSS_PSEUDO_ELEMENT_NONE, parent);
			if (error != CSS_OK)
				goto cleanup;
		}
	}

	/* Pseudo elements, if any */
	for (j = CSS_PSEUDO_ELEMENT_NONE + 1; j < CSS_PSEUDO_ELEMENT_COUNT; j++) {
		state.current_pseudo = j;
		state.computed = state.results->styles[j];

		/* Skip non-existent pseudo elements */
		if (state.computed == NULL)
			continue;

		for (i = 0; i < CSS_N_PROPERTIES; i++) {
			prop_state *prop = &state.props[i][j];

			if (prop->explicit_default == FLAG_VALUE_REVERT) {
				error = css__select_revert_property(&state,
						prop, j, i);
				if (error != CSS_OK) {
					goto cleanup;
				}
			}

			if (prop->explicit_default == FLAG_VALUE_UNSET) {
				if (prop_dispatch[i].inherited == true) {
					prop->explicit_default = FLAG_VALUE_INHERIT;
				} else {
					prop->explicit_default = FLAG_VALUE_INITIAL;
				}
			}

			/* If the property is still unset then set it
			 * to its initial value. */
			if (prop->explicit_default == FLAG_VALUE_INITIAL ||
					prop->set == false) {
				error = set_initial(&state, i, j, parent);
				if (error != CSS_OK)
					goto cleanup;
			}
		}
	}

	/* If this is the root element, then we must ensure that all
	 * length values are absolute, display and float are correctly
	 * computed, and the default border-{top,right,bottom,left}-color
	 * is set to the computed value of color. */
	if (parent == NULL) {
		/* Only compute absolute values for the base element */
		error = css__compute_absolute_values(NULL,
				state.results->styles[CSS_PSEUDO_ELEMENT_NONE],
				unit_ctx);
		if (error != CSS_OK)
			goto cleanup;
	}

	SELECT_PROF_NOTE(CSS_SELECT_PROF_FIXUP);

	/* translate / rotate / scale go onto the transform list now that
	 * every property is final (CSS Transforms 2 section 6). */
	error = css__select_compose_transform(&state);
	if (error != CSS_OK)
		goto cleanup;

	/* Intern the partial computed styles */
	for (j = CSS_PSEUDO_ELEMENT_NONE; j < CSS_PSEUDO_ELEMENT_COUNT; j++) {
		/* Skip non-existent pseudo elements */
		if (state.results->styles[j] == NULL)
			continue;

		error = css__arena_intern_style(&state.results->styles[j]);
		if (error != CSS_OK) {
			goto cleanup;
		}
	}

	SELECT_PROF_NOTE(CSS_SELECT_PROF_INTERN);

complete:
	error = css__set_node_data(node, &state, handler, pw);
	if (error != CSS_OK) {
		goto cleanup;
	}

	/* Steal the results from the selection state, so they don't get
	 * freed when the selection state is finalised */
	*result = state.results;
	state.results = NULL;

	error = CSS_OK;

cleanup:
	/* An error inside the sheet loop leaves the per-sheet walk hint set;
	 * nothing outside matching may see it. */
	css_select_active_scope = CSS_SELECT_SCOPE_NONE;
	css_select__finalise_selection_state(ctx, &state);

	SELECT_PROF_NOTE(CSS_SELECT_PROF_FINISH);
#undef SELECT_PROF_NOTE

	return error;
}

/**
 * Destroy a selection result set
 *
 * \param results  Result set to destroy
 * \return CSS_OK on success, appropriate error otherwise
 */
css_error css_select_results_destroy(css_select_results *results)
{
	uint32_t i;

	if (results == NULL)
		return CSS_BADPARM;

	for (i = 0; i < CSS_PSEUDO_ELEMENT_COUNT; i++) {
		if (results->styles[i] != NULL)
			css_computed_style_destroy(results->styles[i]);
	}

	free(results);

	return CSS_OK;
}

/**
 * Clone a selection result set, sharing its computed styles
 *
 * The computed styles are interned and reference counted, so a clone is a
 * fresh result block holding a new reference to each of the same styles --
 * cheap, and safe for the two owners to destroy independently. This is what
 * lets a caller keep a result set cached while handing copies out to code
 * that owns and frees what it is given.
 *
 * \param results  Result set to clone
 * \param clone    Pointer to location to receive the clone
 * \return CSS_OK on success, appropriate error otherwise
 */
css_error css_select_results_clone(const css_select_results *results,
		css_select_results **clone)
{
	css_select_results *copy;
	uint32_t i;

	if (results == NULL || clone == NULL)
		return CSS_BADPARM;

	copy = malloc(sizeof(css_select_results));
	if (copy == NULL)
		return CSS_NOMEM;

	for (i = 0; i < CSS_PSEUDO_ELEMENT_COUNT; i++) {
		/* Every style in a result set has been through
		 * css__arena_intern_style(), so its count is at least one and
		 * taking a reference is the whole of the copy. */
		copy->styles[i] = css__computed_style_ref(results->styles[i]);
	}

	*clone = copy;

	return CSS_OK;
}

/**
 * Search a selection context for defined font faces
 *
 * \param ctx          Selection context
 * \param media        Currently active media spec
 * \param unit_ctx     Current unit conversion context.
 * \param font_family  Font family to search for
 * \param result       Pointer to location to receive result
 * \return CSS_OK on success, appropriate error otherwise.
 */
static css_error select_font_faces(css_select_ctx *ctx,
		const css_media *media,
		const css_unit_ctx *unit_ctx,
		lwc_string *font_family,
		css_select_font_faces_results **result)
{
	uint32_t i;
	css_error error;
	css_select_font_faces_state state;
	uint32_t n_font_faces;

	if (ctx == NULL || result == NULL)
		return CSS_BADPARM;

	memset(&state, 0, sizeof(css_select_font_faces_state));
	state.font_family = font_family;
	state.media = media;
	state.unit_ctx = unit_ctx;

	/* Iterate through the top-level stylesheets, selecting font-faces
	 * from those which apply to our current media requirements and
	 * are not disabled */
	for (i = 0; i < ctx->n_sheets; i++) {
		const css_select_sheet s = ctx->sheets[i];

		if (mq__list_match(s.media, unit_ctx, media, &ctx->str) &&
				s.sheet->disabled == false) {
			error = select_font_faces_from_sheet(s.sheet,
					s.origin, &state, &ctx->str);
			if (error != CSS_OK)
				goto cleanup;
		}
	}

	n_font_faces = state.ua_font_faces.count +
			state.user_font_faces.count +
			state.author_font_faces.count;


	if (n_font_faces > 0) {
		/* We found some matching faces.  Make a results structure with
		 * the font faces in priority order. */
		css_select_font_faces_results *results;

		results = malloc(sizeof(css_select_font_faces_results));
		if (results == NULL) {
			error = CSS_NOMEM;
			goto cleanup;
		}

		results->font_faces = malloc(
				n_font_faces * sizeof(css_font_face *));
		if (results->font_faces == NULL) {
			free(results);
			error = CSS_NOMEM;
			goto cleanup;
		}

		results->n_font_faces = n_font_faces;

		i = 0;
		if (state.ua_font_faces.count != 0) {
			memcpy(results->font_faces,
					state.ua_font_faces.font_faces,
					sizeof(css_font_face *) *
						state.ua_font_faces.count);

			i += state.ua_font_faces.count;
		}

		if (state.user_font_faces.count != 0) {
			memcpy(results->font_faces + i,
					state.user_font_faces.font_faces,
					sizeof(css_font_face *) *
						state.user_font_faces.count);
			i += state.user_font_faces.count;
		}

		if (state.author_font_faces.count != 0) {
			memcpy(results->font_faces + i,
					state.author_font_faces.font_faces,
					sizeof(css_font_face *) *
						state.author_font_faces.count);
		}

		*result = results;
	}

	error = CSS_OK;

cleanup:
	if (state.ua_font_faces.count != 0)
		free(state.ua_font_faces.font_faces);

	if (state.user_font_faces.count != 0)
		free(state.user_font_faces.font_faces);

	if (state.author_font_faces.count != 0)
		free(state.author_font_faces.font_faces);

	return error;
}

/**
 * Destroy a font-face result set
 *
 * \param results  Result set to destroy
 * \return CSS_OK on success, appropriate error otherwise
 */
/* exported interface documented in libcss/select.h */
css_error css_select_font_faces(css_select_ctx *ctx,
		const css_media *media,
		const css_unit_ctx *unit_ctx,
		lwc_string *font_family,
		css_select_font_faces_results **result)
{
	if (font_family == NULL)
		return CSS_BADPARM;

	return select_font_faces(ctx, media, unit_ctx, font_family, result);
}

/* exported interface documented in libcss/select.h */
css_error css_select_font_faces_all(css_select_ctx *ctx,
		const css_media *media,
		const css_unit_ctx *unit_ctx,
		css_select_font_faces_results **result)
{
	return select_font_faces(ctx, media, unit_ctx, NULL, result);
}

css_error css_select_font_faces_results_destroy(
		css_select_font_faces_results *results)
{
	if (results == NULL)
		return CSS_BADPARM;

	if (results->font_faces != NULL) {
		/* Don't destroy the individual css_font_faces, they're owned
		   by their respective sheets */
		free(results->font_faces);
	}

	free(results);

	return CSS_OK;
}

/******************************************************************************
 * Selection engine internals below here                                      *
 ******************************************************************************/


css_error set_hint(css_select_state *state, css_hint *hint)
{
	uint32_t prop = hint->prop;
	prop_state *existing = &state->props[prop][CSS_PSEUDO_ELEMENT_NONE];
	css_error error;

	/* Hint defined -- set it in the result */
	error = prop_dispatch[prop].set_from_hint(hint, state->computed);
	if (error != CSS_OK)
		return error;

	/* Keep selection state in sync with reality */
	existing->set = 1;
	existing->specificity = 0;
	existing->origin = CSS_ORIGIN_AUTHOR;
	existing->important = 0;
	/* A presentational hint ranks below EVERY author declaration, so it has
	 * to sit in the lowest cascade layer -- `layered`, not unlayered.
	 * Leaving it unlayered (the memset default) put the hint in the highest
	 * layer of its origin, so `<svg width="32px" height="32px">` beat
	 * tomshardware.com's `@layer tw-utilities{.size-1\.5{width:6px}}` and
	 * the locale dropdown's caret was drawn 32px instead of 6px. */
	existing->layer = CSS_LAYER_HINT;
	/* Same reasoning one level up the sorting order: the tree context is
	 * compared before the layer, so a hint left in the outer context would
	 * beat a shadow tree's own declarations outright. Put it in the
	 * innermost context instead, where the layer test still sinks it. */
	existing->scoped = 3;
	existing->explicit_default = (hint->status == 0) ?
			FLAG_VALUE_INHERIT : FLAG_VALUE__NONE;

	return CSS_OK;
}

css_error set_initial(css_select_state *state,
		uint32_t prop, css_pseudo_element pseudo,
		void *parent)
{
	css_error error;

	/* Do nothing if this property is inherited (the default state
	 * of a clean computed style is for everything to be set to inherit)
	 *
	 * If the node is tree root and we're dealing with the base element,
	 * everything should be defaulted.
	 */
	if (state->props[prop][pseudo].explicit_default == FLAG_VALUE_INITIAL ||
			prop_dispatch[prop].inherited == false ||
			(pseudo == CSS_PSEUDO_ELEMENT_NONE && parent == NULL)) {
		error = prop_dispatch[prop].initial(state);
		if (error != CSS_OK)
			return error;
	}

	return CSS_OK;
}

#define IMPORT_STACK_SIZE 256

css_error select_from_sheet(css_select_ctx *ctx, const css_stylesheet *sheet,
		css_origin origin, css_select_state *state)
{
	const css_stylesheet *s = sheet;
	const css_rule *rule = s->rule_list;
	uint32_t sp = 0;
	const css_rule *import_stack[IMPORT_STACK_SIZE];

	do {
		/* Find first non-charset rule, if we're at the list head */
		if (rule == s->rule_list) {
			while (rule != NULL && rule->type == CSS_RULE_CHARSET)
				rule = rule->next;
		}

		if (rule != NULL && rule->type == CSS_RULE_IMPORT) {
			/* Current rule is an import */
			const css_rule_import *import =
					(const css_rule_import *) rule;

			if (import->sheet != NULL &&
					mq__list_match(import->media,
							state->unit_ctx,
							state->media,
							&ctx->str)) {
				/* It's applicable, so process it */
				if (sp >= IMPORT_STACK_SIZE)
					return CSS_NOMEM;

				import_stack[sp++] = rule;

				s = import->sheet;
				rule = s->rule_list;
			} else {
				/* Not applicable; skip over it */
				rule = rule->next;
			}
		} else {
			/* Gone past import rules in this sheet */
			css_error error;

			/* Process this sheet */
			state->sheet = s;
			state->current_origin = origin;

			error = match_selectors_in_sheet(ctx, s, state);
			if (error != CSS_OK)
				return error;

			/* Find next sheet to process */
			if (sp > 0) {
				sp--;
				rule = import_stack[sp]->next;
				s = import_stack[sp]->parent;
			} else {
				s = NULL;
			}
		}
	} while (s != NULL);

	return CSS_OK;
}

static css_error _select_font_face_from_rule(
		const css_rule_font_face *rule, css_origin origin,
		css_select_font_faces_state *state,
		const css_select_strings *str)
{
	if (mq_rule_good_for_media((const css_rule *) rule,
			state->unit_ctx, state->media, str)) {
		bool correct_family = false;

		if (state->font_family == NULL) {
			/* Collecting every face the sheets declare, not the
			 * ones for one family: see css_select_font_faces_all(),
			 * which a client uses to learn up front which families
			 * a document could load a font for. */
			correct_family = true;
		} else if (lwc_string_caseless_isequal(
				rule->font_face->font_family,
				state->font_family,
				&correct_family) != lwc_error_ok) {
			correct_family = false;
		}

		if (correct_family) {
			css_select_font_faces_list *faces = NULL;
			const css_font_face **new_faces;
			uint32_t index;
			size_t new_size;

			switch (origin) {
				case CSS_ORIGIN_UA:
					faces = &state->ua_font_faces;
					break;
				case CSS_ORIGIN_USER:
					faces = &state->user_font_faces;
					break;
				case CSS_ORIGIN_AUTHOR:
					faces = &state->author_font_faces;
					break;
			}

			index = faces->count++;
			new_size = faces->count * sizeof(css_font_face *);

			new_faces = realloc(faces->font_faces, new_size);
			if (new_faces == NULL) {
				return CSS_NOMEM;
			}
			faces->font_faces = new_faces;

			faces->font_faces[index] = rule->font_face;
		}
	}

	return CSS_OK;
}

/**
 * Walk a rule list for @font-face rules, descending into conditional groups.
 *
 * @font-face is not only a top-level rule: a variable-font bundle is served
 * inside `@supports (font-variation-settings: normal)`, and a print sheet
 * inside `@media print`, so a walk that only looked at the top level would
 * miss the faces of most modern font services. Whether a nested rule applies
 * is decided by _select_font_face_from_rule(), which walks the rule's own
 * ancestors -- so descending here cannot let a `@media print` face through.
 *
 * \a depth bounds the recursion; conditional groups nest, and a generated
 * sheet can nest them absurdly.
 */
static css_error select_font_faces_from_rules(
		const css_rule *rule,
		css_origin origin,
		css_select_font_faces_state *state,
		const css_select_strings *str,
		unsigned depth)
{
	css_error error;

	if (depth > 16)
		return CSS_OK;

	for (; rule != NULL; rule = rule->next) {
		const css_rule *child = NULL;

		switch ((css_rule_type) rule->type) {
		case CSS_RULE_FONT_FACE:
			error = _select_font_face_from_rule(
					(const css_rule_font_face *) rule,
					origin, state, str);
			if (error != CSS_OK)
				return error;
			break;

		case CSS_RULE_MEDIA:
			child = ((const css_rule_media *) rule)->first_child;
			break;

		case CSS_RULE_SUPPORTS:
			child = ((const css_rule_supports *) rule)->first_child;
			break;

		case CSS_RULE_IMPORT:
		{
			const css_rule_import *import =
					(const css_rule_import *) rule;

			if (import->sheet != NULL &&
					mq__list_match(import->media,
							state->unit_ctx,
							state->media,
							str)) {
				child = import->sheet->rule_list;
			}
			break;
		}

		default:
			break;
		}

		if (child != NULL) {
			error = select_font_faces_from_rules(child, origin,
					state, str, depth + 1);
			if (error != CSS_OK)
				return error;
		}
	}

	return CSS_OK;
}

static css_error select_font_faces_from_sheet(
		const css_stylesheet *sheet,
		css_origin origin,
		css_select_font_faces_state *state,
		const css_select_strings *str)
{
	return select_font_faces_from_rules(sheet->rule_list, origin,
			state, str, 0);
}

#undef IMPORT_STACK_SIZE

static inline bool _selectors_pending(const css_selector **node,
		const css_selector **id, const css_selector ***classes,
		uint32_t n_classes, const css_selector **univ,
		const css_selector ***attrs, uint32_t n_attrs)
{
	bool pending = false;
	uint32_t i;

	pending |= *node != NULL;
	pending |= *id != NULL;
	pending |= *univ != NULL;

	if (classes != NULL && n_classes > 0) {
		for (i = 0; i < n_classes; i++)
			pending |= *(classes[i]) != NULL;
	}

	if (attrs != NULL && n_attrs > 0) {
		for (i = 0; i < n_attrs; i++)
			pending |= *(attrs[i]) != NULL;
	}

	return pending;
}

static inline bool _selector_less_specific(const css_selector *ref,
		const css_selector *cand)
{
	bool result = true;

	if (cand == NULL)
		return false;

	if (ref == NULL)
		return true;

	/* Sort by cascade rank: layer first, then specificity */
	if (css__selector_rank(cand) < css__selector_rank(ref)) {
		result = true;
	} else if (css__selector_rank(ref) < css__selector_rank(cand)) {
		result = false;
	} else {
		/* Then by rule index -- earliest wins */
		if (cand->rule->index < ref->rule->index)
			result = true;
		else
			result = false;
	}

	return result;
}

static const css_selector *_selector_next(const css_selector **node,
		const css_selector **id, const css_selector ***classes,
		uint32_t n_classes, const css_selector **univ,
		const css_selector ***attrs, uint32_t n_attrs,
		css_select_rule_source *src)
{
	const css_selector *ret = NULL;

	if (_selector_less_specific(ret, *node)) {
		ret = *node;
		src->source = CSS_SELECT_RULE_SRC_ELEMENT;
	}

	if (_selector_less_specific(ret, *id)) {
		ret = *id;
		src->source = CSS_SELECT_RULE_SRC_ID;
	}

	if (_selector_less_specific(ret, *univ)) {
		ret = *univ;
		src->source = CSS_SELECT_RULE_SRC_UNIVERSAL;
	}

	if (classes != NULL && n_classes > 0) {
		uint32_t i;

		for (i = 0; i < n_classes; i++) {
			if (_selector_less_specific(ret, *(classes[i]))) {
				ret = *(classes[i]);
				src->source = CSS_SELECT_RULE_SRC_CLASS;
				src->class = i;
			}
		}
	}

	if (attrs != NULL && n_attrs > 0) {
		uint32_t i;

		for (i = 0; i < n_attrs; i++) {
			if (_selector_less_specific(ret, *(attrs[i]))) {
				ret = *(attrs[i]);
				src->source = CSS_SELECT_RULE_SRC_ATTR;
				src->attr = i;
			}
		}
	}

	return ret;
}

css_error match_selectors_in_sheet(css_select_ctx *ctx,
		const css_stylesheet *sheet, css_select_state *state)
{
	static const css_selector *empty_selector = NULL;
	const uint32_t n_classes = state->n_classes;
	uint32_t i = 0;
	const css_selector *last_selector = NULL;
	/* Selectors already matched among those sharing the current cascade
	 * rank and rule, see the dedup in the loop below. */
	const css_selector *tie_seen[16];
	uint32_t tie_n = 0;
	const css_selector **node_selectors = &empty_selector;
	css_selector_hash_iterator node_iterator;
	const css_selector **id_selectors = &empty_selector;
	css_selector_hash_iterator id_iterator;
	const css_selector ***class_selectors = NULL;
	/* Every element visits every sheet, so this array was one malloc/free
	 * pair per element per stylesheet -- on a page with twenty sheets, the
	 * single largest allocation site in selection. Elements carry a handful
	 * of classes at most, so the common case fits a stack buffer and the
	 * heap is only touched by the rare wide one. */
	const css_selector **class_selectors_stack[8];
	css_selector_hash_iterator class_iterator;
	const css_selector **univ_selectors = &empty_selector;
	css_selector_hash_iterator univ_iterator;
	/* Attribute-keyed chains, one per name the node's gate admitted; the
	 * rest point at the empty selector and cost one NULL test a round.
	 * Same stack-first policy as the class array. */
	const uint32_t n_attrs =
			css__selector_hash_n_attr_keys(sheet->selectors);
	const css_selector ***attr_selectors = NULL;
	const css_selector **attr_selectors_stack[16];
	css_selector_hash_iterator attr_iterator;
	css_select_rule_source src = { CSS_SELECT_RULE_SRC_ELEMENT, 0, 0 };
	struct css_hash_selection_requirments req;
	css_error error;

	/* Set up general selector chain requirments */
	req.media = state->media;
	req.unit_ctx = state->unit_ctx;
	req.node_bloom = state->node_data->bloom;
	req.str = &ctx->str;

	/* Find hash chain that applies to current node */
	req.qname = state->element;
	error = css__selector_hash_find(sheet->selectors,
			&req, &node_iterator,
			&node_selectors);
	if (error != CSS_OK)
		goto cleanup;

	if (state->classes != NULL && n_classes > 0) {
		/* Find hash chains for node classes */
		if (n_classes <= (sizeof(class_selectors_stack) /
				sizeof(class_selectors_stack[0]))) {
			class_selectors = class_selectors_stack;
		} else {
			class_selectors = malloc(
					n_classes * sizeof(css_selector **));
			if (class_selectors == NULL) {
				error = CSS_NOMEM;
				goto cleanup;
			}
		}

		for (i = 0; i < n_classes; i++) {
			req.class = state->classes[i];
			error = css__selector_hash_find_by_class(
					sheet->selectors, &req,
					&class_iterator, &class_selectors[i]);
			if (error != CSS_OK)
				goto cleanup;
		}
	}

	if (state->id != NULL) {
		/* Find hash chain for node ID */
		req.id = state->id;
		error = css__selector_hash_find_by_id(sheet->selectors,
				&req, &id_iterator, &id_selectors);
		if (error != CSS_OK)
			goto cleanup;
	}

	/* Find hash chain for universal selector */
	error = css__selector_hash_find_universal(sheet->selectors, &req,
			&univ_iterator, &univ_selectors);
	if (error != CSS_OK)
		goto cleanup;

	if (n_attrs > 0) {
		/* Gate each attribute-keyed chain on one presence test: a
		 * subject that demands `[name]` cannot match a node without
		 * it, whatever else the rule says. The NO is recorded in the
		 * sharing ledger in place of the per-rule probes it saved. */
		uint32_t a;

		if (n_attrs <= (sizeof(attr_selectors_stack) /
				sizeof(attr_selectors_stack[0]))) {
			attr_selectors = attr_selectors_stack;
		} else {
			attr_selectors = malloc(
					n_attrs * sizeof(css_selector **));
			if (attr_selectors == NULL) {
				error = CSS_NOMEM;
				goto cleanup;
			}
		}

		for (a = 0; a < n_attrs; a++) {
			lwc_string *name = css__selector_hash_attr_key(
					sheet->selectors, a);
			css_qname qname;
			bool present = false;

			attr_selectors[a] = &empty_selector;

			qname.ns = NULL;
			qname.name = name;
			error = state->handler->node_has_attribute(state->pw,
					state->node, &qname, &present);
			if (error != CSS_OK)
				goto cleanup;

			if (present == false) {
				record_attr_gate_absent(state, name);
				continue;
			}

			error = css__selector_hash_find_by_attr(
					sheet->selectors, a, &req,
					&attr_iterator, &attr_selectors[a]);
			if (error != CSS_OK)
				goto cleanup;
		}
	}

	/* Process matching selectors, if any */
	while (_selectors_pending(node_selectors, id_selectors,
			class_selectors, n_classes, univ_selectors,
			attr_selectors, n_attrs)) {
		const css_selector *selector;

		/* Selectors must be matched in ascending order of specificity
		 * and rule index. (c.f. css__outranks_existing())
		 *
		 * Pick the least specific/earliest occurring selector.
		 */
		selector = _selector_next(node_selectors, id_selectors,
				class_selectors, n_classes, univ_selectors,
				attr_selectors, n_attrs, &src);

		/* We know there are selectors pending, so should have a
		 * selector here */
		assert(selector != NULL);

		/* A selector filed under several class chains (an `:is()`
		 * of classes, hash.c) is offered once per class the node
		 * carries. The copies share rank and rule index, so they come
		 * out inside one run of equal (rank, rule) -- but not always
		 * back to back: another selector of the same rule can sit
		 * between them (`:is(.a,.b), :is(.c,.d)` on class="a c b").
		 * Remember what the run has matched so far. */
		if (selector == last_selector)
			goto advance;
		if (last_selector == NULL ||
				selector->rule != last_selector->rule ||
				css__selector_rank(selector) !=
				css__selector_rank(last_selector)) {
			tie_n = 0;	/* a new run */
		} else {
			uint32_t t;

			for (t = 0; t < tie_n; t++) {
				if (tie_seen[t] == selector)
					break;
			}
			if (t < tie_n)
				goto advance;
		}
		if (tie_n < sizeof(tie_seen) / sizeof(tie_seen[0]))
			tie_seen[tie_n++] = selector;
		last_selector = selector;

		switch (src.source) {
		case CSS_SELECT_RULE_SRC_ELEMENT:
			css_cand_stat_element++;
			css_cand_src = 1;
			break;
		case CSS_SELECT_RULE_SRC_CLASS:
			css_cand_stat_class++;
			css_cand_src = 2;
			break;
		case CSS_SELECT_RULE_SRC_ID:
			css_cand_stat_id++;
			css_cand_src = 3;
			break;
		case CSS_SELECT_RULE_SRC_UNIVERSAL:
			css_cand_stat_universal++;
			css_cand_src = 4;
			break;
		case CSS_SELECT_RULE_SRC_ATTR:
			css_cand_stat_attr++;
			css_cand_src = 5;
			break;
		}

		/* Match and handle the selector chain */
		error = match_selector_chain(ctx, selector, state);
		css_cand_src = 0;
		if (error != CSS_OK)
			goto cleanup;

		/* Advance to next selector in whichever chain we extracted
		 * the processed selector from. */
advance:
		switch (src.source) {
		case CSS_SELECT_RULE_SRC_ELEMENT:
			error = node_iterator(&req, node_selectors,
					&node_selectors);
			break;

		case CSS_SELECT_RULE_SRC_ID:
			error = id_iterator(&req, id_selectors,
					&id_selectors);
			break;

		case CSS_SELECT_RULE_SRC_UNIVERSAL:
			error = univ_iterator(&req, univ_selectors,
					&univ_selectors);
			break;

		case CSS_SELECT_RULE_SRC_CLASS:
			req.class = state->classes[src.class];
			error = class_iterator(&req, class_selectors[src.class],
					&class_selectors[src.class]);
			break;

		case CSS_SELECT_RULE_SRC_ATTR:
			error = attr_iterator(&req, attr_selectors[src.attr],
					&attr_selectors[src.attr]);
			break;
		}

		if (error != CSS_OK)
			goto cleanup;
	}

	error = CSS_OK;
cleanup:
	if (attr_selectors != NULL && attr_selectors != attr_selectors_stack)
		free(attr_selectors);
	if (class_selectors != NULL && class_selectors != class_selectors_stack)
		free(class_selectors);

	return error;
}

static void update_reject_cache(css_select_state *state,
		css_combinator comb, const css_selector *s)
{
	const css_selector_detail *detail = &s->data;
	const css_selector_detail *next_detail = NULL;

	/* A slotted node's ancestor chain depends on which sheet is asking
	 * (light for the document's, flat for the component's), so a
	 * rejection learned under one walk must not answer for the other. */
	if (state->node_data->n_slot_scope != 0)
		return;

	if (detail->next)
		next_detail = detail + 1;

	if (state->next_reject < state->reject_cache ||
			comb != CSS_COMBINATOR_ANCESTOR ||
			next_detail == NULL ||
			next_detail->next != 0 ||
			(next_detail->type != CSS_SELECTOR_CLASS &&
			 next_detail->type != CSS_SELECTOR_ID))
		return;

	/* Insert */
	state->next_reject->type = next_detail->type;
	state->next_reject->value = next_detail->qname.name;
	state->next_reject--;
}

/**
 * Match the part of a chain above \a s, given that \a s itself has already
 * matched \a node.
 *
 * The descendant and general-sibling combinators are the only ones with a
 * choice of candidate: for each of them, several nodes may satisfy the
 * combinator's own selector, and only one of them may let the REST of the
 * chain match. This used to walk the chain in a flat loop that committed to
 * the nearest candidate and gave up if what followed failed -- so
 * `#a ~ div div + div > div` was rejected on a tree it matches, because the
 * nearest `div` ancestor was taken for the third compound and the `~ #a`
 * beyond it then had nowhere to go. Recursing lets the failure come back and
 * ask for the next candidate, which is what the selector actually means.
 *
 * Child and adjacent-sibling combinators still have exactly one candidate, so
 * a failure past them ends the attempt rather than looping.
 *
 * \param ctx          Selection context
 * \param s            Selector whose combinator is to be matched
 * \param node         Node \a s matched
 * \param state        Selection state
 * \param may_optimise Whether the chain so far permits the reject cache
 * \param is_head      Whether \a s is the subject end of the chain
 * \param match        Updated with the result
 * \return CSS_OK on success, appropriate error otherwise
 */
static css_error match_chain_tail(css_select_ctx *ctx,
		const css_selector *s, void *node, css_select_state *state,
		bool may_optimise, bool is_head, bool *match)
{
	bool named, backtracks;
	void *from = node;
	css_error error;

	*match = false;

	/* A `:has()` argument records its relation to the element under test
	 * on the chain's leftmost selector: that one carries a combinator code
	 * but no `combinator` link, and match_has() applies it itself. Reading
	 * the code alone walks off the end of the chain. */
	if (s->data.comb == CSS_COMBINATOR_NONE || s->combinator == NULL) {
		*match = true;
		return CSS_OK;
	}

	named = (s->combinator->data.qname.name != ctx->str.universal);
	backtracks = (s->data.comb == CSS_COMBINATOR_ANCESTOR ||
		      s->data.comb == CSS_COMBINATOR_GENERIC_SIBLING);

	/* Backtracking is only informative when a LATER candidate can offer
	 * something the first one could not. The first candidate is the
	 * nearest one, and for the descendant combinator every further
	 * candidate sits above it -- so any assignment of the rest of the
	 * chain that works from a further candidate works verbatim from the
	 * nearest one, *unless* some relation is anchored at the candidate
	 * itself and looks somewhere ancestry does not cover (its parent, its
	 * siblings). That anchor is exactly the candidate's own combinator,
	 * s->combinator->data.comb. So:
	 *
	 *   descendant candidates: monotone iff the next link is another
	 *     descendant (or the chain ends there); `>`, `+`, `~`, `::part()`
	 *     anchored at the candidate genuinely differ per candidate.
	 *   general-sibling candidates: all share parent and ancestors, and
	 *     their preceding-sibling sets nest, so only `+` (and `::part()`)
	 *     anchored at the candidate can distinguish them.
	 *
	 * When the tail is monotone, the first failure is conclusive and the
	 * loop below stops instead of exploring: this is what keeps
	 * `div div div div` -- fusion-c3282b54.css has dozens of such rules --
	 * linear instead of choose(depth, links). Before this test, matching
	 * that sheet made ~45000 named_ancestor_node() calls per element
	 * (hosttools/hasperf.exe counts them), which is where abcnews.com's
	 * 431-second CSS phase went: the callbacks run through libdom on the
	 * device. The acid3 chain `#a ~ div div + div > div` that motivated
	 * backtracking still backtracks -- its `+` and `>` links are anchored
	 * at candidates of the loops that feed them. */
	if (backtracks) {
		css_combinator lcomb = s->combinator->data.comb;

		if (s->data.comb == CSS_COMBINATOR_ANCESTOR)
			backtracks = (lcomb != CSS_COMBINATOR_ANCESTOR &&
				      lcomb != CSS_COMBINATOR_NONE);
		else
			backtracks = (lcomb == CSS_COMBINATOR_SIBLING ||
				      lcomb == CSS_COMBINATOR_PART);
	}

	may_optimise &= (s->data.comb == CSS_COMBINATOR_ANCESTOR ||
			 s->data.comb == CSS_COMBINATOR_PARENT);

	for (;;) {
		bool rejected_by_cache = false;
		void *next_node = NULL;

		/* Both matchers step before they test, so handing back the
		 * candidate that just failed asks for the one after it. */
		if (named) {
			error = match_named_combinator(ctx, s->data.comb,
					s->combinator, state, from, &next_node);
		} else {
			error = match_universal_combinator(ctx, s->data.comb,
					s->combinator, state, from,
					may_optimise, &rejected_by_cache,
					&next_node);
		}
		if (error != CSS_OK)
			return error;

		if (next_node == NULL) {
			/* Only the first link of the chain, and only on the
			 * first attempt, says anything about the node being
			 * selected for. */
			if (named == false && may_optimise && is_head &&
					from == node &&
					rejected_by_cache == false) {
				update_reject_cache(state, s->data.comb,
						s->combinator);
			}
			return CSS_OK;
		}

		error = match_chain_tail(ctx, s->combinator, next_node, state,
				may_optimise, false, match);
		if (error != CSS_OK || *match)
			return error;

		if (backtracks == false)
			return CSS_OK;

		from = next_node;
	}
}

css_error match_selector_chain(css_select_ctx *ctx,
		const css_selector *selector, css_select_state *state)
{
	void *node = state->node;
	const css_selector_detail *detail = &selector->data;
	bool match = false;
	css_pseudo_element pseudo;
	css_error error;

#ifdef DEBUG_CHAIN_MATCHING
	fprintf(stderr, "matching: ");
	dump_chain(selector);
	fprintf(stderr, "\n");
#endif

	/* A sheet from another tree is here on `::part()` business only. */
	if (state->part_only && selector->data.comb != CSS_COMBINATOR_PART)
		return CSS_OK;

	/* ...and one from the tree this node is SLOTTED into is here on
	 * `::slotted()` business only: the subject compound must carry the
	 * rewrite's `:-ns-slotted` marker. Without this every ordinary rule
	 * of a component's sheet was eligible on its slotted children --
	 * ibm.com's `:host(c4d-link-list-item) span{align-self:center}`
	 * (rewritten `[data-ns-shadow] span`) dragged each news headline's
	 * slotted arrow icon into the middle of the row, where Chrome keeps
	 * it at flex-start. */
	/* ...and one from the tree this node HOSTS is here on `:host`
	 * business only, by the same rule and for the same reason: a
	 * component's ordinary rules describe the inside of its shadow tree,
	 * and the host is outside it. This is what stops a 626KB Carbon
	 * bundle being matched in full against the element that hosts it --
	 * 5381 callbacks for one `<c4d-link-list-item>` on ibm.com, against
	 * ~70 for a plain element -- and it is also what Chrome does. */
	if (state->host_only) {
		const css_selector_detail *d = &selector->data;
		bool marked = false;

		while (true) {
			if (d->type == CSS_SELECTOR_PSEUDO_CLASS &&
					d->qname.name == ctx->str.ns_host) {
				marked = true;
				break;
			}
			if (d->next == 0)
				break;
			d++;
		}
		if (marked == false)
			return CSS_OK;
	}

	if (state->slotted_only) {
		const css_selector_detail *d = &selector->data;
		bool marked = false;

		while (true) {
			if (d->type == CSS_SELECTOR_PSEUDO_CLASS &&
					d->qname.name == ctx->str.ns_slotted) {
				marked = true;
				break;
			}
			if (d->next == 0)
				break;
			d++;
		}
		if (marked == false)
			return CSS_OK;
	}

	/* Fresh chain: nothing has asked about `:visited` yet. */
	state->current_visited = false;

	/* Match the details of the first selector in the chain.
	 *
	 * Note that pseudo elements will only appear as details of
	 * the first selector in the chain, as the parser will reject
	 * any selector chains containing pseudo elements anywhere
	 * else.
	 */
	/* Structural dependence discovered in the SUBJECT compound is held
	 * here per chain and only committed once the chain has earned it --
	 * a saturated node bloom "considers" universal-subject positionals
	 * (`.x > :nth-child(...)`) for every element of the document, and
	 * committing on mere consultation tainted every node and turned the
	 * embedder's structural invalidation into a no-op. */
	state->pending_structure = CSS_NODE_FLAGS_NONE;
	state->subject_pos_blocked = false;

	error = match_details(ctx, node, detail, state, &match, &pseudo);	if (error != CSS_OK)
		return error;

	/* Details don't match, so reject selector chain */
	if (match == false) {
		if (state->subject_pos_blocked) {
			/* NEAR-MISS: only positional answers stood between
			 * this chain and a match, so a sibling edit could
			 * flip it -- but only if the rest of the chain holds.
			 * Probe the tail purely for that verdict. */
			bool tail = false;

			error = match_chain_tail(ctx, selector, node, state,
					true, true, &tail);
			if (error != CSS_OK)
				return error;
			if (tail && state->node_data != NULL)
				state->node_data->flags |=
						state->pending_structure;
		}
		return CSS_OK;
	}

	error = match_chain_tail(ctx, selector, node, state, true, true,
			&match);	if (error != CSS_OK || match == false)
		return error;

	/* The whole chain matched: the subject's positional consults were
	 * real dependence, not bloom noise. */
	if (state->node_data != NULL)
		state->node_data->flags |= state->pending_structure;


	/* If we got here, then the entire selector chain matched, so cascade */
	state->current_specificity = selector->specificity;
	state->current_layer = selector->data.layer;

	/* Ensure that the appropriate computed style exists */
	if (state->results->styles[pseudo] == NULL) {
		error = css__computed_style_create(
				&state->results->styles[pseudo]);
		if (error != CSS_OK)
			return error;
	}

	state->current_pseudo = pseudo;
	state->computed = state->results->styles[pseudo];

	return cascade_style(((css_rule_selector *) selector->rule)->style,
			state);
}

/**
 * Does a selector chain match \a node, taking it as the subject?
 *
 * This is match_selector_chain() as a predicate: no cascade, and no reject
 * cache, which belongs to the node actually being selected for rather than to
 * whatever node an `:is()` argument is being tried against.
 *
 * \param ctx       Selection context
 * \param selector  Subject end of the chain to match
 * \param state     Selection state
 * \param subject   Node to match the chain's subject against
 * \param match     Updated with the result
 * \return CSS_OK on success, appropriate error otherwise
 */
static css_error match_selector_chain_at(css_select_ctx *ctx,
		const css_selector *selector, css_select_state *state,
		void *subject, bool *match)
{
	const css_selector *s = selector;
	void *node = subject;
	css_pseudo_element pseudo = CSS_PSEUDO_ELEMENT_NONE;
	css_error error;

	*match = false;

	/* The element name of the subject. In an ordinary chain the hash
	 * bucket has already established this, so match_details() skips the
	 * first detail; here there is no bucket and it must be tested. */
	if (s->data.qname.name != ctx->str.universal) {
		bool name_match = false;

		error = state->handler->node_has_name(state->pw, node,
				&s->data.qname, &name_match);
		if (error != CSS_OK)
			return error;

		if (name_match == false)
			return CSS_OK;
	}

	error = match_details(ctx, node, &s->data, state, match, &pseudo);
	if (error != CSS_OK || *match == false)
		return error;

	/* A pseudo element cannot be the subject of a match */
	if (pseudo != CSS_PSEUDO_ELEMENT_NONE) {
		*match = false;
		return CSS_OK;
	}

	/* may_optimise false: the reject cache belongs to the node being
	 * selected for, not to whatever an :is() argument is tried against. */
	return match_chain_tail(ctx, s, node, state, false, false, match);
}


/**
 * Does any alternative in an `:is()` / `:where()` argument match \a node?
 */
css_error match_selector_list(css_select_ctx *ctx, void *node,
		const css_selector_list *list, css_select_state *state,
		bool *match)
{
	uint32_t i;

	*match = false;

	if (list == NULL)
		return CSS_OK;

	for (i = 0; i < list->n_selectors; i++) {
		css_error error;

		error = match_selector_chain_at(ctx, list->selectors[i],
				state, node, match);
		if (error != CSS_OK)
			return error;

		if (*match)
			return CSS_OK;
	}

	return CSS_OK;
}


/**
 * How far below the subject a `:has(<descendant>)` walk will go.
 *
 * The walk recurses, so this is what keeps a pathological document off the
 * stack. Real documents nest an order of magnitude less deeply than this.
 */
#define HAS_MAX_DEPTH 128

/**
 * Does any element in \a node's subtree match \a selector?
 */
static css_error match_has_descendant(css_select_ctx *ctx, void *node,
		const css_selector *selector, css_select_state *state,
		unsigned depth, bool *match)
{
	void *child = NULL;
	css_error error;

	error = state->handler->node_first_child(state->pw, node, &child);
	if (error != CSS_OK)
		return error;

	while (child != NULL) {
		void *next = NULL;

		error = match_selector_chain_at(ctx, selector, state, child,
				match);
		if (error != CSS_OK || *match)
			return error;

		if (depth + 1 < HAS_MAX_DEPTH) {
			error = match_has_descendant(ctx, child, selector,
					state, depth + 1, match);
			if (error != CSS_OK || *match)
				return error;
		}

		error = state->handler->node_next_sibling(state->pw, child,
				&next);
		if (error != CSS_OK)
			return error;

		child = next;
	}

	return CSS_OK;
}

/**
 * Does \a node have something matching a `:has()` argument?
 *
 * Each alternative is a <relative-selector>: it is matched with a node OTHER
 * than the one under test as its subject, and the combinator recorded on its
 * leftmost link says which nodes are eligible -- descendants by default, else
 * children (`>`), the next sibling (`+`) or any following sibling (`~`).
 *
 * One deliberate over-match: an alternative that is itself a chain, as in
 * `:has(.a .b)`, is matched at each candidate without checking that the rest
 * of the chain also stays inside \a node, so `.a` may be found above it. The
 * scoped reading needs the chain walk to know where it started, and no real
 * sheet distinguishes the two.
 */
css_error match_has(css_select_ctx *ctx, void *node,
		const css_selector_list *list, css_select_state *state,
		bool *match)
{
	uint32_t i;

	*match = false;

	if (list == NULL)
		return CSS_OK;

	/* Looking forwards is what `:has()` is, and the callbacks for it
	 * arrived with handler version 3: an older client simply never
	 * matches, exactly as it did before `:has()` was implemented. */
	if (state->handler->handler_version < CSS_SELECT_HANDLER_VERSION_3 ||
			state->handler->node_first_child == NULL ||
			state->handler->node_next_sibling == NULL)
		return CSS_OK;


	for (i = 0; i < list->n_selectors; i++) {
		const css_selector *sel = list->selectors[i];
		const css_selector *first = sel;
		void *n = NULL;
		css_error error;

		while (first->combinator != NULL)
			first = first->combinator;

		switch (first->data.comb) {
		case CSS_COMBINATOR_PARENT:
			/* `:has(> X)`: children only.
			 *
			 * ...but only when X is a single compound. In
			 * `:has(> a > b)` the SUBJECT is `b`, a grandchild,
			 * while the child-only loop below can only offer
			 * children as the subject -- so such an argument
			 * matched nothing at all, whatever the tree. Fall
			 * back to the descendant walk, which finds the
			 * subject wherever it is and lets the chain's own
			 * links check the shape above it. That drops the
			 * "the top of the chain is a CHILD of this node"
			 * half of the relation, which is the same
			 * over-match this function already documents for
			 * `:has(.a .b)`. */
			if (first != sel) {
				error = match_has_descendant(ctx, node, sel,
						state, 0, match);
				if (error != CSS_OK || *match)
					return error;
				break;
			}
			error = state->handler->node_first_child(state->pw,
					node, &n);
			if (error != CSS_OK)
				return error;

			while (n != NULL) {
				void *next = NULL;

				error = match_selector_chain_at(ctx, sel,
						state, n, match);
				if (error != CSS_OK || *match)
					return error;

				error = state->handler->node_next_sibling(
						state->pw, n, &next);
				if (error != CSS_OK)
					return error;

				n = next;
			}
			break;

		case CSS_COMBINATOR_SIBLING:
			/* `:has(+ X)`: the next sibling, and only it. The
			 * answer is a property of the sibling range, so the
			 * dependence is recorded like any sibling hop --
			 * held for a subject, immediate for a tail node.
			 * (Descendant-direction `:has()` records nothing:
			 * the embedder's invalidation never looks down --
			 * the documented gap.) */
			note_structure_dep(state, node,
					CSS_NODE_FLAGS_DEP_SIB);
			error = state->handler->node_next_sibling(state->pw,
					node, &n);
			if (error != CSS_OK)
				return error;

			if (n != NULL) {
				error = match_selector_chain_at(ctx, sel,
						state, n, match);
				if (error != CSS_OK || *match)
					return error;
			}
			break;

		case CSS_COMBINATOR_GENERIC_SIBLING:
			/* `:has(~ X)`: any following sibling */
			note_structure_dep(state, node,
					CSS_NODE_FLAGS_DEP_SIB);
			error = state->handler->node_next_sibling(state->pw,
					node, &n);
			if (error != CSS_OK)
				return error;

			while (n != NULL) {
				void *next = NULL;

				error = match_selector_chain_at(ctx, sel,
						state, n, match);
				if (error != CSS_OK || *match)
					return error;

				error = state->handler->node_next_sibling(
						state->pw, n, &next);
				if (error != CSS_OK)
					return error;

				n = next;
			}
			break;

		default:
			/* No combinator: any descendant */
			error = match_has_descendant(ctx, node, sel, state,
					0, match);
			if (error != CSS_OK || *match)
				return error;
			break;
		}

		if (*match)
			return CSS_OK;
	}

	return CSS_OK;
}


css_error match_named_combinator(css_select_ctx *ctx, css_combinator type,
		const css_selector *selector, css_select_state *state,
		void *node, void **next_node)
{
	const css_selector_detail *detail = &selector->data;
	void *n = node;
	css_error error;

	do {
		bool match = false;

		/* Find candidate node */
		switch (type) {
		case CSS_COMBINATOR_ANCESTOR:
			error = state->handler->named_ancestor_node(state->pw,
					n, &selector->data.qname, &n);
			if (error != CSS_OK)
				return error;
			break;
		case CSS_COMBINATOR_PARENT:
			error = state->handler->named_parent_node(state->pw,
					n, &selector->data.qname, &n);
			if (error != CSS_OK)
				return error;
			break;
		case CSS_COMBINATOR_SIBLING:
			error = state->handler->named_sibling_node(state->pw,
					n, &selector->data.qname, &n);
			if (error != CSS_OK)
				return error;
			if (state->node_data != NULL)
				state->node_data->flags |=
						CSS_NODE_FLAGS_DEP_SIB;
			if (node == state->node) {
				state->node_data->flags |=
						CSS_NODE_FLAGS_TAINT_SIBLING;
			}
			break;
		case CSS_COMBINATOR_GENERIC_SIBLING:
			error = state->handler->named_generic_sibling_node(
					state->pw, n, &selector->data.qname,
					&n);
			if (error != CSS_OK)
				return error;
			if (state->node_data != NULL)
				state->node_data->flags |=
						CSS_NODE_FLAGS_DEP_SIB;
			if (node == state->node) {
				state->node_data->flags |=
						CSS_NODE_FLAGS_TAINT_SIBLING;
			}
		case CSS_COMBINATOR_PART:
			if (type == CSS_COMBINATOR_PART) {
				bool name_match = false;

				if (css__handler_has_part(state->handler) ==
						false) {
					n = NULL;
					break;
				}

				error = state->handler->node_shadow_host(
						state->pw, n, &n);
				if (error != CSS_OK)
					return error;

				/* The named traversals check the name as they
				 * search; there is nothing to search here, so
				 * the host is tested directly. */
				if (n != NULL) {
					error = state->handler->node_has_name(
							state->pw, n,
							&selector->data.qname,
							&name_match);
					if (error != CSS_OK)
						return error;

					if (name_match == false)
						n = NULL;
				}
			}
			break;
		case CSS_COMBINATOR_NONE:
			break;
		}

		if (n != NULL) {
			/* Match its details */
			error = match_details(ctx, n, detail, state,
					&match, NULL);
			if (error != CSS_OK)
				return error;

			/* If we found a match, use it */
			if (match == true)
				break;

			/* For parent, sibling and part selectors, only one
			 * node is ever valid. Thus, if we failed to match,
			 * give up. */
			if (type == CSS_COMBINATOR_PARENT ||
					type == CSS_COMBINATOR_SIBLING ||
					type == CSS_COMBINATOR_PART)
				n = NULL;
		}
	} while (n != NULL);

	*next_node = n;

	return CSS_OK;
}

static inline void add_node_flags(const void *node,
		const css_select_state *state, css_node_flags flags)
{
	/* If the node in question is the node we're selecting for then its
	 * style has been tainted by particular rules that affect whether the
	 * node's style can be shared.  We don't care whether the rule matched
	 * or not, just that such a rule has been considered. */
	if (node == state->node) {
		state->node_data->flags |= flags;
	}
}

/**
 * Record structural dependence of the SUBJECT's match, classed by which
 * edits can flip it (CSS_NODE_FLAGS_DEP_*). A consult on the subject
 * itself is HELD in pending_structure until the chain earns it (tail
 * verified or near-miss probed -- see match_selector_chain); a consult on
 * a tail node commits at once, since the walk that reached it has already
 * verified the chain up to there. add_node_flags() cannot carry any of
 * this: it drops everything asked of non-subject nodes, and
 * `li:first-child span` depends on li's position while only span is the
 * subject.
 */
static inline void note_structure_dep(css_select_state *state,
		const void *node, css_node_flags dep)
{
	if (node == state->node) {
		state->pending_structure |= dep;
	} else if (state->node_data != NULL) {
		state->node_data->flags |= dep;
	}
}

/**
 * node_count_siblings, with the dependence recorded per the note above.
 * Every caller is answering a positional pseudo-class, and every such
 * answer changes when the asked node's siblings are edited.
 */
/**
 * Drop whatever the positional cache holds if it is about another node.
 */
static inline void pos_cache_for(css_select_state *state, void *node)
{
	if (state->pos_node != node) {
		state->pos_node = node;
		state->pos_valid = 0;
	}
}

/**
 * node_is_root(), asked at most once per node per selection.
 */
static css_error select_node_is_root(css_select_state *state, void *node,
		bool *match)
{
	pos_cache_for(state, node);

	if ((state->pos_valid & 1) == 0) {
		bool is_root = false;
		css_error error = state->handler->node_is_root(state->pw,
				node, &is_root);

		if (error != CSS_OK)
			return error;

		state->pos_is_root = is_root;
		state->pos_valid |= 1;
	}

	*match = state->pos_is_root;

	return CSS_OK;
}

static css_error count_siblings_structural(css_select_state *state,
		void *node, bool same_name, bool after, int32_t *count,
		css_node_flags dep)
{
	unsigned int i = (same_name ? 1u : 0u) | (after ? 2u : 0u);

	note_structure_dep(state, node, dep);

	pos_cache_for(state, node);

	if ((state->pos_valid & (2u << i)) == 0) {
		int32_t n = 0;
		css_error error = state->handler->node_count_siblings(
				state->pw, node, same_name, after, &n);

		if (error != CSS_OK)
			return error;

		state->pos_siblings[i] = n;
		state->pos_valid |= (uint8_t) (2u << i);
	}

	*count = state->pos_siblings[i];

	return CSS_OK;
}

/**
 * Evaluate one recorded attribute test against a node.
 *
 * The same switch match_detail() runs, reached from the sharing check instead
 * of from a selector chain: what a candidate's records buy is the ability to
 * ask THIS node the same questions.
 *
 * \param[in]  probe  The recorded test.
 * \param[in]  state  Selection state (for the handler and its pw).
 * \param[in]  node   Node to ask.
 * \param[out] match  Returns the answer, negation applied.
 * \return CSS_OK on success, appropriate error otherwise.
 */
static css_error css_select__attr_probe_ask(
		const struct css_node_attr_probe *probe,
		css_select_state *state, void *node, bool *match)
{
	css_qname qname;
	css_error error;

	qname.ns = NULL;
	qname.name = probe->name;

	*match = false;

	switch ((css_selector_type) probe->type) {
	case CSS_SELECTOR_ATTRIBUTE:
		error = state->handler->node_has_attribute(state->pw, node,
				&qname, match);
		break;
	case CSS_SELECTOR_ATTRIBUTE_EQUAL:
		error = state->handler->node_has_attribute_equal(state->pw,
				node, &qname, probe->value, match);
		break;
	case CSS_SELECTOR_ATTRIBUTE_DASHMATCH:
		error = state->handler->node_has_attribute_dashmatch(state->pw,
				node, &qname, probe->value, match);
		break;
	case CSS_SELECTOR_ATTRIBUTE_INCLUDES:
		error = state->handler->node_has_attribute_includes(state->pw,
				node, &qname, probe->value, match);
		break;
	case CSS_SELECTOR_ATTRIBUTE_PREFIX:
		error = state->handler->node_has_attribute_prefix(state->pw,
				node, &qname, probe->value, match);
		break;
	case CSS_SELECTOR_ATTRIBUTE_SUFFIX:
		error = state->handler->node_has_attribute_suffix(state->pw,
				node, &qname, probe->value, match);
		break;
	case CSS_SELECTOR_ATTRIBUTE_SUBSTRING:
		error = state->handler->node_has_attribute_substring(state->pw,
				node, &qname, probe->value, match);
		break;
	default:
		/* Not a recordable kind; the recorder never stores one. */
		return CSS_BADPARM;
	}

	if (error == CSS_OK && probe->negate != 0)
		*match = !*match;

	return error;
}

/**
 * Remember one attribute test the subject node answered.
 *
 * Only the subject's own tests are recorded (an ancestor's say nothing about
 * whether two siblings are interchangeable). A test on an attribute the node
 * does not carry answers false whatever its value pattern, so those are kept
 * by NAME only, once each -- which is what makes an ad-blocking sheet's 62
 * `*[src*=...]` rules cost one slot instead of sixty-two. Tests on attributes
 * the node does carry are kept exactly, duplicates folded. Anything that
 * cannot be recorded -- a namespaced name, or more than there is room for --
 * marks the node opaque so sharing refuses it the way it used to refuse every
 * attribute-tested node.
 *
 * \param[in] node    The node the test was evaluated against.
 * \param[in] state   Selection state.
 * \param[in] detail  The selector detail holding the test.
 * \param[in] answer  Its answer for this node, negation NOT yet applied.
 */
/**
 * Can this pseudo-class be re-asked of a sharing candidate?
 *
 * Two ways it can, and the distinction is the whole point:
 *
 *  - PSEUDO_PROBE_IMPLIED: the answer for a candidate implies the answer for
 *    the node. A sharing candidate is a PREVIOUS SIBLING of the same element
 *    name, so a candidate that is not the first child has an earlier sibling,
 *    and so does everything after it. "Candidate said false" therefore means
 *    "node says false" with no work at all -- and false is the common answer,
 *    which is exactly the case that used to be thrown away.
 *  - PSEUDO_PROBE_ASK: the answer is a property of the node that the handler
 *    can simply be asked again. Cheap ones only: `:lang` walks ancestors,
 *    the form states are one call.
 *
 * Everything else -- `:nth-child` and friends, `:target`, `:dir`, client
 * states -- is PSEUDO_PROBE_NONE and still taints, as before.
 */
static enum pseudo_probe_kind pseudo_probe_kind(const css_select_ctx *ctx,
		lwc_string *name)
{
	if (name == ctx->str.first_child || name == ctx->str.only_child ||
	    name == ctx->str.first_of_type || name == ctx->str.only_of_type)
		return PSEUDO_PROBE_IMPLIED;

	if (name == ctx->str.lang || name == ctx->str.empty ||
	    name == ctx->str.enabled || name == ctx->str.disabled ||
	    name == ctx->str.checked ||
	    name == ctx->str.last_child || name == ctx->str.last_of_type ||
	    name == ctx->str.nth_child || name == ctx->str.nth_last_child ||
	    name == ctx->str.nth_of_type || name == ctx->str.nth_last_of_type)
		return PSEUDO_PROBE_ASK;

	/* The UI-state family: one `node_is_state` question the client answers
	 * from the node in front of it, so a candidate can be asked it back.
	 *
	 * `:defined` is the one that pays for the rest. A design system built
	 * out of custom elements ships `x-foo:not(:defined){opacity:0}` -- the
	 * rule that hides a component until its script lands -- and files it
	 * under a UNIVERSAL subject, so every element of the document is asked
	 * and, before this, pseudo-tainted by the asking. reddit.com selected
	 * 96061 elements over one load and shared 4 styles, with 49443 of the
	 * 72245 refusals blamed on pseudo-classes and `:defined`,
	 * `:focus-within` and `:focus-visible` named as the causes.
	 *
	 * Not the whole family. `:valid`/`:invalid` on a form or fieldset walk
	 * its controls, and `:dir()` climbs to the nearest ancestor carrying
	 * `dir` -- both are the shape of question the note on the probe loop in
	 * css_select_style__get_sharable_node_data_for_candidate() warns about,
	 * paid once per candidate before the cheap tests have refused it. The
	 * names below are all either a look at the node itself or an immediate
	 * "no" (`:focus-visible` when nothing has keyboard focus,
	 * `:focus-within` when nothing has focus at all). */
	if (name == ctx->str.defined ||
	    name == ctx->str.focus_within || name == ctx->str.focus_visible ||
	    name == ctx->str.dflt || name == ctx->str.indeterminate ||
	    name == ctx->str.placeholder_shown ||
	    name == ctx->str.required || name == ctx->str.optional ||
	    name == ctx->str.read_only || name == ctx->str.read_write ||
	    name == ctx->str.in_range || name == ctx->str.out_of_range ||
	    name == ctx->str.open || name == ctx->str.popover_open)
		return PSEUDO_PROBE_ASK;

	return PSEUDO_PROBE_NONE;
}

/**
 * Count a node's siblings the way match_detail() does.
 */
static css_error pseudo_probe_count(css_select_state *state, void *node,
		bool same_name, bool after, int32_t *count)
{
	*count = 0;

	return state->handler->node_count_siblings(state->pw, node,
			same_name, after, count);
}

/**
 * Ask one recorded pseudo-class question of another node.
 *
 * \param[in]  ctx    Selection context (for the interned names).
 * \param[in]  probe  The recorded test.
 * \param[in]  state  Selection state (for the handler and its pw).
 * \param[in]  node   Node to ask.
 * \param[out] match  Returns the raw answer.
 * \return CSS_OK on success, appropriate error otherwise.
 */
static css_error css_select__pseudo_probe_ask(const css_select_ctx *ctx,
		const struct css_node_pseudo_probe *probe,
		css_select_state *state, void *node, bool *match)
{
	lwc_string *name = probe->name;

	*match = false;

	if (name == ctx->str.lang) {
		return state->handler->node_is_lang(state->pw, node,
				probe->value, match);
	}
	if (name == ctx->str.empty) {
		return state->handler->node_is_empty(state->pw, node, match);
	}
	if (name == ctx->str.enabled) {
		return state->handler->node_is_enabled(state->pw, node, match);
	}
	if (name == ctx->str.disabled) {
		return state->handler->node_is_disabled(state->pw, node, match);
	}
	if (name == ctx->str.checked) {
		return state->handler->node_is_checked(state->pw, node, match);
	}

	/* Positional. A previous sibling can say nothing about how many
	 * siblings FOLLOW the node, so unlike `:first-child` these have to be
	 * counted again -- one walk per node, since a successful share ends
	 * the candidate loop. */
	if (name == ctx->str.last_child || name == ctx->str.last_of_type ||
	    name == ctx->str.nth_child || name == ctx->str.nth_last_child ||
	    name == ctx->str.nth_of_type || name == ctx->str.nth_last_of_type) {
		bool same_name = (name == ctx->str.last_of_type ||
				  name == ctx->str.nth_of_type ||
				  name == ctx->str.nth_last_of_type);
		bool after = (name == ctx->str.last_child ||
			      name == ctx->str.last_of_type ||
			      name == ctx->str.nth_last_child ||
			      name == ctx->str.nth_last_of_type);
		int32_t n = 0;
		css_error error;

		error = pseudo_probe_count(state, node, same_name, after, &n);
		if (error != CSS_OK)
			return error;

		if (name == ctx->str.last_child ||
		    name == ctx->str.last_of_type) {
			*match = (n == 0);
		} else {
			*match = match_nth(probe->a, probe->b, n + 1);
		}

		return CSS_OK;
	}

	/* The UI-state family, all of it through the one callback. A handler
	 * too old to answer, or a name this build's state map does not know,
	 * matched nothing for the node that recorded the probe and matches
	 * nothing for this one either -- same answer, so still shareable. */
	{
		int32_t node_state = state_for_pseudo(ctx, name);

		if (node_state >= 0) {
			if (css__handler_has_state(state->handler) == false) {
				*match = false;
				return CSS_OK;
			}
			return state->handler->node_is_state(state->pw, node,
					(uint32_t) node_state, match);
		}
	}

	/* Not askable: the caller must not have recorded it. */
	return CSS_BADPARM;
}

/**
 * Remember a pseudo-class test so a candidate can be asked it later.
 *
 * \return true if the test was recorded, false if the caller should taint the
 *         node instead (an unprobeable name, or the ledger is full).
 */
static bool record_pseudo_probe(const css_select_ctx *ctx, const void *node,
		css_select_state *state, const css_selector_detail *detail,
		bool answer)
{
	struct css_node_data *nd = state->node_data;
	lwc_string *name = detail->qname.name;
	lwc_string *value = NULL;
	int32_t a = 0, b = 0;
	uint8_t i;

	if (node != state->node) {
		/* Not this node's business: the flags are only recorded for
		 * the subject anyway, so there is nothing to taint either. */
		return true;
	}

	if (pseudo_probe_kind(ctx, name) == PSEUDO_PROBE_NONE)
		return false;

	if (name == ctx->str.lang) {
		if (detail->value_type != CSS_SELECTOR_DETAIL_VALUE_STRING)
			return false;
		value = detail->value.string;
	}

	if (name == ctx->str.nth_child || name == ctx->str.nth_last_child ||
	    name == ctx->str.nth_of_type || name == ctx->str.nth_last_of_type) {
		if (detail->value_type != CSS_SELECTOR_DETAIL_VALUE_NTH)
			return false;
		a = detail->value.nth.a;
		b = detail->value.nth.b;
	}

	for (i = 0; i < nd->n_pseudo_probe; i++) {
		if (nd->pseudo_probe[i].name == name &&
		    nd->pseudo_probe[i].value == value &&
		    nd->pseudo_probe[i].a == a && nd->pseudo_probe[i].b == b) {
			/* Asked before; the answer cannot have changed within
			 * one selection. */
			return true;
		}
	}

	if (nd->n_pseudo_probe >= CSS_NODE_PSEUDO_PROBE_MAX)
		return false;

	i = nd->n_pseudo_probe;
	nd->pseudo_probe[i].name = lwc_string_ref(name);
	nd->pseudo_probe[i].value = (value != NULL) ?
			lwc_string_ref(value) : NULL;
	nd->pseudo_probe[i].a = a;
	nd->pseudo_probe[i].b = b;
	nd->pseudo_probe[i].answer = (uint8_t) answer;
	nd->n_pseudo_probe = (uint8_t) (i + 1);

	return true;
}

/* The by-attribute bucket's gate said NO: one presence test stood in for
 * every rule filed under  name, so its answer must land in the sharing
 * ledger exactly as the per-detail probes it replaced would have -- an
 * element that skipped `[lang]` rules this way may only share with one
 * that also lacks `lang`. Same dedupe-by-identity and overflow rules as
 * record_attr_probe()'s absent path. */
static void record_attr_gate_absent(css_select_state *state, lwc_string *name)
{
	struct css_node_data *nd = state->node_data;
	uint8_t i;

	nd->flags |= CSS_NODE_FLAGS_TAINT_ATTRIBUTE;

	if (nd->attr_opaque)
		return;

	for (i = 0; i < nd->n_attr_absent; i++) {
		if (nd->attr_absent[i] == name)
			return;
	}

	if (nd->n_attr_absent >= CSS_NODE_ATTR_ABSENT_MAX) {
		nd->attr_opaque = true;
		return;
	}

	nd->attr_absent[nd->n_attr_absent++] = lwc_string_ref(name);
}

static void record_attr_probe(const void *node, css_select_state *state,
		const css_selector_detail *detail, bool answer)
{
	struct css_node_data *nd = state->node_data;
	lwc_string *name = detail->qname.name;
	lwc_string *value = NULL;
	bool present;
	uint8_t i;

	if (node != state->node)
		return;

	/* Kept for any client that reads it; the sharing decision is the
	 * ledgers now. */
	nd->flags |= CSS_NODE_FLAGS_TAINT_ATTRIBUTE;

	if (nd->attr_opaque)
		return;

	if (detail->qname.ns != NULL) {
		nd->attr_opaque = true;
		return;
	}

	/* Already known absent on this node? Then this test said nothing new
	 * (and its raw answer was necessarily false). Interned names, so
	 * identity is equality. */
	for (i = 0; i < nd->n_attr_absent; i++) {
		if (nd->attr_absent[i] == name)
			return;
	}

	/* Is the attribute there at all? A presence test IS that question and
	 * a value test that matched implies it; only a value test that failed
	 * has to ask. */
	if (detail->type == CSS_SELECTOR_ATTRIBUTE) {
		present = answer;
	} else if (answer) {
		present = true;
	} else {
		css_qname qname;

		qname.ns = NULL;
		qname.name = name;
		if (state->handler->node_has_attribute(state->pw,
				(void *) node, &qname, &present) != CSS_OK) {
			nd->attr_opaque = true;
			return;
		}
	}

	if (present == false) {
		if (nd->n_attr_absent >= CSS_NODE_ATTR_ABSENT_MAX) {
			nd->attr_opaque = true;
			return;
		}
		nd->attr_absent[nd->n_attr_absent++] = lwc_string_ref(name);
		return;
	}

	/* Present: keep the exact question. */
	if (detail->type != CSS_SELECTOR_ATTRIBUTE) {
		if (detail->value_type != CSS_SELECTOR_DETAIL_VALUE_STRING) {
			nd->attr_opaque = true;
			return;
		}
		value = detail->value.string;
	}

	for (i = 0; i < nd->n_attr_probe; i++) {
		struct css_node_attr_probe *p = &nd->attr_probe[i];

		if (p->type == (uint8_t) detail->type && p->name == name &&
		    p->value == value &&
		    p->negate == (uint8_t) (detail->negate != 0)) {
			return;
		}
	}

	if (nd->n_attr_probe >= CSS_NODE_ATTR_PROBE_MAX) {
		nd->attr_opaque = true;
		return;
	}

	i = nd->n_attr_probe;
	nd->attr_probe[i].type = (uint8_t) detail->type;
	nd->attr_probe[i].name = lwc_string_ref(name);
	nd->attr_probe[i].value = (value != NULL) ?
			lwc_string_ref(value) : NULL;
	nd->attr_probe[i].negate = (uint8_t) (detail->negate != 0);
	nd->attr_probe[i].answer = (uint8_t)
			((detail->negate != 0) ? !answer : answer);
	nd->n_attr_probe = (uint8_t) (i + 1);
}

/**
 * Adopt a sharing candidate's attribute ledgers as this node's own.
 *
 * A node that shared never ran the tests itself, so without this its ledgers
 * would be empty and the NEXT sibling would read that as "no attribute test
 * applies here" and share unconditionally. Copying keeps a run of shares
 * honest, cell after cell.
 *
 * \param[in] state  Selection state (destination).
 * \param[in] from   The candidate's node data.
 */
static void adopt_attr_probes(css_select_state *state,
		const struct css_node_data *from)
{
	struct css_node_data *nd = state->node_data;
	uint8_t i;

	nd->attr_opaque = from->attr_opaque;
	nd->n_attr_probe = 0;
	nd->n_attr_absent = 0;
	nd->n_pseudo_probe = 0;

	for (i = 0; i < from->n_attr_probe; i++) {
		nd->attr_probe[i] = from->attr_probe[i];
		if (nd->attr_probe[i].name != NULL)
			lwc_string_ref(nd->attr_probe[i].name);
		if (nd->attr_probe[i].value != NULL)
			lwc_string_ref(nd->attr_probe[i].value);
		nd->n_attr_probe = (uint8_t) (i + 1);
	}
	for (i = 0; i < from->n_attr_absent; i++) {
		nd->attr_absent[i] = lwc_string_ref(from->attr_absent[i]);
		nd->n_attr_absent = (uint8_t) (i + 1);
	}

	/* Same argument for the pseudo-class ledger: a node that shared never
	 * ran the tests, and an empty ledger reads as "nothing was asked". */
	for (i = 0; i < from->n_pseudo_probe; i++) {
		nd->pseudo_probe[i].name =
				lwc_string_ref(from->pseudo_probe[i].name);
		nd->pseudo_probe[i].value =
				(from->pseudo_probe[i].value != NULL) ?
				lwc_string_ref(from->pseudo_probe[i].value) :
				NULL;
		nd->pseudo_probe[i].a = from->pseudo_probe[i].a;
		nd->pseudo_probe[i].b = from->pseudo_probe[i].b;
		nd->pseudo_probe[i].answer = from->pseudo_probe[i].answer;
		nd->n_pseudo_probe = (uint8_t) (i + 1);
	}
}

css_error match_universal_combinator(css_select_ctx *ctx, css_combinator type,
		const css_selector *selector, css_select_state *state,
		void *node, bool may_optimise, bool *rejected_by_cache,
		void **next_node)
{
	const css_selector_detail *detail = &selector->data;
	const css_selector_detail *next_detail = NULL;
	void *n = node;
	css_error error;

	if (detail->next)
		next_detail = detail + 1;

	*rejected_by_cache = false;

	/* Consult reject cache first (never for a slotted node -- see
	 * update_reject_cache) */
	if (may_optimise &&
			state->node_data->n_slot_scope == 0 &&
			(type == CSS_COMBINATOR_ANCESTOR ||
			     type == CSS_COMBINATOR_PARENT) &&
			next_detail != NULL &&
			(next_detail->type == CSS_SELECTOR_CLASS ||
			 next_detail->type == CSS_SELECTOR_ID)) {
		reject_item *reject = state->next_reject + 1;
		reject_item *last = state->reject_cache +
				N_ELEMENTS(state->reject_cache) - 1;
		bool match = false;

		while (reject <= last) {
			/* Perform pessimistic matching (may hurt quirks) */
			if (reject->type == next_detail->type &&
					lwc_string_isequal(reject->value,
						next_detail->qname.name,
						&match) == lwc_error_ok &&
				 	match) {
				/* Found it: can't match */
				*next_node = NULL;
				*rejected_by_cache = true;
				return CSS_OK;
			}

			reject++;
		}
	}

	do {
		bool match = false;

		/* Find candidate node */
		switch (type) {
		case CSS_COMBINATOR_ANCESTOR:
		case CSS_COMBINATOR_PARENT:
			error = state->handler->parent_node(state->pw, n, &n);
			if (error != CSS_OK)
				return error;
			break;
		case CSS_COMBINATOR_SIBLING:
		case CSS_COMBINATOR_GENERIC_SIBLING:
			error = state->handler->sibling_node(state->pw, n, &n);
			if (error != CSS_OK)
				return error;
			if (state->node_data != NULL)
				state->node_data->flags |=
						CSS_NODE_FLAGS_DEP_SIB;
			add_node_flags(node, state,
					CSS_NODE_FLAGS_TAINT_SIBLING);
			break;
		case CSS_COMBINATOR_PART:
			if (css__handler_has_part(state->handler) == false) {
				n = NULL;
				break;
			}
			error = state->handler->node_shadow_host(state->pw,
					n, &n);
			if (error != CSS_OK)
				return error;
			break;
		case CSS_COMBINATOR_NONE:
			break;
		}

		if (n != NULL) {
			/* Match its details */
			error = match_details(ctx, n, detail, state,
					&match, NULL);
			if (error != CSS_OK)
				return error;

			/* If we found a match, use it */
			if (match == true)
				break;

			/* For parent, sibling and part selectors, only one
			 * node is ever valid. Thus, if we failed to match,
			 * give up. */
			if (type == CSS_COMBINATOR_PARENT ||
					type == CSS_COMBINATOR_SIBLING ||
					type == CSS_COMBINATOR_PART)
				n = NULL;
		}
	} while (n != NULL);

	*next_node = n;

	return CSS_OK;
}

css_error match_details(css_select_ctx *ctx, void *node,
		const css_selector_detail *detail, css_select_state *state,
		bool *match, css_pseudo_element *pseudo_element)
{
	css_error error;
	css_pseudo_element pseudo = CSS_PSEUDO_ELEMENT_NONE;

	/* Skip the element selector detail, which is always first.
	 * (Named elements are handled by match_named_combinator, so the
	 * element selector detail always matches here.) */
	if (detail->next)
		detail++;
	else
		detail = NULL;

	/* We match by default (if there are no details other than the element
	 * selector, then we must match) */
	*match = true;

	/** \todo Some details are easier to test than others (e.g. dashmatch
	 * actually requires looking at data rather than simply comparing
	 * pointers). Should we consider sorting the detail list such that the
	 * simpler details come first (and thus the expensive match routines
	 * can be avoided unless absolutely necessary)? */

	while (detail != NULL) {
		css_node_flags pend0 = state->pending_structure;

		error = match_detail(ctx, node, detail, state, match, &pseudo);
		if (error != CSS_OK)
			return error;

		/* Detail doesn't match, so reject selector chain */
		if (*match == false) {
			/* ...unless this is the SUBJECT and the failing
			 * detail consulted positional state (the pending
			 * delta says so, which sees through :not()/:is()
			 * wrappers): the chain is then a potential
			 * NEAR-MISS -- a sibling edit could flip exactly
			 * this answer -- and whether the dependence is real
			 * hinges on the remaining details and the tail,
			 * which the caller probes. Keep evaluating so "every
			 * other detail passed" means what it says. */
			if (node == state->node &&
					state->pending_structure != pend0) {
				state->subject_pos_blocked = true;
				*match = true;
				/* fall through to the next detail */
			} else {
				return CSS_OK;
			}
		}

		if (detail->next)
			detail++;
		else
			detail = NULL;
	}

	/* A positional said no: the chain does NOT match, whatever the
	 * remaining details said -- they were only evaluated to qualify the
	 * near-miss. */
	if (node == state->node && state->subject_pos_blocked)
		*match = false;

	/* Return the applicable pseudo element, if required */
	if (pseudo_element != NULL)
		*pseudo_element = pseudo;

	return CSS_OK;
}

/**
 * The css_node_state a Selectors 4 form/UI pseudo-class asks about.
 *
 * \param ctx   Selection context, holding the interned names
 * \param name  Interned pseudo-class name
 * \return the state, or -1 if \a name is not one of them
 */
static int32_t state_for_pseudo(const css_select_ctx *ctx, lwc_string *name)
{
	static const struct {
		size_t offset;
		css_node_state state;
	} map[] = {
#define S(member, st) \
		{ offsetof(css_select_strings, member), (st) }
		S(dflt,              CSS_NODE_STATE_DEFAULT),
		S(indeterminate,     CSS_NODE_STATE_INDETERMINATE),
		S(placeholder_shown, CSS_NODE_STATE_PLACEHOLDER_SHOWN),
		S(required,          CSS_NODE_STATE_REQUIRED),
		S(optional,          CSS_NODE_STATE_OPTIONAL),
		S(read_only,         CSS_NODE_STATE_READ_ONLY),
		S(read_write,        CSS_NODE_STATE_READ_WRITE),
		S(valid,             CSS_NODE_STATE_VALID),
		S(invalid,           CSS_NODE_STATE_INVALID),
		S(in_range,          CSS_NODE_STATE_IN_RANGE),
		S(out_of_range,      CSS_NODE_STATE_OUT_OF_RANGE),
		S(user_valid,        CSS_NODE_STATE_USER_VALID),
		S(user_invalid,      CSS_NODE_STATE_USER_INVALID),
		S(open,              CSS_NODE_STATE_OPEN),
		S(focus_within,      CSS_NODE_STATE_FOCUS_WITHIN),
		S(focus_visible,     CSS_NODE_STATE_FOCUS_VISIBLE),
		S(defined,           CSS_NODE_STATE_DEFINED),
		S(popover_open,      CSS_NODE_STATE_POPOVER_OPEN),
#undef S
	};
	const char *base = (const char *) &ctx->str;
	size_t i;

	for (i = 0; i < N_ELEMENTS(map); i++) {
		if (name == *(lwc_string **) (base + map[i].offset))
			return (int32_t) map[i].state;
	}

	return -1;
}

/**
 * Which way does `:dir()` point? Anything but ltr/rtl matches nothing, as
 * Selectors requires (the argument is not a language and has no fallback).
 */
static int32_t state_for_dir(lwc_string *arg)
{
	const char *p;
	size_t n;

	if (arg == NULL)
		return -1;

	p = lwc_string_data(arg);
	n = lwc_string_length(arg);

	if (n == 3 && strncasecmp(p, "ltr", 3) == 0)
		return CSS_NODE_STATE_DIR_LTR;
	if (n == 3 && strncasecmp(p, "rtl", 3) == 0)
		return CSS_NODE_STATE_DIR_RTL;

	return -1;
}

static inline bool match_nth(int32_t a, int32_t b, int32_t count)
{
	if (a == 0) {
		return count == b;
	} else {
		const int32_t delta = count - b;

		/* (count - b) / a is positive or (count - b) is 0 */
		if (((delta > 0) == (a > 0)) || delta == 0) {
			/* (count - b) / a is integer */
			return (delta % a == 0);
		}

		return false;
	}
}

css_error match_detail(css_select_ctx *ctx, void *node,
		const css_selector_detail *detail, css_select_state *state,
		bool *match, css_pseudo_element *pseudo_element)
{
	bool is_root = false;
	css_error error = CSS_OK;
	css_node_flags flags = CSS_NODE_FLAGS_TAINT_PSEUDO_CLASS;

	switch (detail->type) {
	case CSS_SELECTOR_ELEMENT:
		if (detail->negate != 0) {
			/* Only need to test this inside not(), since
			 * it will have been considered as a named node
			 * otherwise. */
			error = state->handler->node_has_name(state->pw, node,
					&detail->qname, match);
		}
		break;
	case CSS_SELECTOR_CLASS:
		error = state->handler->node_has_class(state->pw, node,
				detail->qname.name, match);
		break;
	case CSS_SELECTOR_ID:
		error = state->handler->node_has_id(state->pw, node,
				detail->qname.name, match);
		break;
	case CSS_SELECTOR_PSEUDO_CLASS:
		if (detail->value_type == CSS_SELECTOR_DETAIL_VALUE_SELECTORS) {
			/* `:has()` asks about other nodes; `:is()` / `:where()`
			 * ask about this one and any alternative will do.
			 * `:not()` carries the same list as the latter, and
			 * the common inversion at the end of this function
			 * turns "any alternative matched" into "none did". */
			if (detail->qname.name == ctx->str.has) {
				error = match_has(ctx, node,
						detail->value.selectors,
						state, match);
				/* `:has()` reads other nodes, and nothing it
				 * looked at was recorded against this one, so
				 * the blanket taint is all there is to go on. */
				add_node_flags(node, state, flags);
			} else {
				/* `:is()` / `:where()` / `:not()` are pure
				 * wrappers: their list is matched against THIS
				 * node, so every detail inside runs through
				 * this same function and records whatever it
				 * actually depends on -- a sibling combinator
				 * taints, `:first-child` taints, a class does
				 * not. Adding a blanket pseudo-class taint on
				 * top said "something unknowable happened
				 * here" about tests that had just declared
				 * themselves.
				 *
				 * That cost every page style sharing outright.
				 * The subject of `[hidden]:not([hidden="until-
				 * found"])` and of `details:not([open]) >
				 * *:not(summary)` -- both in our own
				 * default.css -- is keyed on nothing, so they
				 * sit in the universal bucket and are
				 * considered for every element of every
				 * document. habr.com came out of the profiler
				 * with taint=1580 of 1720 selections and not a
				 * single sharing hit. */
				error = match_selector_list(ctx, node,
						detail->value.selectors,
						state, match);
			}
			break;
		}

		error = select_node_is_root(state, node, &is_root);
		if (error != CSS_OK)
			return error;

		if (is_root == false &&
				detail->qname.name == ctx->str.first_child) {
			int32_t num_before = 0;

			error = count_siblings_structural(state,
					node, false, false, &num_before,
					CSS_NODE_FLAGS_DEP_FIRST);
			if (error == CSS_OK)
				*match = (num_before == 0);
		} else if (is_root == false &&
				detail->qname.name == ctx->str.nth_child) {
			int32_t num_before = 0;

			error = count_siblings_structural(state,
					node, false, false, &num_before,
					CSS_NODE_FLAGS_DEP_NTH);
			if (error == CSS_OK) {
				int32_t a = detail->value.nth.a;
				int32_t b = detail->value.nth.b;

				*match = match_nth(a, b, num_before + 1);
			}
		} else if (is_root == false &&
				detail->qname.name == ctx->str.nth_last_child) {
			int32_t num_after = 0;

			error = count_siblings_structural(state,
					node, false, true, &num_after,
					CSS_NODE_FLAGS_DEP_LAST);
			if (error == CSS_OK) {
				int32_t a = detail->value.nth.a;
				int32_t b = detail->value.nth.b;

				*match = match_nth(a, b, num_after + 1);
			}
		} else if (is_root == false &&
				detail->qname.name == ctx->str.nth_of_type) {
			int32_t num_before = 0;

			error = count_siblings_structural(state,
					node, true, false, &num_before,
					CSS_NODE_FLAGS_DEP_NTH);
			if (error == CSS_OK) {
				int32_t a = detail->value.nth.a;
				int32_t b = detail->value.nth.b;

				*match = match_nth(a, b, num_before + 1);
			}
		} else if (is_root == false &&
				detail->qname.name == ctx->str.nth_last_of_type) {
			int32_t num_after = 0;

			error = count_siblings_structural(state,
					node, true, true, &num_after,
					CSS_NODE_FLAGS_DEP_LAST);
			if (error == CSS_OK) {
				int32_t a = detail->value.nth.a;
				int32_t b = detail->value.nth.b;

				*match = match_nth(a, b, num_after + 1);
			}
		} else if (is_root == false &&
				detail->qname.name == ctx->str.last_child) {
			int32_t num_after = 0;

			error = count_siblings_structural(state,
					node, false, true, &num_after,
					CSS_NODE_FLAGS_DEP_LAST);
			if (error == CSS_OK)
				*match = (num_after == 0);
		} else if (is_root == false &&
				detail->qname.name == ctx->str.first_of_type) {
			int32_t num_before = 0;

			error = count_siblings_structural(state,
					node, true, false, &num_before,
					CSS_NODE_FLAGS_DEP_FIRST);
			if (error == CSS_OK)
				*match = (num_before == 0);
		} else if (is_root == false &&
				detail->qname.name == ctx->str.last_of_type) {
			int32_t num_after = 0;

			error = count_siblings_structural(state,
					node, true, true, &num_after,
					CSS_NODE_FLAGS_DEP_LAST);
			if (error == CSS_OK)
				*match = (num_after == 0);
		} else if (is_root == false &&
				detail->qname.name == ctx->str.only_child) {
			int32_t num_before = 0, num_after = 0;

			error = count_siblings_structural(state,
					node, false, false, &num_before,
					CSS_NODE_FLAGS_DEP_FIRST | CSS_NODE_FLAGS_DEP_LAST);
			if (error == CSS_OK) {
				error = count_siblings_structural(
						state, node, false, true,
						&num_after,
					CSS_NODE_FLAGS_DEP_FIRST | CSS_NODE_FLAGS_DEP_LAST);
				if (error == CSS_OK)
					*match = (num_before == 0) &&
							(num_after == 0);
			}
		} else if (is_root == false &&
				detail->qname.name == ctx->str.only_of_type) {
			int32_t num_before = 0, num_after = 0;

			error = count_siblings_structural(state,
					node, true, false, &num_before,
					CSS_NODE_FLAGS_DEP_FIRST | CSS_NODE_FLAGS_DEP_LAST);
			if (error == CSS_OK) {
				error = count_siblings_structural(
						state, node, true, true,
						&num_after,
					CSS_NODE_FLAGS_DEP_FIRST | CSS_NODE_FLAGS_DEP_LAST);
				if (error == CSS_OK)
					*match = (num_before == 0) &&
							(num_after == 0);
			}
		} else if (detail->qname.name == ctx->str.root) {
			*match = is_root;
			/* No taint, for the same reason :hover carries none:
			 * the answer cannot differ between a node and its
			 * sharing candidate. A candidate is a PREVIOUS
			 * SIBLING, so both have a parent and neither is the
			 * root -- and the root, having no siblings, never has
			 * a candidate to begin with.
			 *
			 * This one mattered out of all proportion to its size:
			 * `:root { --foo: ... }` opens practically every
			 * modern stylesheet, its subject is universal, so it
			 * was considered for every element of every page and
			 * pseudo-tainted the lot. Style sharing was dead on
			 * arrival wherever a custom property was declared. */
			flags = CSS_NODE_FLAGS_NONE;
		} else if (detail->qname.name == ctx->str.empty) {
			error = state->handler->node_is_empty(state->pw,
					node, match);
		} else if (detail->qname.name == ctx->str.link) {
			error = state->handler->node_is_link(state->pw,
					node, match);
			flags = CSS_NODE_FLAGS_NONE;
		} else if (detail->qname.name == ctx->str.visited) {
			error = state->handler->node_is_visited(state->pw,
					node, match);
			flags = CSS_NODE_FLAGS_NONE;
			if (error == CSS_OK && *match)
				state->current_visited = true;
		} else if (detail->qname.name == ctx->str.hover) {
			error = state->handler->node_is_hover(state->pw,
					node, match);
			flags = CSS_NODE_FLAGS_NONE;
		} else if (detail->qname.name == ctx->str.active) {
			error = state->handler->node_is_active(state->pw,
					node, match);
			flags = CSS_NODE_FLAGS_NONE;
		} else if (detail->qname.name == ctx->str.focus) {
			error = state->handler->node_is_focus(state->pw,
					node, match);
			flags = CSS_NODE_FLAGS_NONE;
		} else if (detail->qname.name == ctx->str.target) {
			error = state->handler->node_is_target(state->pw,
					node, match);
		} else if (detail->qname.name == ctx->str.lang) {
			error = state->handler->node_is_lang(state->pw,
					node, detail->value.string, match);
		} else if (detail->qname.name == ctx->str.enabled) {
			error = state->handler->node_is_enabled(state->pw,
					node, match);
		} else if (detail->qname.name == ctx->str.disabled) {
			error = state->handler->node_is_disabled(state->pw,
					node, match);
		} else if (detail->qname.name == ctx->str.checked) {
			error = state->handler->node_is_checked(state->pw,
					node, match);
		} else if (detail->qname.name == ctx->str.any_link) {
			/* `:any-link` is `:is(:link, :visited)`; both answers
			 * are already available, so it needs no callback. */
			error = state->handler->node_is_link(state->pw,
					node, match);
			if (error == CSS_OK && *match == false) {
				error = state->handler->node_is_visited(
						state->pw, node, match);
			}
		} else if (detail->qname.name == ctx->str.ns_host) {
			/* The `:host` rewrite's marker: true for the element
			 * hosting the tree whose sheet is being matched.
			 *
			 * The rewrite used to name the tree outright,
			 * `[data-ns-shadow="<id>"]`, which is the same test --
			 * but writing the id into the sheet text made two
			 * copies of one component sheet compile to two
			 * different sheets, and neither the compiled-sheet
			 * cache nor the duplicate drop could tell they were
			 * the same bytes.
			 *
			 * The subject's own scope was already read for the
			 * scope gate, so that case costs nothing; an ancestor
			 * (`:host x`, most of a component sheet) needs the
			 * one attribute the client keeps on every host.
			 *
			 * No taint: a sharing candidate is a sibling, and the
			 * answer for the subject is part of the sharing key
			 * already (host_scope, see the sharing candidate test). */
			*match = false;
			if (css_select_active_scope != CSS_SELECT_SCOPE_NONE &&
					css_select_active_scope != 0) {
				uint32_t hs = 0;

				if (node == state->node &&
						state->node_data != NULL) {
					hs = state->node_data->host_scope;
				} else if (state->handler->handler_version >=
						CSS_SELECT_HANDLER_VERSION_6 &&
						state->handler->node_host_scope
							!= NULL) {
					error = state->handler->node_host_scope(
							state->pw, node, &hs);
					if (error != CSS_OK)
						return error;
				}
				*match = (hs != 0 &&
						hs == css_select_active_scope);
			}
			flags = CSS_NODE_FLAGS_NONE;
		} else if (detail->qname.name == ctx->str.ns_slotted) {
			/* The `::slotted()` rewrite's marker: true exactly when
			 * this sheet was admitted for a slotted subject, which is
			 * the only way the name can be reached at all.
			 *
			 * No taint. `slotted_only` is decided per sheet from the
			 * node's slot scopes, and the sharing candidate test
			 * above already refuses any candidate whose scope,
			 * host_scope or slot_scope LIST differs -- so a
			 * candidate that got this far answers this the same way
			 * for every sheet, as subject or not. Left in, it was
			 * the port's own rewrite refusing to share the styles of
			 * every element in a component that slots anything;
			 * reddit.com named `:-ns-slotted` among the five causes
			 * of its 49443 pseudo refusals. */
			*match = state->slotted_only && node == state->node;
			flags = CSS_NODE_FLAGS_NONE;
		} else if (detail->qname.name == ctx->str.scope) {
			/* A stylesheet has no scoping root -- that only comes
			 * from an API call carrying one -- so `:scope` is the
			 * document root, as Selectors 4 specifies. */
			*match = is_root;
			flags = CSS_NODE_FLAGS_NONE;	/* as :root above */
		} else {
			int32_t node_state;

			if (detail->qname.name == ctx->str.dir) {
				node_state = state_for_dir(
						detail->value.string);
			} else {
				node_state = state_for_pseudo(ctx,
						detail->qname.name);
			}

			if (node_state >= 0 &&
					css__handler_has_state(state->handler)) {
				error = state->handler->node_is_state(
						state->pw, node,
						(uint32_t) node_state, match);
			} else {
				/* A name this build does not know, or a
				 * handler that cannot be asked: false for
				 * this node and false for every other one,
				 * so nothing about the answer stops the
				 * style being shared. Tainting here made an
				 * unimplemented pseudo-class cost the page
				 * its sharing as surely as a real one. */
				*match = false;
				flags = CSS_NODE_FLAGS_NONE;
			}
		}
		/* Rather than taint outright, remember the question if it is
		 * one a sharing candidate can be asked back (see
		 * pseudo_probe_kind). Only then does the taint stand. */
		if (flags != CSS_NODE_FLAGS_NONE && error == CSS_OK &&
		    record_pseudo_probe(ctx, node, state, detail, *match)) {
			flags = CSS_NODE_FLAGS_NONE;
		}

		/* Which pseudo-classes are actually costing this document its
		 * style sharing. "taint:pseudo is 91%" is not actionable on
		 * its own -- there are twenty tainting names and the rule may
		 * be in the UA sheet rather than the page's. Distinct names
		 * only, first few, so this costs one bounded scan per newly
		 * tainted node and nothing at all once it fills. */
		if (flags != CSS_NODE_FLAGS_NONE && node == state->node &&
		    css_share_taint_used < CSS_SHARE_TAINT_NAMES &&
		    (state->node_data->flags &
			     CSS_NODE_FLAGS_TAINT_PSEUDO_CLASS) == 0) {
			const char *nm = lwc_string_data(detail->qname.name);
			size_t len = lwc_string_length(detail->qname.name);
			unsigned k;

			if (len >= sizeof(css_share_taint_name[0]))
				len = sizeof(css_share_taint_name[0]) - 1;
			for (k = 0; k < css_share_taint_used; k++) {
				if (strncmp(css_share_taint_name[k], nm, len)
						== 0 &&
				    css_share_taint_name[k][len] == '\0')
					break;
			}
			if (k == css_share_taint_used) {
				memcpy(css_share_taint_name[k], nm, len);
				css_share_taint_name[k][len] = '\0';
				css_share_taint_used++;
			}
		}
		add_node_flags(node, state, flags);
		break;
	case CSS_SELECTOR_PSEUDO_ELEMENT:
		*match = true;

		if (detail->qname.name == ctx->str.first_line) {
			*pseudo_element = CSS_PSEUDO_ELEMENT_FIRST_LINE;
		} else if (detail->qname.name == ctx->str.first_letter) {
			*pseudo_element = CSS_PSEUDO_ELEMENT_FIRST_LETTER;
		} else if (detail->qname.name == ctx->str.before) {
			*pseudo_element = CSS_PSEUDO_ELEMENT_BEFORE;
		} else if (detail->qname.name == ctx->str.after) {
			*pseudo_element = CSS_PSEUDO_ELEMENT_AFTER;
		} else if (detail->qname.name == ctx->str.placeholder) {
			*pseudo_element = CSS_PSEUDO_ELEMENT_PLACEHOLDER;
		} else
			*match = false;
		break;
	case CSS_SELECTOR_PSEUDO_PART:
		if (css__handler_has_part(state->handler)) {
			error = state->handler->node_has_part(state->pw, node,
					detail->qname.name, match);
		} else {
			*match = false;
		}
		/* A `::part()` name is not an attribute and the probe machinery
		 * has no way to ask it again, so this stays a flat refusal. */
		if (node == state->node) {
			state->node_data->attr_opaque = true;
			add_node_flags(node, state,
					CSS_NODE_FLAGS_TAINT_ATTRIBUTE);
		}
		break;
	case CSS_SELECTOR_ATTRIBUTE:
		error = state->handler->node_has_attribute(state->pw, node,
				&detail->qname, match);
		if (error == CSS_OK)
			record_attr_probe(node, state, detail, *match);
		break;
	case CSS_SELECTOR_ATTRIBUTE_EQUAL:
		error = state->handler->node_has_attribute_equal(state->pw,
				node, &detail->qname, detail->value.string,
				match);
		if (error == CSS_OK)
			record_attr_probe(node, state, detail, *match);
		break;
	case CSS_SELECTOR_ATTRIBUTE_DASHMATCH:
		error = state->handler->node_has_attribute_dashmatch(state->pw,
				node, &detail->qname, detail->value.string,
				match);
		if (error == CSS_OK)
			record_attr_probe(node, state, detail, *match);
		break;
	case CSS_SELECTOR_ATTRIBUTE_INCLUDES:
		error = state->handler->node_has_attribute_includes(state->pw,
				node, &detail->qname, detail->value.string,
				match);
		if (error == CSS_OK)
			record_attr_probe(node, state, detail, *match);
		break;
	case CSS_SELECTOR_ATTRIBUTE_PREFIX:
		error = state->handler->node_has_attribute_prefix(state->pw,
				node, &detail->qname, detail->value.string,
				match);
		if (error == CSS_OK)
			record_attr_probe(node, state, detail, *match);
		break;
	case CSS_SELECTOR_ATTRIBUTE_SUFFIX:
		error = state->handler->node_has_attribute_suffix(state->pw,
				node, &detail->qname, detail->value.string,
				match);
		if (error == CSS_OK)
			record_attr_probe(node, state, detail, *match);
		break;
	case CSS_SELECTOR_ATTRIBUTE_SUBSTRING:
		error = state->handler->node_has_attribute_substring(state->pw,
				node, &detail->qname, detail->value.string,
				match);
		if (error == CSS_OK)
			record_attr_probe(node, state, detail, *match);
		break;
	}

	/* Invert match, if the detail requests it */
	if (error == CSS_OK && detail->negate != 0)
		*match = !*match;

	return error;
}

/**
 * Cascade one custom property definition, or set one declaration aside for
 * var() substitution once the element's environment is known.
 *
 * \param opv    Opcode/flags/value word
 * \param style  Style being cascaded, positioned at the operand
 * \param state  Selection state
 */
static css_error css__cascade_custom(uint32_t opv, css_style *style,
		css_select_state *state)
{
	const css_custom_blob *blob;
	bool important = isImportant(opv);
	uint32_t index;

	/* The compiler emits the blob index immediately after the opcode, so
	 * in a well-formed block there is always one more code here. Reading
	 * it unchecked is what makes a truncated or mis-consumed block fatal
	 * rather than merely wrong: the read runs past the end and the
	 * advance underflows `used`. */
	if (style->used == 0) {
		return CSS_OK;
	}

	index = *((css_code_t *) style->bytecode);
	advance_bytecode(style, sizeof(css_code_t));

	blob = css__custom_blob_get(style->sheet, index);
	if (blob == NULL)
		return CSS_OK;

	if (getOpcode(opv) == CSS_PROP_CUSTOM_DEF) {
		css_custom_env *env = &state->custom[state->current_pseudo];
		css_custom_entry *existing;
		css_custom_entry entry;

		existing = css__custom_env_find(env, blob->name);
		if (existing != NULL) {
			/* Custom properties cascade like any other property */
			prop_state ps;

			memset(&ps, 0, sizeof(ps));
			ps.set = 1;
			ps.specificity = existing->specificity;
			ps.seq = existing->seq;
			ps.origin = existing->origin;
			ps.important = existing->important;
			ps.layer = existing->layer;
			ps.scoped = existing->scoped;

			if (css__outranks(&ps, important, state,
					FLAG_VALUE__NONE) == false)
				return CSS_OK;
		}

		entry.name = blob->name;
		entry.value = css__custom_defaulting(blob);
		entry.specificity = state->current_specificity;
		entry.seq = state->current_seq;
		entry.origin = (uint8_t) state->current_origin;
		entry.important = important;
		entry.layer = state->current_layer;
		entry.scoped = state->current_scoped;

		return css__custom_env_set(env, &entry);
	}

	/* A declaration awaiting substitution. It cannot be applied until the
	 * element's custom properties are complete -- a definition it depends
	 * on may still be cascaded by a later rule -- so keep it, and the
	 * cascade rank it holds right now, for afterwards. */
	if (state->n_pending == state->pending_alloc) {
		uint32_t alloc = state->pending_alloc == 0 ?
				8 : state->pending_alloc * 2;
		css_pending_decl *p = realloc(state->pending,
				alloc * sizeof(css_pending_decl));

		if (p == NULL)
			return CSS_NOMEM;

		state->pending = p;
		state->pending_alloc = alloc;
	}

	state->pending[state->n_pending].blob = blob;
	state->pending[state->n_pending].specificity = state->current_specificity;
	state->pending[state->n_pending].seq = state->current_seq;
	state->pending[state->n_pending].origin = (uint8_t) state->current_origin;
	state->pending[state->n_pending].pseudo = (uint8_t) state->current_pseudo;
	state->pending[state->n_pending].important = important;
	state->pending[state->n_pending].layer = state->current_layer;
	state->pending[state->n_pending].scoped = state->current_scoped;
	state->pending[state->n_pending].visited = state->current_visited;
	state->n_pending++;

	return CSS_OK;
}

/**
 * Is this property one a `:visited` rule is allowed to set?
 *
 * A rule that asks whether a link has been visited may only change colours.
 * Anything else -- a border style, a width, a font -- would be visible to
 * getComputedStyle() or measurable from a layout read, and the page could
 * then walk a list of URLs and recover the user's browsing history. Every
 * other engine draws the line in the same place, so a site that writes
 * `a:visited { border-bottom: 1px solid }` on top of a more specific
 * `border-bottom-style: dashed` expects the dashes to survive.
 */
static inline bool visited_may_set(opcode_t op)
{
	switch (op) {
	case CSS_PROP_COLOR:
	case CSS_PROP_BACKGROUND_COLOR:
	case CSS_PROP_BORDER_TOP_COLOR:
	case CSS_PROP_BORDER_RIGHT_COLOR:
	case CSS_PROP_BORDER_BOTTOM_COLOR:
	case CSS_PROP_BORDER_LEFT_COLOR:
	case CSS_PROP_OUTLINE_COLOR:
	case CSS_PROP_COLUMN_RULE_COLOR:
	case CSS_PROP_TEXT_DECORATION_COLOR:
	case CSS_PROP_ACCENT_COLOR:
	case CSS_PROP_FILL:
	case CSS_PROP_STROKE:
		return true;
	default:
		return false;
	}
}

/**
 * Apply the declarations of one style block.
 *
 * \param style  Style to apply
 * \param state  Selection state, carrying the cascade position to apply at
 */
static css_error cascade_style_at(const css_style *style,
		css_select_state *state)
{
	css_style s = *style;
	/* Kept only for the CSSBAD report below: which declaration in the
	 * block was the last good one, and how far in the bad opcode sat.
	 * A block is a flat run of generated code, so "the previous opcode"
	 * names the handler that over-consumed -- which is the one thing the
	 * old one-line report could not say, and the reason gitlab.com and
	 * vimeo.com each cost a round of guessing in the 2026-09-04 sweep. */
	const css_code_t *base = style->bytecode;
	uint32_t total = style->used;
	int prev_op = -1;
	uint32_t prev_left = style->used;

	while (s.used > 0) {
		opcode_t op;
		css_error error;
		css_code_t opv = *s.bytecode;

		advance_bytecode(&s, sizeof(opv));

		op = getOpcode(opv);

		if (op == CSS_PROP_CUSTOM_DEF || op == CSS_PROP_PENDING) {
			error = css__cascade_custom(opv, &s, state);
			if (error != CSS_OK)
				return error;
			if (state->seq_pinned == false)
				state->current_seq++;
			continue;
		}

		/* prop_dispatch[] has CSS_N_PROPERTIES entries and the opcode
		 * field is ten bits wide, so a corrupt or overrun stream
		 * indexes past the end and calls whatever lies beyond it --
		 * an immediate jump into unrelated code. The bytecode is
		 * generated, so this can only be reached once something else
		 * has already gone wrong; stop the block rather than take the
		 * jump, and say so once. */
		if (op >= CSS_N_PROPERTIES) {
			extern void nsk_log(const char *);
			static int budget = 8;

			if (budget > 0) {
				char b[192];

				budget--;
				snprintf(b, sizeof(b),
					 "CSSBAD opcode=%u opv=%08x left=%u "
					 "of=%u at=%u after=%d took=%u base=%p\n",
					 (unsigned) op, (unsigned) opv,
					 (unsigned) s.used, (unsigned) total,
					 (unsigned) (total - s.used - 1),
					 prev_op,
					 (unsigned) (prev_left - s.used - 1),
					 (void *) base);
				nsk_log(b);
			}
			return CSS_OK;
		}

		error = prop_dispatch[op].cascade(opv, &s, state);
		if (error != CSS_OK)
			return error;

		prev_op = (int) op;
		prev_left = s.used;

		if (state->seq_pinned == false)
			state->current_seq++;
	}

	return CSS_OK;
}

css_error cascade_style(const css_style *style, css_select_state *state)
{
	/* The cascade position advances per DECLARATION, not per block
	 * (cascade_style_at() does the counting). Per block was enough while
	 * declarations were only ever offered in source order -- within a block
	 * the later one simply overwrote the earlier. It stopped being enough
	 * once var() declarations were held back and replayed after the
	 * cascade: replayed at its block's shared position, such a declaration
	 * ties with every sibling in the same rule, and the tie goes to
	 * whoever ran last -- the replay. So a var() declaration silently beat
	 * the plain one written BELOW it.
	 *
	 * nytimes' right rail is that bug: `grid-column-gap: calc(var(...)*2 +
	 * 1px)` followed by `grid-column-gap: calc(1rem - 1px)` in one rule.
	 * The wide gap won, six 1fr tracks were squeezed to nothing, and the
	 * skeleton cards -- 150px of pure gap -- overflowed their 113px column
	 * and ran into each other. */
	return cascade_style_at(style, state);
}

/**
 * Build the custom property environment of the element and its pseudo
 * elements, and hand it to the computed styles.
 */
static css_error css__select_finalise_custom(css_select_state *state)
{
	css_computed_style *base_style =
			state->results->styles[CSS_PSEUDO_ELEMENT_NONE];
	css_custom_props *base = NULL;
	css_error error;
	uint32_t i;

	error = css__custom_env_finalise(
			&state->custom[CSS_PSEUDO_ELEMENT_NONE],
			state->parent_custom, &base);
	if (error != CSS_OK)
		return error;

	/* The style takes the reference */
	css__custom_props_unref(base_style->custom);
	base_style->custom = base;

	/* A pseudo element resolves var() against the environment of the
	 * element it belongs to, plus whatever it defines for itself. */
	for (i = CSS_PSEUDO_ELEMENT_NONE + 1;
			i < CSS_PSEUDO_ELEMENT_COUNT; i++) {
		css_custom_props *props = NULL;

		if (state->results->styles[i] == NULL)
			continue;

		error = css__custom_env_finalise(&state->custom[i], base,
				&props);
		if (error != CSS_OK)
			return error;

		css__custom_props_unref(state->results->styles[i]->custom);
		state->results->styles[i]->custom = props;
	}

	return CSS_OK;
}

/**
 * Hold a flow-relative declaration back until the cascade has run.
 *
 * Its rank -- origin, specificity, cascade position, layer, tree context,
 * importance -- is recorded now, exactly as css__cascade_custom() records a
 * declaration waiting for var(), so that when it is replayed against its
 * physical property it neither gains nor loses the cascade.
 */
css_error css__select_defer_logical(css_select_state *state,
		css_code_t opv, const css_code_t *words, uint32_t n_words,
		struct css_stylesheet *sheet)
{
	css_logical_decl *d;

	if (state->n_logical == state->logical_alloc) {
		uint32_t alloc = state->logical_alloc == 0 ?
				8 : state->logical_alloc * 2;
		css_logical_decl *l = realloc(state->logical,
				alloc * sizeof(css_logical_decl));

		if (l == NULL)
			return CSS_NOMEM;

		state->logical = l;
		state->logical_alloc = alloc;
	}

	d = &state->logical[state->n_logical++];
	d->opv = opv;
	d->n_words = (uint8_t) n_words;
	if (n_words > 0)
		memcpy(d->words, words, n_words * sizeof(css_code_t));
	d->sheet = sheet;
	d->specificity = state->current_specificity;
	d->seq = state->current_seq;
	d->origin = (uint8_t) state->current_origin;
	d->pseudo = (uint8_t) state->current_pseudo;
	d->important = isImportant(opv);
	d->layer = (uint8_t) state->current_layer;
	d->scoped = state->current_scoped;
	d->visited = state->current_visited;

	return CSS_OK;
}

/**
 * Substitute and apply the declarations held back for var().
 *
 * Each is applied at the cascade position it originally held, so a
 * declaration that lost the cascade to a later one still loses, and one that
 * won still wins. A declaration whose substitution fails -- an unknown
 * custom property with no fallback, a cycle, or a value that does not parse
 * once substituted -- is invalid at computed-value time, which means it
 * never took part in the cascade at all: we simply drop it.
 */
static css_error css__select_resolve_pending(css_select_state *state)
{
	uint32_t saved_seq = state->current_seq;
	css_error error = CSS_OK;
	uint32_t i;


	for (i = 0; i < state->n_pending; i++) {
		const css_pending_decl *p = &state->pending[i];
		css_computed_style *computed;
		css_style *style = NULL;

		computed = state->results->styles[p->pseudo];
		if (computed == NULL)
			continue;

		error = css__custom_resolve(p->blob, computed->custom, &style);
		if (error == CSS_INVALID) {
			/* Invalid at computed-value time. The declaration is
			 * NOT dropped: CSS Variables 1 section 3 keeps it in
			 * the cascade and makes its value `unset`, so a rule
			 * it outranks must not show through. redhat.com's
			 * footer links rely on it -- an `!important`
			 * `text-decoration-color:light-dark(var(--undefined),
			 * var(--undefined))` has to beat the grey an earlier
			 * rule set and leave the initial currentColor. */
			error = css__custom_unset(p->blob, &style);
			if (error == CSS_INVALID) {
				/* No handler for `unset`: nothing better to
				 * do than let the declaration disappear. */
				error = CSS_OK;
				continue;
			}
		}
		if (error != CSS_OK)
			break;

		if (p->important)
			css__make_style_important(style);

		state->current_pseudo = p->pseudo;
		state->computed = computed;
		state->current_origin = (css_origin) p->origin;
		state->current_specificity = p->specificity;
		state->current_seq = p->seq;
		state->current_layer = p->layer;
		state->current_scoped = p->scoped;
		state->current_visited = p->visited != 0;

		/* One declaration, one cascade position. A shorthand expands
		 * to a fistful of longhands, and letting the position walk on
		 * through them lets a declaration replayed from the past
		 * outrank the declarations that legitimately follow it:
		 * hellomagazine.com's section headings are
		 * `font:600 2.375rem/1 var(--font-family-secondary)` followed
		 * three declarations later by `@media(min-width:48rem){
		 * font-size:70px}`, and the shorthand's font-size landed past
		 * the media rule and held the heading at half size. */
		state->seq_pinned = true;
		error = cascade_style_at(style, state);
		state->seq_pinned = false;

		css__stylesheet_style_destroy(style);

		if (error != CSS_OK)
			break;
	}

	state->current_seq = saved_seq;

	return error;
}

/**
 * Compare two declarations of equal origin and importance.
 *
 * The tree context decides first (CSS Cascade 5 6.2, "Context"): a normal
 * declaration from an OUTER tree beats one from a shadow tree it hosts,
 * whatever the specificities, and `!important` reverses that. This is what
 * lets a page override a web component's own `:host` rules -- the only lever
 * it has, since the component's sheet is not editable from outside.
 *
 * ibm.com's leadspace is the case that made it compulsory. Its two CTA
 * buttons sit in a `<c4d-button-group>` whose shadow sheet says
 *
 *	:host(c4d-button-group) { --c4d--button-group--item-count: 3;
 *		grid-template-columns: repeat(var(--c4d--button-group--item-count), 1fr) }
 *
 * -- the 3 being a fallback the component overwrites from script with the
 * real item count -- while the page's own sheet says
 *
 *	.leadspace-expanded__action--button-group { grid-template-columns: repeat(2, 1fr) }
 *
 * On specificity alone `:host(c4d-button-group)` (0,1,1) beats the class
 * (0,1,0), so the group was laid out as three columns; each button got a
 * third of the row and "Explore quantum advantage" wrapped onto three lines
 * with its arrow pushed out of the box.
 *
 * Then the cascade layer (CSS Cascade 5 6.1): within one origin, a
 * declaration inside an `@layer` block loses to an unlayered one whatever the
 * specificities, because unlayered declarations form the last, highest layer.
 * For `!important` that order is REVERSED, so unlayered important is the
 * weakest important declaration of its origin. Tailwind v4 sites live on this:
 * their preflight `*{margin:0}` is unlayered, and it has to beat the site's own
 * `@layer legacy { .a .b:not(#c)>:not(.d){margin:30px 0} }` -- otherwise
 * tomshardware.com opened with a 60px blank strip above its masthead.
 *
 * Then the specificity; on a tie the later declaration wins. Declarations are
 * normally offered in cascade order, which made a plain `>=` on specificity
 * enough, but the ones held back for var() substitution are applied after the
 * cascade has run, so their recorded position is what settles the tie for them.
 */
static inline bool css__wins_on_specificity(const prop_state *existing,
		bool important, const css_select_state *state)
{
	if (state->current_scoped != existing->scoped) {
		/* Normal: the outer tree wins. Important: the inner. */
		return important ?
				state->current_scoped > existing->scoped :
				state->current_scoped < existing->scoped;
	}

	/* CSS Cascade 5 6.1: element-attached styles come next, BEFORE the
	 * layers -- the style attribute beats every rule of its tree, a
	 * layered `!important` included (the layer test below would hand
	 * that one the win, earlier layers winning for important). Inline
	 * style is the only declaration of the node's own tree cascaded with
	 * specificity UINT32_MAX; animations share the marker but sit in
	 * tree context 0 and are settled above. */
	if ((state->current_specificity == UINT32_MAX) !=
			(existing->specificity == UINT32_MAX))
		return state->current_specificity == UINT32_MAX;

	if (state->current_layer != existing->layer) {
		/* CSS Cascade 5 6.1: a later layer wins, and unlayered wins
		 * over every layer of its origin. `!important` reverses the
		 * whole order, earlier layers included.
		 *
		 * Ranking layers only as layered-vs-unlayered, which is all
		 * this did before, left specificity to decide between two
		 * NAMED layers -- and a design system's whole point is that a
		 * later layer's less specific rule wins. www.firefox.com puts
		 * `a:link{color:var(--fl-theme-color-link)}` (0,1,1) in
		 * `@layer defaults` and `.fl-button{color:var(
		 * --button-text-color)}` (0,1,0) in `@layer components`, so
		 * specificity painted the "Get Firefox" label the dark theme's
		 * link purple instead of white. */
		uint32_t la = css__layer_order(state->current_layer);
		uint32_t lb = css__layer_order(existing->layer);

		return important ? (la < lb) : (la > lb);
	}

	if (state->current_specificity != existing->specificity)
		return state->current_specificity > existing->specificity;

	return state->current_seq >= existing->seq;
}

/**
 * Decide whether a declaration replaces the one that currently holds a slot.
 *
 * \param existing           Rank of the declaration holding the slot
 * \param important          Whether the new declaration is important
 * \param state              Selection state (supplies the new declaration's
 *                           origin, specificity and cascade position)
 * \param explicit_default   Any explicit defaulting keyword on the new one
 * \return true if the new declaration wins, in which case \a existing is
 *         updated to describe it
 */
static bool css__outranks(prop_state *existing, bool important,
		css_select_state *state, enum flag_value explicit_default)
{
	bool outranks = false;

	/* Sorting on origin & importance gives the following:
	 *
	 *           | UA, - | UA, i | USER, - | USER, i | AUTHOR, - | AUTHOR, i
	 *           |----------------------------------------------------------
	 * UA    , - |   S       Y       Y          Y         Y           Y
	 * UA    , i |   -       S       -          -         -           -
	 * USER  , - |   -       Y       S          Y         Y           Y
	 * USER  , i |   -       Y       -          S         -           -
	 * AUTHOR, - |   -       Y       -          Y         S           Y
	 * AUTHOR, i |   -       Y       -          Y         -           S
	 *
	 * This is the CSS 2.1 6.4.1 order, lowest to highest:
	 *
	 *   UA normal < user normal < author normal
	 *             < author important < user important < UA important
	 *
	 * Stock libcss treats `!important` in a UA sheet as meaningless (the
	 * CSS1 rule), which put UA,i level with UA,- and let any author
	 * declaration override it. The port relies on the spec order: the ad
	 * blocker's `[class*="ad-slot"] { display: none !important }` in the
	 * UA-origin res/adblock.css has to beat the site's own `display` --
	 * without that, theguardian.com kept eight 298px blank ad bands and a
	 * 300px rail that squeezed "Most popular" to 651px of its 960.
	 *
	 * Where the columns represent the origin/importance of the property
	 * being considered and the rows represent the origin/importance of
	 * the existing property.
	 *
	 * - means that the existing property must be preserved
	 * Y means that the new property must be applied
	 * S means that the specificities of the rules must be considered.
	 *
	 * If specificities are considered, the highest specificity wins.
	 * If specificities are equal, then the rule defined last wins.
	 *
	 * We have no need to explicitly consider the ordering of rules if
	 * the specificities are the same because:
	 *
	 * a) We process stylesheets in order
	 * b) The selector hash chains within a sheet are ordered such that
	 *    more specific rules come after less specific ones and, when
	 *    specificities are identical, rules defined later occur after
	 *    those defined earlier.
	 *
	 * Therefore, where we consider specificity, below, the property
	 * currently being considered will always be applied if its specificity
	 * is greater than or equal to that of the existing property.
	 */

	if (existing->set == 0) {
		/* Property hasn't been set before, new one wins */
		outranks = true;
	} else {
		assert(CSS_ORIGIN_UA < CSS_ORIGIN_USER);
		assert(CSS_ORIGIN_USER < CSS_ORIGIN_AUTHOR);

		if (existing->origin < state->current_origin) {
			/* New origin has more weight than existing one.
			 * Thus, new property wins -- unless the existing one
			 * is important, which lifts it above every origin
			 * heavier than itself (UA, i and USER, i). */
			if (existing->important == 0) {
				outranks = true;
			}
		} else if (existing->origin == state->current_origin) {
			/* Origins are identical, consider importance */
			if (existing->important == 0 && important) {
				/* New is more important than old. */
				outranks = true;
			} else if (existing->important && important == false) {
				/* Old is more important than new */
			} else {
				/* Same importance, consider specificity */
				if (css__wins_on_specificity(existing,
						important, state)) {
					outranks = true;
				}
			}
		} else {
			/* Existing origin has more weight than new one.
			 * Thus, existing property wins, except when the new
			 * one is important -- the new origin is lighter, so
			 * it is UA or USER, and either outranks everything
			 * heavier once marked important. */
			if (important) {
				outranks = true;
			}
		}
	}

	if (outranks) {
		/* The new property is about to replace the old one.
		 * Update our state to reflect this. */
		existing->set = 1;
		existing->specificity = state->current_specificity;
		existing->seq = state->current_seq;
		existing->origin = state->current_origin;
		existing->important = important;
		existing->layer = state->current_layer;
		existing->scoped = state->current_scoped;
		existing->explicit_default = explicit_default;
	}

	return outranks;
}

/* Internally exported function, documented in select/select.h */
bool css__outranks_existing(uint16_t op, bool important,
		css_select_state *state, enum flag_value explicit_default)
{
	/* A `:visited` rule may only paint. Refusing here rather than in
	 * cascade_style_at() is deliberate: the property handler has already
	 * walked the declaration's operands off the bytecode by the time it
	 * asks, so a refusal costs nothing and leaves the stream aligned,
	 * whereas skipping the dispatch would need every operand layout
	 * repeated at the skip site. */
	if (state->current_visited && visited_may_set(op) == false)
		return false;

	return css__outranks(&state->props[op][state->current_pseudo],
			important, state, explicit_default);
}

/******************************************************************************
 * Debug helpers                                                              *
 ******************************************************************************/
#ifdef DEBUG_CHAIN_MATCHING
void dump_chain(const css_selector *selector)
{
	const css_selector_detail *detail = &selector->data;

	if (selector->data.comb != CSS_COMBINATOR_NONE)
		dump_chain(selector->combinator);

	if (selector->data.comb == CSS_COMBINATOR_ANCESTOR)
		fprintf(stderr, " ");
	else if (selector->data.comb == CSS_COMBINATOR_SIBLING)
		fprintf(stderr, " + ");
	else if (selector->data.comb == CSS_COMBINATOR_PARENT)
		fprintf(stderr, " > ");

	do {
		switch (detail->type) {
		case CSS_SELECTOR_ELEMENT:
			if (lwc_string_length(detail->name) == 1 &&
				lwc_string_data(detail->name)[0] == '*' &&
					detail->next == 1) {
				break;
			}
			fprintf(stderr, "%.*s",
					(int) lwc_string_length(detail->name),
					lwc_string_data(detail->name));
			break;
		case CSS_SELECTOR_CLASS:
			fprintf(stderr, ".%.*s",
					(int) lwc_string_length(detail->name),
					lwc_string_data(detail->name));
			break;
		case CSS_SELECTOR_ID:
			fprintf(stderr, "#%.*s",
					(int) lwc_string_length(detail->name),
					lwc_string_data(detail->name));
			break;
		case CSS_SELECTOR_PSEUDO_CLASS:
		case CSS_SELECTOR_PSEUDO_ELEMENT:
			fprintf(stderr, ":%.*s",
					(int) lwc_string_length(detail->name),
					lwc_string_data(detail->name));

			if (detail->value != NULL) {
				fprintf(stderr, "(%.*s)",
					(int) lwc_string_length(detail->value),
					lwc_string_data(detail->value));
			}
			break;
		case CSS_SELECTOR_ATTRIBUTE:
			fprintf(stderr, "[%.*s]",
					(int) lwc_string_length(detail->name),
					lwc_string_data(detail->name));
			break;
		case CSS_SELECTOR_ATTRIBUTE_EQUAL:
			fprintf(stderr, "[%.*s=\"%.*s\"]",
					(int) lwc_string_length(detail->name),
					lwc_string_data(detail->name),
					(int) lwc_string_length(detail->value),
					lwc_string_data(detail->value));
			break;
		case CSS_SELECTOR_ATTRIBUTE_DASHMATCH:
			fprintf(stderr, "[%.*s|=\"%.*s\"]",
					(int) lwc_string_length(detail->name),
					lwc_string_data(detail->name),
					(int) lwc_string_length(detail->value),
					lwc_string_data(detail->value));
			break;
		case CSS_SELECTOR_ATTRIBUTE_INCLUDES:
			fprintf(stderr, "[%.*s~=\"%.*s\"]",
					(int) lwc_string_length(detail->name),
					lwc_string_data(detail->name),
					(int) lwc_string_length(detail->value),
					lwc_string_data(detail->value));
			break;
		case CSS_SELECTOR_ATTRIBUTE_PREFIX:
			fprintf(stderr, "[%.*s^=\"%.*s\"]",
					(int) lwc_string_length(detail->name),
					lwc_string_data(detail->name),
					(int) lwc_string_length(detail->value),
					lwc_string_data(detail->value));
			break;
		case CSS_SELECTOR_ATTRIBUTE_SUFFIX:
			fprintf(stderr, "[%.*s$=\"%.*s\"]",
					(int) lwc_string_length(detail->name),
					lwc_string_data(detail->name),
					(int) lwc_string_length(detail->value),
					lwc_string_data(detail->value));
			break;
		case CSS_SELECTOR_ATTRIBUTE_SUBSTRING:
			fprintf(stderr, "[%.*s*=\"%.*s\"]",
					(int) lwc_string_length(detail->name),
					lwc_string_data(detail->name),
					(int) lwc_string_length(detail->value),
					lwc_string_data(detail->value));
			break;
		}

		if (detail->next)
			detail++;
		else
			detail = NULL;
	} while (detail);
}
#endif

