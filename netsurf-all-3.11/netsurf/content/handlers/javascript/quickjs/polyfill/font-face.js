/* ---- FontFace ----------------------------------------------------------
 *
 * document.fonts (the FontFaceSet) has been here since Google's homepage
 * needed it, but the FontFace CONSTRUCTOR was never published, and the two
 * are used together: the idiom is
 *
 *     document.fonts.add(new FontFace(family, url, descriptors))
 *
 * duolingo.com does exactly that from an inline bootstrap script, so the
 * ReferenceError took out its whole webpack runtime entry before any of
 * the app modules ran (2026-09-04 sweep: blank page).
 *
 * The frontend cannot load a font on demand, so this is deliberately a
 * descriptor record and nothing more: it parses and reflects what it was
 * given, and reports the font as already loaded. That is the same answer
 * FontFaceSet gives, and it is the answer that lets a page proceed --
 * a rejected load() would send well-written pages down a "web fonts are
 * broken" path and leave them with fallback text, which is what they would
 * get anyway. */
(function (global, nsk) {
  "use strict";
  var def = nsk.def, needsCtor = nsk.needsCtor;

  if (!needsCtor('FontFace', function (C) {
    return new C('x', 'url(x)');
  })) {
    return;
  }

  var DESCRIPTORS = {
    style: 'normal', weight: 'normal', stretch: 'normal',
    unicodeRange: 'U+0-10FFFF', variant: 'normal',
    featureSettings: 'normal', variationSettings: 'normal',
    display: 'auto', ascentOverride: 'normal', descentOverride: 'normal',
    lineGapOverride: 'normal'
  };

  function FontFaceImpl(family, source, descriptors) {
    var k;

    if (arguments.length < 2) {
      throw new TypeError(
        "Failed to construct 'FontFace': 2 arguments required");
    }
    this.family = String(family);
    /* An ArrayBuffer(View) source is a font already in hand; a string is
     * a src descriptor to be fetched. Neither can reach the renderer, but
     * the distinction decides what `status` starts as in a real engine,
     * and pages read it. */
    this._binary = (source !== null && typeof source === 'object');
    this._source = this._binary ? source : String(source);
    for (k in DESCRIPTORS) {
      if (Object.prototype.hasOwnProperty.call(DESCRIPTORS, k)) {
        this[k] = (descriptors && descriptors[k] !== undefined) ?
          String(descriptors[k]) : DESCRIPTORS[k];
      }
    }
    this.status = 'unloaded';
    this._loaded = null;
  }

  /* `loaded` is lazy: creating it eagerly would make every FontFace a
   * promise nobody awaits, and an unobserved settled promise is fine but
   * an unobserved REJECTED one is a console warning per font. */
  Object.defineProperty(FontFaceImpl.prototype, 'loaded', {
    get: function () {
      if (this._loaded === null) { this._loaded = this.load(); }
      return this._loaded;
    },
    configurable: true
  });

  FontFaceImpl.prototype.load = function () {
    if (this._loaded !== null) { return this._loaded; }
    this.status = 'loaded';
    this._loaded = Promise.resolve(this);
    return this._loaded;
  };

  def('FontFace', FontFaceImpl);
})
