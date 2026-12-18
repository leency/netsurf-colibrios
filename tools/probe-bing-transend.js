/*
 * F4 probe: ask a loaded page what actually happened.
 *
 * (Earlier rounds are parked in tools/probe-bing.js and
 * tools/probe-bbc-hydration.js.)
 *
 * This round: bing.com's homepage renders THREE full-viewport hero panels
 * stacked vertically where Chrome has one. The F8 boxdump shows
 *
 *     BODY
 *       DIV.hp_body.hp_body_ssrshell   y=0    (114 nodes)
 *       DIV#hpapp                      y=637
 *         DIV.hp_body                  y=0    (316 nodes -- the real app)
 *         DIV.hp_body                  y=637  (113 nodes -- a near-copy
 *                                              of the SSR shell)
 *
 * .hp_body is background #555 and the photo comes from .img_cont, which is
 * position:fixed -- so it paints over the first panel only and the other two
 * are the bare grey sheet. Chrome (checked live) has exactly one .hp_body,
 * inside #hp_app, and no shell: the shell is meant to be gone once the app
 * renders.
 *
 * Two candidate causes, and the boxdump cannot tell them apart because it is
 * the BOX tree, not the DOM:
 *
 *   (a) The DOM really does hold three. Either bing moved the shell into
 *       #hpapp with appendChild and our insert copied instead of reparenting
 *       (the original would stay in BODY -- exactly the shape seen), or the
 *       app rendered twice and nothing removed the shell.
 *   (b) The DOM holds one or two and box construction duplicated a subtree on
 *       a later REBOX (the late-sheet select_ctx rebuild reconverts the tree).
 *
 * The counts below settle it: domHeroes=1 means (b), 3 means (a), and the
 * parents/order say which insert went wrong.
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

	function where(el) {
		var p = el.parentElement;
		if (!p) return 'detached';
		return (p.id ? '#' + p.id : p.tagName) +
			(p.className ? '.' + String(p.className).trim()
					.split(/\s+/).join('.') : '');
	}

	/* (a) vs (b): how many heroes does the DOM actually hold? */
	safe('heroes', function () {
		var h = document.querySelectorAll('.hp_body');
		var i, out = [];

		for (i = 0; i < h.length; i++) {
			out.push('[' + i + '] parent=' + where(h[i]) +
				 ' cls="' + h[i].className + '"' +
				 ' kids=' + h[i].getElementsByTagName('*').length +
				 ' offsetTop=' + h[i].offsetTop +
				 ' h=' + h[i].offsetHeight);
		}
		return 'domHeroes=' + h.length + ' ' + out.join(' ');
	});

	/* The shell should be gone. If it is still here, is it inside the app
	 * container (a move that did not unlink) or beside it? */
	safe('shell', function () {
		var s = document.querySelector('.hp_body_ssrshell');
		var app = document.getElementById('hpapp') ||
			document.getElementById('hp_app');

		if (!s) return 'shell removed (good)';
		return 'shell present, parent=' + where(s) +
			' inApp=' + (app ? app.contains(s) : 'no app') +
			' kids=' + s.getElementsByTagName('*').length;
	});

	safe('app container', function () {
		var app = document.getElementById('hpapp') ||
			document.getElementById('hp_app');
		var i, out = [];

		if (!app) return 'MISSING (neither #hpapp nor #hp_app)';
		for (i = 0; i < app.children.length; i++) {
			out.push(app.children[i].tagName + '.' +
				 String(app.children[i].className).trim());
		}
		return 'id=' + app.id + ' children=' + app.children.length +
			' [' + out.join(' | ') + ']';
	});

	/* The photo layer: fixed, so it covers one viewport only. Confirms the
	 * grey is unpainted hero rather than a failed image. */
	safe('photo layer', function () {
		var c = document.querySelector('.img_cont');
		var m = document.querySelector('.hp_media_container');

		if (!c) return 'no .img_cont';
		return 'img_cont position=' + getComputedStyle(c).position +
			' h=' + c.offsetHeight +
			' bg=' + getComputedStyle(c).backgroundImage.slice(0, 60) +
			' media_container position=' +
			(m ? getComputedStyle(m).position : 'n/a');
	});

	/* The other half of the report: the dark band across the menu. These are
	 * translucent black gradients that our x-grad carrier pre-blends against
	 * an opaque colour, so over a photo they paint solid. */
	safe('scrims', function () {
		var sel = ['.topLeft', '.topRight', '.hp_media_container_gradient'];
		var i, e, out = [];

		for (i = 0; i < sel.length; i++) {
			e = document.querySelector(sel[i]);
			if (!e) { out.push(sel[i] + '=absent'); continue; }
			out.push(sel[i] + ' ' + e.offsetWidth + 'x' + e.offsetHeight +
				 ' bg=' + getComputedStyle(e).backgroundImage
					.slice(0, 70));
		}
		return out.join(' ; ');
	});

	safe('doc', function () {
		return 'scrollHeight=' + document.documentElement.scrollHeight +
			' bodyKids=' + document.body.children.length +
			' inner=' + window.innerWidth + 'x' + window.innerHeight;
	});

	/* Does the count grow after the late sheets land? A hero appearing
	 * between these two readings is a REBOX duplicate or a second late
	 * render; either way the delta is the tell. */
	setTimeout(function () {
		safe('after 4s', function () {
			return 'domHeroes=' +
				document.querySelectorAll('.hp_body').length +
				' shell=' +
				(document.querySelector('.hp_body_ssrshell') ?
					'present' : 'gone') +
				' scrollHeight=' +
				document.documentElement.scrollHeight;
		});
	}, 4000);
})();
