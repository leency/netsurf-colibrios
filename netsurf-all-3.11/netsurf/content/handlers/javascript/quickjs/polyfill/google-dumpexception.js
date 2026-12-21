/* ---- Diagnostic: _DumpException ------------------------------------- *
 * Not a web API. It is Google's own exception reporter, installed by their
 * boot code, and their module loader calls it from the catch around every
 * module init. When it is missing the report throws over the error it was
 * reporting, and the log gets "_DumpException is not a function" with the
 * real failure gone -- which is all google.com/search left behind.
 *
 * Providing a fallback does not fix anything on Google's side; it just
 * stops the second error from eating the first. Installed only when
 * absent, so their own version always wins once their boot code runs.
 */
(function (global, nsk) {
  "use strict";
  var def = nsk.def, describe = nsk.describe, warn = nsk.warn;

  /* Google hosts only: anywhere else it is a global no Firefox has,
   * and Cloudflare's challenge enumerates the window. */
  if (typeof global._DumpException === 'function' ||
      !/(^|\.)google\./.test(String(global.location &&
                                       global.location.hostname))) {
    return;
  }
  def('_DumpException', function (e) {
    warn('_DumpException: ' + describe(e));
  });
})
