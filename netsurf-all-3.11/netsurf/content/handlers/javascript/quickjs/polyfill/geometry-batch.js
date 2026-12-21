/* ---- batched geometry, shared by both observers ------------------- *
 *
 * Border boxes for a whole LIST of elements in one engine call, as
 * viewport-coordinate rects, with null for "no box at all" -- unlaid,
 * mid re-box, display:none -- which is the signal both observers key
 * their "hold the last answer" case on.
 *
 * The answers are the same ones getClientRects() gives one at a time; what
 * changes is the price. Per element that call is a binding crossing, an
 * owner-document lookup for the scroll offset and an eight-property DOMRect
 * object, and BOTH observers measure everything they hold on every pass. On
 * youtube's search results, which observe ~430 elements, one ioEvaluate()
 * sweep cost 340 ms and the F12 profile put 26 s of a single load inside
 * it, plus 9 s in roCheckAll().
 *
 * Falls back to measuring one at a time wherever __nsRects is missing, so
 * this file still runs unchanged on a build (or a front end) without it.
 */
(function (global, nsk) {
  "use strict";

  function nsRectsOf(els) {
    var out = [];
    var flat = null;
    var i;

    if (typeof global.__nsRects === 'function') {
      try {
        flat = global.__nsRects(els);
      } catch (e) {
        flat = null;
      }
      if (!flat || flat.length < els.length * 5) {
        flat = null;
      }
    }

    for (i = 0; i < els.length; i++) {
      if (flat === null) {
        out.push(nsRectOf(els[i]));
        continue;
      }

      var b = i * 5;

      if (!flat[b]) {
        out.push(null);
        continue;
      }

      var l = flat[b + 1], t = flat[b + 2];
      var w = flat[b + 3], h = flat[b + 4];

      out.push({ x: l, y: t, top: t, left: l,
                 bottom: t + h, right: l + w, width: w, height: h });
    }
    return out;
  }

  /* The single-element form, and the fallback above.
   *
   * getClientRects rather than getBoundingClientRect: the same border box
   * when a box exists, and the EMPTY list is the "no box at all" signal --
   * one round trip for both questions. */
  function nsRectOf(el) {
    var r = null;

    try {
      if (el && typeof el.getClientRects === 'function') {
        var l = el.getClientRects();

        if (!l || l.length === 0) {
          return null;
        }
        r = l[0];
      } else if (el && typeof el.getBoundingClientRect === 'function') {
        r = el.getBoundingClientRect();
      }
    } catch (e) { }

    if (!r) {
      return { x: 0, y: 0, top: 0, left: 0, bottom: 0, right: 0,
               width: 0, height: 0 };
    }

    /* Copied into a plain object: the native rect is a live binding, and
     * every caller wants a snapshot. */
    return {
      x: r.left || 0, y: r.top || 0,
      top: r.top || 0, left: r.left || 0,
      bottom: r.bottom || 0, right: r.right || 0,
      width: r.width || 0, height: r.height || 0
    };
  }

  return { nsRectOf: nsRectOf, nsRectsOf: nsRectsOf };
})
