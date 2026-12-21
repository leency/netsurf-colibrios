/* new Image() -- the classic tracking-pixel/preload constructor. Missing it
 * is not cosmetic: analytics and lazy-loading bundles call it at top level,
 * so the ReferenceError kills the whole script and takes every unrelated
 * feature registered later in that file down with it. */
(function (global, nsk) {
  "use strict";
  var def = nsk.def, needsCtor = nsk.needsCtor;

  if (needsCtor('Image')) {
    var ImageCtor = function Image(width, height) {
      var img = global.document.createElement('img');
      if (width !== undefined) {
        img.width = width;
      }
      if (height !== undefined) {
        img.height = height;
      }
      return img;
    };
    def('Image', ImageCtor);
  }
})
