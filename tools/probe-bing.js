/*
 * F4 probe: ask a loaded page what actually happened.
 *
 * Deployed to /hd0/1/probe.js. Press F4 with the page focused; every line
 * below shows up in nsdbg.txt as a JSLOG entry.
 *
 * This round: bing.com's late-loaded UI. The static markup carries the AI
 * tool buttons (#aitools, `display:none` until a late sheet turns them on)
 * and an empty #idCont for the Sign in / Mobile controls. Chrome ends up
 * with 7 external stylesheets and 6212 bytes inside #idCont; the port loads
 * 3 sheets and leaves #idCont empty. Everything missing arrives through
 * bing's RMS loader, which XHRs bundle manifests and injects <link> and
 * <script> elements for them -- so the question is which step of that
 * pipeline stops, not which CSS rule lost.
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

	/* --- is the RMS loader alive at all? --- */
	safe('rms globals', function () {
		return 'bbe=' + (typeof window.bbe) +
			' sj_ce=' + (typeof window.sj_ce) +
			' sj_appHTML=' + (typeof window.sj_appHTML) +
			' sj_evt=' + (typeof window.sj_evt) +
			' fb_is=' + (typeof window.fb_is) +
			' _G=' + (typeof window._G) +
			' _w=' + (typeof window._w) +
			' define=' + (typeof window.define) +
			' require=' + (typeof window.require);
	});

	/* --- what did it manage to inject? --- */
	safe('injected', function () {
		var links = document.querySelectorAll('link[rel=stylesheet]');
		var scripts = document.querySelectorAll('script[src]');
		var rms = document.querySelectorAll('script[type="text/rms"]');
		var i, hrefs = [];

		for (i = 0; i < links.length; i++) {
			hrefs.push((links[i].getAttribute('href') || '')
					.slice(-34));
		}
		return 'sheets(dom)=' + links.length +
			' sheets(cssom)=' + document.styleSheets.length +
			' scripts=' + scripts.length +
			' rmsBlocks=' + rms.length +
			' :: ' + hrefs.join(' | ');
	});

	/* --- the two things Leency can see are missing --- */
	safe('aitools', function () {
		var e = document.getElementById('aitools');
		if (!e) return 'element absent from the DOM';
		return 'class=' + e.className +
			' display=' + getComputedStyle(e).display +
			' inline=' + e.getAttribute('style') +
			' children=' + e.children.length;
	});

	/* getComputedStyle used to answer only from the inline style="", so
	 * every one of these read back as "". Compared against an element
	 * that is definitely laid out, to tell "no mapping" from "no box". */
	safe('computed style', function () {
		var f = document.getElementById('sb_form');
		var cs;

		if (!f) return 'no #sb_form to measure';
		cs = getComputedStyle(f);
		return 'display=' + cs.display +
			' position=' + cs.position +
			' visibility=' + cs.visibility +
			' width=' + cs.width +
			' height=' + cs.height +
			' color=' + cs.color +
			' bg=' + cs.backgroundColor +
			' getPropertyValue(display)=' +
				cs.getPropertyValue('display');
	});

	safe('idCont', function () {
		var e = document.getElementById('idCont');
		if (!e) return 'element absent from the DOM';
		return 'innerHTML=' + e.innerHTML.length + ' bytes' +
			' children=' + e.children.length +
			' id_l=' + (document.getElementById('id_l') ? 'yes' : 'no');
	});

	/* --- APIs the loader and its bundles reach for --- */
	safe('platform', function () {
		var names = ['XMLHttpRequest', 'fetch', 'Promise', 'indexedDB',
			'PerformanceObserver', 'IntersectionObserver',
			'MutationObserver', 'requestAnimationFrame',
			'requestIdleCallback', 'queueMicrotask', 'matchMedia',
			'customElements', 'localStorage', 'WeakRef',
			'structuredClone', 'scheduler'];
		var missing = [], i;

		for (i = 0; i < names.length; i++) {
			if (typeof window[names[i]] === 'undefined')
				missing.push(names[i]);
		}
		return missing.length ? 'missing: ' + missing.join(', ') :
			'all present';
	});

	/* --- does a dynamically injected sheet report back? ---
	 *
	 * Both paths, because they are wired separately: `onload` was bound
	 * and `onerror` was not, so a probe that only 404s says "no events"
	 * when half of it works. The good href is an existing sheet with a
	 * cache-buster so it is a real fetch rather than a cache hit. */
	safe('dynamic link ok', function () {
		var src = document.querySelector('link[rel=stylesheet]');
		var l = document.createElement('link');

		if (!src) return 'no sheet to copy an href from';
		l.rel = 'stylesheet';
		l.onload = function () { say('dynamic link ok', 'LOAD fired'); };
		l.onerror = function () { say('dynamic link ok', 'error fired'); };
		l.href = src.getAttribute('href') + '&nsprobe=1';
		document.head.appendChild(l);
		return 'appended, handlers=' + typeof l.onload + '/' +
			typeof l.onerror;
	});

	safe('dynamic link 404', function () {
		var l = document.createElement('link');
		l.rel = 'stylesheet';
		l.onload = function () { say('dynamic link 404', 'load fired (wrong)'); };
		l.onerror = function () { say('dynamic link 404', 'ERROR fired'); };
		l.href = '/rp/probe-no-such-sheet.css';
		document.head.appendChild(l);
		return 'appended, head links now ' +
			document.querySelectorAll('link[rel=stylesheet]').length;
	});

	/* --- does a script injected the way sj_appHTML does it run? ---
	 *
	 * Two shapes, because they take different routes through the parser:
	 * a leading <script> is head content, while anything after a <br> is
	 * body content. Only the second used to survive. */
	safe('innerHTML script', function () {
		var d = document.createElement('div');
		var s, n;

		d.innerHTML = '<script>window.__probeInner = 1<\/script>';
		n = d.getElementsByTagName('script')[0];
		if (!n) return 'innerHTML kept no script node';

		s = document.createElement('script');
		s.text = n.text;
		document.head.appendChild(s);
		return 'ran=' + (window.__probeInner === 1);
	});

	safe('innerHTML after br', function () {
		var d = document.createElement('div');
		d.innerHTML = '<br><script>window.__probeBr = 1<\/script>';
		return 'scripts=' + d.getElementsByTagName('script').length +
			' children=' + d.childNodes.length;
	});

	/* Ordering must survive draining two sections: markup written
	 * head-content-first has to come out in the order it was written. */
	safe('innerHTML order', function () {
		var d = document.createElement('div');
		var i, names = [];

		d.innerHTML = '<style>.x{}<\/style><p>one<\/p>' +
			'<script>0<\/script><p>two<\/p>';
		for (i = 0; i < d.childNodes.length; i++) {
			names.push(d.childNodes[i].nodeName);
		}
		return names.join(',');
	});

	/* --- and again after the late bundles have had their chance --- */
	setTimeout(function () {
		safe('after 3s', function () {
			var e = document.getElementById('aitools');
			var c = document.getElementById('idCont');
			return 'sheets=' + document.styleSheets.length +
				' aitools=' + (e ? getComputedStyle(e).display :
						'absent') +
				' idCont=' + (c ? c.innerHTML.length : 'absent');
		});
	}, 3000);
})();
