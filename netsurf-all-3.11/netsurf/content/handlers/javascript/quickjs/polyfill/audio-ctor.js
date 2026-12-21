/* new Audio(src) -- the <audio> counterpart of Image(), and defined by the
 * spec as exactly that: create an <audio>, set preload to "auto", and set
 * src if one was given. Nothing here can play it (see
 * HTMLMediaElement.bnd), but the object it returns answers every media
 * property honestly, so a page that builds one for a click sound gets a
 * rejected play() rather than a ReferenceError at parse time. */
(function (global, nsk) {
  "use strict";
  var def = nsk.def, needsCtor = nsk.needsCtor;

  if (needsCtor('Audio')) {
    var AudioCtor = function Audio(src) {
      var audio = global.document.createElement('audio');
      audio.preload = 'auto';
      if (src !== undefined) {
        audio.src = src;
      }
      return audio;
    };
    def('Audio', AudioCtor);
  }
})
