/* WebGLRenderingContext / WebGL2RenderingContext as bare interface
 * objects: the browser has no WebGL, getContext('webgl') answers null, and
 * these exist only so code that tests a context with `instanceof` gets
 * false instead of a ReferenceError. That is exactly what a real browser
 * with WebGL blocked for the GPU looks like, and what libraries already
 * handle -- "WebGL supported but context creation failed".
 *
 * dos.zone's Space Cadet Pinball died in Emscripten's GL.createContext:
 *
 *     var gl = canvas.getContext(ver, attrs);
 *     return ver == "webgl" == gl instanceof WebGLRenderingContext ? gl : null
 *
 * With the interface there it returns 0, eglCreateContext fails, and SDL
 * falls back to its software renderer, which draws through canvas 2D. */
(function (global, nsk) {
  "use strict";
  var def = nsk.def, describe = nsk.describe, warn = nsk.warn;

  try {
    var glIface = function (name) {
      var C = function () {
        throw new TypeError('Illegal constructor');
      };

      Object.defineProperty(C, 'name', { value: name, configurable: true });
      return C;
    };

    if (typeof global.WebGLRenderingContext !== 'function') {
      def('WebGLRenderingContext', glIface('WebGLRenderingContext'));
    }
    if (typeof global.WebGL2RenderingContext !== 'function') {
      def('WebGL2RenderingContext', glIface('WebGL2RenderingContext'));
    }
  } catch (e1) {
    warn('WebGL interface stubs failed: ' + describe(e1));
  }
})
