/* ---- EventSource (Server-Sent Events) -------------------------------- *
 *
 * An SSE stream is a long-lived GET whose body arrives in pieces, and the
 * piece boundaries are the events. The XHR binding buffers the body as it
 * comes and answers responseText from that buffer at any readyState -- but
 * it dispatches `readystatechange` for LOADING only once, on the first
 * chunk, so there is no callback that says "more arrived". Hence the
 * poll: watch responseText.length grow and parse whatever is new. The
 * interval is the event latency, and 250ms is under what a person notices
 * on a notification feed while costing nothing when the stream is idle.
 *
 * The reconnect half matters as much as the parse: a server sending
 * `retry:` expects it, and Last-Event-ID on the retry is what lets it
 * resume rather than replay. Without those an EventSource shim is worse
 * than none -- the page connects once, loses the stream, and sits there.
 */
(function (global, nsk) {
  "use strict";
  var NSEventTarget = nsk.NSEventTarget, def = nsk.def;

  if (typeof global.EventSource === 'function') { return; }

  var CONNECTING = 0, OPEN = 1, CLOSED = 2;

  function EventSource(url, config) {
    NSEventTarget.call(this);

    this.url = String(url);
    this.readyState = CONNECTING;
    this.withCredentials = !!(config && config.withCredentials);
    this.onopen = null;
    this.onmessage = null;
    this.onerror = null;

    this._xhr = null;
    this._poll = null;
    this._reconnect = null;
    this._seen = 0;		/* chars of responseText already parsed */
    this._seenBytes = 0;	/* raw bytes last seen; the cheap idle gate */
    this._tail = '';		/* an incomplete line held over */
    this._buf = null;		/* the frame being accumulated */
    this._retry = 3000;
    this._lastId = '';

    /* Deferred, not immediate: `var es = new EventSource(url); es.onopen =
     * ...` is how every page writes it, so a connection that resolves
     * synchronously -- a cached response, or an immediate failure -- would
     * dispatch open or error before the handler exists and the page would
     * wait forever for an event it already missed. */
    var self = this;

    this._reconnect = global.setTimeout(function () {
      self._reconnect = null;
      self._connect();
    }, 0);
  }

  EventSource.prototype = Object.create(NSEventTarget.prototype);
  EventSource.prototype.constructor = EventSource;

  EventSource.CONNECTING = EventSource.prototype.CONNECTING = CONNECTING;
  EventSource.OPEN = EventSource.prototype.OPEN = OPEN;
  EventSource.CLOSED = EventSource.prototype.CLOSED = CLOSED;

  EventSource.prototype._connect = function () {
    var self = this;
    var xhr;

    if (this.readyState === CLOSED) { return; }

    try {
      xhr = new global.XMLHttpRequest();
    } catch (e) {
      this._fail();
      return;
    }

    this._xhr = xhr;
    this._seen = 0;
    this._seenBytes = 0;
    this._tail = '';

    try {
      xhr.open('GET', this.url, true);
      xhr.setRequestHeader('Accept', 'text/event-stream');
      /* Resume where the stream left off rather than replaying it. */
      if (this._lastId) {
        xhr.setRequestHeader('Last-Event-ID', this._lastId);
      }
      if (this.withCredentials) { xhr.withCredentials = true; }
    } catch (e2) { }

    xhr.onreadystatechange = function () {
      if (self._xhr !== xhr) { return; }	/* superseded */

      if (xhr.readyState >= 2 && self.readyState === CONNECTING) {
        var status = 0;

        try { status = xhr.status; } catch (e3) { }
        if (status && (status < 200 || status >= 300)) {
          /* The spec makes a non-2xx a permanent failure: the server
           * said no, and retrying the same GET says nothing new. */
          self._xhr = null;
          self.readyState = CLOSED;
          self.dispatchEvent(NSEventTarget.event('error', {
            status: status
          }));
          return;
        }
        self.readyState = OPEN;
        self.dispatchEvent(NSEventTarget.event('open'));
      }

      if (xhr.readyState === 4) {
        self._drain(xhr);
        self._xhr = null;
        self._stopPoll();
        /* A stream that ends is a stream to reopen -- servers close
         * idle connections and count on the client coming back. */
        self._fail();
      }
    };

    this._startPoll();

    try {
      xhr.send(null);
    } catch (e4) {
      this._xhr = null;
      this._stopPoll();
      this._fail();
    }
  };

  EventSource.prototype._startPoll = function () {
    var self = this;

    this._stopPoll();
    this._poll = global.setInterval(function () {
      if (self._xhr) { self._drain(self._xhr); }
    }, 250);
  };

  EventSource.prototype._stopPoll = function () {
    if (this._poll !== null) {
      global.clearInterval(this._poll);
      this._poll = null;
    }
  };

  /* Take whatever arrived since last time and turn complete frames into
   * events. A frame ends at a blank line; a trailing partial line is held
   * in _tail because the next chunk may finish it mid-field. */
  EventSource.prototype._drain = function (xhr) {
    var text, fresh, lines, i, blen;

    /* The idle gate, in bytes. The responseText getter decodes the WHOLE
     * body into a fresh string on every read, so the 250ms poll below was
     * paying O(stream length) per tick for the life of the stream just to
     * learn nothing had arrived. nsResponseLength is the raw byte count,
     * read without building anything; a quiet tick now costs one number.
     * The character-based _seen check stays for what bytes cannot see. */
    try { blen = xhr.nsResponseLength; } catch (e0) { blen = undefined; }
    if (typeof blen === 'number') {
      if (blen === this._seenBytes) { return; }
      this._seenBytes = blen;
    }

    try { text = xhr.responseText || ''; } catch (e) { return; }
    if (text.length <= this._seen) { return; }

    fresh = this._tail + text.slice(this._seen);
    this._seen = text.length;

    lines = fresh.split(/\r\n|\r|\n/);
    /* The last element is either "" (the text ended on a newline) or a
     * partial line; either way it is not ready to parse. */
    this._tail = lines.pop();

    for (i = 0; i < lines.length; i++) {
      this._line(lines[i]);
    }
  };

  EventSource.prototype._line = function (line) {
    var colon, field, value;

    if (line === '') {
      this._flush();
      return;
    }
    if (line.charAt(0) === ':') { return; }	/* a keep-alive comment */

    colon = line.indexOf(':');
    if (colon < 0) {
      field = line;
      value = '';
    } else {
      field = line.slice(0, colon);
      value = line.slice(colon + 1);
      if (value.charAt(0) === ' ') { value = value.slice(1); }
    }

    if (!this._buf) {
      this._buf = { type: '', data: [], id: null };
    }

    switch (field) {
    case 'event':
      this._buf.type = value;
      break;
    case 'data':
      this._buf.data.push(value);
      break;
    case 'id':
      this._buf.id = value;
      break;
    case 'retry':
      if (/^\d+$/.test(value)) { this._retry = parseInt(value, 10); }
      break;
    default:
      break;			/* unknown fields are ignored, per spec */
    }
  };

  EventSource.prototype._flush = function () {
    var buf = this._buf;
    var ev;

    this._buf = null;
    if (!buf || buf.data.length === 0) { return; }

    if (buf.id !== null) { this._lastId = buf.id; }

    ev = NSEventTarget.event(buf.type || 'message', {
      data: buf.data.join('\n'),
      lastEventId: this._lastId,
      origin: this.url
    });

    this.dispatchEvent(ev);
  };

  /* Connection lost: report it and come back after the retry delay,
   * unless close() has been called. */
  EventSource.prototype._fail = function () {
    var self = this;

    if (this.readyState === CLOSED) { return; }

    this.readyState = CONNECTING;
    this.dispatchEvent(NSEventTarget.event('error'));

    if (this._reconnect !== null) { global.clearTimeout(this._reconnect); }
    this._reconnect = global.setTimeout(function () {
      self._reconnect = null;
      self._connect();
    }, this._retry);
  };

  EventSource.prototype.close = function () {
    this.readyState = CLOSED;
    this._stopPoll();
    if (this._reconnect !== null) {
      global.clearTimeout(this._reconnect);
      this._reconnect = null;
    }
    if (this._xhr) {
      var xhr = this._xhr;

      this._xhr = null;
      try { xhr.abort(); } catch (e) { }
    }
  };

  def('EventSource', EventSource);
})
