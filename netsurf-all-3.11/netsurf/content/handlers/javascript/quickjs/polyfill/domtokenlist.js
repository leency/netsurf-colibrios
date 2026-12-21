// DOMTokenList formatter, in theory we can remove this if we do the stringifier IDL support

(function (global, nsk) {
  DOMTokenList.prototype.toString = function () {
    if (this.length == 0) {
      return "";
    }

    var ret = this.item(0);
    for (var index = 1; index < this.length; index++) {
      ret = ret + " " + this.item(index);
    }

    return ret;
  }

  // Inherit the same toString for settable lists. Guarded: the Firefox surface
  // section at the end of this file removes the name (no Firefox has it) from
  // the Window prototype that a heap's frames share, so every frame after the
  // first runs this line without it -- and an exception here, outside any try,
  // cost that frame the whole polyfill.
  if (typeof DOMSettableTokenList === 'function') {
    DOMSettableTokenList.prototype.toString = DOMTokenList.prototype.toString;
  }

  // DOMTokenList.replace(): bankofamerica.com swaps classList entries with it,
  // and the rejection left its hero section empty. Keeps the old token's place.
  if (typeof DOMTokenList === 'function' &&
      typeof DOMTokenList.prototype.replace !== 'function') {
    Object.defineProperty(DOMTokenList.prototype, 'replace', {
      writable: true,
      configurable: true,
      value: function replace(token, newToken) {
        var list = [], out = [], i, t;

        token = String(token);
        newToken = String(newToken);
        if (token === '' || newToken === '') {
          throw new DOMException('The token provided must not be empty.',
                                 'SyntaxError');
        }
        if (/[\t\n\f\r ]/.test(token) || /[\t\n\f\r ]/.test(newToken)) {
          throw new DOMException('The token provided contains HTML space ' +
                                 'characters, which are not valid in tokens.',
                                 'InvalidCharacterError');
        }
        for (i = 0; i < this.length; i++) {
          list.push(this.item(i));
        }
        if (list.indexOf(token) < 0) {
          return false;
        }
        if (!('value' in this)) {
          this.remove(token);
          this.add(newToken);
          return true;
        }
        for (i = 0; i < list.length; i++) {
          t = (list[i] === token) ? newToken : list[i];
          if (out.indexOf(t) < 0) {
            out.push(t);
          }
        }
        this.value = out.join(' ');
        return true;
      }
    });
  }
})
