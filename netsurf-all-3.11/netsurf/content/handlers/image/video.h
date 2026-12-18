/*
 * Copyright 2011 John-Mark Bell <jmb@netsurf-browser.org>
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

#ifndef NETSURF_IMAGE_VIDEO_H_
#define NETSURF_IMAGE_VIDEO_H_

#include <stdbool.h>

#include "utils/errors.h"

struct content;
struct dom_node;

nserror nsvideo_init(void);

/**
 * Is this content one of ours?
 *
 * A <video>'s box carries its media the same way an <img> carries a picture,
 * so everything that reaches for it arrives holding a plain struct content
 * and has to ask. Answers by handler identity, not by MIME type.
 */
bool nsvideo_is_video(struct content *c);

/* Playback control, driven by the HTMLMediaElement binding. All of these are
 * no-ops on a content that is not a video. */
void nsvideo_play(struct content *c);
void nsvideo_pause(struct content *c);
/** Play if paused, pause if playing -- what a click on the box does. */
void nsvideo_toggle(struct content *c);
/** The <video> element this content belongs to, so it can be sent
 * `ended`. Referenced for as long as it is held. */
void nsvideo_set_node(struct content *c, struct dom_node *node);

/**
 * Deliver the media readiness events (loadstart .. canplaythrough) to the
 * element again. This is what load() ends in for an element that already has
 * a decoder; the ordinary arrival of a decoder does it by itself.
 */
void nsvideo_notify_ready(struct content *c);
/** The element's `loop` attribute, applied when the media is ready. */
void nsvideo_set_loop(struct content *c, bool loop);
bool nsvideo_is_playing(struct content *c);
bool nsvideo_has_ended(struct content *c);
double nsvideo_get_position(struct content *c);
void nsvideo_set_position(struct content *c, double secs);
double nsvideo_get_duration(struct content *c);
int nsvideo_get_width(struct content *c);
int nsvideo_get_height(struct content *c);

/**
 * Is there a decoder behind this content yet?
 *
 * True before the content is DONE for sound opened while its fetch was still
 * running (video.c, "sound before the fetch is done"): the element can be
 * attached and played from here on, and this is what html_object_media_for_node()
 * asks instead of waiting for DONE.
 */
bool nsvideo_has_decoder(struct content *c);

/** Is the fetch behind this content still running? (networkState) */
bool nsvideo_is_loading(struct content *c);

/** Is this content playing a MediaSource (image/video_mse.h)? */
bool nsvideo_is_mse(struct content *c);

/** HTMLMediaElement.readyState: 4 for a decoded file; for a MediaSource,
 * what is buffered at the playhead says. */
unsigned nsvideo_ready_state(struct content *c);

/** HTMLMediaElement.seeking: a MediaSource seek whose frames are not here
 * yet. */
bool nsvideo_is_seeking(struct content *c);

/** The MediaSource this content plays has changed (image/video_mse.c). */
void nsvideo_mse_notify(struct content *c);

/**
 * How far from the start playback could get on the bytes here, in seconds:
 * the end of the element's `buffered` range. The duration once the fetch
 * is done; a share of it while sound is still arriving; 0 with no decoder.
 */
double nsvideo_get_buffered(struct content *c);

/**
 * A click on the content's box.
 *
 * A video toggles play/pause wherever it is clicked. Sound-only content has
 * a control bar: the glyph toggles, the track seeks.
 *
 * \param c      the content
 * \param rx     x of the click relative to the box's padding box
 * \param width  the width the box is drawn at
 */
void nsvideo_click(struct content *c, int rx, int width);

#endif
