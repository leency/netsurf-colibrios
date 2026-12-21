/* AudioContext: a Web Audio graph where only ScriptProcessorNode makes
 * sound. Its blocks are mixed here and queued through __nsk_audio
 * (quickjs/nsk_audio.c) on the ColibriOS sound service; every other node
 * accepts connect()/start() and stays silent, and without the sound
 * service the whole graph is silent.
 *
 * dos.zone's Space Cadet Pinball (Emscripten SDL2) died on
 * "Could not initialize SDL2": SDL's emscripten audio driver asks
 * `typeof AudioContext`, and without it there is no audio driver at all
 * (the dummy one is demand-only), so SDL_Init(... | SDL_INIT_AUDIO) fails
 * and takes video down with it. With a silent context the game runs muted.
 *
 * The pump (ACtx._run) only runs while a ScriptProcessor is connected
 * and the context is running, so a page that merely probes for Web Audio
 * burns no timer. decodeAudioData hands back a short silent buffer so players
 * (Howler & co.) treat the sound as loaded rather than broken.
 * OfflineAudioContext is deliberately NOT defined -- fingerprinting
 * scripts render through it and compare sample sums. */
(function (global, nsk) {
  "use strict";
  var def = nsk.def, describe = nsk.describe, warn = nsk.warn;

  var audioNative = global.__nsk_audio;

  try { delete global.__nsk_audio; } catch (e) { }
  if (!audioNative || typeof audioNative.write !== 'function') {
    audioNative = null;
  }

  if (typeof global.AudioContext !== 'function' &&
      typeof global.webkitAudioContext !== 'function') {
    try {
      var AParam = function AudioParam(v) {
        this.value = v;
        this.defaultValue = v;
      };
      AParam.prototype.setValueAtTime = function (v) {
        this.value = v; return this;
      };
      AParam.prototype.linearRampToValueAtTime = AParam.prototype.setValueAtTime;
      AParam.prototype.exponentialRampToValueAtTime =
        AParam.prototype.setValueAtTime;
      AParam.prototype.setTargetAtTime = AParam.prototype.setValueAtTime;
      AParam.prototype.setValueCurveAtTime = function () { return this; };
      AParam.prototype.cancelScheduledValues = function () { return this; };
      AParam.prototype.cancelAndHoldAtTime = function () { return this; };

      var ANode = function AudioNode(ctx) {
        this.context = ctx;
        this.numberOfInputs = 1;
        this.numberOfOutputs = 1;
        this.channelCount = 2;
        this.channelCountMode = 'max';
        this.channelInterpretation = 'speakers';
      };
      ANode.prototype.connect = function (dst) { return dst; };
      ANode.prototype.disconnect = function () { };
      ANode.prototype.addEventListener = function () { };
      ANode.prototype.removeEventListener = function () { };
      ANode.prototype.dispatchEvent = function () { return true; };

      var ABuffer = function AudioBuffer(opts) {
        var ch = (opts && opts.numberOfChannels) | 0 || 1;
        var len = (opts && opts.length) | 0 || 1;
        var i;

        this.numberOfChannels = ch;
        this.length = len;
        this.sampleRate = (opts && +opts.sampleRate) || 48000;
        this.duration = len / this.sampleRate;
        this._data = [];
        for (i = 0; i < ch; i++) {
          this._data.push(new Float32Array(len));
        }
      };
      ABuffer.prototype.getChannelData = function (c) {
        return this._data[c | 0];
      };
      ABuffer.prototype.copyFromChannel = function () { };
      ABuffer.prototype.copyToChannel = function () { };

      var node = function (ctx, extra) {
        var n = new ANode(ctx), k;

        if (extra) {
          for (k in extra) {
            n[k] = extra[k];
          }
        }
        return n;
      };
      var source = function (ctx, extra) {
        var n = node(ctx, extra);

        n.numberOfInputs = 0;
        n.onended = null;
        n.start = function () { };
        n.stop = function () {
          var self = this;
          global.setTimeout(function () {
            if (typeof self.onended === 'function') {
              try { self.onended({ type: 'ended', target: self }); }
              catch (e) { }
            }
          }, 0);
        };
        return n;
      };

      var ACtx = function AudioContext() {
        this.sampleRate = 48000;
        this.state = 'suspended';
        this._procs = [];
        this._pump = 0;
        this._mixL = null;
        this._mixR = null;
        /* A context that got the device starts running, the way a
         * browser without an autoplay block does: SDL resumes on the first
         * key anyway, and most players only ever ask for resume() too. */
        this._native = false;
        try {
          this._native = !!(audioNative && audioNative.open());
        } catch (e) { }
        if (this._native) {
          this.state = 'running';
        }
        this.baseLatency = 0.01;
        this.outputLatency = 0.02;
        this.onstatechange = null;
        this._t0 = global.performance ? global.performance.now() : Date.now();
        this.destination = node(this, {
          numberOfOutputs: 0, maxChannelCount: 2
        });
        this.listener = {
          positionX: new AParam(0), positionY: new AParam(0),
          positionZ: new AParam(0),
          setPosition: function () { }, setOrientation: function () { }
        };
      };
      Object.defineProperty(ACtx.prototype, 'currentTime', {
        configurable: true,
        get: function () {
          var now = global.performance ? global.performance.now() : Date.now();
          return this.state === 'running' ? (now - this._t0) / 1000 : 0;
        }
      });
      ACtx.prototype._setState = function (s) {
        if (this.state === s) {
          return;
        }
        this.state = s;
        if (typeof this.onstatechange === 'function') {
          try { this.onstatechange({ type: 'statechange', target: this }); }
          catch (e) { }
        }
      };
      ACtx.prototype.resume = function () {
        if (this.state !== 'closed') {
          this._setState('running');
          this._startPump();
        }
        return global.Promise.resolve();
      };
      ACtx.prototype.suspend = function () {
        if (this.state !== 'closed') {
          this._setState('suspended');
          this._stopPump();
        }
        return global.Promise.resolve();
      };
      ACtx.prototype.close = function () {
        if (this.state !== 'closed') {
          this._stopPump();
          this._procs = [];
          if (this._native) {
            this._native = false;
            try { audioNative.close(); } catch (e) { }
          }
          this._setState('closed');
        }
        return global.Promise.resolve();
      };

      /* The pump. Every 20 ms: while the device has room for a block, run
       * each live ScriptProcessor's onaudioprocess for that block, sum
       * their outputs and queue the mix. A processor smaller than the
       * block runs several times to fill it. The native side bounds room()
       * by a latency target, so this never races far ahead of the speaker,
       * and stops after a few blocks per tick so one slow callback cannot
       * hold the browser. */
      ACtx.prototype._startPump = function () {
        var self = this;

        if (this._pump || !this._native || this.state !== 'running' ||
            this._procs.length === 0) {
          return;
        }
        this._pump = global.setInterval(function () { self._run(); }, 20);
      };
      ACtx.prototype._stopPump = function () {
        if (this._pump) {
          global.clearInterval(this._pump);
          this._pump = 0;
        }
      };
      ACtx.prototype._run = function () {
        var procs = [], block = 0, room, rounds = 0;
        var L, R, i, j, n, off, p, d0, d1, direct;

        if (this.state !== 'running' || !this._native) {
          return;
        }
        for (i = 0; i < this._procs.length; i++) {
          p = this._procs[i];
          if (typeof p.onaudioprocess === 'function' || p._ls.length) {
            procs.push(p);
            if (p.bufferSize > block) {
              block = p.bufferSize;
            }
          }
        }
        if (procs.length === 0) {
          return;
        }
        /* One processor (websdr.org, most players) needs no mix: its own
         * buffers, a whole block, go to the device. The copy-and-add cost
         * ~8 ms of a 26 ms block in the guest. */
        direct = procs.length === 1;
        if (!direct && (!this._mixL || this._mixL.length !== block)) {
          this._mixL = new Float32Array(block);
          this._mixR = new Float32Array(block);
        }

        room = audioNative.room(block);
        while (room >= block && rounds++ < 8) {
          if (direct) {
            p = procs[0];
            p._fire(this.currentTime);
            L = p._out._data[0];
            R = p._out.numberOfChannels > 1 ? p._out._data[1] : L;
          } else {
            L = this._mixL;
            R = this._mixR;
            L.fill(0);
            R.fill(0);
            for (i = 0; i < procs.length; i++) {
              p = procs[i];
              for (off = 0; off < block; off += p.bufferSize) {
                p._fire(this.currentTime);
                d0 = p._out._data[0];
                d1 = p._out.numberOfChannels > 1 ? p._out._data[1] : d0;
                n = Math.min(p.bufferSize, block - off);
                for (j = 0; j < n; j++) {
                  L[off + j] += d0[j];
                  R[off + j] += d1[j];
                }
              }
            }
          }
          if (audioNative.write(L, R, block) < block) {
            break;
          }
          room -= block;
        }
      };
      ACtx.prototype.getOutputTimestamp = function () {
        return { contextTime: this.currentTime, performanceTime: 0 };
      };
      ACtx.prototype.addEventListener = function () { };
      ACtx.prototype.removeEventListener = function () { };
      ACtx.prototype.dispatchEvent = function () { return true; };
      ACtx.prototype.createBuffer = function (ch, len, rate) {
        return new ABuffer({
          numberOfChannels: ch, length: len, sampleRate: rate
        });
      };
      ACtx.prototype.decodeAudioData = function (data, ok) {
        var buf = new ABuffer({ length: 1, sampleRate: this.sampleRate });

        if (typeof ok === 'function') {
          global.setTimeout(function () { ok(buf); }, 0);
        }
        return global.Promise.resolve(buf);
      };
      ACtx.prototype.createGain = function () {
        return node(this, { gain: new AParam(1) });
      };
      ACtx.prototype.createBufferSource = function () {
        return source(this, {
          buffer: null, loop: false, loopStart: 0, loopEnd: 0,
          playbackRate: new AParam(1), detune: new AParam(0)
        });
      };
      ACtx.prototype.createOscillator = function () {
        return source(this, {
          type: 'sine', frequency: new AParam(440), detune: new AParam(0),
          setPeriodicWave: function () { }
        });
      };
      ACtx.prototype.createConstantSource = function () {
        return source(this, { offset: new AParam(1) });
      };
      ACtx.prototype.createScriptProcessor = function (size, ins, outs) {
        var ctx = this, p, len, nIn, nOut;

        len = size | 0;
        if (len !== 256 && len !== 512 && len !== 1024 && len !== 2048 &&
            len !== 4096 && len !== 8192 && len !== 16384) {
          len = 4096;                    /* 0 = "you pick" */
        }
        nIn = arguments.length > 1 ? ins | 0 : 2;
        nOut = arguments.length > 2 ? outs | 0 : 2;

        p = node(this, {
          bufferSize: len, onaudioprocess: null,
          numberOfInputs: nIn ? 1 : 0, numberOfOutputs: nOut ? 1 : 0,
          channelCount: nOut || 1
        });
        p._ls = [];
        p._out = new ABuffer({
          numberOfChannels: nOut || 1, length: len, sampleRate: 48000
        });
        p._ev = {
          type: 'audioprocess', target: p, currentTarget: p,
          playbackTime: 0, outputBuffer: p._out,
          inputBuffer: new ABuffer({
            numberOfChannels: nIn || 1, length: len, sampleRate: 48000
          })
        };
        p._failed = false;
        p.addEventListener = function (type, fn) {
          if (type === 'audioprocess' && typeof fn === 'function' &&
              this._ls.indexOf(fn) < 0) {
            this._ls.push(fn);
            ctx._startPump();
          }
        };
        p.removeEventListener = function (type, fn) {
          var i = this._ls.indexOf(fn);

          if (type === 'audioprocess' && i >= 0) {
            this._ls.splice(i, 1);
          }
        };
        /* One callback round: a clean output buffer, then the handler and
         * the listeners. A handler that throws is reported once and left
         * in place -- SDL throws on a transient mismatch and recovers. */
        p._fire = function (t) {
          var d = this._out._data, i;

          for (i = 0; i < d.length; i++) {
            d[i].fill(0);
          }
          this._ev.playbackTime = t;
          try {
            if (typeof this.onaudioprocess === 'function') {
              this.onaudioprocess(this._ev);
            }
            for (i = 0; i < this._ls.length; i++) {
              this._ls[i].call(this, this._ev);
            }
          } catch (e) {
            if (!this._failed) {
              this._failed = true;
              warn('onaudioprocess threw: ' + describe(e));
            }
          }
        };
        /* Joining the graph is what makes it audible; disconnect() drops
         * it from the pump. The target is not checked -- everything here
         * ends at the one destination. */
        p.connect = function (dst) {
          if (ctx._procs.indexOf(this) < 0) {
            ctx._procs.push(this);
          }
          ctx._startPump();
          return dst;
        };
        p.disconnect = function () {
          var i = ctx._procs.indexOf(this);

          if (i >= 0) {
            ctx._procs.splice(i, 1);
          }
          if (ctx._procs.length === 0) {
            ctx._stopPump();
          }
        };
        return p;
      };
      ACtx.prototype.createAnalyser = function () {
        return node(this, {
          fftSize: 2048, frequencyBinCount: 1024, minDecibels: -100,
          maxDecibels: -30, smoothingTimeConstant: 0.8,
          getFloatFrequencyData: function (a) { a.fill(-Infinity); },
          getByteFrequencyData: function (a) { a.fill(0); },
          getFloatTimeDomainData: function (a) { a.fill(0); },
          getByteTimeDomainData: function (a) { a.fill(128); }
        });
      };
      ACtx.prototype.createBiquadFilter = function () {
        return node(this, {
          type: 'lowpass', frequency: new AParam(350), Q: new AParam(1),
          gain: new AParam(0), detune: new AParam(0),
          getFrequencyResponse: function () { }
        });
      };
      ACtx.prototype.createDynamicsCompressor = function () {
        return node(this, {
          threshold: new AParam(-24), knee: new AParam(30),
          ratio: new AParam(12), attack: new AParam(0.003),
          release: new AParam(0.25), reduction: 0
        });
      };
      ACtx.prototype.createStereoPanner = function () {
        return node(this, { pan: new AParam(0) });
      };
      ACtx.prototype.createPanner = function () {
        return node(this, {
          positionX: new AParam(0), positionY: new AParam(0),
          positionZ: new AParam(0), setPosition: function () { },
          setOrientation: function () { }
        });
      };
      ACtx.prototype.createDelay = function () {
        return node(this, { delayTime: new AParam(0) });
      };
      ACtx.prototype.createWaveShaper = function () {
        return node(this, { curve: null, oversample: 'none' });
      };
      ACtx.prototype.createConvolver = function () {
        return node(this, { buffer: null, normalize: true });
      };
      ACtx.prototype.createChannelSplitter = function () { return node(this); };
      ACtx.prototype.createChannelMerger = function () { return node(this); };
      ACtx.prototype.createMediaElementSource = function (el) {
        return node(this, { mediaElement: el });
      };
      ACtx.prototype.createMediaStreamDestination = function () {
        return node(this, { stream: null });
      };
      ACtx.prototype.createPeriodicWave = function () { return {}; };

      def('AudioContext', ACtx);
      def('AudioBuffer', ABuffer);
      def('AudioNode', ANode);
      def('AudioParam', AParam);
    } catch (e1) {
      warn('AudioContext stub failed: ' + describe(e1));
    }
  }
})
