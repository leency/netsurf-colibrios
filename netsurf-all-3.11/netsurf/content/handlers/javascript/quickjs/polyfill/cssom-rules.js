/* ---- CSSOM descriptor surface for @font-face rules ---------------------
 *
 * CSSFontFaceRule.style is a CSSStyleDeclaration over the rule's block, and
 * CSSOM (and every feature test) expects the @font-face descriptors to be
 * reachable on it as properties -- `'src' in rule.style`,
 * `rule.style.fontDisplay` -- the way properties are on an element's style.
 * The shared prototype carries the property accessors; the descriptors are
 * not properties, so they go on the declaration object itself, the first
 * time it is handed out. Values validate through libcss's @font-face parser
 * (getPropertyValue/setProperty in the binding know the block is a
 * font-face one).
 *
 * CSSMediaRule.matches (CSS Conditional 3) is matchMedia() over the rule's
 * own condition; the native CSSSupportsRule.matches asks css_supports().
 */
(function (global) {
  var FontFace = global.CSSFontFaceRule;
  var descriptors = [
    'src', 'font-family', 'font-style', 'font-weight', 'font-stretch',
    'font-display', 'unicode-range', 'font-feature-settings',
    'font-variation-settings', 'ascent-override', 'descent-override',
    'line-gap-override', 'size-adjust', 'font-named-instance'
  ];
  function camel(name) {
    return name.replace(/-([a-z])/g, function (m, c) {
      return c.toUpperCase();
    });
  }
  function installDescriptor(style, cssName, jsName) {
    if (Object.getOwnPropertyDescriptor(style, jsName)) {
      return;
    }
    Object.defineProperty(style, jsName, {
      get: function () { return this.getPropertyValue(cssName); },
      set: function (value) {
        this.setProperty(cssName, value === null ? '' : String(value));
      },
      enumerable: true,
      configurable: true
    });
  }
  if (FontFace && FontFace.prototype) {
    var native = Object.getOwnPropertyDescriptor(FontFace.prototype, 'style');
    if (native && native.get) {
      Object.defineProperty(FontFace.prototype, 'style', {
        get: function () {
          var style = native.get.call(this);
          var i;
          if (style && !style.__fontFaceDescriptors) {
            for (i = 0; i < descriptors.length; i++) {
              installDescriptor(style, descriptors[i], descriptors[i]);
              installDescriptor(style, descriptors[i], camel(descriptors[i]));
            }
            Object.defineProperty(style, '__fontFaceDescriptors', {
              value: true, enumerable: false, configurable: true
            });
          }
          return style;
        },
        configurable: true
      });
    }
  }

  var Media = global.CSSMediaRule;
  if (Media && Media.prototype &&
      !Object.getOwnPropertyDescriptor(Media.prototype, 'matches')) {
    Object.defineProperty(Media.prototype, 'matches', {
      get: function () {
        var text = this.conditionText;
        try {
          return !!(global.matchMedia && global.matchMedia(text).matches);
        } catch (e) {
          return false;
        }
      },
      configurable: true
    });
  }
})
