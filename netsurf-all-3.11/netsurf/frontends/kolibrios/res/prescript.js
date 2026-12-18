/* prescript.js -- runs in every JS realm before the document's own scripts.
 *
 * Present only while something is being traced; the browser behaves exactly
 * as before when the file is absent (see nsk_prescript_get() in gui.c).
 *
 * What this one traces: the Transcend consent library on vimeo.com. Its
 * airgap.js installs a stub
 *
 *     self.transcend = Object.assign({readyQueue: [],
 *                                     ready(c) { this.readyQueue.push(c) },
 *                                     ...}, self.transcend)
 *
 * and its ui.js then takes that queue and does `delete Ht.readyQueue` at the
 * START of an async chain, putting the real object back only at the END of
 * it. Anything calling transcend.ready() in between throws "cannot read
 * property 'push' of undefined", which React reports as a client-side
 * exception and answers with a blank page. vimeo's own bundle calls it from
 * an effect, so whether the page renders is a race -- and the log shows only
 * the losing side, never how wide the window was.
 *
 * So this logs the four moments that bound it:
 *   SET name        -- every write to window.transcend / window.airgap
 *   readyQueue read -- ui.js taking the queue, i.e. the window opening
 *   name.ready(#n)  -- a call, with the receiver's state at that instant
 *   callback FIRED  -- when the library finally honoured that registration
 *
 * Output goes to the log as JSLOG lines prefixed TRSC.
 */
(function (G) {
	'use strict';

	if (G === null || typeof G !== 'object') {
		return;
	}

	var t0 = Date.now();
	var lines = 0;
	var LIMIT = 400;
	var seq = 0;
	/* Set while this file is reading the objects it watches, so its own
	 * bookkeeping does not show up as the page touching them. */
	var busy = 0;

	function log(s) {
		if (lines >= LIMIT) {
			return;
		}
		lines++;
		try {
			console.log('TRSC +' + (Date.now() - t0) + 'ms ' + s);
		} catch (e) { }
	}

	/* Who did it: three frames, with this file's own dropped. A stub
	 * called from a minified bundle is identifiable only by the caller's
	 * file:line, and the tail of those URLs is the part that identifies
	 * the chunk. */
	function whence() {
		var s, parts, out, i, L;

		try {
			s = new Error().stack;
		} catch (e) {
			return '?';
		}
		if (!s) {
			return '?';
		}
		parts = String(s).split('\n');
		out = [];
		for (i = 0; i < parts.length && out.length < 3; i++) {
			L = parts[i].replace(/^\s+/, '').replace(/^at\s+/, '');
			if (L === '' || L.indexOf('prescript.js') >= 0) {
				continue;
			}
			if (L.length > 90) {
				L = '...' + L.substring(L.length - 87);
			}
			out.push(L);
		}
		return out.join(' < ');
	}

	/* What the object looks like from the caller's side. `rq` is the whole
	 * question: the stub's ready() reads this.readyQueue and pushes. */
	function shape(o) {
		var keys, rq;

		if (o === null || typeof o !== 'object') {
			return String(typeof o);
		}
		busy++;
		try {
			keys = Object.keys(o).join(',');
		} catch (e) {
			keys = '?';
		}
		try {
			rq = o.readyQueue;
		} catch (e) {
			rq = undefined;
		}
		busy--;
		return '{' + keys + '} rq=' +
			(Array.isArray(rq) ? 'array[' + rq.length + ']'
					   : String(typeof rq));
	}

	function readyState() {
		try {
			return G.document ? G.document.readyState : '-';
		} catch (e) {
			return '-';
		}
	}

	/* Turn the stub's readyQueue into an accessor so the read that
	 * precedes `delete` is visible -- that read is the moment the window
	 * opens, and nothing else in the log marks it. The property stays
	 * configurable, so the delete still works and the object behaves as
	 * the library expects. */
	function watchQueue(name, o) {
		var q, reads = 0;

		busy++;
		try {
			q = o.readyQueue;
		} catch (e) {
			q = undefined;
		}
		busy--;
		if (!Array.isArray(q)) {
			return;
		}
		try {
			Object.defineProperty(o, 'readyQueue', {
				configurable: true,
				enumerable: true,
				get: function () {
					if (busy === 0 && reads < 6) {
						reads++;
						log(name + '.readyQueue read' +
						    ' (len=' + q.length +
						    ')  <- ' + whence());
					}
					return q;
				},
				set: function (nv) {
					q = nv;
				}
			});
		} catch (e) { }
	}

	/* Wrap ready() so a call is logged with the receiver's state, and wrap
	 * the callback it is handed so the moment it FIRES is logged too. The
	 * wrapper is transparent: same `this`, same arguments, same return. */
	function wrapReady(name, o) {
		var orig, wrapper;

		if (o === null || typeof o !== 'object') {
			return;
		}
		busy++;
		try {
			orig = o.ready;
		} catch (e) {
			orig = undefined;
		}
		busy--;
		if (typeof orig !== 'function') {
			return;
		}
		/* Object.assign copies the wrapper into each successive stub;
		 * wrapping a wrapper would nest a frame per generation. */
		if (orig.__trsc) {
			return;
		}

		wrapper = function (cb) {
			var id = ++seq;
			var wrapped;

			log(name + '.ready(#' + id + ') this=' + shape(this) +
			    ' rs=' + readyState() + '  <- ' + whence());

			if (typeof cb === 'function') {
				wrapped = function () {
					log(name + '.ready(#' + id +
					    ') callback FIRED, ' + name + '=' +
					    shape(G[name]));
					return cb.apply(this, arguments);
				};
				return orig.call(this, wrapped);
			}
			return orig.apply(this, arguments);
		};

		wrapper.__trsc = 1;
		try {
			o.ready = wrapper;
		} catch (e) {
			log(name + '.ready is not writable');
		}
	}

	/* An accessor in place of the plain global, so every assignment is
	 * seen. The library assigns to it several times per load
	 * (Object.assign(stub, self.transcend) each time), and which of those
	 * objects is current when the page calls ready() is the answer. */
	function watch(name) {
		var v;

		try {
			v = G[name];
		} catch (e) {
			v = undefined;
		}
		try {
			Object.defineProperty(G, name, {
				configurable: true,
				enumerable: true,
				get: function () {
					return v;
				},
				set: function (nv) {
					v = nv;
					log('SET ' + name + ' = ' + shape(nv) +
					    ' rs=' + readyState() +
					    '  <- ' + whence());
					wrapReady(name, nv);
					watchQueue(name, nv);
				}
			});
		} catch (e) {
			log('cannot watch ' + name);
		}
	}

	watch('transcend');
	watch('airgap');
})(typeof globalThis !== 'undefined' ? globalThis : this);
