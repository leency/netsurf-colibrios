/*
 * F4 probe: ask a loaded page what actually happened.
 *
 * (The bing.com version of this file is parked in tools/probe-bing.js.)
 *
 * For LIVE www.bbc.com. Two engine bugs are fixed and verified: DOM objects
 * now reach Object.prototype (hasOwnProperty works), and complete /
 * naturalWidth / naturalHeight / currentSrc are implemented. All 66 photos
 * load and report complete=true. On the local fixture that is enough for
 * hydration to finish -- router=SET, the page component runs.
 *
 * Live is still stuck: initialize() completed (window.next has its four keys,
 * and __turbopack_load_page_chunks__ exists, which is defined in its .then),
 * yet router never gets set and nothing throws.
 *
 * hydrate() awaits two entrypoints in order, /_app then the page, and creates
 * the router only after both. They are registered by two entry modules the
 * turbopack runtimes instantiate: 750835 (/_app, from turbopack-0gjzdmwo) and
 * 929959 (the page, from turbopack-16vur4eapf). 910783 -- the client entry
 * that made window.next -- is first in BOTH lists, so it proves only that one
 * of the two runtimes finished. If the other did not, exactly one entrypoint
 * is missing and hydrate() waits forever, silently.
 *
 * window.__NEXT_P.push is Next's own onEntrypoint binder, so feeding it a
 * dummy resolves whichever await is pending. Feed /_app first: if the router
 * appears only after the page dummy, the page entrypoint was the missing one.
 */
(function () {
	function say(k, v) {
		try {
			console.log('PROBE ' + k + ' = ' + v);
		} catch (e) { }
	}

	function safe(k, fn) {
		try {
			say(k, fn());
		} catch (e) {
			say(k, 'threw: ' + e);
		}
	}

	function state() {
		return 'router=' +
			(window.next && window.next.router ? 'SET' : 'unset') +
			' #__next=' +
			(document.getElementById('__next') || { innerHTML: '' })
				.innerHTML.length +
			' placeholders=' +
			document.querySelectorAll('img.hide-when-no-script').length;
	}

	safe('start', state);
	safe('page type', function () {
		return window.__NEXT_DATA__.props.pageProps.type +
			' / route ' + window.__NEXT_DATA__.page;
	});

	/* A component with no children of its own: enough to satisfy the await
	 * without pretending to be the real page. */
	function dummy() {
		return { default: function () { return null; } };
	}

	safe('feed /_app', function () {
		window.__NEXT_P.push(['/_app', dummy]);
		return 'pushed';
	});

	setTimeout(function () {
		safe('after /_app', state);

		safe('feed page', function () {
			window.__NEXT_P.push([window.__NEXT_DATA__.page, dummy]);
			return 'pushed ' + window.__NEXT_DATA__.page;
		});

		setTimeout(function () {
			safe('after page', state);
		}, 1500);
	}, 1500);
})();
