/* ---- Streams --------------------------------------------------------
 *
 * ReadableStream, WritableStream and TransformStream. Not the whole
 * standard -- no byte streams, no BYOB readers, no piping backpressure
 * negotiation beyond a queue length -- but the shape every page actually
 * uses: construct with a source object, pull values with a reader, and
 * pipe one into another.
 *
 * Feature detection here is `'ReadableStream' in window`, and a script
 * that finds it missing usually takes a path that assumes a whole
 * different era of the platform. Providing the real thing is barely more
 * work than providing the name, so this is the real thing.
 */
(function (global, nsk) {
  "use strict";
  var def = nsk.def;

  if (!global.ReadableStream && typeof global.Promise === 'function') {
    var streamsP = global.Promise;

    /* A promise with its settle functions exposed. Every stream operation
     * is "hand back a promise now, settle it when the other side moves". */
    function deferred() {
      var d = {};

      d.promise = new streamsP(function (res, rej) {
        d.resolve = res;
        d.reject = rej;
      });

      return d;
    }

    /* The same, with the rejection pre-observed.
     *
     * A stream's `closed` promise rejects whenever the stream errors, and
     * nothing requires anyone to have read `.closed` -- the page may only
     * care about the read() that failed. Left alone, that lone rejection is
     * reported as unhandled, so a stream erroring on purpose logs a warning
     * that names no page code at all. Claiming it here, before anything can
     * reject it, changes nothing for a caller who does attach a handler:
     * they get their own derived promise either way. */
    function quietDeferred() {
      var d = deferred();

      d.promise.then(function () { }, function () { });

      return d;
    }

    function callOrNothing(obj, name, args) {
      if (obj == null || typeof obj[name] !== 'function') {
        return streamsP.resolve();
      }

      try {
        return streamsP.resolve(obj[name].apply(obj, args));
      } catch (e) {
        return streamsP.reject(e);
      }
    }

    /* ---- ReadableStream --------------------------------------------- */

    function ReadableStreamDefaultController(stream) {
      this._stream = stream;
    }

    ReadableStreamDefaultController.prototype = {
      constructor: ReadableStreamDefaultController,

      get desiredSize() {
        var s = this._stream;

        if (s._state === 'errored') { return null; }
        if (s._state === 'closed') { return 0; }

        return s._highWaterMark - s._queue.length;
      },

      enqueue: function (chunk) {
        var s = this._stream;

        if (s._state !== 'readable') {
          throw new TypeError('Cannot enqueue on a stream that is not readable');
        }

        /* A reader already waiting is served directly: queueing it first
         * and draining afterwards would be the same thing with an extra
         * turn of latency. */
        if (s._pending.length > 0) {
          s._pending.shift().resolve({ value: chunk, done: false });
        } else {
          s._queue.push(chunk);
        }
      },

      close: function () {
        var s = this._stream;

        if (s._state !== 'readable') { return; }
        s._state = 'closed';

        while (s._pending.length > 0) {
          s._pending.shift().resolve({ value: undefined, done: true });
        }
        s._closed.resolve(undefined);
      },

      error: function (e) {
        var s = this._stream;

        if (s._state === 'errored') { return; }
        s._state = 'errored';
        s._storedError = e;
        s._queue.length = 0;

        while (s._pending.length > 0) {
          s._pending.shift().reject(e);
        }
        s._closed.reject(e);
      }
    };

    function ReadableStreamDefaultReader(stream) {
      if (stream._reader) {
        throw new TypeError('This stream has already been locked for exclusive reading');
      }

      this._stream = stream;
      stream._reader = this;
    }

    ReadableStreamDefaultReader.prototype = {
      constructor: ReadableStreamDefaultReader,

      get closed() {
        return this._stream ? this._stream._closed.promise
                            : streamsP.reject(new TypeError('Reader released'));
      },

      read: function () {
        var s = this._stream;
        var d;

        if (!s) {
          return streamsP.reject(new TypeError('Reader has been released'));
        }

        if (s._state === 'errored') {
          return streamsP.reject(s._storedError);
        }

        if (s._queue.length > 0) {
          var chunk = s._queue.shift();

          /* Draining a chunk is what makes room for the next pull. */
          s._pull();

          return streamsP.resolve({ value: chunk, done: false });
        }

        if (s._state === 'closed') {
          return streamsP.resolve({ value: undefined, done: true });
        }

        d = deferred();
        s._pending.push(d);
        s._pull();

        return d.promise;
      },

      cancel: function (reason) {
        return this._stream ? this._stream.cancel(reason)
                            : streamsP.resolve();
      },

      releaseLock: function () {
        if (this._stream) {
          this._stream._reader = null;
          this._stream = null;
        }
      }
    };

    function ReadableStream(source, strategy) {
      var self = this;

      source = source || {};
      strategy = strategy || {};

      this._source = source;
      this._queue = [];
      this._pending = [];
      this._state = 'readable';
      this._storedError = undefined;
      this._reader = null;
      this._closed = quietDeferred();
      this._pulling = false;
      this._highWaterMark = (typeof strategy.highWaterMark === 'number')
        ? strategy.highWaterMark : 1;
      this._controller = new ReadableStreamDefaultController(this);

      /* Ask the source for more only when the queue has room and no pull is
       * already in flight -- otherwise a source that enqueues synchronously
       * would recurse until the stack ran out. */
      this._pull = function () {
        if (self._pulling || self._state !== 'readable') { return; }
        if (self._queue.length >= self._highWaterMark &&
            self._pending.length === 0) {
          return;
        }
        if (typeof source.pull !== 'function') { return; }

        self._pulling = true;
        callOrNothing(source, 'pull', [self._controller]).then(
          function () {
            self._pulling = false;
            if (self._pending.length > 0) { self._pull(); }
          },
          function (e) { self._pulling = false; self._controller.error(e); }
        );
      };

      callOrNothing(source, 'start', [this._controller]).then(
        function () { self._pull(); },
        function (e) { self._controller.error(e); }
      );
    }

    ReadableStream.prototype = {
      constructor: ReadableStream,

      get locked() { return this._reader !== null; },

      getReader: function () {
        return new ReadableStreamDefaultReader(this);
      },

      cancel: function (reason) {
        var self = this;

        if (this._state === 'errored') {
          return streamsP.reject(this._storedError);
        }

        this._queue.length = 0;
        if (this._state === 'readable') {
          this._state = 'closed';
          while (this._pending.length > 0) {
            this._pending.shift().resolve({ value: undefined, done: true });
          }
          this._closed.resolve(undefined);
        }

        return callOrNothing(this._source, 'cancel', [reason]).then(
          function () { return undefined; }
        );
      },

      pipeTo: function (dest) {
        var reader = this.getReader();
        var writer = dest.getWriter();

        function step() {
          return reader.read().then(function (r) {
            if (r.done) {
              return writer.close();
            }
            return writer.write(r.value).then(step);
          });
        }

        return step().then(
          function () { reader.releaseLock(); writer.releaseLock(); },
          function (e) {
            reader.releaseLock();
            try { writer.abort(e); } catch (e2) { }
            writer.releaseLock();
            throw e;
          }
        );
      },

      pipeThrough: function (pair) {
        this.pipeTo(pair.writable).then(function () { },
                                        function () { });
        return pair.readable;
      },

      tee: function () {
        var reader = this.getReader();
        var controllers = [];

        function make() {
          return new ReadableStream({
            start: function (c) { controllers.push(c); }
          });
        }

        var a = make();
        var b = make();

        (function pump() {
          reader.read().then(function (r) {
            var i;

            if (r.done) {
              for (i = 0; i < controllers.length; i++) {
                controllers[i].close();
              }
              return;
            }
            for (i = 0; i < controllers.length; i++) {
              controllers[i].enqueue(r.value);
            }
            pump();
          }, function (e) {
            var i;

            for (i = 0; i < controllers.length; i++) {
              controllers[i].error(e);
            }
          });
        }());

        return [a, b];
      }
    };

    /* ---- WritableStream --------------------------------------------- */

    function WritableStreamDefaultController(stream) {
      this._stream = stream;
    }

    WritableStreamDefaultController.prototype = {
      constructor: WritableStreamDefaultController,
      error: function (e) {
        var s = this._stream;

        if (s._state === 'errored') { return; }
        s._state = 'errored';
        s._storedError = e;
        s._closed.reject(e);
      }
    };

    function WritableStreamDefaultWriter(stream) {
      if (stream._writer) {
        throw new TypeError('This stream has already been locked for exclusive writing');
      }

      this._stream = stream;
      stream._writer = this;
    }

    WritableStreamDefaultWriter.prototype = {
      constructor: WritableStreamDefaultWriter,

      get closed() { return this._stream._closed.promise; },
      get desiredSize() { return this._stream._state === 'writable' ? 1 : 0; },
      get ready() { return this._stream._ready; },

      write: function (chunk) {
        return this._stream._write(chunk);
      },

      close: function () { return this._stream.close(); },
      abort: function (reason) { return this._stream.abort(reason); },

      releaseLock: function () {
        if (this._stream) { this._stream._writer = null; }
        this._stream = null;
      }
    };

    function WritableStream(sink, strategy) {
      var self = this;

      sink = sink || {};

      this._sink = sink;
      this._state = 'writable';
      this._storedError = undefined;
      this._writer = null;
      this._closed = quietDeferred();
      this._controller = new WritableStreamDefaultController(this);
      /* Writes are serialised through this: a sink's write() may be async,
       * and two overlapping calls would deliver chunks out of order. */
      this._queue = streamsP.resolve();
      this._ready = streamsP.resolve();

      this._write = function (chunk) {
        if (self._state === 'errored') {
          return streamsP.reject(self._storedError);
        }
        if (self._state !== 'writable') {
          return streamsP.reject(new TypeError('Cannot write to a stream that is closed'));
        }

        self._queue = self._queue.then(function () {
          return callOrNothing(sink, 'write', [chunk, self._controller]);
        });

        self._queue['catch'](function (e) { self._controller.error(e); });

        return self._queue;
      };

      callOrNothing(sink, 'start', [this._controller]).then(
        function () { },
        function (e) { self._controller.error(e); }
      );
    }

    WritableStream.prototype = {
      constructor: WritableStream,

      get locked() { return this._writer !== null; },

      getWriter: function () { return new WritableStreamDefaultWriter(this); },

      close: function () {
        var self = this;

        if (this._state !== 'writable') {
          return streamsP.reject(new TypeError('Cannot close a stream that is not writable'));
        }
        this._state = 'closing';

        return this._queue.then(function () {
          return callOrNothing(self._sink, 'close', []);
        }).then(function () {
          self._state = 'closed';
          self._closed.resolve(undefined);
        }, function (e) {
          self._controller.error(e);
          throw e;
        });
      },

      abort: function (reason) {
        var self = this;

        if (this._state === 'closed' || this._state === 'errored') {
          return streamsP.resolve();
        }
        this._state = 'errored';
        this._storedError = reason;
        this._closed.reject(reason);

        return callOrNothing(this._sink, 'abort', [reason]).then(
          function () { return undefined; }
        );
      }
    };

    /* ---- TransformStream -------------------------------------------- *
     *
     * A writable end and a readable end joined by a transformer. This is
     * what pipeThrough() is for, and what TextDecoderStream and every
     * hand-rolled "chunk munger" are built on. */
    function TransformStream(transformer, writableStrategy, readableStrategy) {
      var self = this;
      var readableController = null;

      transformer = transformer || {};

      this.readable = new ReadableStream({
        start: function (c) { readableController = c; }
      }, readableStrategy);

      this.writable = new WritableStream({
        write: function (chunk) {
          if (typeof transformer.transform === 'function') {
            return transformer.transform(chunk, readableController);
          }
          readableController.enqueue(chunk);
          return undefined;
        },
        close: function () {
          var done = (typeof transformer.flush === 'function')
            ? streamsP.resolve(transformer.flush(readableController))
            : streamsP.resolve();

          return done.then(function () { readableController.close(); });
        },
        abort: function (e) { readableController.error(e); }
      }, writableStrategy);

      callOrNothing(transformer, 'start', [readableController]).then(
        function () { },
        function (e) { readableController.error(e); }
      );

      /* The pair is also the argument pipeThrough() expects. */
      this._transformer = transformer;
      void self;
    }

    /* Queuing strategies. Pages pass them to constructors far more often
     * than they inspect them, but `new CountQueuingStrategy({...})` throwing
     * ReferenceError takes the whole script down. */
    function CountQueuingStrategy(opts) {
      this.highWaterMark = (opts && opts.highWaterMark) || 0;
    }
    CountQueuingStrategy.prototype.size = function () { return 1; };

    function ByteLengthQueuingStrategy(opts) {
      this.highWaterMark = (opts && opts.highWaterMark) || 0;
    }
    ByteLengthQueuingStrategy.prototype.size = function (chunk) {
      return (chunk && typeof chunk.byteLength === 'number')
        ? chunk.byteLength : 0;
    };

    def('ReadableStream', ReadableStream);
    def('ReadableStreamDefaultReader', ReadableStreamDefaultReader);
    def('ReadableStreamDefaultController', ReadableStreamDefaultController);
    def('WritableStream', WritableStream);
    def('WritableStreamDefaultWriter', WritableStreamDefaultWriter);
    def('WritableStreamDefaultController', WritableStreamDefaultController);
    def('TransformStream', TransformStream);
    def('CountQueuingStrategy', CountQueuingStrategy);
    def('ByteLengthQueuingStrategy', ByteLengthQueuingStrategy);
  }
})
