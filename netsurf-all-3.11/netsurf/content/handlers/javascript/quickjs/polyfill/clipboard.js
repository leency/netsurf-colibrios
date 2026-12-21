/* navigator.clipboard.writeText().
 *
 * This is what every current "copy" button tries FIRST; only if the object
 * is missing (or writeText throws) do they fall back to the old
 * textarea + document.execCommand('copy') dance. Both paths end in
 * Document::execCommand, which does the actual ColibriOS clipboard write --
 * the third argument is this port's extension for handing it the text
 * directly, so no throwaway DOM node is needed here.
 *
 * No readText: reading the clipboard is permission-gated in real browsers
 * and a rejected promise is the response a page is written to expect,
 * whereas a missing method is not. */
(function (global, nsk) {
  "use strict";
  var defOn = nsk.defOn;

  var proto = (typeof Navigator !== 'undefined' && Navigator.prototype) ?
      Navigator.prototype : global.navigator;

  if (!proto || proto.clipboard || typeof Promise === 'undefined') {
    return;
  }

  var clipboard = {
    writeText: function (text) {
      return new Promise(function (resolve, reject) {
        var str = (text === null || text === undefined) ? '' : String(text);

        if (document.execCommand('copy', false, str)) {
          resolve();
        } else {
          reject(new Error('copy failed'));
        }
      });
    },
    readText: function () {
      return new Promise(function (resolve, reject) {
        reject(new Error('NotAllowedError: clipboard read is not permitted'));
      });
    }
  };

  defOn(proto, 'clipboard', clipboard);
})
