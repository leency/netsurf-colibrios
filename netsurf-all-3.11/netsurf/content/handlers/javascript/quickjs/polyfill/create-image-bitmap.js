/* createImageBitmap: hand back a <canvas> holding the decoded pixels.
 *
 * There is no ImageBitmap object here, and there does not need to be one:
 * the only thing callers do with the result is drawImage() it, and
 * drawImage() already accepts a <canvas> source -- so a canvas IS an
 * ImageBitmap for every purpose this engine can observe.
 *
 * Rejecting instead (what this did before) is not the harmless
 * "route it through the caller's .catch()" it looks like. google maps
 * prepares each map tile by filling a 256x256 canvas with the base colour
 * and then compositing the decoded tile into it through this call; with
 * the call rejecting, the fill stood and the tile never landed. Those
 * washed canvases are then blitted over the map every frame AFTER the
 * real tiles, so the map drew correctly for a few seconds and was then
 * painted out to a flat beige -- 20 opaque 256x256 washes, 65536 pixels
 * each, straight over the roads.
 */
(function (global, nsk) {
  "use strict";
  var def = nsk.def;

  def('createImageBitmap', function (src, sx, sy, sw, sh) {
    return new Promise(function (resolve, reject) {
      function fromDrawable(d) {
        var w = d.naturalWidth || d.width || 0;
        var h = d.naturalHeight || d.height || 0;
        var cx, cy, cw, ch, canvas, ctx;

        /* The (source, sx, sy, sw, sh) crop form. */
        if (typeof sw === 'number' && typeof sh === 'number') {
          cx = sx | 0; cy = sy | 0; cw = sw | 0; ch = sh | 0;
        } else {
          cx = 0; cy = 0; cw = w; ch = h;
        }
        if (!(cw > 0) || !(ch > 0)) {
          reject(new Error('createImageBitmap: source has no size'));
          return;
        }

        canvas = document.createElement('canvas');
        canvas.width = cw;
        canvas.height = ch;
        ctx = canvas.getContext('2d');
        if (!ctx) {
          reject(new Error('createImageBitmap: no 2d context'));
          return;
        }
        if (d.data && typeof d.width === 'number' && !d.tagName) {
          /* An ImageData: no drawImage path, put the pixels directly. */
          ctx.putImageData(d, -cx, -cy);
        } else {
          ctx.drawImage(d, cx, cy, cw, ch, 0, 0, cw, ch);
        }
        /* close() is part of the interface and callers do call it; there
         * is nothing to release, so make it a no-op rather than a
         * TypeError. */
        canvas.close = function () { };
        resolve(canvas);
      }

      try {
        if (src == null) {
          reject(new Error('createImageBitmap: no source'));
          return;
        }
        /* A Blob has no pixels yet -- route it through an <img>, which is
         * the only decoder reachable from script. */
        if (typeof src.arrayBuffer === 'function' ||
            (typeof Blob !== 'undefined' && src instanceof Blob)) {
          if (!(global.URL && typeof global.URL.createObjectURL ===
                'function')) {
            reject(new Error('createImageBitmap: no object URLs'));
            return;
          }
          var img = new Image();
          img.onload = function () { fromDrawable(img); };
          img.onerror = function () {
            reject(new Error('createImageBitmap: blob did not decode'));
          };
          img.src = global.URL.createObjectURL(src);
          return;
        }
        fromDrawable(src);
      } catch (e) {
        reject(e);
      }
    });
  });
})
