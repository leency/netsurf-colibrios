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
 * The MediaSources of the browser: who owns each frame store, which object
 * URL names it, and which <video> content is playing it.
 *
 * Three parties meet here. The page's script creates a MediaSource and fills
 * it (window.nsMse(), Window.bnd, over the objects polyfill.js builds); the
 * blob: fetcher answers the element's fetch of its object URL
 * (fetchers/blob.c); and the video content that fetch creates plays the
 * frames (image/video.c). A store lives until both the page and the content
 * have let go of it, in whichever order that happens.
 */

#ifndef NETSURF_IMAGE_VIDEO_MSE_H
#define NETSURF_IMAGE_VIDEO_MSE_H

#include <stdbool.h>

struct content;
struct nsk_mse;

/**
 * A new MediaSource for a page.
 *
 * \param owner  the page (its html_content): nsvideo_mse_release_owner()
 *               lets go of everything it made
 * \return id for the script to hold, or 0 if no store could be made (the
 *         decoder DLL is missing, or fast_mode)
 */
int nsvideo_mse_create(void *owner);

/** The store behind \a id, if it is \a owner's. */
struct nsk_mse *nsvideo_mse_get(int id, void *owner);

/** URL.createObjectURL(mediaSource): the URL the element will fetch. */
bool nsvideo_mse_bind_url(int id, void *owner, const char *url);

/** The page is going away: its MediaSources are no longer fed. */
void nsvideo_mse_release_owner(void *owner);

/** The script changed the store (append, remove, end of stream...): tell
 * the content playing it. */
void nsvideo_mse_changed(int id);

/** Does this blob: URL name a live MediaSource? (the fetcher's question) */
bool nsvideo_mse_known_url(const char *url);

/** Does this blob: URL name the MediaSource whose frames are \a store? */
bool nsvideo_mse_url_names(const char *url, const struct nsk_mse *store);

/**
 * A video content created by fetching \a url takes the store it names.
 *
 * \param replaced  set to the content that was playing it until now, if one
 *                  still is (a re-box fetched the URL again), else NULL
 * \return the store, or NULL if the URL is not a MediaSource's
 */
struct nsk_mse *nsvideo_mse_attach(const char *url, struct content *c,
		struct content **replaced);

/** The content is being destroyed. */
void nsvideo_mse_detach(struct content *c);

#endif
