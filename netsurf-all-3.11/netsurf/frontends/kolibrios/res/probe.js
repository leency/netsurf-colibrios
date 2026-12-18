/* F4 probe v17: beautifier.io -- what does CodeMirror measure the caret on?
 *
 * (v14, the reddit rpl-number shadow probe, is in git history.)
 *
 * Established so far: our Range measurement is CORRECT. The engine log shows
 * `RANGERUN rect ... x=43 w=7`, `x=50`, `x=57` for the first three
 * characters, and the line's <pre> rect starts at 39 -- so CodeMirror's
 * `charRect.left - preRect.left` should be 4, 11, 18.
 *
 * But from the FOURTH character on, CodeMirror stops calling Range entirely
 * (no RANGECALL in the log) and the caret ends up at `left: -39px`, which is
 * `0 - 39`: something measured to zero. measureCharInner() only skips the
 * Range when the line map hands it an ELEMENT instead of a text node --
 * `rect = node.getBoundingClientRect()`. So dump the map: what kind of node
 * is in it, and what rect does each one report.
 *
 * Type a word (say `kolibrios`), leave the caret at the end, press F4.
 */

function fmt(r) {
	if (!r) {
		return "(none)";
	}
	return r.left + "," + r.top + " " + r.width + "x" + r.height;
}

(function probe() {
	var wrap = document.querySelector(".CodeMirror");
	var cm = wrap ? wrap.CodeMirror : null;

	console.log("PROBE wrap=" + !!wrap + " cm=" + !!cm);
	if (!cm) {
		return;
	}

	var head = cm.getCursor();
	var cur = wrap.querySelector(".CodeMirror-cursor");

	console.log("PROBE ch=" + head.ch + " line=" + head.line +
		    " cursorLeft=[" + (cur ? cur.style.left : "no cursor") +
		    "] charCoords=" + cm.charCoords(head, "div").left);

	var d = cm.display;

	console.log("PROBE view n=" + d.view.length + " viewFrom=" + d.viewFrom);

	var view = d.view[head.line - d.viewFrom];

	if (!view) {
		console.log("PROBE no view for the caret's line");
		return;
	}

	console.log("PROBE view.text=" + (view.text ? view.text.nodeName +
		    " rect=" + fmt(view.text.getBoundingClientRect()) :
		    "(none)"));

	var meas = view.measure;

	if (!meas) {
		console.log("PROBE view.measure is empty");
		return;
	}

	var map = meas.map, i;

	console.log("PROBE map entries=" + (map ? map.length / 3 : -1) +
		    " cacheKeys=[" +
		    (meas.cache ? Object.keys(meas.cache).join(" ") : "-") +
		    "]");

	for (i = 0; map && i < map.length; i += 3) {
		var node = map[i + 2];
		var kind = node.nodeType === 3 ?
			"TEXT[" + node.nodeValue.slice(0, 12) + "]" :
			node.nodeName + "." + (node.className || "-");
		var rect = node.nodeType === 3 ? null :
			node.getBoundingClientRect();

		console.log("PROBE map " + map[i] + ".." + map[i + 1] +
			    " " + kind +
			    (rect ? " rect=" + fmt(rect) : ""));
	}

	/* And measure every character of the line by hand, the way
	 * measureCharInner() would when the map does hand it a text node. */
	var texts = [];

	(function walk(n) {
		var k;

		for (k = 0; k < n.childNodes.length; k++) {
			var ch = n.childNodes[k];

			if (ch.nodeType === 3) {
				if (ch.nodeValue.length > 0) {
					texts.push(ch);
				}
			} else {
				walk(ch);
			}
		}
	}(view.text));

	for (i = 0; i < texts.length; i++) {
		var tn = texts[i];
		var j, out = "";

		for (j = 0; j < tn.nodeValue.length && j < 8; j++) {
			var r = document.createRange();

			r.setStart(tn, j);
			r.setEnd(tn, j + 1);

			var rl = r.getClientRects();

			out += " " + j + ":" + (rl.length === 0 ? "NONE" :
						rl[0].left + "+" + rl[0].width);
		}
		console.log("PROBE text" + i + " [" +
			    tn.nodeValue.slice(0, 12).replace(/ /g, "_") +
			    "] in " + tn.parentNode.nodeName + "." +
			    (tn.parentNode.className || "-") + out);
	}
}());
