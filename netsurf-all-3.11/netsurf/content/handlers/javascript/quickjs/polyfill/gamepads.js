/* navigator.getGamepads: "no pads plugged in". Emscripten's SDL2 treats a
 * missing getGamepads as "joystick subsystem unavailable", and SDL_Init
 * with SDL_INIT_JOYSTICK/GAMECONTROLLER then fails as a whole -- the game
 * never starts. An empty list is the truthful answer on this machine. */
(function (global, nsk) {
  "use strict";
  var describe = nsk.describe, markNative = nsk.markNative,
      nsHostProto = nsk.nsHostProto, warn = nsk.warn;

  try {
    if (global.navigator && typeof global.navigator.getGamepads !==
        'function') {
      var getPads = function getGamepads() { return []; };
      markNative(getPads);
      try {
        /* On Navigator.prototype like the real method: an own property shows
         * in Object.getOwnPropertyNames(navigator), which is [] in browsers. */
        Object.defineProperty(nsHostProto(global.navigator), 'getGamepads', {
          value: getPads, configurable: true, writable: true,
          enumerable: true
        });
      } catch (e0) {
        global.navigator.getGamepads = getPads;
      }
    }
  } catch (e1) {
    warn('getGamepads stub failed: ' + describe(e1));
  }
})
