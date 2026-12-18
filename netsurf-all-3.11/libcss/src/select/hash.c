/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 * Copyright 2009 John-Mark Bell <jmb@netsurf-browser.org>
 */

#include <stdio.h>
#include <string.h>

#include <libcss/hint.h>

#include "stylesheet.h"
#include "select/hash.h"
#include "select/mq.h"
#include "utils/utils.h"

typedef struct hash_entry {
	const css_selector *sel;
	/* The name this entry is filed under (borrowed from the selector's
	 * own detail, so it lives exactly as long as the membership does).
	 * For the class table the key is CHOSEN -- the least-populated class
	 * of the subject compound, not blindly the first one. Airbnb writes
	 * every RTL rule as `.dir.atm_xxx`: keying on the first class put
	 * 7955 selectors in ONE chain, and since 95% of the page's elements
	 * carry `dir`, nearly every select walked all of them (9044
	 * node_has_class callbacks per element, 92M over the load). Keyed on
	 * the selective class the same lookup touches a handful. */
	lwc_string *key;
	css_chain_bloom sel_chain_bloom;
	struct hash_entry *next;
} hash_entry;

typedef struct hash_t {
#define DEFAULT_SLOTS (1<<6)
	size_t n_slots;
	/* Live entries, so insertion knows when to grow. The table never
	 * grew before: youtube-sized sheets put 18K+ distinct class names
	 * into 64 slots, ~300 per chain, and every per-class lookup walked
	 * one such chain per sheet per element. */
	size_t n_entries;

	hash_entry *slots;
} hash_t;

/* Grow when a table holds more than GROW_LOAD entries per slot, doubling
 * up to MAX_SLOTS. 4 keeps chains at a handful of entries while never
 * spending more than ~2x the entries' own memory on slot heads. */
#define GROW_LOAD 4
#define MAX_SLOTS (1<<14)
/** Most distinct class chains an `:is()`-keyed selector is filed under. */
#define IS_KEYS_MAX 16

/* One chain per distinct attribute name; see hash.h. A linear array --
 * real sheets key a couple dozen names at most, and the find side walks
 * it once per sheet per element anyway. */
typedef struct attr_chain {
	lwc_string *name;		/* Owned ref: the filed attribute name */
	hash_entry head;
} attr_chain;

struct css_selector_hash {
	hash_t elements;

	hash_t classes;

	hash_t ids;

	hash_entry universal;

	attr_chain *attrs;
	size_t n_attrs;

	size_t hash_size;
};

static hash_entry empty_slot;

static inline lwc_string *_class_name(const css_selector *selector);
static inline lwc_string *_id_name(const css_selector *selector);
static inline lwc_string *_attr_name(const css_selector *selector);
static uint32_t _is_class_keys(const css_selector *selector,
		lwc_string **keys, uint32_t max);
static css_error _insert_into_chain(css_selector_hash *ctx, hash_entry *head,
		const css_selector *selector, lwc_string *key,
		const css_chain_bloom *bloom);
static css_error _remove_from_chain(css_selector_hash *ctx, hash_entry *head,
		const css_selector *selector);
static lwc_string *_choose_class_key(const hash_t *classes,
		const css_selector *selector);
static void _maybe_grow(css_selector_hash *ctx, hash_t *table);

static css_error _iterate_elements(
		const struct css_hash_selection_requirments *req,
		const css_selector **current,
		const css_selector ***next);
static css_error _iterate_classes(
		const struct css_hash_selection_requirments *req,
		const css_selector **current,
		const css_selector ***next);
static css_error _iterate_ids(
		const struct css_hash_selection_requirments *req,
		const css_selector **current,
		const css_selector ***next);
static css_error _iterate_universal(
		const struct css_hash_selection_requirments *req,
		const css_selector **current,
		const css_selector ***next);
static css_error _iterate_attrs(
		const struct css_hash_selection_requirments *req,
		const css_selector **current,
		const css_selector ***next);



/* Get case insensitive hash value for a name.
 * All element/class/id names are known to have their insensitive ptr set. */
#define _hash_name(name) \
	lwc_string_hash_value(name->insensitive)


/* No bytecode if rule body is empty or wholly invalid --
 * Only interested in rules with bytecode */
#define RULE_HAS_BYTECODE(r) \
	(((css_rule_selector *)(r->sel->rule))->style != NULL)


/**
 * Test first selector on selector chain for having matching element name.
 *
 *   If source of rule is element or universal hash, we know the
 *   element name is a match.  If it comes from the class or id hash,
 *   we have to test for a match.
 *
 * \param selector	selector chain head to test
 * \param qname		element name to look for
 * \return true iff chain head doesn't fail to match element name
 */
static inline bool _chain_good_for_element_name(const css_selector *selector,
		const css_qname *qname, const lwc_string *uni)
{
	if (selector->data.qname.name != uni) {
		bool match;
		if (lwc_string_caseless_isequal(
				selector->data.qname.name, qname->name,
				&match) == lwc_error_ok && match == false) {
			return false;
		}
	}

	return true;
}


/**
 * Create a hash
 *
 * \param hash   Pointer to location to receive result
 * \return CSS_OK on success, appropriate error otherwise
 */
css_error css__selector_hash_create(css_selector_hash **hash)
{
	css_selector_hash *h;

	if (hash == NULL)
		return CSS_BADPARM;

	h = calloc(1, sizeof(css_selector_hash));
	if (h == NULL)
		return CSS_NOMEM;

	/* Element hash */
	h->elements.slots = calloc(DEFAULT_SLOTS, sizeof(hash_entry));
	if (h->elements.slots == NULL) {
		free(h);
		return CSS_NOMEM;
	}
	h->elements.n_slots = DEFAULT_SLOTS;

	/* Class hash */
	h->classes.slots = calloc(DEFAULT_SLOTS, sizeof(hash_entry));
	if (h->classes.slots == NULL) {
		free(h->elements.slots);
		free(h);
		return CSS_NOMEM;
	}
	h->classes.n_slots = DEFAULT_SLOTS;

	/* ID hash */
	h->ids.slots = calloc(DEFAULT_SLOTS, sizeof(hash_entry));
	if (h->ids.slots == NULL) {
		free(h->classes.slots);
		free(h->elements.slots);
		free(h);
		return CSS_NOMEM;
	}
	h->ids.n_slots = DEFAULT_SLOTS;

	/* Universal chain head already initiliased by calloc of `h`. */

	h->hash_size = sizeof(css_selector_hash) +
			DEFAULT_SLOTS * sizeof(hash_entry) +
			DEFAULT_SLOTS * sizeof(hash_entry) +
			DEFAULT_SLOTS * sizeof(hash_entry);

	*hash = h;

	return CSS_OK;
}

/**
 * Destroy a hash
 *
 * \param hash  The hash to destroy
 * \return CSS_OK on success, appropriate error otherwise
 */
css_error css__selector_hash_destroy(css_selector_hash *hash)
{
	hash_entry *d, *e;
	uint32_t i;

	if (hash == NULL)
		return CSS_BADPARM;

	/* Element hash */
	for (i = 0; i < hash->elements.n_slots; i++) {
		for (d = hash->elements.slots[i].next; d != NULL; d = e) {
			e = d->next;

			free(d);
		}
	}
	free(hash->elements.slots);

	/* Class hash */
	for (i = 0; i < hash->classes.n_slots; i++) {
		for (d = hash->classes.slots[i].next; d != NULL; d = e) {
			e = d->next;

			free(d);
		}
	}
	free(hash->classes.slots);

	/* ID hash */
	for (i = 0; i < hash->ids.n_slots; i++) {
		for (d = hash->ids.slots[i].next; d != NULL; d = e) {
			e = d->next;

			free(d);
		}
	}
	free(hash->ids.slots);

	/* Universal chain */
	for (d = hash->universal.next; d != NULL; d = e) {
		e = d->next;

		free(d);
	}

	/* Attribute chains */
	for (i = 0; i < hash->n_attrs; i++) {
		for (d = hash->attrs[i].head.next; d != NULL; d = e) {
			e = d->next;

			free(d);
		}
		lwc_string_unref(hash->attrs[i].name);
	}
	free(hash->attrs);

	free(hash);

	return CSS_OK;
}

/**
 * Insert an item into a hash
 *
 * \param hash      The hash to insert into
 * \param selector  Pointer to selector
 * \return CSS_OK on success, appropriate error otherwise
 */
css_error css__selector_hash_insert(css_selector_hash *hash,
		const css_selector *selector)
{
	uint32_t index, mask;
	lwc_string *name;
	css_error error;

	if (hash == NULL || selector == NULL)
		return CSS_BADPARM;

	/* Work out which hash to insert into */
	if ((name = _id_name(selector)) != NULL) {
		/* Named ID */
		mask = hash->ids.n_slots - 1;
		index = _hash_name(name) & mask;

		error = _insert_into_chain(hash, &hash->ids.slots[index],
				selector, name, NULL);
		if (error == CSS_OK) {
			hash->ids.n_entries++;
			_maybe_grow(hash, &hash->ids);
		}
	} else if ((name = _choose_class_key(&hash->classes,
			selector)) != NULL) {
		/* Named class */
		mask = hash->classes.n_slots - 1;
		index = _hash_name(name) & mask;

		error = _insert_into_chain(hash, &hash->classes.slots[index],
				selector, name, NULL);
		if (error == CSS_OK) {
			hash->classes.n_entries++;
			_maybe_grow(hash, &hash->classes);
		}
	} else if (lwc_string_length(selector->data.qname.name) != 1 ||
			lwc_string_data(selector->data.qname.name)[0] != '*') {
		/* Named element */
		name = selector->data.qname.name;
		mask = hash->elements.n_slots - 1;
		index = _hash_name(name) & mask;

		error = _insert_into_chain(hash, &hash->elements.slots[index],
				selector, name, NULL);
		if (error == CSS_OK) {
			hash->elements.n_entries++;
			_maybe_grow(hash, &hash->elements);
		}
	} else if ((name = _attr_name(selector)) != NULL) {
		/* Keyed on an attribute name: find or create its chain.
		 * Interned-pointer identity -- the same spelling is the same
		 * string; a different spelling gates through its own chain. */
		attr_chain *c = NULL;
		size_t i;

		for (i = 0; i < hash->n_attrs; i++) {
			if (hash->attrs[i].name == name) {
				c = &hash->attrs[i];
				break;
			}
		}

		if (c == NULL) {
			attr_chain *grown = realloc(hash->attrs,
					(hash->n_attrs + 1) *
						sizeof(attr_chain));
			if (grown == NULL)
				return CSS_NOMEM;
			hash->attrs = grown;
			c = &hash->attrs[hash->n_attrs];
			memset(c, 0, sizeof(*c));
			c->name = lwc_string_ref(name);
			hash->n_attrs++;
			hash->hash_size += sizeof(attr_chain);
		}

		error = _insert_into_chain(hash, &c->head, selector, name,
				NULL);
	} else {
		lwc_string *keys[IS_KEYS_MAX];
		uint32_t nkeys = _is_class_keys(selector, keys, IS_KEYS_MAX);

		if (nkeys > 0) {
			/* `:is(.a:x, .b.y)`: a subject keyed on nothing of its
			 * own, but every alternative names a class, so a node
			 * matching it carries one of them. File the selector
			 * under EACH -- the class chains between them see
			 * exactly the nodes the universal chain would have
			 * offered it usefully. Parcel's CSS modules write
			 * every state rule this way (`:is(.x:active,
			 * .x.active)`), and nytimes.com had 210 of them in the
			 * universal chain: 222 rules considered for every
			 * element, 657 has_class probes per selection, 6-10 s
			 * per full re-box (2026-09-07). The match loop skips
			 * the copies a node with two of the classes would
			 * meet twice. */
			uint32_t k;

			error = CSS_OK;
			for (k = 0; k < nkeys; k++) {
				mask = hash->classes.n_slots - 1;
				index = _hash_name(keys[k]) & mask;

				error = _insert_into_chain(hash,
						&hash->classes.slots[index],
						selector, keys[k], NULL);
				if (error != CSS_OK) {
					/* Revert: the chains it did reach */
					while (k-- > 0) {
						mask = hash->classes.n_slots - 1;
						index = _hash_name(keys[k]) &
								mask;
						if (_remove_from_chain(hash,
							&hash->classes.slots[
								index],
							selector) == CSS_OK)
							hash->classes.n_entries--;
					}
					break;
				}
				hash->classes.n_entries++;
				_maybe_grow(hash, &hash->classes);
			}
		} else {
			/* Universal chain */
			error = _insert_into_chain(hash, &hash->universal,
					selector, NULL, NULL);
		}
	}

	return error;
}

/**
 * Remove an item from a hash
 *
 * \param hash      The hash to remove from
 * \param selector  Pointer to selector
 * \return CSS_OK on success, appropriate error otherwise
 */
css_error css__selector_hash_remove(css_selector_hash *hash,
		const css_selector *selector)
{
	uint32_t index, mask;
	lwc_string *name;
	css_error error;

	if (hash == NULL || selector == NULL)
		return CSS_BADPARM;

	/* Work out which hash to remove from */
	if ((name = _id_name(selector)) != NULL) {
		/* Named ID */
		mask = hash->ids.n_slots - 1;
		index = _hash_name(name) & mask;

		error = _remove_from_chain(hash, &hash->ids.slots[index],
				selector);
		if (error == CSS_OK)
			hash->ids.n_entries--;
	} else if ((name = _class_name(selector)) != NULL) {
		/* Named class: the key was chosen by chain population at
		 * insert time, so it can be ANY of the subject's classes --
		 * try each one's chain until the selector is found. */
		const css_selector_detail *detail = &selector->data;

		mask = hash->classes.n_slots - 1;
		error = CSS_INVALID;

		do {
			if (detail->type == CSS_SELECTOR_CLASS &&
					detail->negate == 0) {
				index = _hash_name(detail->qname.name) & mask;
				error = _remove_from_chain(hash,
						&hash->classes.slots[index],
						selector);
				if (error == CSS_OK) {
					hash->classes.n_entries--;
					break;
				}
			}

			if (detail->next)
				detail++;
			else
				detail = NULL;
		} while (detail != NULL);
	} else if (lwc_string_length(selector->data.qname.name) != 1 ||
			lwc_string_data(selector->data.qname.name)[0] != '*') {
		/* Named element */
		mask = hash->elements.n_slots - 1;
		index = _hash_name(selector->data.qname.name) & mask;

		error = _remove_from_chain(hash, &hash->elements.slots[index],
				selector);
		if (error == CSS_OK)
			hash->elements.n_entries--;
	} else if ((name = _attr_name(selector)) != NULL) {
		/* Attribute-keyed: it was filed under its first positive attr
		 * name, which is what _attr_name() returns again. The chain
		 * stays even when emptied -- names are few and the find side
		 * skips an empty head for free. */
		size_t i;

		error = CSS_INVALID;
		for (i = 0; i < hash->n_attrs; i++) {
			if (hash->attrs[i].name == name) {
				error = _remove_from_chain(hash,
						&hash->attrs[i].head,
						selector);
				break;
			}
		}
	} else {
		lwc_string *keys[IS_KEYS_MAX];
		uint32_t nkeys = _is_class_keys(selector, keys, IS_KEYS_MAX);

		if (nkeys > 0) {
			/* Filed under every alternative's class: see the
			 * insert side. */
			uint32_t k;

			error = CSS_OK;
			for (k = 0; k < nkeys; k++) {
				css_error e;

				mask = hash->classes.n_slots - 1;
				index = _hash_name(keys[k]) & mask;
				e = _remove_from_chain(hash,
						&hash->classes.slots[index],
						selector);
				if (e == CSS_OK)
					hash->classes.n_entries--;
				else
					error = e;
			}
		} else {
			/* Universal chain */
			error = _remove_from_chain(hash, &hash->universal,
					selector);
		}
	}

	return error;
}

/**
 * Find the first selector that matches name
 *
 * \param hash      Hash to search
 * \param qname     Qualified name to match
 * \param iterator  Pointer to location to receive iterator function
 * \param matched   Pointer to location to receive selector
 * \return CSS_OK on success, appropriate error otherwise
 *
 * If nothing matches, CSS_OK will be returned and **matched == NULL
 */
css_error css__selector_hash_find(css_selector_hash *hash,
		const struct css_hash_selection_requirments *req,
		css_selector_hash_iterator *iterator,
		const css_selector ***matched)
{
	uint32_t index, mask;
	lwc_hash name_hash;
	hash_entry *head;

	if (hash == NULL || req == NULL || iterator == NULL || matched == NULL)
		return CSS_BADPARM;

	/* Find index */
	mask = hash->elements.n_slots - 1;

	if (lwc_string_caseless_hash_value(req->qname.name,
			&name_hash) != lwc_error_ok) {
		return CSS_NOMEM;
	}
	index = name_hash & mask;

	head = &hash->elements.slots[index];

	if (head->sel != NULL) {
		/* Search through chain for first match */
		while (head != NULL) {
			lwc_error lerror;
			bool match = false;

			lerror = lwc_string_isequal(
					req->qname.name->insensitive,
					head->sel->data.qname.name->insensitive,
					&match);
			if (lerror != lwc_error_ok)
				return css_error_from_lwc_error(lerror);

			if (match && RULE_HAS_BYTECODE(head)) {
				if (css_chain_bloom_in(
						&head->sel_chain_bloom,
						req->node_bloom) &&
				    mq_rule_good_for_media(head->sel->rule,
						req->unit_ctx, req->media,
						req->str)) {
					/* Found a match */
					break;
				}
			}

			head = head->next;
		}

		if (head == NULL)
			head = &empty_slot;
	}

	(*iterator) = _iterate_elements;
	(*matched) = (const css_selector **) head;

	return CSS_OK;
}

/**
 * Find the first selector that has a class that matches name
 *
 * \param hash      Hash to search
 * \param name      Name to match
 * \param iterator  Pointer to location to receive iterator function
 * \param matched   Pointer to location to receive selector
 * \return CSS_OK on success, appropriate error otherwise
 *
 * If nothing matches, CSS_OK will be returned and **matched == NULL
 */
css_error css__selector_hash_find_by_class(css_selector_hash *hash,
		const struct css_hash_selection_requirments *req,
		css_selector_hash_iterator *iterator,
		const css_selector ***matched)
{
	uint32_t index, mask;
	lwc_hash class_hash;
	hash_entry *head;

	if (hash == NULL || req == NULL || req->class == NULL ||
			iterator == NULL || matched == NULL)
		return CSS_BADPARM;

	/* Find index */
	mask = hash->classes.n_slots - 1;

	if (lwc_string_caseless_hash_value(req->class,
			&class_hash) != lwc_error_ok) {
		return CSS_NOMEM;
	}
	index = class_hash & mask;

	head = &hash->classes.slots[index];

	if (head->sel != NULL) {
		/* Search through chain for first match. The comparison is
		 * against the entry's FILED key: keys are chosen per-entry
		 * now, and deriving the name from the selector again would
		 * disagree with the filing whenever the chosen key was not
		 * the first class. */
		while (head != NULL) {
			lwc_error lerror;
			lwc_string *n;
			bool match = false;

			n = head->key;
			if (n != NULL) {
				lerror = lwc_string_isequal(
						req->class->insensitive,
						n->insensitive, &match);
				if (lerror != lwc_error_ok)
					return css_error_from_lwc_error(lerror);

				if (match && RULE_HAS_BYTECODE(head)) {
					if (css_chain_bloom_in(
							&head->sel_chain_bloom,
							req->node_bloom) &&
					    _chain_good_for_element_name(
							head->sel,
							&(req->qname),
							req->str->universal) &&
					    mq_rule_good_for_media(
							head->sel->rule,
							req->unit_ctx,
							req->media,
							req->str)) {
						/* Found a match */
						break;
					}
				}
			}

			head = head->next;
		}

		if (head == NULL)
			head = &empty_slot;
	}

	(*iterator) = _iterate_classes;
	(*matched) = (const css_selector **) head;

	return CSS_OK;
}

/**
 * Find the first selector that has an ID that matches name
 *
 * \param hash      Hash to search
 * \param name      Name to match
 * \param iterator  Pointer to location to receive iterator function
 * \param matched   Pointer to location to receive selector
 * \return CSS_OK on success, appropriate error otherwise
 *
 * If nothing matches, CSS_OK will be returned and **matched == NULL
 */
css_error css__selector_hash_find_by_id(css_selector_hash *hash,
		const struct css_hash_selection_requirments *req,
		css_selector_hash_iterator *iterator,
		const css_selector ***matched)
{
	uint32_t index, mask;
	lwc_hash id_hash;
	hash_entry *head;

	if (hash == NULL || req == NULL || req->id == NULL ||
			iterator == NULL || matched == NULL)
		return CSS_BADPARM;

	/* Find index */
	mask = hash->ids.n_slots - 1;

	if (lwc_string_caseless_hash_value(req->id,
			&id_hash) != lwc_error_ok) {
		return CSS_NOMEM;
	}
	index = id_hash & mask;

	head = &hash->ids.slots[index];

	if (head->sel != NULL) {
		/* Search through chain for first match */
		while (head != NULL) {
			lwc_error lerror;
			lwc_string *n;
			bool match = false;

			n = _id_name(head->sel);
			if (n != NULL) {
				lerror = lwc_string_isequal(
						req->id->insensitive,
						n->insensitive, &match);
				if (lerror != lwc_error_ok)
					return css_error_from_lwc_error(lerror);

				if (match && RULE_HAS_BYTECODE(head)) {
					if (css_chain_bloom_in(
							&head->sel_chain_bloom,
							req->node_bloom) &&
					    _chain_good_for_element_name(
							head->sel,
							&req->qname,
							req->str->universal) &&
					    mq_rule_good_for_media(
							head->sel->rule,
							req->unit_ctx,
							req->media,
							req->str)) {
						/* Found a match */
						break;
					}
				}
			}

			head = head->next;
		}

		if (head == NULL)
			head = &empty_slot;
	}

	(*iterator) = _iterate_ids;
	(*matched) = (const css_selector **) head;

	return CSS_OK;
}

/**
 * Find the first universal selector
 *
 * \param hash      Hash to search
 * \param iterator  Pointer to location to receive iterator function
 * \param matched   Pointer to location to receive selector
 * \return CSS_OK on success, appropriate error otherwise
 *
 * If nothing matches, CSS_OK will be returned and **matched == NULL
 */
css_error css__selector_hash_find_universal(css_selector_hash *hash,
		const struct css_hash_selection_requirments *req,
		css_selector_hash_iterator *iterator,
		const css_selector ***matched)
{
	hash_entry *head;

	if (hash == NULL || req == NULL || iterator == NULL || matched == NULL)
		return CSS_BADPARM;

	head = &hash->universal;

	if (head->sel != NULL) {
		/* Search through chain for first match */
		while (head != NULL) {
			if (RULE_HAS_BYTECODE(head) &&
			    css_chain_bloom_in(
					&head->sel_chain_bloom,
					req->node_bloom) &&
			    mq_rule_good_for_media(head->sel->rule,
					req->unit_ctx, req->media,
					req->str)) {
				/* Found a match */
				break;
			}

			head = head->next;
		}

		if (head == NULL)
			head = &empty_slot;
	}

	(*iterator) = _iterate_universal;
	(*matched) = (const css_selector **) head;

	return CSS_OK;
}

/**
 * Number of distinct attribute names selectors are filed under
 */
uint32_t css__selector_hash_n_attr_keys(const css_selector_hash *hash)
{
	if (hash == NULL)
		return 0;

	return (uint32_t) hash->n_attrs;
}

/**
 * The i-th filed attribute name (borrowed; owned by the hash)
 */
lwc_string *css__selector_hash_attr_key(const css_selector_hash *hash,
		uint32_t i)
{
	if (hash == NULL || i >= hash->n_attrs)
		return NULL;

	return hash->attrs[i].name;
}

/**
 * Find the first selector in the i-th attribute chain
 *
 * The caller has already established that the node carries the attribute
 * (that is the whole point of the bucket), so this filters exactly like
 * the universal chain: bytecode, chain bloom and media. Subject element
 * names here are always universal -- a named subject files under the
 * element table instead.
 *
 * If nothing matches, CSS_OK will be returned and **matched == NULL
 */
css_error css__selector_hash_find_by_attr(css_selector_hash *hash,
		uint32_t i,
		const struct css_hash_selection_requirments *req,
		css_selector_hash_iterator *iterator,
		const css_selector ***matched)
{
	hash_entry *head;

	if (hash == NULL || req == NULL || iterator == NULL || matched == NULL
			|| i >= hash->n_attrs)
		return CSS_BADPARM;

	head = &hash->attrs[i].head;

	if (head->sel != NULL) {
		/* Search through chain for first match */
		while (head != NULL) {
			if (RULE_HAS_BYTECODE(head) &&
			    css_chain_bloom_in(
					&head->sel_chain_bloom,
					req->node_bloom) &&
			    mq_rule_good_for_media(head->sel->rule,
					req->unit_ctx, req->media,
					req->str)) {
				/* Found a match */
				break;
			}

			head = head->next;
		}

		if (head == NULL)
			head = &empty_slot;
	}

	(*iterator) = _iterate_attrs;
	(*matched) = (const css_selector **) head;

	return CSS_OK;
}

/**
 * Determine the memory-resident size of a hash
 *
 * \param hash  Hash to consider
 * \param size  Pointer to location to receive byte count
 * \return CSS_OK on success.
 *
 * \note The returned size will represent the size of the hash datastructures,
 *       and will not include the size of the data stored in the hash.
 */
css_error css__selector_hash_size(css_selector_hash *hash, size_t *size)
{
	if (hash == NULL || size == NULL)
		return CSS_BADPARM;

	*size = hash->hash_size;

	return CSS_OK;
}

/******************************************************************************
 * Private functions                                                          *
 ******************************************************************************/

/**
 * The class chains a subject keyed on nothing else can be filed under.
 *
 * Looks for the first non-negated `:is()` / `:where()` in the subject
 * compound whose every alternative has a non-negated class in ITS subject
 * compound (`_class_name()` of the alternative). A node the selector matches
 * must carry one of those classes, so filing the selector under each of them
 * is as complete as the universal chain and considered by far fewer nodes.
 * Repeated names (`:is(.x:active, .x.active)` -- the common shape) are
 * reported once.
 *
 * Anything short of that -- an alternative with no class, a nested list,
 * more names than \a max -- reports 0, and the caller keeps the universal
 * chain. Insert and remove both ask this, so the answer must not depend on
 * table state.
 *
 * \param selector  Selector to consider
 * \param keys      Receives the distinct class names (interned, unowned)
 * \param max       Capacity of \a keys
 * \return the number of names in \a keys, 0 if the subject is not keyable
 */
uint32_t _is_class_keys(const css_selector *selector, lwc_string **keys,
		uint32_t max)
{
	const css_selector_detail *detail = &selector->data;

	do {
		if (detail->type == CSS_SELECTOR_PSEUDO_CLASS &&
		    detail->value_type == CSS_SELECTOR_DETAIL_VALUE_SELECTORS &&
		    detail->negate == 0 &&
		    detail->value.selectors != NULL &&
		    detail->value.selectors->n_selectors > 0) {
			const char *pn = lwc_string_data(detail->qname.name);
			size_t pl = lwc_string_length(detail->qname.name);

			if ((pl == 2 && memcmp(pn, "is", 2) == 0) ||
			    (pl == 5 && memcmp(pn, "where", 5) == 0)) {
				const css_selector_list *list =
						detail->value.selectors;
				uint32_t i, n = 0;

				for (i = 0; i < list->n_selectors; i++) {
					lwc_string *name;
					uint32_t j;

					if (list->selectors[i] == NULL)
						return 0;
					name = _class_name(list->selectors[i]);
					if (name == NULL)
						return 0;
					for (j = 0; j < n; j++) {
						if (keys[j] == name)
							break;
					}
					if (j < n)
						continue;
					if (n == max)
						return 0;
					keys[n++] = name;
				}
				return n;
			}
		}

		if (detail->next)
			detail++;
		else
			detail = NULL;
	} while (detail != NULL);

	return 0;
}

/**
 * Retrieve the first class name in a selector, or NULL if none
 *
 * \param selector  Selector to consider
 * \return Pointer to class name, or NULL if none
 */
lwc_string *_class_name(const css_selector *selector)
{
	const css_selector_detail *detail = &selector->data;
	lwc_string *name = NULL;

	do {
		/* Ignore :not(.class) */
		if (detail->type == CSS_SELECTOR_CLASS && detail->negate == 0) {
			name = detail->qname.name;
			break;
		}

		if (detail->next)
			detail++;
		else
			detail = NULL;
	} while (detail != NULL);

	return name;
}

/**
 * Retrieve the first ID name in a selector, or NULL if none
 *
 * \param selector  Selector to consider
 * \return Pointer to ID name, or NULL if none
 */
lwc_string *_id_name(const css_selector *selector)
{
	const css_selector_detail *detail = &selector->data;
	lwc_string *name = NULL;

	do {
		/* Ignore :not(#id) */
		if (detail->type == CSS_SELECTOR_ID && detail->negate == 0) {
			name = detail->qname.name;
			break;
		}

		if (detail->next)
			detail++;
		else
			detail = NULL;
	} while (detail != NULL);

	return name;
}

/**
 * Retrieve the first positively-tested attribute name in a selector's
 * subject compound, or NULL if none.
 *
 * Only a plain, non-negated attribute test qualifies: `:not([x])` demands
 * absence, and a namespaced name may reach the client differently from the
 * bare gate probe, so both stay unkeyed (universal chain). Details inside
 * `:is()`/`:not()` argument lists live in nested selectors, not in this
 * detail array, so alternated attribute tests never key a chain.
 *
 * \param selector  Selector to consider
 * eturn Pointer to attribute name, or NULL if none
 */
lwc_string *_attr_name(const css_selector *selector)
{
	const css_selector_detail *detail = &selector->data;
	lwc_string *name = NULL;

	do {
		switch (detail->type) {
		case CSS_SELECTOR_ATTRIBUTE:
		case CSS_SELECTOR_ATTRIBUTE_EQUAL:
		case CSS_SELECTOR_ATTRIBUTE_DASHMATCH:
		case CSS_SELECTOR_ATTRIBUTE_INCLUDES:
		case CSS_SELECTOR_ATTRIBUTE_PREFIX:
		case CSS_SELECTOR_ATTRIBUTE_SUFFIX:
		case CSS_SELECTOR_ATTRIBUTE_SUBSTRING:
			if (detail->negate == 0 &&
					detail->qname.ns == NULL)
				name = detail->qname.name;
			break;
		default:
			break;
		}

		if (name != NULL)
			break;

		if (detail->next)
			detail++;
		else
			detail = NULL;
	} while (detail != NULL);

	return name;
}


/**
 * Add a selector detail to the bloom filter, if the detail is relevant.
 *
 * \param d		Selector detail to consider and add if relevant
 * \param bloom		Bloom filter to add to.
 */
static inline void _chain_bloom_add_detail(
		const css_selector_detail *d,
		css_bloom bloom[CSS_BLOOM_SIZE])
{
	lwc_string *add; /* String to add to bloom */

	switch (d->type) {
	case CSS_SELECTOR_ELEMENT:
		/* Don't add universal element selector to bloom */
		if (lwc_string_length(d->qname.name) == 1 &&
				lwc_string_data(d->qname.name)[0] == '*') {
			return;
		}
		/* Fall through */
	case CSS_SELECTOR_CLASS:
	case CSS_SELECTOR_ID:
		/* Element, Id and Class names always have the insensitive
		 * string set at css_selector_detail creation time. */
		add = d->qname.name->insensitive;

		if (add != NULL) {
			css_bloom_add_hash(bloom, lwc_string_hash_value(add));
		}
		break;

	default:
		break;
	}

	return;
}


/**
 * Generate a selector chain's bloom filter
 *
 * \param s		Selector at head of selector chain
 * \param bloom		Bloom filter to generate.
 */
static void _chain_bloom_generate(const css_selector *s,
		css_chain_bloom *out)
{
	css_bloom bloom[CSS_BLOOM_SIZE];

	css_bloom_init(bloom);

	/* Work back through selector chain... */
	do {
		/* ...looking for Ancestor/Parent combinators */
		if (s->data.comb == CSS_COMBINATOR_ANCESTOR ||
				 s->data.comb == CSS_COMBINATOR_PARENT) {
			const css_selector_detail *d = &s->combinator->data;
			do {
				if (d->negate == 0) {
					_chain_bloom_add_detail(d, bloom);
				}
			} while ((d++)->next != 0);
		}

		s = s->combinator;
	} while (s != NULL);

	css_chain_bloom_set(bloom, out);
}


/**
 * Insert a selector into a hash chain
 *
 * \param ctx       Selector hash
 * \param head      Head of chain to insert into
 * \param selector  Selector to insert
 * \return CSS_OK    on success,
 *         CSS_NOMEM on memory exhaustion.
 */
css_error _insert_into_chain(css_selector_hash *ctx, hash_entry *head,
		const css_selector *selector, lwc_string *key,
		const css_chain_bloom *bloom)
{
	if (head->sel == NULL) {
		head->sel = selector;
		head->key = key;
		head->next = NULL;
		if (bloom != NULL)
			head->sel_chain_bloom = *bloom;
		else
			_chain_bloom_generate(selector,
					&head->sel_chain_bloom);

	} else {
		hash_entry *search = head;
		hash_entry *prev = NULL;
		hash_entry *entry = malloc(sizeof(hash_entry));
		if (entry == NULL)
			return CSS_NOMEM;

		/* Find place to insert entry */
		do {
			/* Sort by ascending cascade rank (layer, then
			 * specificity) */
			uint64_t srank = css__selector_rank(search->sel);
			uint64_t crank = css__selector_rank(selector);

			if (srank > crank)
				break;

			/* Sort by ascending rule index */
			if (srank == crank &&
					search->sel->rule->index >
					selector->rule->index)
				break;

			prev = search;
			search = search->next;
		} while (search != NULL);

		if (prev == NULL) {
			*entry = *head;
			head->next = entry;

			entry = head;
		} else {
			entry->next = prev->next;
			prev->next = entry;
		}

		entry->sel = selector;
		entry->key = key;
		if (bloom != NULL)
			entry->sel_chain_bloom = *bloom;
		else
			_chain_bloom_generate(selector,
					&entry->sel_chain_bloom);


		ctx->hash_size += sizeof(hash_entry);
	}

	return CSS_OK;
}

/**
 * Pick which class of the subject compound to file a selector under.
 *
 * The textual-first class is whatever the site's tooling emits first, and
 * design systems emit a MARKER first: airbnb's RTL layer writes 7955 rules
 * as `.dir.atm_xxx`, so first-class keying built one 7955-entry chain on a
 * name that 95% of elements carry, and selection degenerated into matching
 * every one of those rules against every element. Any class of the compound
 * is an equally correct key (a matching node must carry them all), so file
 * the selector under the one whose chain is currently shortest -- popular
 * names saturate quickly and later rules drain to their selective classes.
 *
 * The walk is capped: past WALK_CAP entries a chain is simply "long", and
 * telling 300 from 8000 costs more than it informs. Sheets where every rule
 * shares ALL its classes stay O(rules x cap), not O(rules^2).
 *
 * \param classes   The class table (for current chain populations)
 * \param selector  Selector to consider
 * \return The chosen class name, or NULL if the compound has no usable class
 */
lwc_string *_choose_class_key(const hash_t *classes,
		const css_selector *selector)
{
	const css_selector_detail *detail = &selector->data;
	const uint32_t mask = classes->n_slots - 1;
	lwc_string *best = NULL;
	size_t best_len = (size_t) -1;
#define WALK_CAP 16

	do {
		/* Ignore :not(.class), as _class_name() does */
		if (detail->type == CSS_SELECTOR_CLASS &&
				detail->negate == 0) {
			const hash_entry *e =
				&classes->slots[_hash_name(detail->qname.name)
						& mask];
			size_t len = 0;

			if (e->sel != NULL) {
				for (; e != NULL && len < WALK_CAP;
						e = e->next)
					len++;
			}

			if (len < best_len) {
				best_len = len;
				best = detail->qname.name;
				if (len == 0)
					break;
			}
		}

		if (detail->next)
			detail++;
		else
			detail = NULL;
	} while (detail != NULL);
#undef WALK_CAP

	return best;
}

/**
 * Double a table's slot count once its chains average past GROW_LOAD.
 *
 * Grows by building a fresh slot array and re-filing every entry under its
 * stored key (blooms are copied, not regenerated). On any allocation
 * failure the half-built copy is discarded and the old table stays in
 * service -- growth is an optimisation, never a correctness requirement.
 *
 * \param ctx    Hash the table belongs to (for hash_size bookkeeping)
 * \param table  Table to consider growing
 */
void _maybe_grow(css_selector_hash *ctx, hash_t *table)
{
	size_t new_slots, i;
	hash_t grown;
	bool failed = false;

	if (table->n_entries <= table->n_slots * GROW_LOAD ||
			table->n_slots >= MAX_SLOTS)
		return;

	new_slots = table->n_slots * 2;

	grown.slots = calloc(new_slots, sizeof(hash_entry));
	if (grown.slots == NULL)
		return;
	grown.n_slots = new_slots;
	grown.n_entries = table->n_entries;

	for (i = 0; i < table->n_slots && !failed; i++) {
		const hash_entry *e = &table->slots[i];

		if (e->sel == NULL)
			continue;

		for (; e != NULL; e = e->next) {
			uint32_t index = _hash_name(e->key) &
					(new_slots - 1);

			if (_insert_into_chain(ctx, &grown.slots[index],
					e->sel, e->key,
					&e->sel_chain_bloom) != CSS_OK) {
				failed = true;
				break;
			}
		}
	}

	if (failed) {
		hash_entry *d, *e;

		/* _insert_into_chain charged hash_size for the copies that
		 * did land; the frees below take the memory back, so take
		 * the bookkeeping back with it. */
		for (i = 0; i < new_slots; i++) {
			for (d = grown.slots[i].next; d != NULL; d = e) {
				e = d->next;
				free(d);
				ctx->hash_size -= sizeof(hash_entry);
			}
		}
		free(grown.slots);
		return;
	}

	/* Success: free the old table's heap entries and array. Heads are
	 * embedded in the array, so only .next chains are heap-owned. */
	{
		hash_entry *d, *e;

		for (i = 0; i < table->n_slots; i++) {
			for (d = table->slots[i].next; d != NULL; d = e) {
				e = d->next;
				free(d);
				ctx->hash_size -= sizeof(hash_entry);
			}
		}
		free(table->slots);
	}

	ctx->hash_size += (new_slots - table->n_slots) * sizeof(hash_entry);

	table->slots = grown.slots;
	table->n_slots = grown.n_slots;
}

/**
 * Remove a selector from a hash chain
 *
 * \param ctx       Selector hash
 * \param head      Head of chain to remove from
 * \param selector  Selector to remove
 * \return CSS_OK       on success,
 *         CSS_INVALID  if selector not found in chain.
 */
css_error _remove_from_chain(css_selector_hash *ctx, hash_entry *head,
		const css_selector *selector)
{
	hash_entry *search = head, *prev = NULL;

	if (head->sel == NULL)
		return CSS_INVALID;

	do {
		if (search->sel == selector)
			break;

		prev = search;
		search = search->next;
	} while (search != NULL);

	if (search == NULL)
		return CSS_INVALID;

	if (prev == NULL) {
		if (search->next != NULL) {
			/* The successor moves into the embedded head WHOLE:
			 * sel, filed key, chain bloom and next together.
			 * Copying only sel+next (as this used to) left the
			 * removed selector's bloom -- and now key -- pinned
			 * on the survivor, and leaked the successor's heap
			 * entry. */
			hash_entry *succ = search->next;

			*head = *succ;
			free(succ);
			ctx->hash_size -= sizeof(hash_entry);
		} else {
			head->sel = NULL;
			head->key = NULL;
			head->next = NULL;
		}
	} else {
		prev->next = search->next;

		free(search);

		ctx->hash_size -= sizeof(hash_entry);
	}

	return CSS_OK;
}

/**
 * Find the next selector that matches
 *
 * \param current  Current item
 * \param next     Pointer to location to receive next item
 * \return CSS_OK on success, appropriate error otherwise
 *
 * If nothing further matches, CSS_OK will be returned and **next == NULL
 */
css_error _iterate_elements(
		const struct css_hash_selection_requirments *req,
		const css_selector **current,
		const css_selector ***next)
{
	const hash_entry *head = (const hash_entry *) current;
	bool match = false;
	lwc_error lerror = lwc_error_ok;
	lwc_string *name;

	name = req->qname.name;
	head = head->next;

	if (head != NULL && head->sel != NULL) {
		/* Search through chain for first match */
		while (head != NULL) {
			lerror = lwc_string_caseless_isequal(name,
					head->sel->data.qname.name, &match);
			if (lerror != lwc_error_ok)
				return css_error_from_lwc_error(lerror);

			if (match && RULE_HAS_BYTECODE(head)) {
				if (css_chain_bloom_in(
						&head->sel_chain_bloom,
						req->node_bloom) &&
				    mq_rule_good_for_media(head->sel->rule,
						req->unit_ctx, req->media,
						req->str)) {
					/* Found a match */
					break;
				}
			}
			head = head->next;
		}
	}

	if (head == NULL)
		head = &empty_slot;

	(*next) = (const css_selector **) head;

	return CSS_OK;
}

/**
 * Find the next selector that matches
 *
 * \param current  Current item
 * \param next     Pointer to location to receive next item
 * \return CSS_OK on success, appropriate error otherwise
 *
 * If nothing further matches, CSS_OK will be returned and **next == NULL
 */
css_error _iterate_classes(
		const struct css_hash_selection_requirments *req,
		const css_selector **current,
		const css_selector ***next)
{
	const hash_entry *head = (const hash_entry *) current;
	bool match = false;
	lwc_error lerror = lwc_error_ok;
	lwc_string *name, *ref;

	ref = req->class;
	head = head->next;

	if (head != NULL && head->sel != NULL) {
		/* Search through chain for first match (against the filed
		 * key -- see css__selector_hash_find_by_class) */
		while (head != NULL) {
			name = head->key;

			if (name != NULL) {
				lerror = lwc_string_caseless_isequal(
						ref, name, &match);
				if (lerror != lwc_error_ok)
					return css_error_from_lwc_error(lerror);

				if (match && RULE_HAS_BYTECODE(head)) {
					if (css_chain_bloom_in(
							&head->sel_chain_bloom,
							req->node_bloom) &&
					    _chain_good_for_element_name(
							head->sel,
							&(req->qname),
							req->str->universal) &&
					    mq_rule_good_for_media(
							head->sel->rule,
							req->unit_ctx,
							req->media,
							req->str)) {
						/* Found a match */
						break;
					}
				}
			}
			head = head->next;
		}
	}

	if (head == NULL)
		head = &empty_slot;

	(*next) = (const css_selector **) head;

	return CSS_OK;
}

/**
 * Find the next selector that matches
 *
 * \param current  Current item
 * \param next     Pointer to location to receive next item
 * \return CSS_OK on success, appropriate error otherwise
 *
 * If nothing further matches, CSS_OK will be returned and **next == NULL
 */
css_error _iterate_ids(
		const struct css_hash_selection_requirments *req,
		const css_selector **current,
		const css_selector ***next)
{
	const hash_entry *head = (const hash_entry *) current;
	bool match = false;
	lwc_error lerror = lwc_error_ok;
	lwc_string *name, *ref;

	ref = req->id;
	head = head->next;

	if (head != NULL && head->sel != NULL) {
		/* Search through chain for first match */
		while (head != NULL) {
			name = _id_name(head->sel);

			if (name != NULL) {
				lerror = lwc_string_caseless_isequal(
						ref, name, &match);
				if (lerror != lwc_error_ok)
					return css_error_from_lwc_error(lerror);

				if (match && RULE_HAS_BYTECODE(head)) {
					if (css_chain_bloom_in(
							&head->sel_chain_bloom,
							req->node_bloom) &&
					    _chain_good_for_element_name(
							head->sel,
							&req->qname,
							req->str->universal) &&
					    mq_rule_good_for_media(
							head->sel->rule,
							req->unit_ctx,
							req->media,
							req->str)) {
						/* Found a match */
						break;
					}
				}
			}
			head = head->next;
		}
	}

	if (head == NULL)
		head = &empty_slot;

	(*next) = (const css_selector **) head;

	return CSS_OK;
}

/**
 * Find the next selector that matches
 *
 * \param current  Current item
 * \param next     Pointer to location to receive next item
 * \return CSS_OK on success, appropriate error otherwise
 *
 * If nothing further matches, CSS_OK will be returned and **next == NULL
 */
css_error _iterate_universal(
		const struct css_hash_selection_requirments *req,
		const css_selector **current,
		const css_selector ***next)
{
	const hash_entry *head = (const hash_entry *) current;
	head = head->next;

	if (head != NULL && head->sel != NULL) {
		/* Search through chain for first match */
		while (head != NULL) {
			if (RULE_HAS_BYTECODE(head) &&
			    css_chain_bloom_in(
					&head->sel_chain_bloom,
					req->node_bloom) &&
			    mq_rule_good_for_media(head->sel->rule,
					req->unit_ctx, req->media,
					req->str)) {
				/* Found a match */
				break;
			}
			head = head->next;
		}
	}

	if (head == NULL)
		head = &empty_slot;

	(*next) = (const css_selector **) head;

	return CSS_OK;
}

/**
 * Iterator for attribute-keyed chains. Chain membership is the filter --
 * every entry demands the same, already-gated attribute -- so this is the
 * universal iterator applied to a different chain.
 */
css_error _iterate_attrs(
		const struct css_hash_selection_requirments *req,
		const css_selector **current,
		const css_selector ***next)
{
	return _iterate_universal(req, current, next);
}

