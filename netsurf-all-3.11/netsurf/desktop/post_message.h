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
 * Cross-document messaging (window.postMessage) routing.
 *
 * Every document gets its own JS heap, and a Duktape value cannot be handed
 * to another heap: the sending binding serialises the message, this queues it
 * against the TARGET window's handle, and the delivering side turns it back
 * into a value inside the receiving heap. The queue is what makes the
 * delivery asynchronous, which the spec requires and which pages depend on --
 * a handler that runs synchronously inside the sender's postMessage() call
 * would re-enter whatever the sender was in the middle of.
 *
 * Nothing here knows what the payload means; see the Window binding for the
 * serialisation and its limits.
 */

#ifndef NETSURF_DESKTOP_POST_MESSAGE_H
#define NETSURF_DESKTOP_POST_MESSAGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "utils/errors.h"

struct browser_window;
struct content;

/**
 * Queue a message for delivery to another document.
 *
 * \param target        window whose document is to receive the message
 * \param source        window the message is from, for the event's `source`
 * \param source_origin serialised origin of \a source, for the event's
 *                      `origin`
 * \param target_origin origin \a target must have for the message to be
 *                      delivered, or "*" for any. Checked at delivery time,
 *                      as the spec requires: the frame may still be
 *                      navigating when the message is sent.
 * \param data_json     the serialised message, owned by the caller
 * \return NSERROR_OK if the message was queued
 */
/**
 * Serialise a window's document origin as "scheme://host[:port]" or "null".
 *
 * The same serialisation window.origin reports and webstorage.c keys its
 * areas by, so a targetOrigin a page compares against either matches all
 * three or none of them.
 *
 * The document asked about is the one currently running script in the window:
 * a frame part-way through its first parse has no current content yet, and
 * answering with the previous page's origin -- or an opaque one -- would put
 * every message the new document sends under the wrong name.
 *
 * \param bw     window to describe, may be NULL
 * \param buf    buffer for the result, always NUL-terminated
 * \param buflen size of \a buf
 */
void browser_window_origin(struct browser_window *bw, char *buf, size_t buflen);

/**
 * The document a window is currently running script in.
 *
 * NOT simply the window's current content: a document part-way through its own
 * parse is already running script -- that is what an inline <script> is -- and
 * does not become the current content until it reaches READY. A frame asked
 * before that answers with the page it is replacing, or with nothing.
 *
 * Two callers need the same answer or they contradict each other.
 * `event.source` on a message from a still-loading frame and that frame's
 * `iframe.contentWindow` have to be ONE object, because the guard a page
 * writes around a handshake is an identity test:
 *
 *     e.source && e.source === frame.contentWindow && ...
 *
 * Answering the first with a stand-in fails it silently -- no error, and the
 * port the message carried is never picked up. reCAPTCHA's anchor iframe posts
 * its setup during its own parse, so that is exactly when it happens.
 *
 * \param bw the window to ask about, may be NULL
 * \return the content whose heap runs this window's script, or NULL
 */
struct hlcache_handle *
browser_window_script_document(struct browser_window *bw);

/**
 * Serialise the origin a script running in \a doc posts under.
 *
 * The document is asked first and the window only stands in for it. Which
 * document a browsing context is running is a guess -- an accurate one, but
 * still a guess about state that moves during a load -- whereas a binding that
 * already holds the content its heap belongs to needs no guess at all. That
 * matters most exactly when the guess is hardest: a module script runs long
 * after the parse that started it, with the window somewhere else entirely.
 *
 * \param bw     browsing context the script runs in, may be NULL
 * \param doc    content whose heap is running, may be NULL
 * \param buf    buffer for the result, always NUL-terminated
 * \param buflen size of \a buf
 */
void browser_window_script_origin(struct browser_window *bw,
				  struct content *doc,
				  char *buf, size_t buflen);

nserror browser_window_post_message(struct browser_window *target,
				    struct browser_window *source,
				    const char *source_origin,
				    const char *target_origin,
				    const char *data_json,
				    const uint32_t *ports, size_t n_ports);

/**
 * A MessagePort that has been handed to another document.
 *
 * postMessage's transfer list is the only way two documents can end up with
 * the two halves of one MessageChannel, and a great deal of frame RPC is
 * built on nothing else: the opening message carries a port, and every
 * request after it goes through that port rather than through the window.
 * Google's reCAPTCHA is one -- `new MessageChannel`, `postMessage(setup,
 * [port2])`, then silence on the window for ever after.
 *
 * A port cannot cross a heap any more than a message value can, so what
 * crosses is a LINK: an id naming the two ends. The half that was shipped
 * stays where it was made and keeps its peer (the half the sender kept); the
 * receiving document gets a stand-in carrying the same id. Sending on either
 * end serialises through the same JSON path a window message takes and comes
 * out of this router at the other.
 *
 * Ids are global and never reused, so a message queued against a link whose
 * document has gone is dropped rather than delivered to whatever took its
 * place.
 */

/**
 * Register a port that is leaving \a home, and return its link id.
 *
 * \param home window whose heap holds the shipped port
 * \return the new link id, or 0 if one could not be made
 */
uint32_t browser_window_port_ship(struct browser_window *home);

/**
 * Record which document a shipped port actually arrived in.
 *
 * Called at delivery time rather than at send time: the target window is
 * known when the message is queued, but the document that will receive it is
 * not -- the frame may still be navigating.
 */
void browser_window_port_landed(uint32_t link, struct browser_window *away);

/**
 * Queue a message for one end of a port link.
 *
 * \param link      the link id
 * \param to_home   true to deliver to the document the port was shipped
 *                  FROM, false to deliver to the one it arrived in
 * \param data_json the serialised message, owned by the caller
 * \param ports     link ids of further ports transferred with it, or NULL.
 *                  A port carrying a port is the ordinary case once an RPC
 *                  is running: reCAPTCHA opens a fresh channel per request
 *                  and sends its far end down the channel it already has.
 * \param n_ports   number of entries in \a ports
 */
nserror browser_window_port_send(uint32_t link, bool to_home,
				 const char *data_json,
				 const uint32_t *ports, size_t n_ports);

/**
 * Forget a link, because one of its ends was closed.
 *
 * Closing a port disentangles it, so the far end stops receiving whichever
 * end was closed. Worth doing rather than leaving to the window teardown: a
 * page that opens a channel per request -- which is the normal way to build
 * an RPC on ports, and what reCAPTCHA does -- would otherwise hold every
 * link it ever made for as long as it is on screen.
 */
void browser_window_port_close(uint32_t link);

/**
 * Deliver every queued window and port message now, instead of waiting for
 * the scheduler to reach the drain's node.
 *
 * For the scheduler's stall path (frontends/kolibrios/schedule.c): after
 * the main loop was held for a long time, a message posted during the hold
 * was posted before the timers that came due in it, and has to be handed
 * over before they fire -- or a request timeout runs ahead of the answer
 * it was waiting for.
 */
void browser_window_post_message_flush(void);

/**
 * Drop any queued messages to or from a window that is being destroyed.
 *
 * \param bw the window going away
 */
void browser_window_post_message_drop(struct browser_window *bw);

#endif
