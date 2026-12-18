/*
 * Copyright 2026 NetSurf KolibriOS port
 *
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * Released under the terms of the MIT License.
 */

/**
 * \file
 * Backing store for the Web Storage API (localStorage / sessionStorage).
 *
 * nsgenbind generates the whole Storage interface from the IDL, but every
 * member came out a stub, so window.localStorage was undefined and any script
 * that touched it threw rather than degrading. This supplies the store the
 * bindings in Storage.bnd talk to.
 *
 * Stores are keyed by origin, as the spec requires: scheme://host[:port], so
 * two sites cannot read each other's data. localStorage is shared by every
 * document of an origin and survives navigation; sessionStorage is separate
 * per storage area but otherwise identical here, since this port has no
 * per-tab isolation to hang it on.
 *
 * Persistence is optional and frontend-driven: call webstorage_set_path()
 * with a writable directory and localStorage is loaded from and saved to a
 * file there. Without it everything works for the life of the process and is
 * then forgotten. The ColibriOS frontend passes its profile directory
 * (<exe dir>/profile/); the stock ~/.netsurf paths cannot be used because '~'
 * expands through getenv("HOME") and that port has no environment.
 */

#ifndef NETSURF_JAVASCRIPT_WEBSTORAGE_H
#define NETSURF_JAVASCRIPT_WEBSTORAGE_H

#include <stdbool.h>
#include <stddef.h>

#include "utils/errors.h"

struct nsurl;

/** An opaque per-origin storage area. */
struct webstorage;

/**
 * Set the directory used to persist localStorage.
 *
 * Optional. Until this is called (or if it is called with NULL) localStorage
 * lives only in memory. Existing data is loaded immediately.
 *
 * \param dir  Writable directory, with trailing separator, or NULL.
 */
void webstorage_set_path(const char *dir);

/**
 * Obtain the storage area for a URL's origin, creating it if needed.
 *
 * \param url        URL whose origin selects the area.
 * \param session    True for sessionStorage, false for localStorage.
 * \param storage    Updated to the area on success.
 * \return NSERROR_OK, or NSERROR_NOMEM.
 */
nserror webstorage_get(struct nsurl *url, bool session,
		       struct webstorage **storage);

/** Number of stored keys. */
size_t webstorage_length(struct webstorage *storage);

/**
 * Key at an index, in insertion order.
 *
 * \param len  Updated to the key's byte length.
 * \return The key, owned by the store, or NULL if the index is out of range.
 */
const char *webstorage_key(struct webstorage *storage, size_t idx,
			   size_t *len);

/**
 * Value for a key.
 *
 * \param len  Updated to the value's byte length.
 * \return The value, owned by the store, or NULL if the key is absent.
 */
const char *webstorage_get_item(struct webstorage *storage,
				const char *key, size_t keylen,
				size_t *len);

/** Set a key, replacing any existing value. */
nserror webstorage_set_item(struct webstorage *storage,
			    const char *key, size_t keylen,
			    const char *value, size_t valuelen);

/** Remove a key. Absent keys are not an error. */
void webstorage_remove_item(struct webstorage *storage,
			    const char *key, size_t keylen);

/** Remove every key. */
void webstorage_clear(struct webstorage *storage);

/** Flush localStorage to disk if a path is set, and release everything. */
void webstorage_finalise(void);

#endif
