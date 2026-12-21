/* VTTCue -- the WebVTT text-track cue. Nothing here renders captions, but
 * a media bundle subclasses the global at module top level:
 *
 *     let p = typeof document > 'u' ? d : window.VTTCue;
 *     var m = class extends p { ... }
 *
 * (reddit.com's player chunk, 2026-09-10) -- and `class extends undefined`
 * is "TypeError: parent class must be constructor", which is thrown while
 * the module body evaluates, so every component that chunk defines is
 * lost with it. The shape below is the spec's: the three-argument
 * constructor, the cue settings at their defaults, and an EventTarget
 * underneath for the enter/exit listeners a player attaches. */
(function (global, nsk) {
  "use strict";
  var def = nsk.def, defOn = nsk.defOn, needsCtor = nsk.needsCtor;

  if (needsCtor('VTTCue', function (C) { new C(0, 1, ''); })) {
    var VTTCueCtor = function VTTCue(startTime, endTime, text) {
      if (!(this instanceof VTTCueCtor)) {
        throw new TypeError('Illegal constructor');
      }
      this.id = '';
      this.pauseOnExit = false;
      this.startTime = Number(startTime) || 0;
      this.endTime = Number(endTime) || 0;
      this.text = (text === undefined) ? '' : String(text);
      this.track = null;
      this.region = null;
      this.vertical = '';
      this.snapToLines = true;
      this.line = 'auto';
      this.lineAlign = 'start';
      this.position = 'auto';
      this.positionAlign = 'auto';
      this.size = 100;
      this.align = 'center';
      this.onenter = null;
      this.onexit = null;
    };
    VTTCueCtor.prototype = Object.create(
      (typeof global.EventTarget === 'function' &&
       global.EventTarget.prototype) ?
        global.EventTarget.prototype : Object.prototype
    );
    defOn(VTTCueCtor.prototype, 'constructor', VTTCueCtor);
    defOn(VTTCueCtor.prototype, 'getCueAsHTML', function () {
      var frag = global.document.createDocumentFragment();
      frag.appendChild(global.document.createTextNode(this.text));
      return frag;
    });
    def('VTTCue', VTTCueCtor);
    if (typeof global.TextTrackCue !== 'function') {
      def('TextTrackCue', VTTCueCtor);
    }
  }
})
