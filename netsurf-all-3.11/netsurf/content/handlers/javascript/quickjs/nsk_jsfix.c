/*
 * Copyright 2026 NetSurf/KolibriOS port
 *
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * NetSurf is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; version 2 of the License.
 */

/**
 * \file
 * Known JIT-only idioms in page scripts, rewritten before they are compiled.
 *
 * QuickJS is an interpreter, and this port runs it on a ColibriOS guest under
 * TCG emulation, where an interpreted loop iteration costs a few microseconds
 * rather than a few nanoseconds. Some shipped bundles carry loops that are
 * only reasonable with a JIT underneath: tens of millions of iterations that
 * a desktop browser finishes in a tenth of a second and this machine needs
 * minutes for. The runaway-script watchdog in qjs_exec.c then kills the callback
 * (`InternalError: interrupted`) and the site's state machine never advances.
 * No interpreter fast path closes a gap that size -- the frame-free builtin
 * call in quickjs.c bought 1.5x where 20x is needed -- so the loop must not
 * run per element at all.
 *
 * Each rewrite here replaces one such idiom, recognised on the text the
 * bundler emits, with an equivalent bulk operation. Local names are matched
 * as identifier placeholders, so a rebuilt bundle whose minifier chose other
 * names still matches; anything that deviates from the shape is left alone,
 * and a rewrite that finds its assumptions false at run time falls back to
 * the original statement (see the `else` arm below). The rewritten source is
 * what the compiler and the bytecode cache see, so the cache keys on it too.
 *
 * Idioms:
 *
 *  ookla-fill -- Ookla's Speedtest engine (speedtest.net and every
 *     ISP-branded "Speedtest Custom" site) builds its upload payload as
 *
 *         for(var b=new ArrayBuffer(n),u=new Uint8Array(b),i=0;i<n;i++)
 *             u[i]=Math.floor(100*Math.random()+20);
 *
 *     for n = 25,000,000, and a second copy with a 7 byte "UPLOAD " prefix
 *     (for(var i=7;i<n;i++)...) for its WebSocket upload path. Native
 *     QuickJS on the host takes 8 s for the fill; the guest took over 120 s
 *     and was cut off four times in a row on 2026-09-02 (the result is
 *     cached by the site only on completion), so the upload stage never
 *     started and the page looped on its stats socket for ever. The rewrite
 *     fills one 64 KiB block with the same expression and replicates it
 *     with TypedArray.prototype.set(), a memcpy: bytes stay in [20,119],
 *     the buffer and the loop variable end exactly where the original left
 *     them, and the fill costs a fraction of a second.
 *
 *  emotion-hash -- @emotion/hash's murmur2(), which emotion (and MUI,
 *     Chakra and everything else built on it) runs over the serialised CSS
 *     of every styled element on every render to derive its class name:
 *
 *         for(var k,h=0,i=0,len=str.length;len>=4;++i,len-=4)
 *             k=1540483477*(65535&(k=255&str.charCodeAt(i)|...
 *
 *     Not millions of iterations at once, but a charCodeAt loop over
 *     kilobytes of text, thousands of times per page: 14% of every JS
 *     sample of a nike.com load (2026-09-08, ~45 s of a 330 s load) sat in
 *     the three copies the nav bundle and @emotion/core 10.3.1 ship. The
 *     rewrite leaves the loop alone and puts a guard at the top of the
 *     function body: return __nsMurmur2(str) -- the same hash as a builtin
 *     in quickjs.c -- when that exists and the argument is a string, else
 *     fall through to the original code. The builtin must agree with the
 *     JS bit for bit, because the server-rendered <style data-emotion>
 *     tags carry class names hashed by the original and hydration compares
 *     them. Every minifier renders the function differently, so the shapes
 *     are listed verbatim with identifier placeholders
 *     (emotion_hash_shapes[]); a bundle whose shape is not there is left
 *     alone, and hosttools/jsfixtest.c checks each listed one against the
 *     builtin on random code-unit strings.
 *
 *  cryptography-aes -- @cryptography/aes's AES-IGE class and GramJS's
 *     byte-wise AES-CTR class, which Telegram Web A's MTProto worker runs
 *     over every message (IGE) and the whole socket stream (CTR): an
 *     interpreted T-table round per 16 bytes and a new Uint32Array per
 *     block, 45% of the worker's samples on 2026-09-13 -- and a worker
 *     shares the page's thread here, so the UI froze for all of it. A guard
 *     at the top of encrypt()/decrypt() hands the data to __nsAesIge() or
 *     __nsAesCtr() in quickjs.c, which answer undefined for anything but
 *     the states the classes themselves produce, so the original body still
 *     runs for those. hosttools/aescheck.py runs original and rewrite over
 *     random keys, IVs, counters and split points and compares.
 *
 *  fflate-gunzip -- fflate's gunzipSync(), which the same worker runs over
 *     every gzip_packed MTProto reply: a DEFLATE decoder in interpreted JS,
 *     32% of the worker's samples on 2026-09-13. The guard parses the
 *     header and allocates the output with the page's own functions, then
 *     asks __nsInflateInto() (nsk_zlib.c, zlib) to fill it; a stream zlib
 *     will not finish inside that buffer falls through to the original.
 *     hosttools/gunzipcheck.py checks both halves.
 *
 *  gramjs-reader -- GramJS's BinaryReader, which deserialises every TL
 *     object the same worker receives. readInt() and readByte() go through
 *     read() -> readBuffer(), i.e. stream.slice(): a fresh Uint8Array and
 *     ArrayBuffer for every 4-byte int and every single byte, then a bounds
 *     helper. That call chain topped the worker's samples in the 20-38 s
 *     freezes of 2026-09-13 once AES and inflate were in C. The rewrite reads
 *     the bytes straight off the stream when they are all there and falls
 *     back to the original body otherwise, so the short-read exception stays
 *     the site's own; only `_last`, which nothing but that exception's text
 *     reads, is no longer updated on the fast path. 3.7x on the host bench.
 *
 *  maps-pending-redraw -- a SITE WORKAROUND, not an engine fix, and not a
 *     hot loop either: a race in Google Maps' own code that only a fast
 *     machine wins. Its canvas tile renderer draws a frame at the end of a
 *     three-frame countdown, and starts a countdown only while some tile of
 *     the view waits for data or the drawn set changed. Every minute or so
 *     it rebuilds a second tile group for the same view; while that group
 *     waits, each frame paints the "loading" grid over the whole map. With
 *     a JIT the group resolves inside the countdown. Here it is 2-8 s of
 *     interpreted script (lazy modules compile for seconds, frames cost
 *     200-700 ms), the countdown has already painted the grid, and the
 *     frame that sees the group resolved finds nothing that starts another
 *     one: a cream wash with the labels on top until the user moves the map
 *     (2026-09-24, caught frame by frame -- `nyc=20 drew=1`, then
 *     `nyc=0 Oa 0->0 drew=0` and no frame after). Checked before settling
 *     on this: the engine is not stalling anywhere in that window -- the
 *     MessageChannel slices chain inside one scheduler pass, and the time
 *     is Maps' own script. The rewrite remembers whether the previous frame
 *     saw tiles waiting and starts the countdown once when they all arrive.
 *     The shape is Maps' minified text; the next bundle may not match
 *     (`JSFIX maps-pending-redraw` missing from the log), and then the
 *     cream wash is back.
 *
 *  tgsticker-native -- a SITE WORKAROUND too. t.me's tgsticker.js plays
 *     .tgs stickers with rlottie compiled to wasm in four workers, a fresh
 *     render of every frame at 60 fps; on wasm3 that is hundreds of
 *     milliseconds a frame. The browser draws the sticker itself instead
 *     (image/tgs.c picks the `<source type="application/x-tgsticker">` of
 *     the <picture>), so RLottie.init() on a <picture> only reports
 *     `tg:init` and starts nothing.
 *
 *  tgweb-noworker -- a SITE WORKAROUND. web.telegram.org/k now runs MTProto
 *     in a module worker graph that needs WebSocket and IndexedDB, which a
 *     worker thread here does not have. Its own `noWorker` flag (the
 *     `?noWorker=1` switch) runs the same code in the tab instead.
 */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "javascript/quickjs/nsk_jsfix.h"

/* frontends/kolibrios/kolibri_debug.c; declared here rather than included so
 * the host harness (hosttools/jsfixtest.c) can supply its own. */
void nsk_log(const char *msg);

/* ---- small text helpers ------------------------------------------------- */

static bool jsfix_ident_start(char c)
{
	return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
	       c == '_' || c == '$';
}

static bool jsfix_ident_char(char c)
{
	return jsfix_ident_start(c) || (c >= '0' && c <= '9');
}

/**
 * Identifier ending at (and including) position `end`, scanning backwards.
 *
 * \return its start index, or a value > end when there is none.
 */
static size_t jsfix_ident_before(const char *s, size_t end)
{
	size_t start = end;

	if (!jsfix_ident_char(s[end])) {
		return end + 1;
	}
	while (start > 0 && jsfix_ident_char(s[start - 1])) {
		start--;
	}
	/* An identifier cannot start with a digit. */
	while (start <= end && !jsfix_ident_start(s[start])) {
		start++;
	}
	return start;
}

/**
 * Identifier or unsigned decimal literal ending at position `end`.
 */
static size_t jsfix_operand_before(const char *s, size_t end)
{
	size_t start = end;

	if (!jsfix_ident_char(s[end])) {
		return end + 1;
	}
	while (start > 0 && jsfix_ident_char(s[start - 1])) {
		start--;
	}
	return start;
}

/* A growable output buffer; NUL terminated on finish. */
struct jsfix_out {
	char *buf;
	size_t len;
	size_t cap;
	bool failed;
};

static void jsfix_append(struct jsfix_out *o, const char *s, size_t n)
{
	if (o->failed) {
		return;
	}
	if (o->len + n + 1 > o->cap) {
		size_t ncap = o->cap ? o->cap : 4096;
		char *nb;

		while (ncap < o->len + n + 1) {
			ncap *= 2;
		}
		nb = realloc(o->buf, ncap);
		if (nb == NULL) {
			o->failed = true;
			return;
		}
		o->buf = nb;
		o->cap = ncap;
	}
	memcpy(o->buf + o->len, s, n);
	o->len += n;
}

static void jsfix_append_str(struct jsfix_out *o, const char *s)
{
	jsfix_append(o, s, strlen(s));
}

/* ---- ookla-fill --------------------------------------------------------- */

/* The loop body as the minifier leaves it; the anchor of the search. */
static const char ookla_body[] = "=Math.floor(100*Math.random()+20)";
#define OOKLA_BODY_LEN (sizeof(ookla_body) - 1)

/**
 * One match of the ookla-fill idiom.
 *
 * Offsets are into the source; the span [start, end) is what the rewrite
 * replaces: `A[I]=Math.floor(100*Math.random()+20)` -- the statement that
 * is the for loop's body. The header `;I<N;I++)` before it is checked and
 * kept.
 */
struct ookla_match {
	size_t start, end;
	const char *arr;	/* A */
	size_t arrlen;
	const char *idx;	/* I */
	size_t idxlen;
	const char *lim;	/* N: identifier or integer literal */
	size_t limlen;
};

/**
 * Try the idiom at an anchor: `eq` is the offset of the '=' that starts
 * ookla_body.
 */
static bool ookla_try(const char *s, size_t len, size_t eq,
		      struct ookla_match *m)
{
	size_t bodyend = eq + OOKLA_BODY_LEN;
	size_t p, istart, astart, lstart, iend2;
	size_t hdr_i_start, hdr_i_end;

	/* The body must end its statement. */
	if (bodyend < len && s[bodyend] != ';' && s[bodyend] != '}') {
		return false;
	}
	/* `A[I]` immediately before the '='. */
	if (eq < 4 || s[eq - 1] != ']') {
		return false;
	}
	istart = jsfix_ident_before(s, eq - 2);
	if (istart > eq - 2 || istart < 2 || s[istart - 1] != '[') {
		return false;
	}
	astart = jsfix_ident_before(s, istart - 2);
	if (astart > istart - 2 || astart < 1 || s[astart - 1] != ')') {
		return false;
	}
	m->idx = s + istart;
	m->idxlen = eq - 1 - istart;
	m->arr = s + astart;
	m->arrlen = istart - 1 - astart;
	m->start = astart;
	m->end = bodyend;

	/* Before the ')': `I++` or `++I`. */
	p = astart - 1;	/* the ')' */
	if (p < 3) {
		return false;
	}
	if (s[p - 1] == '+' && s[p - 2] == '+') {
		/* I++ */
		iend2 = p - 3;
		hdr_i_start = jsfix_ident_before(s, iend2);
		if (hdr_i_start > iend2) {
			return false;
		}
		hdr_i_end = iend2;
		p = hdr_i_start;	/* first char of I */
	} else {
		/* ++I */
		iend2 = p - 1;
		hdr_i_start = jsfix_ident_before(s, iend2);
		if (hdr_i_start > iend2 || hdr_i_start < 2 ||
		    s[hdr_i_start - 1] != '+' || s[hdr_i_start - 2] != '+') {
			return false;
		}
		hdr_i_end = iend2;
		p = hdr_i_start - 2;	/* first '+' */
	}
	if (hdr_i_end + 1 - hdr_i_start != m->idxlen ||
	    memcmp(s + hdr_i_start, m->idx, m->idxlen) != 0) {
		return false;
	}
	/* `;I<N` before the increment. */
	if (p < 1 || s[p - 1] != ';') {
		return false;
	}
	p--;	/* the ';' */
	if (p < 4) {
		return false;
	}
	lstart = jsfix_operand_before(s, p - 1);
	if (lstart > p - 1 || lstart < 3 || s[lstart - 1] != '<') {
		return false;
	}
	m->lim = s + lstart;
	m->limlen = p - lstart;
	iend2 = lstart - 2;
	hdr_i_start = jsfix_ident_before(s, iend2);
	if (hdr_i_start > iend2 || hdr_i_start < 1 ||
	    s[hdr_i_start - 1] != ';') {
		return false;
	}
	if (iend2 + 1 - hdr_i_start != m->idxlen ||
	    memcmp(s + hdr_i_start, m->idx, m->idxlen) != 0) {
		return false;
	}
	/* The limit must not be the loop variable or the array itself. */
	if ((m->limlen == m->idxlen &&
	     memcmp(m->lim, m->idx, m->limlen) == 0) ||
	    (m->limlen == m->arrlen &&
	     memcmp(m->lim, m->arr, m->limlen) == 0)) {
		return false;
	}
	return true;
}

/**
 * Emit the replacement for one match.
 *
 * Shape, with A/I/N substituted:
 *
 *   {if(typeof A.set=="function"&&typeof A.subarray=="function"){
 *      for(var __nskB=new Uint8Array(Math.min(65536,N-I)),__nskJ=0;
 *          __nskJ<__nskB.length;__nskJ++)
 *        __nskB[__nskJ]=Math.floor(100*Math.random()+20);
 *      for(var __nskO=I;__nskO<N;__nskO+=__nskB.length)
 *        A.set(__nskB.subarray(0,Math.min(__nskB.length,N-__nskO)),__nskO);
 *      I=N-1}
 *    else A[I]=Math.floor(100*Math.random()+20)}
 *
 * Inside the body I<N holds, so the block is at least one byte. Setting
 * I=N-1 lets the header's I++ take it to N and the condition end the loop,
 * which is where the original leaves I. The else arm is the original
 * statement, for an A that turns out not to be a typed array.
 */
static void ookla_emit(struct jsfix_out *o, const struct ookla_match *m)
{
	jsfix_append_str(o, "{if(typeof ");
	jsfix_append(o, m->arr, m->arrlen);
	jsfix_append_str(o, ".set==\"function\"&&typeof ");
	jsfix_append(o, m->arr, m->arrlen);
	jsfix_append_str(o, ".subarray==\"function\"){for(var __nskB=new "
			    "Uint8Array(Math.min(65536,");
	jsfix_append(o, m->lim, m->limlen);
	jsfix_append_str(o, "-");
	jsfix_append(o, m->idx, m->idxlen);
	jsfix_append_str(o, ")),__nskJ=0;__nskJ<__nskB.length;__nskJ++)"
			    "__nskB[__nskJ]=Math.floor(100*Math.random()+20);"
			    "for(var __nskO=");
	jsfix_append(o, m->idx, m->idxlen);
	jsfix_append_str(o, ";__nskO<");
	jsfix_append(o, m->lim, m->limlen);
	jsfix_append_str(o, ";__nskO+=__nskB.length)");
	jsfix_append(o, m->arr, m->arrlen);
	jsfix_append_str(o, ".set(__nskB.subarray(0,Math.min(__nskB.length,");
	jsfix_append(o, m->lim, m->limlen);
	jsfix_append_str(o, "-__nskO)),__nskO);");
	jsfix_append(o, m->idx, m->idxlen);
	jsfix_append_str(o, "=");
	jsfix_append(o, m->lim, m->limlen);
	jsfix_append_str(o, "-1}else ");
	jsfix_append(o, m->arr, m->arrlen);
	jsfix_append_str(o, "[");
	jsfix_append(o, m->idx, m->idxlen);
	jsfix_append_str(o, "]=Math.floor(100*Math.random()+20)}");
}

/* ---- driver ------------------------------------------------------------- */

/* memmem() is not in every libc this builds against. */
static const char *jsfix_find(const char *s, size_t len,
			      const char *needle, size_t nlen)
{
	const char *end;

	if (nlen == 0 || len < nlen) {
		return NULL;
	}
	end = s + len - nlen;
	for (; s <= end; s++) {
		s = memchr(s, needle[0], (size_t) (end - s) + 1);
		if (s == NULL) {
			return NULL;
		}
		if (memcmp(s, needle, nlen) == 0) {
			return s;
		}
	}
	return NULL;
}

/* The ookla-fill pass: the rewritten text, or NULL when nothing matched. */
static char *jsfix_pass_ookla(const char *s, size_t len, size_t *outlen,
			      const char *name)
{
	struct jsfix_out o = { NULL, 0, 0, false };
	size_t pos = 0;
	unsigned n = 0;

	if (s == NULL || len < OOKLA_BODY_LEN) {
		return NULL;
	}

	for (;;) {
		const char *hit = jsfix_find(s + pos, len - pos,
					     ookla_body, OOKLA_BODY_LEN);
		struct ookla_match m;
		size_t eq;

		if (hit == NULL) {
			break;
		}
		eq = (size_t) (hit - s);
		if (ookla_try(s, len, eq, &m)) {
			jsfix_append(&o, s + pos, m.start - pos);
			ookla_emit(&o, &m);
			pos = m.end;
			n++;
		}
		/* Past the anchor either way: a rewritten body's own copy of
		 * the expression (in the else arm) was emitted, not scanned. */
		if (pos <= eq) {
			pos = eq + OOKLA_BODY_LEN;
		}
	}

	if (n == 0) {
		free(o.buf);
		return NULL;
	}
	jsfix_append(&o, s + pos, len - pos);
	if (o.failed) {
		free(o.buf);
		return NULL;
	}
	o.buf[o.len] = '\0';
	*outlen = o.len;

	{
		char b[300];

		snprintf(b, sizeof(b), "JSFIX ookla-fill n=%u bytes=%u->%u %s\n",
			 n, (unsigned) len, (unsigned) o.len,
			 (name != NULL) ? name : "?");
		nsk_log(b);
	}
	return o.buf;
}

/* ---- shape templates ---------------------------------------------------- */

/* A shape is the bundler's text with `$X` (X a capital letter) standing for
 * one identifier: the first occurrence binds the name, every later one must
 * repeat it, and distinct letters must bind distinct names. 26 slots. */
#define JSFIX_TPL_SLOTS 26

struct jsfix_tpl_bind {
	const char *id[JSFIX_TPL_SLOTS];
	size_t len[JSFIX_TPL_SLOTS];
};

/**
 * Match shape \a tpl against the source at \a pos.
 *
 * \return true, with \a end one past the matched text and the placeholders
 *         bound in \a b, when the whole shape matched.
 */
static bool jsfix_tpl_match(const char *tpl, const char *s, size_t len,
			    size_t pos, size_t *end, struct jsfix_tpl_bind *b)
{
	int i, j;

	memset(b, 0, sizeof(*b));
	while (*tpl != '\0') {
		if (tpl[0] == '$' && tpl[1] >= 'A' && tpl[1] <= 'Z') {
			int slot = tpl[1] - 'A';
			size_t st = pos, e;

			if (st >= len || !jsfix_ident_start(s[st])) {
				return false;
			}
			e = st + 1;
			while (e < len && jsfix_ident_char(s[e])) {
				e++;
			}
			if (b->id[slot] == NULL) {
				b->id[slot] = s + st;
				b->len[slot] = e - st;
			} else if (b->len[slot] != e - st ||
				   memcmp(b->id[slot], s + st, e - st) != 0) {
				return false;
			}
			pos = e;
			tpl += 2;
		} else {
			if (pos >= len || s[pos] != *tpl) {
				return false;
			}
			pos++;
			tpl++;
		}
	}
	/* `for(var r,r=0,...)` is not the shape: the locals are distinct. */
	for (i = 0; i < JSFIX_TPL_SLOTS; i++) {
		if (b->id[i] == NULL) {
			continue;
		}
		for (j = i + 1; j < JSFIX_TPL_SLOTS; j++) {
			if (b->id[j] != NULL && b->len[j] == b->len[i] &&
			    memcmp(b->id[j], b->id[i], b->len[i]) == 0) {
				return false;
			}
		}
	}
	*end = pos;
	return true;
}

/* ---- emotion-hash ------------------------------------------------------- */

/* murmur2()'s body, opening brace to closing brace, as each minifier renders
 * it ($E the string, $K $H $I $N the locals k, h, i, len of the source).
 * Collected 2026-09-08: terser from nike.com (the dotcom-nav commons bundle
 * and @emotion/core 10.3.1 UMD -- @emotion/hash 0.8 and 0.9 are the same
 * code), SWC from mui.com's Next.js _app chunk, esbuild 0.24 and uglify-js
 * 3.19 by running them over src/index.ts. A new minifier is a new entry
 * here and a vector in hosttools/jsfixtest.c that proves it against the
 * builtin. */
static const char *const emotion_hash_shapes[] = {
	/* terser */
	"{for(var $K,$H=0,$I=0,$N=$E.length;$N>=4;++$I,$N-=4)"
	"$K=1540483477*(65535&($K=255&$E.charCodeAt($I)|(255&$E.charCodeAt(++$I))"
	"<<8|(255&$E.charCodeAt(++$I))<<16|(255&$E.charCodeAt(++$I))<<24))"
	"+(59797*($K>>>16)<<16),"
	"$H=1540483477*(65535&($K^=$K>>>24))+(59797*($K>>>16)<<16)"
	"^1540483477*(65535&$H)+(59797*($H>>>16)<<16);"
	"switch($N){case 3:$H^=(255&$E.charCodeAt($I+2))<<16;"
	"case 2:$H^=(255&$E.charCodeAt($I+1))<<8;"
	"case 1:$H=1540483477*(65535&($H^=255&$E.charCodeAt($I)))"
	"+(59797*($H>>>16)<<16)}"
	"return((($H=1540483477*(65535&($H^=$H>>>13))+(59797*($H>>>16)<<16))"
	"^$H>>>15)>>>0).toString(36)}",
	/* uglify-js: terser's text with the loop test flipped */
	"{for(var $K,$H=0,$I=0,$N=$E.length;4<=$N;++$I,$N-=4)"
	"$K=1540483477*(65535&($K=255&$E.charCodeAt($I)|(255&$E.charCodeAt(++$I))"
	"<<8|(255&$E.charCodeAt(++$I))<<16|(255&$E.charCodeAt(++$I))<<24))"
	"+(59797*($K>>>16)<<16),"
	"$H=1540483477*(65535&($K^=$K>>>24))+(59797*($K>>>16)<<16)"
	"^1540483477*(65535&$H)+(59797*($H>>>16)<<16);"
	"switch($N){case 3:$H^=(255&$E.charCodeAt($I+2))<<16;"
	"case 2:$H^=(255&$E.charCodeAt($I+1))<<8;"
	"case 1:$H=1540483477*(65535&($H^=255&$E.charCodeAt($I)))"
	"+(59797*($H>>>16)<<16)}"
	"return((($H=1540483477*(65535&($H^=$H>>>13))+(59797*($H>>>16)<<16))"
	"^$H>>>15)>>>0).toString(36)}",
	/* SWC (Next.js) */
	"{for(var $K,$H=0,$I=0,$N=$E.length;$N>=4;++$I,$N-=4)"
	"$K=(65535&($K=255&$E.charCodeAt($I)|(255&$E.charCodeAt(++$I))<<8"
	"|(255&$E.charCodeAt(++$I))<<16|(255&$E.charCodeAt(++$I))<<24))"
	"*0x5bd1e995+(($K>>>16)*59797<<16),"
	"$K^=$K>>>24,"
	"$H=(65535&$K)*0x5bd1e995+(($K>>>16)*59797<<16)"
	"^(65535&$H)*0x5bd1e995+(($H>>>16)*59797<<16);"
	"switch($N){case 3:$H^=(255&$E.charCodeAt($I+2))<<16;"
	"case 2:$H^=(255&$E.charCodeAt($I+1))<<8;"
	"case 1:$H^=255&$E.charCodeAt($I),"
	"$H=(65535&$H)*0x5bd1e995+(($H>>>16)*59797<<16)}"
	"return $H^=$H>>>13,((($H=(65535&$H)*0x5bd1e995+(($H>>>16)*59797<<16))"
	"^$H>>>15)>>>0).toString(36)}",
	/* esbuild */
	"{for(var $H=0,$K,$I=0,$N=$E.length;$N>=4;++$I,$N-=4)"
	"$K=$E.charCodeAt($I)&255|($E.charCodeAt(++$I)&255)<<8"
	"|($E.charCodeAt(++$I)&255)<<16|($E.charCodeAt(++$I)&255)<<24,"
	"$K=($K&65535)*1540483477+(($K>>>16)*59797<<16),"
	"$K^=$K>>>24,"
	"$H=($K&65535)*1540483477+(($K>>>16)*59797<<16)"
	"^($H&65535)*1540483477+(($H>>>16)*59797<<16);"
	"switch($N){case 3:$H^=($E.charCodeAt($I+2)&255)<<16;"
	"case 2:$H^=($E.charCodeAt($I+1)&255)<<8;"
	"case 1:$H^=$E.charCodeAt($I)&255,"
	"$H=($H&65535)*1540483477+(($H>>>16)*59797<<16)}"
	"return $H^=$H>>>13,$H=($H&65535)*1540483477+(($H>>>16)*59797<<16),"
	"(($H^$H>>>15)>>>0).toString(36)}",
};

/* Every shape ends with this and opens with `{for(var `; the anchor is the
 * end because it is the rarer text. */
static const char hash_anchor[] = ">>>0).toString(36)}";
#define HASH_ANCHOR_LEN (sizeof(hash_anchor) - 1)
static const char hash_open[] = "{for(var ";
#define HASH_OPEN_LEN (sizeof(hash_open) - 1)
/* The longest shape, with room for the identifiers a minifier hands out. */
#define HASH_SPAN_MAX 900

/* The emotion-hash pass: the rewritten text, or NULL when nothing matched. */
static char *jsfix_pass_emotion_hash(const char *s, size_t len,
				     size_t *outlen, const char *name)
{
	struct jsfix_out o = { NULL, 0, 0, false };
	size_t pos = 0, scan = 0;
	unsigned n = 0;
	const int eslot = 'E' - 'A';

	if (s == NULL || len < HASH_ANCHOR_LEN) {
		return NULL;
	}

	for (;;) {
		const char *hit = jsfix_find(s + scan, len - scan,
					     hash_anchor, HASH_ANCHOR_LEN);
		size_t aend, lo, ob = 0, k;
		bool found = false;

		if (hit == NULL) {
			break;
		}
		aend = (size_t) (hit - s) + HASH_ANCHOR_LEN;
		scan = aend;

		/* The body's brace is the LAST `{for(var ` within a shape's
		 * length before the anchor, and after anything already
		 * emitted. */
		lo = (aend > HASH_SPAN_MAX) ? aend - HASH_SPAN_MAX : 0;
		if (lo < pos) {
			lo = pos;
		}
		for (k = lo; k + HASH_OPEN_LEN <= aend;) {
			const char *h2 = jsfix_find(s + k, aend - k,
						    hash_open, HASH_OPEN_LEN);

			if (h2 == NULL) {
				break;
			}
			ob = (size_t) (h2 - s);
			found = true;
			k = ob + 1;
		}
		if (!found) {
			continue;
		}

		for (k = 0; k < sizeof(emotion_hash_shapes) /
				sizeof(emotion_hash_shapes[0]); k++) {
			struct jsfix_tpl_bind b;
			size_t e = 0;

			if (!jsfix_tpl_match(emotion_hash_shapes[k], s, len,
					     ob, &e, &b) ||
			    e != aend || b.id[eslot] == NULL) {
				continue;
			}
			/* Everything through the brace, then the guard; the
			 * original body follows untouched. */
			jsfix_append(&o, s + pos, ob + 1 - pos);
			jsfix_append_str(&o, "if(typeof __nsMurmur2==\"function\""
					    "&&typeof ");
			jsfix_append(&o, b.id[eslot], b.len[eslot]);
			jsfix_append_str(&o, "==\"string\")return __nsMurmur2(");
			jsfix_append(&o, b.id[eslot], b.len[eslot]);
			jsfix_append_str(&o, ");");
			pos = ob + 1;
			n++;
			break;
		}
	}

	if (n == 0) {
		free(o.buf);
		return NULL;
	}
	jsfix_append(&o, s + pos, len - pos);
	if (o.failed) {
		free(o.buf);
		return NULL;
	}
	o.buf[o.len] = '\0';
	*outlen = o.len;

	{
		char b[300];

		snprintf(b, sizeof(b),
			 "JSFIX emotion-hash n=%u bytes=%u->%u %s\n",
			 n, (unsigned) len, (unsigned) o.len,
			 (name != NULL) ? name : "?");
		nsk_log(b);
	}
	return o.buf;
}

/* ---- cryptography-aes --------------------------------------------------- */

/* The three methods, from the name through the text that proves which class
 * it is. $E is the data argument, $T the optional output array of the IGE
 * methods. Collected 2026-09-13 from Telegram Web A's MTProto worker
 * (worker-DLkCQxoG.js, rolldown): @cryptography/aes's IGE class and GramJS's
 * byte-wise CTR class. The guard goes in right after the body's opening
 * brace -- the first `{` of the matched text in every shape. */
struct aes_shape {
	const char *anchor;	/* rare text inside the shape */
	const char *lead;	/* the literal text the shape opens with */
	const char *tpl;
	int kind;		/* 0 IGE encrypt, 1 IGE decrypt, 2 CTR */
};

static const struct aes_shape aes_shapes[] = {
	{ "=this.iv.subarray(this.blockSize,this.iv.length),",
	  ".prototype.encrypt=function(",
	  ".prototype.encrypt=function($E,$T){for(var $N=$D($E),"
	  "$R=$T||new Uint32Array($N.length),"
	  "$I=this.iv.subarray(this.blockSize,this.iv.length),", 0 },
	{ "=this.iv.subarray(this.blockSize,this.iv.length),",
	  ".prototype.decrypt=function(",
	  ".prototype.decrypt=function($E,$T){for(var $N=$D($E),"
	  "$R=$T||new Uint32Array($N.length),"
	  "$I=this.iv.subarray(this.blockSize,this.iv.length),", 1 },
	{ "=this._aes,",
	  "encrypt(",
	  "encrypt($E){let $T=this._aes,$N=this._counter,$R=$E,$I=$R.length,"
	  "$A=new Uint8Array($I),$O=0;", 2 },
};

/* How far before the anchor a shape may open. */
#define AES_LEAD_SPAN 160
#define AES_MAX_HITS 32

struct aes_hit {
	size_t at;		/* one past the body's `{` */
	int kind;
	const char *e, *t;
	size_t elen, tlen;
};

/* The cryptography-aes pass: the rewritten text, or NULL when nothing
 * matched. */
static char *jsfix_pass_cryptography_aes(const char *s, size_t len,
					 size_t *outlen, const char *name)
{
	struct jsfix_out o = { NULL, 0, 0, false };
	struct aes_hit hits[AES_MAX_HITS];
	unsigned n = 0, i, j;
	size_t k, pos = 0;
	const int eslot = 'E' - 'A', tslot = 'T' - 'A';

	if (s == NULL || len < 64) {
		return NULL;
	}

	for (i = 0; i < sizeof(aes_shapes) / sizeof(aes_shapes[0]); i++) {
		const struct aes_shape *sh = &aes_shapes[i];
		size_t alen = strlen(sh->anchor), llen = strlen(sh->lead);
		size_t scan = 0;

		for (;;) {
			const char *hit = jsfix_find(s + scan, len - scan,
						     sh->anchor, alen);
			size_t astart, aend, lo;

			if (hit == NULL || n >= AES_MAX_HITS) {
				break;
			}
			astart = (size_t) (hit - s);
			aend = astart + alen;
			scan = aend;
			lo = astart > AES_LEAD_SPAN ? astart - AES_LEAD_SPAN : 0;

			/* The nearest opening before the anchor is the one
			 * the anchor belongs to. */
			for (k = astart; k + 1 > lo; k--) {
				struct jsfix_tpl_bind b;
				size_t e = 0, brace;

				if (k + llen <= len &&
				    memcmp(s + k, sh->lead, llen) == 0) {
					if (jsfix_tpl_match(sh->tpl, s, len, k,
							    &e, &b) &&
					    e >= aend && b.id[eslot] != NULL) {
						brace = k;
						while (brace < e && s[brace] != '{') {
							brace++;
						}
						if (brace < e) {
							hits[n].at = brace + 1;
							hits[n].kind = sh->kind;
							hits[n].e = b.id[eslot];
							hits[n].elen = b.len[eslot];
							hits[n].t = b.id[tslot];
							hits[n].tlen = b.len[tslot];
							n++;
						}
					}
					break;
				}
				if (k == 0) {
					break;
				}
			}
		}
	}

	if (n == 0) {
		return NULL;
	}

	/* In source order, and never the same brace twice. */
	for (i = 1; i < n; i++) {
		for (j = i; j > 0 && hits[j - 1].at > hits[j].at; j--) {
			struct aes_hit tmp = hits[j];

			hits[j] = hits[j - 1];
			hits[j - 1] = tmp;
		}
	}

	for (i = 0; i < n; i++) {
		const struct aes_hit *h = &hits[i];

		if (i > 0 && h->at == hits[i - 1].at) {
			continue;
		}
		jsfix_append(&o, s + pos, h->at - pos);
		if (h->kind == 2) {
			jsfix_append_str(&o, "if(typeof __nsAesCtr==\"function\")"
					    "{let __nsR=__nsAesCtr(this,");
			jsfix_append(&o, h->e, h->elen);
			jsfix_append_str(&o, ");if(__nsR!==void 0)return __nsR}");
		} else {
			jsfix_append_str(&o, "if(typeof __nsAesIge==\"function\"&&");
			jsfix_append(&o, h->t, h->tlen);
			jsfix_append_str(&o, "===void 0&&this.blockSize===4)"
					    "{var __nsR=__nsAesIge(this.key,this.iv,");
			jsfix_append(&o, h->e, h->elen);
			jsfix_append_str(&o, h->kind == 1 ? ",1);" : ",0);");
			jsfix_append_str(&o, "if(__nsR!==void 0)return __nsR}");
		}
		pos = h->at;
	}
	jsfix_append(&o, s + pos, len - pos);
	if (o.failed) {
		free(o.buf);
		return NULL;
	}
	o.buf[o.len] = '\0';
	*outlen = o.len;

	{
		char b[300];

		snprintf(b, sizeof(b),
			 "JSFIX cryptography-aes n=%u bytes=%u->%u %s\n",
			 n, (unsigned) len, (unsigned) o.len,
			 (name != NULL) ? name : "?");
		nsk_log(b);
	}
	return o.buf;
}

/* ---- fflate-gunzip ------------------------------------------------------ */

/* Append \a tpl with each $X replaced by the text bound to placeholder X. */
static void jsfix_emit_tpl(struct jsfix_out *o, const char *tpl,
			   const struct jsfix_tpl_bind *b)
{
	while (*tpl != '\0') {
		if (tpl[0] == '$' && tpl[1] >= 'A' && tpl[1] <= 'Z' &&
		    b->id[tpl[1] - 'A'] != NULL) {
			jsfix_append(o, b->id[tpl[1] - 'A'], b->len[tpl[1] - 'A']);
			tpl += 2;
		} else {
			jsfix_append(o, tpl, 1);
			tpl++;
		}
	}
}

/* fflate's gunzipSync(data, opts), whole: $H is its gzip header parser,
 * $V the error thrower, $I the raw inflater, $F Uint8Array, $O the trailer
 * length reader. Collected 2026-09-13 from Telegram Web A's MTProto worker
 * (fflate 0.8, rolldown), where it unpacks every gzip_packed reply -- the
 * inflater was 32% of the worker's samples. */
static const char gunzip_lead[] = "function ";
static const char gunzip_anchor[] = "-8),{i:2},";
static const char gunzip_tpl[] =
	"function $L($E,$T){var $N=$H($E);"
	"return $N+8>$E.length&&$V(6,`invalid gzip data`),"
	"$I($E.subarray($N,-8),{i:2},$T&&$T.out||new $F($O($E)),"
	"$T&&$T.dictionary)}";

/* The guard keeps the header parse, its exceptions and the output
 * allocation in the page's own code, and hands only the raw stream to C. */
static const char gunzip_guard[] =
	"if(typeof __nsInflateInto==\"function\"&&!($T&&$T.dictionary))"
	"{var __nsP=$H($E);if(__nsP+8<$E.length)"
	"{var __nsB=$T&&$T.out||new $F($O($E)),"
	"__nsL=__nsInflateInto($E.subarray(__nsP,-8),__nsB);"
	"if(__nsL!==void 0)return __nsB.subarray(0,__nsL)}}";

#define GUNZIP_LEAD_SPAN 80

static char *jsfix_pass_fflate_gunzip(const char *s, size_t len,
				      size_t *outlen, const char *name)
{
	struct jsfix_out o = { NULL, 0, 0, false };
	const size_t alen = sizeof(gunzip_anchor) - 1;
	const size_t llen = sizeof(gunzip_lead) - 1;
	size_t scan = 0, pos = 0, k;
	unsigned n = 0;

	if (s == NULL || len < sizeof(gunzip_tpl)) {
		return NULL;
	}

	for (;;) {
		const char *hit = jsfix_find(s + scan, len - scan,
					     gunzip_anchor, alen);
		size_t astart, lo;

		if (hit == NULL) {
			break;
		}
		astart = (size_t) (hit - s);
		scan = astart + alen;
		lo = astart > sizeof(gunzip_tpl) + GUNZIP_LEAD_SPAN ?
			astart - sizeof(gunzip_tpl) - GUNZIP_LEAD_SPAN : 0;
		if (lo < pos) {
			lo = pos;
		}

		for (k = astart; k + 1 > lo; k--) {
			struct jsfix_tpl_bind b;
			size_t e = 0, brace;

			if (k + llen <= len &&
			    memcmp(s + k, gunzip_lead, llen) == 0) {
				if (jsfix_tpl_match(gunzip_tpl, s, len, k,
						    &e, &b) && e > astart) {
					brace = k;
					while (brace < e && s[brace] != '{') {
						brace++;
					}
					jsfix_append(&o, s + pos, brace + 1 - pos);
					jsfix_emit_tpl(&o, gunzip_guard, &b);
					pos = brace + 1;
					scan = e;
					n++;
				}
				break;
			}
			if (k == 0) {
				break;
			}
		}
	}

	if (n == 0) {
		free(o.buf);
		return NULL;
	}
	jsfix_append(&o, s + pos, len - pos);
	if (o.failed) {
		free(o.buf);
		return NULL;
	}
	o.buf[o.len] = '\0';
	*outlen = o.len;

	{
		char b[300];

		snprintf(b, sizeof(b),
			 "JSFIX fflate-gunzip n=%u bytes=%u->%u %s\n",
			 n, (unsigned) len, (unsigned) o.len,
			 (name != NULL) ? name : "?");
		nsk_log(b);
	}
	return o.buf;
}

/* ---- gramjs-reader ------------------------------------------------------ */

/* The two methods as rolldown prints them: $E is readInt's `signed` flag,
 * $T the bytes, $K/$U the signed and unsigned little-endian readers.
 * Collected 2026-09-13 from worker-DLkCQxoG.js. */
static const char reader_anchor[] = "readByte(){return this.read(1)[0]}readInt(";
static const char reader_tpl[] =
	"readByte(){return this.read(1)[0]}"
	"readInt($E=!0){let $T=this.read(4);return $E?$K($T):$U($T)}";

/* read() must really be the slice()ing readBuffer for the fast path to be
 * the same answer; this text has to follow within READER_PROOF_SPAN. */
static const char reader_proof[] =
	"read(e=-1){return this.readBuffer(e,!0)}";
#define READER_PROOF_SPAN 1024

static const char reader_fast[] =
	"readByte(){var __nsS=this.stream,__nsO=this.offset;"
	"if(__nsO<__nsS.length){this.offset=__nsO+1;return __nsS[__nsO]}"
	"return this.read(1)[0]}"
	"readInt($E=!0){var __nsS=this.stream,__nsO=this.offset;"
	"if(__nsO+4<=__nsS.length){this.offset=__nsO+4;"
	"var __nsV=__nsS[__nsO]|__nsS[__nsO+1]<<8|__nsS[__nsO+2]<<16|"
	"__nsS[__nsO+3]<<24;return $E?__nsV:__nsV>>>0}"
	"let $T=this.read(4);return $E?$K($T):$U($T)}";

static char *jsfix_pass_gramjs_reader(const char *s, size_t len,
				      size_t *outlen, const char *name)
{
	struct jsfix_out o = { NULL, 0, 0, false };
	const size_t alen = sizeof(reader_anchor) - 1;
	const size_t plen = sizeof(reader_proof) - 1;
	size_t scan = 0, pos = 0;
	unsigned n = 0;

	if (s == NULL || len < sizeof(reader_tpl)) {
		return NULL;
	}

	for (;;) {
		const char *hit = jsfix_find(s + scan, len - scan,
					     reader_anchor, alen);
		struct jsfix_tpl_bind b;
		size_t at, e = 0, span;

		if (hit == NULL) {
			break;
		}
		at = (size_t) (hit - s);
		scan = at + alen;
		if (!jsfix_tpl_match(reader_tpl, s, len, at, &e, &b)) {
			continue;
		}
		span = len - e < READER_PROOF_SPAN ? len - e : READER_PROOF_SPAN;
		if (span < plen || jsfix_find(s + e, span, reader_proof,
					      plen) == NULL) {
			continue;
		}
		jsfix_append(&o, s + pos, at - pos);
		jsfix_emit_tpl(&o, reader_fast, &b);
		pos = e;
		scan = e;
		n++;
	}

	if (n == 0) {
		free(o.buf);
		return NULL;
	}
	jsfix_append(&o, s + pos, len - pos);
	if (o.failed) {
		free(o.buf);
		return NULL;
	}
	o.buf[o.len] = '\0';
	*outlen = o.len;

	{
		char b[300];

		snprintf(b, sizeof(b),
			 "JSFIX gramjs-reader n=%u bytes=%u->%u %s\n",
			 n, (unsigned) len, (unsigned) o.len,
			 (name != NULL) ? name : "?");
		nsk_log(b);
	}
	return o.buf;
}

/* ---- maps-pending-redraw (site workaround) ------------------------------ */

/* The frame gate of Google Maps' canvas tile renderer (the `vcr` module), as
 * shipped 2026-09-24: $A the frame countdown, $C/$F the "a tile's readiness
 * changed" / "a tile left the set" tests, $H the count of tiles still
 * waiting for data, $I the tile manager. */
static const char maps_gate_anchor[] = "!this.";
static const char maps_gate_tpl[] =
	"!this.$A&&($B=$C(this,$D),$E=$F(this,$D),$G=!!_.$H(this.$I),"
	"$B||$E||$G)&&(this.$A=3);";
static const char maps_gate_fixed[] =
	"!this.$A&&($B=$C(this,$D),$E=$F(this,$D),$G=!!_.$H(this.$I),"
	"$B||$E||$G||this.__nsPendRedraw)&&(this.$A=3);"
	"this.__nsPendRedraw=!!_.$H(this.$I);";

static char *jsfix_pass_maps_pending_redraw(const char *s, size_t len,
					    size_t *outlen, const char *name)
{
	struct jsfix_out o = { NULL, 0, 0, false };
	const size_t alen = sizeof(maps_gate_anchor) - 1;
	size_t scan = 0, pos = 0;
	unsigned n = 0;

	if (s == NULL || len < sizeof(maps_gate_tpl)) {
		return NULL;
	}

	for (;;) {
		const char *hit = jsfix_find(s + scan, len - scan,
					     maps_gate_anchor, alen);
		struct jsfix_tpl_bind b;
		size_t at, e = 0;

		if (hit == NULL) {
			break;
		}
		at = (size_t) (hit - s);
		scan = at + alen;
		if (!jsfix_tpl_match(maps_gate_tpl, s, len, at, &e, &b)) {
			continue;
		}
		jsfix_append(&o, s + pos, at - pos);
		jsfix_emit_tpl(&o, maps_gate_fixed, &b);
		pos = e;
		scan = e;
		n++;
	}

	if (n == 0) {
		free(o.buf);
		return NULL;
	}
	jsfix_append(&o, s + pos, len - pos);
	if (o.failed) {
		free(o.buf);
		return NULL;
	}
	o.buf[o.len] = '\0';
	*outlen = o.len;

	{
		char b[300];

		snprintf(b, sizeof(b),
			 "JSFIX maps-pending-redraw n=%u bytes=%u->%u %.200s\n",
			 n, (unsigned) len, (unsigned) o.len,
			 (name != NULL) ? name : "?");
		nsk_log(b);
	}
	return o.buf;
}

/* ---- graphql-lex -------------------------------------------------------- */

/* graphql-js's lexer walks the source one charCodeAt() per character, and
 * graphql-tag hands it every fragment's body again for each query that
 * spreads it. imdb.com (2026-12-15): readNextToken + readName were 58% of
 * all JS samples and the page never hydrated in 60 s. Runs of whitespace
 * and the rest of a name are skipped by a sticky regex instead (native
 * scan); the switch still sees every other character. SWC shapes from
 * imdb's _app chunk: $F the function, $L the lexer, $T the start, $B the
 * body, $N its length, $P the position. */
static const char gql_anchor[] = ".source.body,";
static const char gql_ws_tpl[] =
	"function $F($L,$T){let $B=$L.source.body,$N=$B.length,$P=$T;"
	"for(;$P<$N;){let $T=$B.charCodeAt($P);switch($T){"
	"case 65279:case 9:case 32:case 44:++$P;continue;"
	"case 10:++$P,++$L.line,$L.lineStart=$P;continue;"
	"case 13:10===$B.charCodeAt($P+1)?$P+=2:++$P,++$L.line,$L.lineStart=$P;"
	"continue;case 35:return $S($L,$P);"
	"case 33:return $C($L,$K.BANG,$P,$P+1);";
/* The same, with spaces and whole NAME tokens taken before the switch: a
 * name start fell through ~20 cases and two calls first. The NAME token is
 * the one readName() makes. */
static const char gql_ws_fixed[] =
	"function $F($L,$T){let $B=$L.source.body,$N=$B.length,$P=$T;"
	"for(;$P<$N;){let __nsC=$B.charCodeAt($P);if(32===__nsC){"
	"let __nsR=$F.__nsWs||($F.__nsWs=/[\\t ,]+/y);"
	"__nsR.lastIndex=$P;__nsR.test($B);$P=__nsR.lastIndex;continue}"
	"if(__nsC>=97&&__nsC<=122||__nsC>=65&&__nsC<=90||95===__nsC){"
	"let __nsR=$F.__nsNm||($F.__nsNm=/[_0-9A-Za-z]*/y);"
	"__nsR.lastIndex=$P+1;__nsR.test($B);"
	"return $C($L,$K.NAME,$P,__nsR.lastIndex,"
	"$B.slice($P,__nsR.lastIndex))}"
	"let $T=__nsC;switch($T){"
	"case 65279:case 9:case 32:case 44:++$P;continue;"
	"case 10:++$P,++$L.line,$L.lineStart=$P;continue;"
	"case 13:10===$B.charCodeAt($P+1)?$P+=2:++$P,++$L.line,$L.lineStart=$P;"
	"continue;case 35:return $S($L,$P);"
	"case 33:return $C($L,$K.BANG,$P,$P+1);";
static const char gql_name_tpl[] =
	"function $F($L,$T){let $B=$L.source.body,$N=$B.length,$P=$T+1;"
	"for(;$P<$N;){let $L=$B.charCodeAt($P);if((0,$U.$H)($L))++$P;"
	"else break}return $C($L,$K.NAME,$T,$P,";
static const char gql_name_fixed[] =
	"function $F($L,$T){let $B=$L.source.body,$N=$B.length,$P=$T+1;"
	"{let __nsR=$F.__nsNm||($F.__nsNm=/[_0-9A-Za-z]*/y);"
	"__nsR.lastIndex=$P;__nsR.test($B);$P=__nsR.lastIndex}"
	"return $C($L,$K.NAME,$T,$P,";

#define GQL_LEAD_SPAN 40

static char *jsfix_pass_graphql_lex(const char *s, size_t len,
				    size_t *outlen, const char *name)
{
	struct jsfix_out o = { NULL, 0, 0, false };
	const size_t alen = sizeof(gql_anchor) - 1;
	size_t scan = 0, pos = 0, k;
	unsigned n = 0;

	if (s == NULL || len < sizeof(gql_ws_tpl)) {
		return NULL;
	}

	for (;;) {
		const char *hit = jsfix_find(s + scan, len - scan,
					     gql_anchor, alen);
		size_t at, lo;

		if (hit == NULL) {
			break;
		}
		at = (size_t) (hit - s);
		scan = at + alen;
		lo = at > GQL_LEAD_SPAN ? at - GQL_LEAD_SPAN : 0;
		if (lo < pos) {
			lo = pos;
		}
		for (k = at; k + 1 > lo; k--) {
			struct jsfix_tpl_bind b;
			size_t e = 0;
			const char *fixed = NULL;

			if (k + 9 > len || memcmp(s + k, "function ", 9) != 0) {
				if (k == 0) {
					break;
				}
				continue;
			}
			if (jsfix_tpl_match(gql_ws_tpl, s, len, k, &e, &b)) {
				fixed = gql_ws_fixed;
			} else if (jsfix_tpl_match(gql_name_tpl, s, len, k,
						   &e, &b)) {
				fixed = gql_name_fixed;
			}
			if (fixed != NULL) {
				jsfix_append(&o, s + pos, k - pos);
				jsfix_emit_tpl(&o, fixed, &b);
				pos = e;
				scan = e;
				n++;
			}
			break;
		}
	}

	if (n == 0) {
		free(o.buf);
		return NULL;
	}
	jsfix_append(&o, s + pos, len - pos);
	if (o.failed) {
		free(o.buf);
		return NULL;
	}
	o.buf[o.len] = '\0';
	*outlen = o.len;

	{
		char b[300];

		snprintf(b, sizeof(b),
			 "JSFIX graphql-lex n=%u bytes=%u->%u %.200s\n",
			 n, (unsigned) len, (unsigned) o.len,
			 (name != NULL) ? name : "?");
		nsk_log(b);
	}
	return o.buf;
}

/* ---- graphql-tag-dedup -------------------------------------------------- */

/* graphql-tag's gql`` appends each embedded document's WHOLE source text, and
 * that text already holds every fragment nested below it, so the string the
 * lexer gets grows with each level: imdb.com lexed 1.5 MB in 259 documents of
 * up to 167 KB for one page (2026-12-15), most of it the same fragments over
 * and over. processFragments() threw the copies away only after parsing.
 *
 * Now parseDocument() keeps the text of each definition it kept
 * (`__nsDefs`), and gql`` appends those, each text once per call, instead of
 * the source. The definitions that come out are the ones processFragments()
 * kept before, in the same order; only doc.loc.source.body is shorter.
 * $F parseDocument, $P gql, $A the doc cache, $C normalize, $D
 * processFragments, $U stripLoc, $Q parse; graphql-tag 2.12 as SWC prints
 * it (imdb's _app chunk). */
static const char gtag_anchor[] = "\"Not a valid GraphQL document.\"";
static const char gtag_tpl[] =
	"function $F($E){var $T=$C($E);if(!$A.has($T)){"
	"var $R=(0,$I.$Q)($E,{experimentalFragmentVariables:$L,"
	"allowLegacyFragmentVariables:$L});"
	"if(!$R||\"Document\"!==$R.kind)"
	"throw Error(\"Not a valid GraphQL document.\");"
	"$A.set($T,$U($D($R)))}return $A.get($T)}"
	"function $P($E){for(var $T=[],$R=1;$R<arguments.length;$R++)"
	"$T[$R-1]=arguments[$R];\"string\"==typeof $E&&($E=[$E]);"
	"var $N=$E[0];return $T.forEach(function($T,$R){"
	"$T&&\"Document\"===$T.kind?$N+=$T.loc.source.body:$N+=$T,"
	"$N+=$E[$R+1]}),$F($N)}";
static const char gtag_fixed[] =
	"function $F($E){var $T=$C($E);if(!$A.has($T)){"
	"var $R=(0,$I.$Q)($E,{experimentalFragmentVariables:$L,"
	"allowLegacyFragmentVariables:$L});"
	"if(!$R||\"Document\"!==$R.kind)"
	"throw Error(\"Not a valid GraphQL document.\");"
	"$A.set($T,function(__nsD){var __nsS=__nsD.loc&&__nsD.loc.source&&"
	"__nsD.loc.source.body,__nsT=[];__nsD.definitions.forEach("
	"function(__nsE){__nsS&&__nsE.loc?__nsT.push(__nsS.substring("
	"__nsE.loc.start,__nsE.loc.end)):__nsS=null});__nsD=$U(__nsD);"
	"if(__nsS)try{Object.defineProperty(__nsD,\"__nsDefs\","
	"{value:__nsT})}catch(__nsX){}return __nsD}($D($R)))}"
	"return $A.get($T)}"
	"function $P($E){for(var $T=[],$R=1;$R<arguments.length;$R++)"
	"$T[$R-1]=arguments[$R];\"string\"==typeof $E&&($E=[$E]);"
	"var $N=$E[0],__nsSeen=new Set;return $T.forEach(function($T,$R){"
	"$T&&\"Document\"===$T.kind?$N+=$T.__nsDefs?\"\\n\"+$T.__nsDefs.filter("
	"function(__nsQ){return!__nsSeen.has(__nsQ)&&!!__nsSeen.add(__nsQ)})"
	".join(\"\\n\")+\"\\n\":$T.loc.source.body:$N+=$T,"
	"$N+=$E[$R+1]}),$F($N)}";

#define GTAG_LEAD_SPAN 260

static char *jsfix_pass_graphql_tag(const char *s, size_t len,
				    size_t *outlen, const char *name)
{
	struct jsfix_out o = { NULL, 0, 0, false };
	const size_t alen = sizeof(gtag_anchor) - 1;
	size_t scan = 0, pos = 0, k;
	unsigned n = 0;

	if (s == NULL || len < sizeof(gtag_tpl)) {
		return NULL;
	}

	for (;;) {
		const char *hit = jsfix_find(s + scan, len - scan,
					     gtag_anchor, alen);
		size_t at, lo;

		if (hit == NULL) {
			break;
		}
		at = (size_t) (hit - s);
		scan = at + alen;
		lo = at > GTAG_LEAD_SPAN ? at - GTAG_LEAD_SPAN : 0;
		if (lo < pos) {
			lo = pos;
		}
		for (k = at; k + 1 > lo; k--) {
			struct jsfix_tpl_bind b;
			size_t e = 0;

			if (k + 9 <= len && memcmp(s + k, "function ", 9) == 0 &&
			    jsfix_tpl_match(gtag_tpl, s, len, k, &e, &b)) {
				jsfix_append(&o, s + pos, k - pos);
				jsfix_emit_tpl(&o, gtag_fixed, &b);
				pos = e;
				scan = e;
				n++;
				break;
			}
			if (k == 0) {
				break;
			}
		}
	}

	if (n == 0) {
		free(o.buf);
		return NULL;
	}
	jsfix_append(&o, s + pos, len - pos);
	if (o.failed) {
		free(o.buf);
		return NULL;
	}
	o.buf[o.len] = '\0';
	*outlen = o.len;

	{
		char b[300];

		snprintf(b, sizeof(b),
			 "JSFIX graphql-tag-dedup n=%u bytes=%u->%u %.200s\n",
			 n, (unsigned) len, (unsigned) o.len,
			 (name != NULL) ? name : "?");
		nsk_log(b);
	}
	return o.buf;
}

/* ---- tgsticker-native (site workaround) --------------------------------- */

static const char tgs_anchor[] = "rlottie.init = function(el, options) {";
static const char tgs_insert[] =
	"if(el&&el.tagName&&el.tagName.toLowerCase()=='picture'){"
	"triggerEvent(el,'tg:init');return;}";

static char *jsfix_pass_tgsticker(const char *s, size_t len, size_t *outlen,
				  const char *name)
{
	struct jsfix_out o = { NULL, 0, 0, false };
	const size_t alen = sizeof(tgs_anchor) - 1;
	const char *hit;
	size_t at;

	if (s == NULL || len < alen) {
		return NULL;
	}
	hit = jsfix_find(s, len, tgs_anchor, alen);
	if (hit == NULL) {
		return NULL;
	}
	at = (size_t) (hit - s) + alen;
	jsfix_append(&o, s, at);
	jsfix_append_str(&o, tgs_insert);
	jsfix_append(&o, s + at, len - at);
	if (o.failed) {
		free(o.buf);
		return NULL;
	}
	o.buf[o.len] = '\0';
	*outlen = o.len;

	{
		char b[300];

		snprintf(b, sizeof(b), "JSFIX tgsticker-native %.200s\n",
			 (name != NULL) ? name : "?");
		nsk_log(b);
	}
	return o.buf;
}

/* ---- tgweb-noworker (site workaround) ----------------------------------- */

static const char tgnw_anchor[] = "noWorker:";
static const char tgnw_tpl[] = "$A(`noWorker`)||!1";

static char *jsfix_pass_tgweb_noworker(const char *s, size_t len,
				       size_t *outlen, const char *name)
{
	struct jsfix_out o = { NULL, 0, 0, false };
	const size_t alen = sizeof(tgnw_anchor) - 1;
	struct jsfix_tpl_bind b;
	const char *hit;
	size_t at, end;

	if (s == NULL || len < alen) {
		return NULL;
	}
	hit = jsfix_find(s, len, tgnw_anchor, alen);
	while (hit != NULL) {
		at = (size_t) (hit - s) + alen;
		if (jsfix_tpl_match(tgnw_tpl, s, len, at, &end, &b)) {
			break;
		}
		hit = jsfix_find(s + at, len - at, tgnw_anchor, alen);
	}
	if (hit == NULL) {
		return NULL;
	}
	jsfix_append(&o, s, at);
	jsfix_append_str(&o, "!0");
	jsfix_append(&o, s + end, len - end);
	if (o.failed) {
		free(o.buf);
		return NULL;
	}
	o.buf[o.len] = '\0';
	*outlen = o.len;

	{
		char m[300];

		snprintf(m, sizeof(m), "JSFIX tgweb-noworker %.200s\n",
			 (name != NULL) ? name : "?");
		nsk_log(m);
	}
	return o.buf;
}

/* ---- driver ------------------------------------------------------------- */

/* exported interface documented in nsk_jsfix.h */
char *nsk_jsfix_source(const uint8_t *src, size_t len, size_t *outlen,
		       const char *name)
{
	const char *s = (const char *) src;
	size_t alen = 0, blen = 0, clen = 0, dlen = 0, elen = 0, flen = 0;
	char *a, *b, *c, *d, *e, *f;

	if (src == NULL) {
		return NULL;
	}

	/* The passes chain, each on the previous one's output, so the text
	 * the compiler gets carries every rewrite. */
	a = jsfix_pass_ookla(s, len, &alen, name);
	b = jsfix_pass_emotion_hash(a != NULL ? a : s,
				    a != NULL ? alen : len, &blen, name);
	if (b != NULL) {
		free(a);
		a = b;
		alen = blen;
	}
	c = jsfix_pass_cryptography_aes(a != NULL ? a : s,
					a != NULL ? alen : len, &clen, name);
	if (c != NULL) {
		free(a);
		a = c;
		alen = clen;
	}
	d = jsfix_pass_fflate_gunzip(a != NULL ? a : s,
				     a != NULL ? alen : len, &dlen, name);
	if (d != NULL) {
		free(a);
		a = d;
		alen = dlen;
	}
	e = jsfix_pass_gramjs_reader(a != NULL ? a : s,
				     a != NULL ? alen : len, &elen, name);
	if (e != NULL) {
		free(a);
		a = e;
		alen = elen;
	}
	f = jsfix_pass_maps_pending_redraw(a != NULL ? a : s,
					   a != NULL ? alen : len, &flen, name);
	if (f != NULL) {
		free(a);
		a = f;
		alen = flen;
	}
	f = jsfix_pass_graphql_lex(a != NULL ? a : s,
				   a != NULL ? alen : len, &flen, name);
	if (f != NULL) {
		free(a);
		a = f;
		alen = flen;
	}
	f = jsfix_pass_graphql_tag(a != NULL ? a : s,
				   a != NULL ? alen : len, &flen, name);
	if (f != NULL) {
		free(a);
		a = f;
		alen = flen;
	}
	f = jsfix_pass_tgweb_noworker(a != NULL ? a : s,
				      a != NULL ? alen : len, &flen, name);
	if (f != NULL) {
		free(a);
		a = f;
		alen = flen;
	}
	f = jsfix_pass_tgsticker(a != NULL ? a : s,
				 a != NULL ? alen : len, &flen, name);
	if (f != NULL) {
		free(a);
		*outlen = flen;
		return f;
	}
	if (a != NULL) {
		*outlen = alen;
	}
	return a;
}
