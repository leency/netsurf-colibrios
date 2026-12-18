/*
 * Copyright 2012 Vincent Sanders <vince@netsurf-browser.org>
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

/** \file
 * Interface to javascript engine functions.
 */

#ifndef NETSURF_JAVASCRIPT_JS_H_
#define NETSURF_JAVASCRIPT_JS_H_

#include <stdbool.h>
#include <stdint.h>

#include "utils/errors.h"

struct dom_event;
struct dom_document;
struct dom_node;
struct dom_element;
struct dom_string;

/**
 * JavaScript interpreter heap
 *
 * In order to try and be moderately performant, we create a heap
 * per browser window.  This heap is shared by all browsing contexts
 * we end up creating in that window.
 */
typedef struct jsheap jsheap;

/**
 * JavaScript interpreter thread
 *
 * When we create a browsing context itself (window+content) we have
 * to create a JS thread to attach to the browsing context.
 *
 * JS threads are associated with heaps and will be destroyed when
 * the heap is destroyed.  They can be shut down manually though
 * and should be for object lifetime safety reasons.
 */
typedef struct jsthread jsthread;

/**
 * Initialise javascript interpreter
 */
void js_initialise(void);

/**
 * finalise javascript interpreter
 */
void js_finalise(void);

/**
 * Create a new javascript heap.
 *
 * There is usually one heap per browser window.
 *
 * \param timeout elapsed wallclock time (in seconds) before \a callback is called
 * \param heap Updated to the created JS heap
 * \return NSERROR_OK on success, appropriate error otherwise.
 */
nserror js_newheap(int timeout, jsheap **heap);

/**
 * Destroy a previously created heap.
 *
 * \param heap The heap to destroy
 */
void js_destroyheap(jsheap *heap);

/**
 * Create a new javascript thread
 *
 * This is called once for a page with javascript script tags on
 * it. It constructs a fresh global window object and prepares the JS
 * browsing context.  It's important that threads are shut down cleanly
 * when the browsing context is going to be cleaned up.
 *
 * \param heap The heap to create the thread within
 * \param win_priv The value to give to the Window constructor as the window
 * \param doc_priv The value to give to the Document constructor as the document
 * \param borrowed_heap Whether \a heap belongs to another browsing
 *        context. A same-origin frame joins its parent's heap, so such a
 *        document arrives in a realm whose owner is still running; it says
 *        nothing about this thread, it says who else is already in there.
 * \param thread Updated to the created thread
 * \return NSERROR_OK on success, appropriate error otherwise
 */
nserror js_newthread(jsheap *heap, void *win_priv, void *doc_priv, bool borrowed_heap, jsthread **thread);

/**
 * Close a javascript thread
 *
 * This should be called when the HTML content which owns the thread is
 * being closed.  This is a separate process from destroying the thread
 * and merely disconnects any callbacks and thus hopefully stops
 * additional JS things from triggering.  If any code runs and attempts to
 * register callbacks after closedown, they will fail.
 *
 * \param thread The thread to close down
 * \return NSERROR_OK on success, appropriate error otherwise
 */
nserror js_closethread(jsthread *thread);

/**
 * Destroy a javascript thread
 *
 * This should be called when the browsing context is done with the thread.
 *
 * This will be called when the HTML content associated with the browsing
 * context is being destroyed.  The thread should have already been closed
 * down during the HTML content close.
 *
 * \param thread The thread to be destroyed
 */
void js_destroythread(jsthread *thread);

/**
 * execute some javascript in a context
 */
bool js_exec(jsthread *thread, const uint8_t *txt, size_t txtlen, const char *name);

/**
 * Look up the source of an already-fetched module.
 *
 * The engine resolves imports synchronously while linking a module graph, so
 * it can only be given sources that are already in memory. The caller is
 * responsible for having fetched the whole graph first.
 *
 * \param pw private data supplied alongside this callback
 * \param url absolute URL of the wanted module
 * \param len_out updated with the source length in bytes
 * \return source text, or NULL if that module was never fetched
 */
typedef const uint8_t *(*js_module_source_fn)(void *pw, const char *url,
					      size_t *len_out);

/**
 * Fetch a module that was not part of the prefetched graph.
 *
 * A dynamic import whose specifier is computed cannot be seen by the static
 * scan that fills the loader, so the engine asks for it here rather than
 * failing the import.  The import is parked until \a ready runs.
 *
 * \param pw private data supplied alongside this callback
 * \param url absolute URL of the wanted module
 * \param ready called once the module and its own imports are all in, or have
 *              definitively failed
 * \param ready_pw private data for \a ready
 * \return true if \a ready will be called, false if there is nothing to wait
 *         for and the import should proceed at once
 */
/**
 * Rewrite an import specifier through the document's import map.
 *
 * `<script type="importmap">` is the only thing that gives a BARE specifier
 * ("react", "@rhds/elements/rh-button/rh-button.js") a meaning, and the map
 * belongs to the document -- so the engine, which knows only URLs, has to ask
 * for it.
 *
 * \param pw         the module private data (the importing document)
 * \param specifier  the specifier exactly as written in the source
 * \return a malloc()ed replacement the caller frees, or NULL when no entry
 *         applies, which means "resolve it as before"
 */
typedef char *(*js_module_map_fn)(void *pw, const char *specifier);

typedef bool (*js_module_request_fn)(void *pw, const char *url,
				     void (*ready)(void *ready_pw),
				     void *ready_pw);

/**
 * Forget every parked import belonging to \a ready_pw.
 *
 * \param pw private data supplied alongside this callback
 * \param ready_pw the ready_pw handed to js_module_request_fn
 */
typedef void (*js_module_cancel_fn)(void *pw, void *ready_pw);

/**
 * Execute a script as an ES module.
 *
 * Unlike js_exec this evaluates in module goal: import and export are
 * grammatical, the code is strict and has its own top-level scope, and
 * evaluation is asynchronous -- top-level await is legal, so the graph runs
 * through the job queue, which this drains before returning.
 *
 * \param thread The JS thread to execute in
 * \param txt Module source
 * \param txtlen Length of txt in bytes
 * \param name Absolute URL of this module; import specifiers resolve against
 *             it, and it is what import.meta.url reports
 * \param source Callback the engine's module loader reads imports through
 * \param request Callback that fetches a module the loader does not have, for
 *                dynamic imports; may be NULL, and then such an import fails
 * \param cancel Callback dropping this heap's parked imports; may be NULL
 * \param source_pw Private data for source, request and cancel
 * \return true if the module linked and evaluated without an uncaught error
 */
bool js_exec_module(jsthread *thread, const uint8_t *txt, size_t txtlen,
		    const char *name, js_module_source_fn source,
		    js_module_request_fn request, js_module_cancel_fn cancel,
		    void *source_pw);

/**
 * Install the import-map resolver for this heap's module loader.
 *
 * Separate from js_exec_module() because it is per-DOCUMENT rather than
 * per-module, and because a map can be parsed before any module runs. Safe to
 * call with NULL, which is the same as having no map.
 *
 * \param thread the thread whose heap loads modules
 * \param map    the resolver, or NULL
 */
void js_module_set_map(jsthread *thread, js_module_map_fn map);

/**
 * Install this document's module loader on the heap.
 *
 * js_exec_module() does this too, but only a document that actually runs a
 * `<script type="module">` ever calls it -- and a CLASSIC script can perfectly
 * well contain a dynamic import(). Until the loader is installed the engine
 * has none at all and rejects every such import out of hand, with no fetch
 * attempted and nothing for the host to log: ebay.com's `@ebay/rum-web`
 * bootstrap is an inline classic script that import()s its own bundles, and it
 * died on "could not load module" ~2900 log lines before the page's first
 * module ran.
 *
 * Per-DOCUMENT, like js_module_set_map(), and for the same reason: it can be
 * (and should be) installed the moment the document has a thread, long before
 * anything decides whether a module is involved. Destroying the owning thread
 * clears it again, so the next document on a shared heap must reinstall.
 *
 * The caller takes the binding over from whichever document held it -- a heap
 * outlives its documents, so that is usually the previous page in the tab,
 * and an import resolved against it fetches into the wrong document and runs
 * in the wrong realm. The one exception is an owner with imports still in
 * flight, which cannot be moved off its thread. Safe to call repeatedly.
 *
 * \param thread    the thread whose heap loads modules
 * \param source    callback the loader reads module sources through
 * \param request   callback that fetches what the loader does not have
 * \param cancel    callback dropping this heap's parked imports
 * \param source_pw private data for the three above
 * \param base      the document's base URL, used to resolve a specifier whose
 *                  importer has no URL of its own -- an inline classic script,
 *                  eval, new Function; may be NULL
 */
void js_module_set_hooks(jsthread *thread, js_module_source_fn source,
			 js_module_request_fn request,
			 js_module_cancel_fn cancel, void *source_pw,
			 const char *base);

/**
 * fire an event at a dom node
 */
bool js_fire_event(jsthread *thread, const char *type, struct dom_document *doc, struct dom_node *target);

/**
 * fire an event at the Window object
 *
 * This is the browser core's way in: a history traversal or fragment change
 * happens in desktop/, and the page has to hear about it as popstate or
 * hashchange. The event is dispatched to window.addEventListener listeners
 * and the window.on<type> handler.
 *
 * \param thread The JS thread of the content's browsing context
 * \param type Event type, e.g. "popstate"
 * \param state_json Optional JSON-encoded value exposed as the event's
 *                   .state property (popstate's payload), or NULL, which
 *                   for "popstate" means a null state
 * \return true unless dispatch could not even be attempted
 */
bool js_fire_window_event(jsthread *thread, const char *type, const char *state_json);

/**
 * Dispatch an already-built DOM event to window-level JS listeners.
 *
 * Window is not a dom node, so events dispatched through libdom never
 * reach listeners added with window.addEventListener(). Call this after
 * the libdom dispatch with the same event (e.g. a KeyboardEvent, so the
 * listener sees the real .key/.code) to close that gap.
 *
 * \param thread The JS thread of the content
 * \param evt The dom event to hand to window listeners
 * \return true unless dispatch could not even be attempted
 */
bool js_fire_window_dom_event(jsthread *thread, struct dom_event *evt);

/**
 * The Window's turn on a node event's propagation path.
 *
 * libdom's dispatch loop stops at the Document, because the Window is not a
 * node; per DOM the path continues to it -- capture listeners on window run
 * before anything in the tree, bubbling listeners (and window.on<type>)
 * after the document's. The html handler calls this from the default-action
 * hooks that bracket the loop: `capture` true from DOM_DEFAULT_ACTION_STARTED,
 * false from END/PREVENTED. The bubbling half is skipped unless the event
 * bubbles and nothing on the path called stopPropagation(); both halves are
 * skipped for a target that is not in the document, and for any type no
 * window listener was ever registered for.
 *
 * \param thread   The JS thread of the content
 * \param evt      The event in dispatch
 * \param doc      The document node the path would end at
 * \param capture  Which half of the window's listeners
 * \return true if the listeners were run
 */
bool js_fire_window_dom_event_phase(jsthread *thread, struct dom_event *evt,
				    struct dom_node *doc, bool capture);

/**
 * Deliver a cross-document message as a MessageEvent at the Window object.
 *
 * The payload crossed from another JS heap as text, because a Duktape value
 * cannot be shared between heaps; this parses it back into a value in the
 * receiving heap. See desktop/post_message.c for the routing and the Window
 * binding for what the serialisation can and cannot carry.
 *
 * \param thread    The JS thread of the receiving document
 * \param data_json The message, JSON-encoded as {"v": <message>} so that a
 *                  message of `undefined` survives the round trip
 * \param origin    Serialised origin of the sending document, for
 *                  event.origin
 * \param source_id Handle of the sending window (see
 *                  browser_window_get_id()), for event.source; 0 if the
 *                  sender is unknown
 * \param ports     Link ids of the MessagePorts transferred with the
 *                  message, for event.ports; NULL if there are none
 * \param n_ports   Number of entries in \a ports
 * \return true unless dispatch could not even be attempted
 */
bool js_fire_message_event(jsthread *thread, const char *data_json,
			   const char *origin, uint32_t source_id,
			   const uint32_t *ports, size_t n_ports);

/**
 * Deliver a message at one end of a transferred MessagePort.
 *
 * The port itself never crossed -- what crossed is the link id, and each
 * document holds its own JS object for its end of it. This finds that object
 * and fires the message at it.
 *
 * \param thread    The JS thread of the receiving document
 * \param link      The port link id
 * \param to_home   true if this end is the document the port was shipped
 *                  from, false if it is the one that received it
 * \param data_json The message, encoded as for js_fire_message_event()
 * \param ports     Link ids of further ports transferred along this one,
 *                  for the event's `ports`; NULL if there are none
 * \param n_ports   Number of entries in \a ports
 * \return true unless dispatch could not even be attempted
 */
bool js_fire_port_message(jsthread *thread, uint32_t link, bool to_home,
			  const char *data_json,
			  const uint32_t *ports, size_t n_ports);


/*** New Events ***/

/**
 * Handle a new element being created.
 *
 * This is called once an element is inserted into the DOM document handled
 * by the context provided.  The JS implementation must then scan the element
 * for on* attributes and register appropriate listeners for those handlers.
 */
/**
 * Does an `<input>`'s value fail its `pattern` attribute?
 *
 * The only constraint that needs a regular-expression engine, and the script
 * engine already has one -- which also means CSS and `validity.patternMismatch`
 * cannot disagree about the dialect. False when there is no pattern, no value,
 * or the pattern does not compile.
 *
 * \param thread  Thread to compile the pattern in
 * \param node    The `<input>`
 * \return true if the value is present and does not match
 */
bool js_input_pattern_mismatch(jsthread *thread, struct dom_node *node);

void js_handle_new_element(jsthread *thread, struct dom_element *node);

/**
 * Handle an attribute being set on an existing element.
 *
 * js_handle_new_element() only sees an element as it arrives, so an `on*`
 * handler installed later -- `iframe.setAttribute("onload", ...)`, as Acid3's
 * test 48 does -- had no listener behind it and never ran. Called for every
 * attribute set; the implementation ignores the ones that are not handlers.
 */
void js_handle_element_attribute(jsthread *thread, struct dom_element *node,
		struct dom_string *name);

/**
 * Handle an element becoming connected to the document.
 *
 * Called for an element, and by implication its subtree, once it has been
 * inserted somewhere with the document as an ancestor. The JS implementation
 * uses this to upgrade custom elements and run their connectedCallback.
 */
void js_handle_element_connected(jsthread *thread, struct dom_element *node);

/**
 * Could any custom element definition be interested in this element?
 *
 * A pure test, meant to be asked before the work that would only matter if
 * the answer were yes -- notably dom_node_in_document(), which walks the
 * ancestor chain and, asked for every element the parser inserts, was 9 s of
 * youtube's load on its own. False for every element on a page that defines
 * no custom elements, and for every <div> on one that does.
 */
bool js_element_may_react(jsthread *thread, struct dom_element *node);

/**
 * Handle an element leaving the document.
 *
 * Called while the element is still attached, just before it is detached, so
 * that the implementation can tell whether it was connected at all.
 */
void js_handle_element_disconnected(jsthread *thread,
				    struct dom_element *node);

/**
 * Handle an attribute of an element changing.
 *
 * \param name  attribute name
 * \param old   previous value, or NULL if the attribute was absent
 * \param nval  new value, or NULL if the attribute was removed
 */
void js_handle_attribute_changed(jsthread *thread, struct dom_element *node,
				 struct dom_string *name,
				 struct dom_string *old,
				 struct dom_string *nval);

/**
 * Has some page registered a custom element under this local name?
 *
 * The client half of the `:defined` pseudo-class: an element whose name
 * contains a dash is defined only once customElements.define() has run for
 * it. Process-wide, like the rest of the registry's fast-path hints -- a
 * name defined by one document answers for every document, which is the
 * same approximation the reaction filters make. Case-insensitive on
 *  name, since libdom reports HTML element names uppercased.
 *
 * \param name  local name, not necessarily NUL-terminated
 * \param len   its length
 */
bool js_custom_element_defined(const char *name, size_t len);

/**
 * What a form's form-associated custom elements contribute to its submission.
 *
 * libdom's `form.elements` holds the listed elements only, so a custom
 * element is invisible to the DOM walk form_dom_to_data() makes however
 * associated it is -- the value it handed to
 * `ElementInternals.setFormValue()` lives in the JS registry and nowhere
 * else. This asks for it.
 *
 * \param thread      the thread the document's scripts run in
 * \param form        the <form> element being submitted
 * \param values_out  receives a malloc()ed array of 2*n malloc()ed strings,
 *                    name and value alternating; the caller frees both
 * \return the number of PAIRS, 0 (with \a values_out NULL) when the page has
 *         no custom elements, none of them is form-associated, or the call
 *         failed
 */
size_t js_form_custom_values(jsthread *thread, struct dom_node *form,
			     char ***values_out);

/**
 * Tell the form-associated custom elements in a form that it was reset.
 *
 * Drops the submission value each one set and runs its formResetCallback().
 * A no-op on a document with no custom elements.
 *
 * \param thread  the thread the document's scripts run in
 * \param form    the <form> element being reset
 */
void js_form_custom_reset(jsthread *thread, struct dom_node *form);

/**
 * Handle an event propagation finished callback.
 *
 * This is called once an event finishes propagating, no matter how it
 * finishes.  The intent here is that the JS context can perform any cleanups
 * it may need to perform before the DOM finishes and the event may end up
 * freed.
 */
void js_event_cleanup(jsthread *thread, struct dom_event *evt);

/**
 * Hold the microtask checkpoint while the HTML parser is feeding.
 *
 * Every node the tree builder inserts is a mutation event, and with a
 * MutationObserver on the document each one is an entry into script. The
 * checkpoint used to run on the way out of every such entry, so the
 * observer's callback ran once per NODE -- 20k times on cnn.com, each time
 * re-evaluating its selectors against the whole document. A browser fires
 * no script for parser insertions at all and delivers the records at the
 * next checkpoint: after the next script, or at the end of the parse. Holding
 * the drain across the feed (js_exec still drains after each script it runs)
 * is that behaviour. Counted, because the feed re-enters itself.
 *
 * \param delta  +1 when a parser feed begins, -1 when it ends
 */
void js_parse_hold(int delta);

/**
 * Run the microtask queue to exhaustion now, if nothing is holding it.
 *
 * The parser's end-of-feed checkpoint: what js_parse_hold() deferred.
 * NULL is fine (no script on this page).
 */
void js_drain_jobs(jsthread *thread);

#endif /* NETSURF_JAVASCRIPT_JS_H_ */
