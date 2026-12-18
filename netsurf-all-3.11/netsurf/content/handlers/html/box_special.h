/*
 * Copyright 2020 Vincent Sanders <vince@netsurf-browser.org>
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
 * HTML Box tree construction special element conversion interface.
 */

#ifndef NETSURF_HTML_BOX_SPECIAL_H
#define NETSURF_HTML_BOX_SPECIAL_H


/**
 * call an elements special conversion handler
 *
 * \return true if box construction should continue else false on error.
 */
bool convert_special_elements(dom_node *node, html_content *content, struct box *box, bool *convert_children);

/**
 * Choose the url an img element should load.
 *
 * Applies the responsive-image selection: <source> children of a <picture>
 * parent first, then the img's own srcset, then plain src. Exported so the
 * speculative fetch made when the img is inserted into the DOM (dom_event.c)
 * requests the same url box construction will settle on -- speculating on
 * bare src fetched every photograph on a srcset-using page twice.
 *
 * \param n        The img element
 * \param content  The html content the img belongs to
 * \param url      Updated to the chosen url, or NULL if the img has none
 * \return false on memory exhaustion
 */
bool box_img_choose_url(dom_node *n, html_content *content, struct nsurl **url);

/**
 * Put a <video>'s poster on the box in place of media that would not play.
 *
 * The poster is normally fetched only when no source was chosen at all: the
 * box holds one object, and while the media is in flight that object is the
 * media. When the media then fails -- no decoder for the codec, a 404, a
 * server that answers text/html -- the poster is what the author meant to be
 * seen, so html/object.c asks for it here from the failure path.
 *
 * \param box      The <video>'s box, carrying VIDEO_HOLDER
 * \param content  The html content the box belongs to
 * \return true if a poster fetch was started
 */
bool box_video_poster_fetch(struct box *box, html_content *content);

/**
 * Let a <video> whose media failed fall back to its own children.
 *
 * HTML gives fallback content to user agents that cannot show the element,
 * and a media file that 404s or carries a codec we have no decoder for puts
 * us in exactly that position -- but by then the box has been built with
 * `convert_children` false, so the author's <a>/<p>/<img> is not in the tree
 * to show. This marks the element so the next box construction skips the
 * media fetch and takes the fallback path, and answers whether that re-box
 * is worth asking for (it is not, if the element has no fallback: the
 * placeholder is right there).
 *
 * \param box      The <video>'s box, whose media has just failed
 * \param content  document of type CONTENT_HTML
 * \return true if the element was marked and wants re-boxing
 */
bool box_video_fallback_after_failure(struct box *box, html_content *content);

/**
 * The resource a <video> or <audio> element names, if any.
 *
 * `src` on the element first; otherwise the first <source> child whose
 * `type` nsk_media_can_play() says yes to (one with no type is taken on
 * trust). Also what the HTMLMediaElement binding fetches for an element that
 * has no box -- an <audio> without `controls`, or one script built and never
 * inserted -- since box construction never reaches those.
 *
 * \param n        the media element
 * \param content  document of type CONTENT_HTML, for the base URL
 * eturn referenced URL, or NULL
 */
struct nsurl *box_media_source(struct dom_node *n, html_content *content);

#endif
