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
 * Cross-document messaging (window.postMessage) routing -- implementation.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "utils/log.h"
#include "utils/nsurl.h"
#include "netsurf/browser_window.h"
#include "netsurf/content.h"
#include "content/hlcache.h"
#include "content/content_protected.h"
#include "html/html.h"
#include "javascript/js.h"
#include "desktop/gui_internal.h"
#include "netsurf/misc.h"

#include "desktop/browser_private.h"
#include "desktop/post_message.h"

/** One queued message. */
struct post_message {
	struct post_message *next;

	/** Handles, not pointers: either window may be destroyed between the
	 * send and the delivery, and that must resolve to "dropped" rather
	 * than to a freed window. */
	uint32_t target_id;
	uint32_t source_id;

	char *source_origin;
	char *target_origin;
	char *data_json;

	/** Non-zero for a message travelling along a port link rather than to
	 * a window; the origin and target-origin checks do not apply to one,
	 * because an entangled port needs no address. */
	uint32_t link;
	bool to_home;

	/** Ports transferred with a window message, by link id. */
	uint32_t *ports;
	size_t n_ports;
};

/** One MessageChannel half that has crossed a document boundary.
 *
 * `home` is the document the port was made in and still lives in; `away` is
 * the one holding the stand-in. `away` is 0 until the message that carried
 * the port is actually delivered -- until then there is nothing to send to,
 * and a send on the home end is dropped rather than queued, exactly as a
 * message to a window that never existed is.
 */
struct pm_link {
	struct pm_link *next;
	uint32_t id;
	uint32_t home_id;
	uint32_t away_id;
};

static struct pm_link *pm_links;
static uint32_t pm_next_link = 1;

/** Ports outlive nothing but their documents, and a page that opens a channel
 * per request (reCAPTCHA opens one per RPC) would otherwise grow this list for
 * as long as it is on screen. Reaped when a window goes; capped so a runaway
 * page cannot make the list itself the problem. */
#define PM_LINK_MAX 4096
static int pm_link_count;


static struct pm_link *pm_link_find(uint32_t id)
{
	struct pm_link *l;

	for (l = pm_links; l != NULL; l = l->next) {
		if (l->id == id) {
			return l;
		}
	}
	return NULL;
}

static struct post_message *pm_head;
static struct post_message *pm_tail;
static bool pm_scheduled;

/** Longest queue we will hold. A page that posts in a loop faster than the
 * scheduler drains would otherwise grow this without bound; dropping the
 * newest is the same shape as the storm caps elsewhere in the port. */
#define PM_QUEUE_MAX 512
static int pm_queued;


static void post_message_free(struct post_message *msg)
{
	free(msg->source_origin);
	free(msg->target_origin);
	free(msg->data_json);
	free(msg->ports);
	free(msg);
}


/**
 * Serialise a URL's origin as "scheme://host[:port]", or "null".
 *
 * nsurl_origin() is the one implementation; window.origin and the
 * localStorage area key go through it too, so a targetOrigin a page compares
 * against either matches all three or none.
 */
static void
post_message_origin(char *buf, size_t buflen, struct nsurl *url)
{
	nsurl_origin(url, buf, buflen);
}


/**
 * Does this URL name an origin at all, or an opaque one?
 */
static bool post_message_url_has_host(struct nsurl *url)
{
	char *host = NULL;
	size_t len;
	bool has_host;

	if (url == NULL) {
		return false;
	}

	nsurl_get(url, NSURL_HOST, &host, &len);
	has_host = (host != NULL && *host != '\0');
	free(host);

	return has_host;
}


/**
 * The document a window's scripts belong to.
 *
 * A document part-way through its own parse IS running script -- that is what
 * an inline <script> does -- but does not become the window's current content
 * until it reaches READY. Until then the window still describes the page being
 * replaced, and asking it puts every message the new document sends under the
 * previous page's name and delivers every message aimed at the window into the
 * previous page's heap, where nothing is listening.
 *
 * A loading document that has asked for a JS thread is therefore the answer:
 * having a thread is exactly the point at which scripts can be running in it,
 * and no message can concern a document that has not reached that point.
 * Otherwise the window's current content, which is the ordinary case -- a
 * message queued to a window that has since started navigating still goes to
 * the document that was on screen when it was sent.
 *
 * Both halves of this were originally answered with the current content alone.
 * tests/postmsg.html did not catch the miss because a fixture opened into a
 * blank window has NO current content, so the fallback happened to give the
 * right document; redhat.com, reached from a start page like every real
 * navigation is, does have one. Its oidc-client handshake posts from a module
 * script during the parse, and both the sender's origin and the targetOrigin
 * check came out as the start page's opaque "null": every such message was
 * dropped as an origin mismatch. tests/pmorigin.html reproduces that shape.
 *
 * Exported since 2026-09-07, because the SAME question is asked outside this
 * file: `event.source` and `iframe.contentWindow` have to name one window
 * object, and a frame that is still loading was answered there with its
 * previous document (usually none), so the message arrived carrying a
 * stand-in. See browser_window_script_document() in the header.
 */
/* exported interface documented in desktop/post_message.h */
struct hlcache_handle *
browser_window_script_document(struct browser_window *bw)
{
	struct hlcache_handle *current = browser_window_get_content(bw);

	if (bw->loading_content != NULL &&
	    html_get_jsthread(bw->loading_content) != NULL) {
		return bw->loading_content;
	}

	return current != NULL ? current : bw->loading_content;
}


/* exported interface documented in desktop/post_message.h */
void browser_window_origin(struct browser_window *bw, char *buf, size_t buflen)
{
	struct hlcache_handle *h;
	struct nsurl *url;

	if (bw == NULL) {
		snprintf(buf, buflen, "null");
		return;
	}

	h = browser_window_script_document(bw);
	url = (h != NULL) ? hlcache_handle_get_url(h) :
			    browser_window_access_url(bw);

	/* A frame that has not navigated sits at about:blank, and the spec has
	 * such a document inherit its parent's origin rather than take an
	 * opaque one -- so a page and the srcdoc-less frame it drives are same
	 * origin and may name each other's origin as a targetOrigin. Loops are
	 * impossible: the frame tree is a tree. Nothing with a host anywhere up
	 * the chain keeps the opaque answer, which is the only case that wants
	 * one. */
	if (post_message_url_has_host(url) == false) {
		struct browser_window *anc;

		for (anc = bw->parent; anc != NULL; anc = anc->parent) {
			struct nsurl *u;

			h = browser_window_script_document(anc);
			u = (h != NULL) ? hlcache_handle_get_url(h) :
					  browser_window_access_url(anc);
			if (post_message_url_has_host(u)) {
				url = u;
				break;
			}
		}
	}

	post_message_origin(buf, buflen, url);
}


/* exported interface documented in desktop/post_message.h */
void browser_window_script_origin(struct browser_window *bw,
				  struct content *doc,
				  char *buf, size_t buflen)
{
	struct nsurl *url = (doc != NULL) ? content_get_url(doc) : NULL;

	if (post_message_url_has_host(url)) {
		post_message_origin(buf, buflen, url);
		return;
	}

	/* The document has no origin of its own (about:, data:, a fixture off
	 * file:), so it takes one from the context it was created in. */
	browser_window_origin(bw, buf, buflen);
}


/**
 * Reduce a targetOrigin argument to the origin it names.
 *
 * HTML says targetOrigin is parsed as a URL and only its ORIGIN is compared,
 * so "https://cdn.example/cds/content.543676.html" and "https://cdn.example"
 * are the same target. Comparing the argument as a string instead is a subtle
 * and total failure: a page that passes the frame's full src -- which is the
 * natural thing to write, and what rozetka.com.ua does -- has every message
 * dropped, with no error anywhere, because postMessage neither returns a
 * value nor throws. Its cross-domain localStorage bridge asked and was never
 * answered, so the APP_INITIALIZER awaiting the reply never settled and
 * Angular never bootstrapped.
 *
 * \return the serialised origin, caller frees; NULL on allocation failure
 */
static char *post_message_canonical_origin(const char *target_origin)
{
	nsurl *url;
	char origin[256];

	if (target_origin == NULL || strcmp(target_origin, "*") == 0) {
		return strdup("*");
	}

	if (nsurl_create(target_origin, &url) != NSERROR_OK) {
		/* The spec throws a SyntaxError at the postMessage call for
		 * this. Keeping the raw string matches no origin, which is
		 * the same outcome for the message and gentler on the page. */
		return strdup(target_origin);
	}

	post_message_origin(origin, sizeof(origin), url);
	nsurl_unref(url);

	return strdup(origin);
}


/**
 * Does the target window's document match the origin the sender demanded?
 *
 * \a target_origin has already been reduced to an origin by
 * post_message_canonical_origin() at send time.
 */
static bool
post_message_target_ok(struct browser_window *target, const char *target_origin)
{
	char origin[256];

	if (target_origin == NULL || strcmp(target_origin, "*") == 0) {
		return true;
	}

	browser_window_origin(target, origin, sizeof(origin));

	/* "/" means "the sender's own origin"; the sender already resolved
	 * that to its serialised origin before queuing. */
	return strcmp(origin, target_origin) == 0;
}


/* HUNTING (rozetka, bootstrap never finishes): every message, where it was
 * aimed and what became of it.
 *
 * The page's third APP_INITIALIZER is an async function parked at an await,
 * and a request posted into a frame whose reply never comes is exactly that
 * shape. Both halves have to be on the record: a message that is never SENT
 * and one that is sent and silently dropped look identical from the page,
 * which is how this went unexplained once already. Budgeted; one flushed FAT
 * write per line. */
static void
post_message_trace(const char *what, struct post_message *msg,
		   const char *why)
{
	extern void nsk_log(const char *);
	static int budget = 60;
	char b[460];
	char ports[80];
	char link[64];
	size_t i, n = 0;

	if (budget <= 0) {
		return;
	}
	budget--;

	/* Which ports rode along, and -- for a message travelling ON a port
	 * -- which link and where its two ends are. Without these the trace
	 * says a port message was delivered but not to whom, and a handshake
	 * that lands in the wrong document reads exactly like one that
	 * works. */
	ports[0] = link[0] = '\0';
	for (i = 0; i < msg->n_ports && n + 12 < sizeof(ports); i++) {
		n += snprintf(ports + n, sizeof(ports) - n, "%s%u",
			      (i == 0) ? " ports=" : ",", msg->ports[i]);
	}
	if (msg->link != 0) {
		struct pm_link *l = pm_link_find(msg->link);

		snprintf(link, sizeof(link), " link=%u(home=%u away=%u)%s",
			 msg->link, l != NULL ? l->home_id : 0,
			 l != NULL ? l->away_id : 0,
			 msg->to_home ? " ->home" : " ->away");
	}

	snprintf(b, sizeof(b),
		 "PMSG %s src=%u(%.40s) dst=%u to=%.40s%s%s %.140s%s%.60s\n",
		 what, msg->source_id, msg->source_origin, msg->target_id,
		 msg->target_origin, link, ports, msg->data_json,
		 why != NULL ? " :: " : "", why != NULL ? why : "");
	nsk_log(b);
}


/**
 * The ship/land half of the port trail, which no message carries.
 */
static void post_message_port_trace(const char *what, uint32_t link,
				    uint32_t home, uint32_t away)
{
	extern void nsk_log(const char *);
	static int budget = 40;
	char b[120];

	if (budget <= 0) {
		return;
	}
	budget--;

	snprintf(b, sizeof(b), "PMSGPORT %s link=%u home=%u away=%u\n",
		 what, link, home, away);
	nsk_log(b);
}


/**
 * The JS thread of the document currently running script in a window.
 *
 * \return the thread, or NULL with \a why set to what was missing
 */
static struct jsthread *
post_message_thread(struct browser_window *bw, const char **why)
{
	struct hlcache_handle *h;
	struct jsthread *thread;

	h = browser_window_script_document(bw);
	if (h == NULL || content_get_type(h) != CONTENT_HTML) {
		*why = "target has no HTML document";
		return NULL;
	}

	thread = html_get_jsthread(h);
	if (thread == NULL) {
		/* No script has run in the target yet, so nothing can be
		 * listening. Dropping is right: the listener a page registers
		 * later is not entitled to messages that predate it. */
		*why = "target has no JS thread";
		return NULL;
	}

	return thread;
}


/**
 * Hand one queued port message to whichever end of the link it names.
 */
static void post_message_deliver_port(struct post_message *msg)
{
	struct pm_link *link = pm_link_find(msg->link);
	struct browser_window *target;
	struct jsthread *thread;
	const char *why = NULL;
	uint32_t target_id;
	size_t i;

	if (link == NULL) {
		post_message_trace("drop", msg, "port link gone");
		return;
	}

	target_id = msg->to_home ? link->home_id : link->away_id;
	target = browser_window_from_id(target_id);
	if (target == NULL) {
		/* The far end's document went away. A real browser leaves the
		 * port entangled with nothing, which is this: silence. */
		post_message_trace("drop", msg, "port end gone");
		return;
	}

	thread = post_message_thread(target, &why);
	if (thread == NULL) {
		post_message_trace("drop", msg, why);
		return;
	}

	for (i = 0; i < msg->n_ports; i++) {
		browser_window_port_landed(msg->ports[i], target);
	}

	post_message_trace("deliver", msg, NULL);
	js_fire_port_message(thread, msg->link, msg->to_home, msg->data_json,
			     msg->ports, msg->n_ports);
}


/**
 * Hand one queued message to its target document.
 */
static void post_message_deliver(struct post_message *msg)
{
	struct browser_window *target;
	struct jsthread *thread;
	const char *why = NULL;
	size_t i;

	if (msg->link != 0) {
		post_message_deliver_port(msg);
		return;
	}

	target = browser_window_from_id(msg->target_id);
	if (target == NULL) {
		/* The frame went away between the send and now. Silently
		 * dropped, exactly as a real browser drops a message to a
		 * closed window. */
		post_message_trace("drop", msg, "target window gone");
		return;
	}

	if (post_message_target_ok(target, msg->target_origin) == false) {
		NSLOG(netsurf, INFO,
		      "postMessage dropped: targetOrigin %s does not match",
		      msg->target_origin);
		post_message_trace("drop", msg, "targetOrigin mismatch");
		return;
	}

	thread = post_message_thread(target, &why);
	if (thread == NULL) {
		post_message_trace("drop", msg, why);
		return;
	}

	/* The ports travel with the message, so this is the moment their far
	 * end acquires a document: not when they were shipped -- the frame
	 * may have been navigating then -- but now, in the window that is
	 * about to be handed the stand-ins. */
	for (i = 0; i < msg->n_ports; i++) {
		browser_window_port_landed(msg->ports[i], target);
	}

	post_message_trace("deliver", msg, NULL);
	js_fire_message_event(thread, msg->data_json, msg->source_origin,
			      msg->source_id, msg->ports, msg->n_ports);
}


/**
 * Scheduler callback: drain everything queued so far.
 */
static void post_message_run(void *pw)
{
	struct post_message *batch;

	(void) pw;

	pm_scheduled = false;

	/* Detach the whole queue first. A listener is free to postMessage
	 * again, and that must land in the NEXT batch rather than extend this
	 * one -- two frames answering each other would otherwise never let
	 * the scheduler go. */
	batch = pm_head;
	pm_head = NULL;
	pm_tail = NULL;
	pm_queued = 0;

	while (batch != NULL) {
		struct post_message *msg = batch;

		batch = batch->next;
		post_message_deliver(msg);
		post_message_free(msg);
	}
}


/* exported interface documented in desktop/post_message.h */
void browser_window_post_message_flush(void)
{
	if (pm_head != NULL) {
		post_message_run(NULL);
	}
}


/**
 * Put a built message on the queue and make sure the drain is armed.
 */
static void post_message_enqueue(struct post_message *msg)
{
	post_message_trace("send", msg, NULL);

	if (pm_tail == NULL) {
		pm_head = msg;
	} else {
		pm_tail->next = msg;
	}
	pm_tail = msg;
	pm_queued++;

	if (pm_scheduled == false) {
		pm_scheduled = true;
		guit->misc->schedule(0, post_message_run, NULL);
	}
}


/* exported interface documented in desktop/post_message.h */
nserror browser_window_post_message(struct browser_window *target,
				    struct browser_window *source,
				    const char *source_origin,
				    const char *target_origin,
				    const char *data_json,
				    const uint32_t *ports, size_t n_ports)
{
	struct post_message *msg;
	uint32_t target_id;

	if (target == NULL || data_json == NULL) {
		return NSERROR_BAD_PARAMETER;
	}

	if (pm_queued >= PM_QUEUE_MAX) {
		NSLOG(netsurf, WARNING,
		      "postMessage queue full (%d), dropping", pm_queued);
		return NSERROR_NOSPACE;
	}

	target_id = browser_window_get_id(target);
	if (target_id == 0) {
		return NSERROR_NOMEM;
	}

	msg = calloc(1, sizeof(*msg));
	if (msg == NULL) {
		return NSERROR_NOMEM;
	}

	msg->target_id = target_id;
	msg->source_id = browser_window_get_id(source);
	msg->data_json = strdup(data_json);
	msg->source_origin = strdup(source_origin ? source_origin : "null");
	msg->target_origin = post_message_canonical_origin(target_origin);

	if (msg->data_json == NULL || msg->source_origin == NULL ||
	    msg->target_origin == NULL) {
		post_message_free(msg);
		return NSERROR_NOMEM;
	}

	if (ports != NULL && n_ports > 0) {
		msg->ports = malloc(n_ports * sizeof(*msg->ports));
		if (msg->ports == NULL) {
			post_message_free(msg);
			return NSERROR_NOMEM;
		}
		memcpy(msg->ports, ports, n_ports * sizeof(*msg->ports));
		msg->n_ports = n_ports;
	}

	post_message_enqueue(msg);

	return NSERROR_OK;
}


/* exported interface documented in desktop/post_message.h */
uint32_t browser_window_port_ship(struct browser_window *home)
{
	struct pm_link *link;
	uint32_t home_id;

	if (home == NULL || pm_link_count >= PM_LINK_MAX) {
		return 0;
	}

	home_id = browser_window_get_id(home);
	if (home_id == 0) {
		return 0;
	}

	link = calloc(1, sizeof(*link));
	if (link == NULL) {
		return 0;
	}

	link->id = pm_next_link++;
	link->home_id = home_id;
	link->next = pm_links;
	pm_links = link;
	pm_link_count++;

	post_message_port_trace("ship", link->id, link->home_id, 0);

	return link->id;
}


/* exported interface documented in desktop/post_message.h */
void browser_window_port_landed(uint32_t link_id, struct browser_window *away)
{
	struct pm_link *link = pm_link_find(link_id);

	if (link == NULL || away == NULL) {
		return;
	}

	/* A port arrives exactly once. If the same message were somehow
	 * delivered twice the second window would silently steal the far end
	 * from the first, so the first landing wins. */
	if (link->away_id == 0) {
		link->away_id = browser_window_get_id(away);
		post_message_port_trace("land", link->id, link->home_id,
					link->away_id);
	}
}


/* exported interface documented in desktop/post_message.h */
nserror browser_window_port_send(uint32_t link_id, bool to_home,
				 const char *data_json,
				 const uint32_t *ports, size_t n_ports)
{
	struct post_message *msg;
	struct pm_link *link = pm_link_find(link_id);

	if (link == NULL || data_json == NULL) {
		return NSERROR_BAD_PARAMETER;
	}

	if (pm_queued >= PM_QUEUE_MAX) {
		NSLOG(netsurf, WARNING,
		      "postMessage queue full (%d), dropping", pm_queued);
		return NSERROR_NOSPACE;
	}

	msg = calloc(1, sizeof(*msg));
	if (msg == NULL) {
		return NSERROR_NOMEM;
	}

	msg->link = link_id;
	msg->to_home = to_home;
	msg->target_id = to_home ? link->home_id : link->away_id;
	msg->source_id = to_home ? link->away_id : link->home_id;
	msg->data_json = strdup(data_json);
	msg->source_origin = strdup("port");
	msg->target_origin = strdup("*");

	if (msg->data_json == NULL || msg->source_origin == NULL ||
	    msg->target_origin == NULL) {
		post_message_free(msg);
		return NSERROR_NOMEM;
	}

	if (ports != NULL && n_ports > 0) {
		msg->ports = malloc(n_ports * sizeof(*msg->ports));
		if (msg->ports == NULL) {
			post_message_free(msg);
			return NSERROR_NOMEM;
		}
		memcpy(msg->ports, ports, n_ports * sizeof(*msg->ports));
		msg->n_ports = n_ports;
	}

	post_message_enqueue(msg);

	return NSERROR_OK;
}


/* exported interface documented in desktop/post_message.h */
void browser_window_port_close(uint32_t link_id)
{
	struct pm_link *cur = pm_links, *prev = NULL;

	while (cur != NULL) {
		if (cur->id == link_id) {
			if (prev == NULL) {
				pm_links = cur->next;
			} else {
				prev->next = cur->next;
			}
			free(cur);
			pm_link_count--;
			return;
		}
		prev = cur;
		cur = cur->next;
	}
}


/**
 * Forget every link with an end in a window that is going away.
 *
 * Both ends go, not just the one that died: a link with one end left is a
 * port that can never be answered, and keeping it only keeps the id alive to
 * be looked up by a sender that will be dropped anyway.
 */
static void post_message_links_drop(uint32_t id)
{
	struct pm_link *cur = pm_links, *prev = NULL;

	while (cur != NULL) {
		struct pm_link *next = cur->next;

		if (cur->home_id == id || cur->away_id == id) {
			if (prev == NULL) {
				pm_links = next;
			} else {
				prev->next = next;
			}
			free(cur);
			pm_link_count--;
		} else {
			prev = cur;
		}
		cur = next;
	}
}


/* exported interface documented in desktop/post_message.h */
void browser_window_post_message_drop(struct browser_window *bw)
{
	struct post_message *cur, *prev = NULL;
	/* bw->id, NOT browser_window_get_id(): this runs from
	 * browser_window_destroy_internal(), AFTER the window has been struck
	 * from the handle table, and get_id() MINTS an id for a window that
	 * has none -- which put the dying window straight back in the table,
	 * where it stayed as a dangling pointer once the struct was freed.
	 * A window that was never asked for a handle has id 0 and cannot be a
	 * postMessage target, so there is nothing of its to drop either. */
	uint32_t id = bw != NULL ? bw->id : 0;

	if (id == 0) {
		return;
	}

	post_message_links_drop(id);

	cur = pm_head;
	while (cur != NULL) {
		struct post_message *next = cur->next;

		if (cur->target_id != id) {
			/* A message merely FROM the window still goes: the
			 * receiver's handler is entitled to run, it just gets
			 * a source that no longer resolves. */
			prev = cur;
			cur = next;
			continue;
		}

		if (prev == NULL) {
			pm_head = next;
		} else {
			prev->next = next;
		}
		if (pm_tail == cur) {
			pm_tail = prev;
		}
		post_message_free(cur);
		pm_queued--;
		cur = next;
	}
}
