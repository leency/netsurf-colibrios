/* ---- DOMException -------------------------------------------------- *
 * The error type the platform throws for everything from an aborted
 * fetch to a rejected clipboard write, and code branches on `.name`.
 * Without it AbortController falls back to a plain Error, and a caller
 * that filters `err.name === 'AbortError'` cannot tell a cancel apart
 * from a network failure.
 *
 * The legacy code numbers are part of the interface, not decoration:
 * older libraries still compare against DOMException.ABORT_ERR. */
(function (global, nsk) {
  "use strict";
  var def = nsk.def;

  if (typeof global.DOMException !== 'function') {
    var domExcCodes = {
      IndexSizeError: 1, HierarchyRequestError: 3, WrongDocumentError: 4,
      InvalidCharacterError: 5, NoModificationAllowedError: 7,
      NotFoundError: 8, NotSupportedError: 9, InUseAttributeError: 10,
      InvalidStateError: 11, SyntaxError: 12, InvalidModificationError: 13,
      NamespaceError: 14, InvalidAccessError: 15, TypeMismatchError: 17,
      SecurityError: 18, NetworkError: 19, AbortError: 20,
      URLMismatchError: 21, QuotaExceededError: 22, TimeoutError: 23,
      InvalidNodeTypeError: 24, DataCloneError: 25
    };

    var DOMExceptionImpl = function DOMException(message, name) {
      this.message = message === undefined ? '' : String(message);
      this.name = name === undefined ? 'Error' : String(name);
      this.code = domExcCodes[this.name] || 0;
      /* A stack is not specified, but every consumer that logs an
       * exception expects one. */
      try {
        this.stack = new Error(this.message).stack;
      } catch (e) { }
    };

    DOMExceptionImpl.prototype = Object.create(Error.prototype);
    DOMExceptionImpl.prototype.constructor = DOMExceptionImpl;
    DOMExceptionImpl.prototype.toString = function () {
      return this.message ? this.name + ': ' + this.message : this.name;
    };

    (function () {
      var k;
      for (k in domExcCodes) {
        if (Object.prototype.hasOwnProperty.call(domExcCodes, k)) {
          /* ABORT_ERR from AbortError, INDEX_SIZE_ERR from
           * IndexSizeError: the legacy spelling is the name with the
           * "Error" suffix dropped, upper-snake-cased. */
          try {
            DOMExceptionImpl[k.replace(/Error$/, '')
                              .replace(/([a-z0-9])([A-Z])/g, '$1_$2')
                              .toUpperCase() + '_ERR'] = domExcCodes[k];
          } catch (e) { }
        }
      }
    }());

    def('DOMException', DOMExceptionImpl);
  }
})
