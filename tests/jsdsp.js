/* What each kind of JS operation costs, for comparing guest against host.
 *
 * The guest/host ratio of the plain int loop is the emulator's baseline; an
 * operation whose ratio is far above it is one our build of QuickJS does in
 * a way TCG hates (x87, control-word reloads, helpers). Same file on both:
 *   host:  hosttools/qjstest.exe tests/jsdsp.js
 *   guest: file:///hd0/1/test/jsdsp.html  -> JSDSP lines in NSDBG.TXT
 * The two DSP rows are the shapes of websdr.org's audio code: a float
 * biquad chain over closure state per output sample, and an integer
 * 20-tap predictor over plain arrays per decoded sample. */
var JSDSP = (function () {
	var out = [];
	var sink = 0;

	function run(name, fn, n) {
		var lo = 1e9, r, t0, ms;

		fn(n >> 4);
		for (r = 0; r < 3; r++) {
			t0 = Date.now();
			sink += fn(n);
			ms = Date.now() - t0;
			if (ms < lo)
				lo = ms;
		}
		out.push(name + '=' + Math.round(lo * 1e6 / n));
	}

	var A = [1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16];
	var D = [];
	var F32 = new Float32Array(4096), I16 = new Int16Array(4096);
	var i;

	for (i = 0; i < 16; i++)
		D.push(i * 1.25 + 0.1);
	for (i = 0; i < 4096; i++)
		I16[i] = (i * 37) & 0x7fff;

	/* Closure state, like a minified IIFE's. */
	var c1 = 0.1, c2 = 0.2, c3 = 0.3, c4 = 0.4, k1 = 0.97, k2 = -1.9;

	var t = {
		empty: function (n) {
			var s = 0, i;
			for (i = 0; i < n; i++) s += i & 1;
			return s;
		},
		int_arith: function (n) {
			var s = 0, i;
			for (i = 0; i < n; i++) s = (s + i * 3) | 0;
			return s;
		},
		fp_local: function (n) {
			var x = 0.5, i;
			for (i = 0; i < n; i++) x = x * 0.999 + 0.25;
			return x;
		},
		fp_closure: function (n) {
			var i;
			for (i = 0; i < n; i++) c1 = c1 * k1 + c2 * 0.01;
			return c1;
		},
		fp_cmp: function (n) {
			var x = 0.5, s = 0, i;
			for (i = 0; i < n; i++) { x += 0.001; if (x < 1e-8) s++; }
			return s;
		},
		d2i_or: function (n) {
			var x = 0.5, s = 0, i;
			for (i = 0; i < n; i++) { x += 1.5; s = (s + (x | 0)) | 0; }
			return s;
		},
		d2i_shift: function (n) {
			var x = 0.5, s = 0, i;
			for (i = 0; i < n; i++) { x += 1.5; s ^= x >> 3; }
			return s;
		},
		int_to_fp: function (n) {
			var s = 0, i;
			for (i = 0; i < n; i++) s += i * 0.5;
			return s;
		},
		arr_int: function (n) {
			var s = 0, i;
			for (i = 0; i < n; i++) s = (s + A[i & 15]) | 0;
			return s;
		},
		arr_dbl: function (n) {
			var s = 0, i;
			for (i = 0; i < n; i++) s += D[i & 15];
			return s;
		},
		arr_put: function (n) {
			var i;
			for (i = 0; i < n; i++) D[i & 15] = D[(i + 1) & 15] * 0.5 + 1;
			return D[0];
		},
		f32_put: function (n) {
			var x = 0.5, i;
			for (i = 0; i < n; i++) { x += 0.001; F32[i & 4095] = x; }
			return F32[7];
		},
		i16_get: function (n) {
			var s = 0, i;
			for (i = 0; i < n; i++) s += I16[i & 4095];
			return s;
		},
		math_abs: function (n) {
			var x = -0.5, s = 0, i;
			for (i = 0; i < n; i++) { x += 0.001; s += Math.abs(x); }
			return s;
		},
		math_round: function (n) {
			var x = 0.5, s = 0, i;
			for (i = 0; i < n; i++) { x += 0.37; s += Math.round(x); }
			return s;
		},
		/* Per output sample: resample step, a 2-biquad band filter, a DC
		 * high-pass, a clip, a Float32Array store. */
		dsp_out: function (n) {
			var o = F32, i, x, y, ph = 0, src = 0;
			for (i = 0; i < n; i++) {
				ph += 0.1666;
				if (ph >= 1) { ph -= 1; src = I16[i & 4095]; }
				x = 2e-5 * src;
				if (Math.abs(x) < 1e-8) x = 0;
				y = 0.44 * x + c1 - 0.3 * (c2 = x * 0.22 + c3);
				c1 = x * 0.22 - 0.18 * c2;
				c3 = 0.44 * c2 + c4 - 0.3 * (y = c2 * 0.22 + c3);
				c4 = c2 * 0.22 - 0.18 * y;
				x = y * 0.995 + k1;
				k1 = k2 * y + k1 - 1.99 * x;
				k2 = y * 0.995 - 0.99 * x;
				if (x < -1) x = -1; else if (x > 1) x = 1;
				o[i & 4095] = x;
			}
			return o[5];
		},
		/* Per decoded sample: a 20-tap predictor over plain arrays. */
		dsp_dec: function (n) {
			var E = [], R = [], s, i, p, f, j;
			for (j = 0; j < 20; j++) { E.push(j * 3); R.push(j * 5 - 40); }
			for (j = 0; j < n; j++) {
				f = (I16[j & 4095] & 255) - 128;
				for (s = p = 0; s < 20; s++) p += E[s] * R[s];
				p = 0 <= (p |= 0) ? p >> 12 : p + 4095 >> 12;
				for (s = 19; 0 <= s && (E[s] += -(E[s] >> 7) +
						(R[s] * f >> 14), 0 != s); s--)
					R[s] = R[s - 1];
				R[0] = (p + f * 50) | 0;
			}
			return R[0];
		}
	};

	return function (scale) {
		var n = 200000 * (scale || 1), k;

		out = [];
		for (k in t) {
			if (k === 'dsp_dec')
				run(k, t[k], n >> 4);
			else
				run(k, t[k], n);
		}
		return 'JSDSP ns/iter ' + out.join(' ');
	};
})();

if (typeof print === 'function' && typeof document === 'undefined')
	print(JSDSP(20));
