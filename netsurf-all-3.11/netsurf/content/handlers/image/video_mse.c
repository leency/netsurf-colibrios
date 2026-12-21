/*
 * Copyright 2026 NetSurf KolibriOS port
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
 * The MediaSource registry (see video_mse.h).
 *
 * A handful of entries per page at most -- YouTube makes one MediaSource per
 * video it plays -- so a list is the whole data structure.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "image/video.h"
#include "image/video_mse.h"
#include "kolibrios/kolibri_media.h"
#include "kolibrios/kolibri_debug.h"

struct nsvideo_mse_entry {
	int id;
	void *owner;            /**< the page; NULL once it has gone */
	struct nsk_mse *store;
	char key[64];           /**< last path segment of the object URL */
	struct content *content;
	struct nsvideo_mse_entry *next;
};

static struct nsvideo_mse_entry *nsvideo_mse_list;
static int nsvideo_mse_next_id = 1;

/**
 * The part of an object URL that identifies it.
 *
 * `blob:https://www.youtube.com/5f3c...` -- the origin in front is the page's
 * and says nothing the UUID does not, and it is the part nsurl might
 * normalise on the way through the element's fetch. So the UUID is the key.
 */
static bool nsvideo_mse_key(const char *url, char *out, size_t n)
{
	const char *slash;
	size_t len;

	if (url == NULL || strncmp(url, "blob:", 5) != 0) {
		return false;
	}
	slash = strrchr(url, '/');
	slash = slash != NULL ? slash + 1 : url + 5;
	len = strcspn(slash, "?#");
	if (len == 0 || len >= n) {
		return false;
	}
	memcpy(out, slash, len);
	out[len] = '\0';
	return true;
}

static void nsvideo_mse_maybe_free(struct nsvideo_mse_entry *e)
{
	struct nsvideo_mse_entry **pp;
	char lb[80];

	if (e->owner != NULL || e->content != NULL) {
		return;
	}
	for (pp = &nsvideo_mse_list; *pp != NULL; pp = &(*pp)->next) {
		if (*pp == e) {
			*pp = e->next;
			break;
		}
	}
	snprintf(lb, sizeof lb, "MSE free id=%d\n", e->id);
	nsk_log(lb);
	nsk_mse_free(e->store);
	free(e);
}

/* exported function documented in image/video_mse.h */
int nsvideo_mse_create(void *owner)
{
	struct nsvideo_mse_entry *e;
	char lb[64];

	if (owner == NULL) {
		return 0;
	}
	e = calloc(1, sizeof(*e));
	if (e == NULL) {
		return 0;
	}
	e->store = nsk_mse_new();
	if (e->store == NULL) {
		free(e);
		nsk_log("MSE create failed: no decoder\n");
		return 0;
	}
	e->id = nsvideo_mse_next_id++;
	e->owner = owner;
	e->next = nsvideo_mse_list;
	nsvideo_mse_list = e;

	snprintf(lb, sizeof lb, "MSE create id=%d\n", e->id);
	nsk_log(lb);
	return e->id;
}

static struct nsvideo_mse_entry *nsvideo_mse_find(int id)
{
	struct nsvideo_mse_entry *e;

	for (e = nsvideo_mse_list; e != NULL; e = e->next) {
		if (e->id == id) {
			return e;
		}
	}
	return NULL;
}

/* exported function documented in image/video_mse.h */
struct nsk_mse *nsvideo_mse_get(int id, void *owner)
{
	struct nsvideo_mse_entry *e = nsvideo_mse_find(id);

	return (e != NULL && owner != NULL && e->owner == owner) ?
			e->store : NULL;
}

/* exported function documented in image/video_mse.h */
bool nsvideo_mse_bind_url(int id, void *owner, const char *url)
{
	struct nsvideo_mse_entry *e = nsvideo_mse_find(id);
	char lb[200];

	if (e == NULL || owner == NULL || e->owner != owner ||
	    nsvideo_mse_key(url, e->key, sizeof e->key) == false) {
		return false;
	}
	snprintf(lb, sizeof lb, "MSE bind id=%d %.160s\n", id, url);
	nsk_log(lb);
	return true;
}

/* exported function documented in image/video_mse.h */
void nsvideo_mse_release_owner(void *owner)
{
	struct nsvideo_mse_entry *e, *next;

	for (e = nsvideo_mse_list; e != NULL; e = next) {
		next = e->next;
		if (e->owner == owner) {
			e->owner = NULL;
			nsvideo_mse_maybe_free(e);
		}
	}
}

/* exported function documented in image/video_mse.h */
void nsvideo_mse_changed(int id)
{
	struct nsvideo_mse_entry *e = nsvideo_mse_find(id);

	if (e != NULL && e->content != NULL) {
		nsvideo_mse_notify(e->content);
	}
}

static struct nsvideo_mse_entry *nsvideo_mse_by_url(const char *url)
{
	struct nsvideo_mse_entry *e;
	char key[64];

	if (nsvideo_mse_key(url, key, sizeof key) == false) {
		return NULL;
	}
	for (e = nsvideo_mse_list; e != NULL; e = e->next) {
		if (e->owner != NULL && e->key[0] != '\0' &&
		    strcmp(e->key, key) == 0) {
			return e;
		}
	}
	return NULL;
}

/* exported function documented in image/video_mse.h */
bool nsvideo_mse_known_url(const char *url)
{
	return nsvideo_mse_by_url(url) != NULL;
}

/* exported function documented in image/video_mse.h */
bool nsvideo_mse_url_names(const char *url, const struct nsk_mse *store)
{
	struct nsvideo_mse_entry *e = nsvideo_mse_by_url(url);

	return e != NULL && store != NULL && e->store == store;
}

/* exported function documented in image/video_mse.h */
struct nsk_mse *nsvideo_mse_attach(const char *url, struct content *c,
		struct content **replaced)
{
	struct nsvideo_mse_entry *e = nsvideo_mse_by_url(url);
	char lb[96];

	*replaced = NULL;
	if (e == NULL) {
		return NULL;
	}
	if (e->content != c) {
		*replaced = e->content;
	}
	/* A second content for the same element (a re-box that fetched the
	 * URL again) takes over; the first one lets go when it is destroyed
	 * and finds it is no longer the one attached. */
	snprintf(lb, sizeof lb, "MSE attach id=%d content=%p%s\n", e->id,
		 (void *) c, e->content != NULL ? " (replacing)" : "");
	nsk_log(lb);
	e->content = c;
	return e->store;
}

/* exported function documented in image/video_mse.h */
void nsvideo_mse_detach(struct content *c)
{
	struct nsvideo_mse_entry *e, *next;

	for (e = nsvideo_mse_list; e != NULL; e = next) {
		next = e->next;
		if (e->content == c) {
			e->content = NULL;
			nsvideo_mse_maybe_free(e);
		}
	}
}
