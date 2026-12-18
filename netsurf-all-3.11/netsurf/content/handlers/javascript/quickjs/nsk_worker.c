/*
 * Copyright 2026 NetSurf KolibriOS port
 *
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * Released under the terms of the MIT License,
 *         http://www.opensource.org/licenses/mit-license
 */

/**
 * \file
 * Dedicated workers on a thread of their own.
 *
 * Until this, a Worker in this port ran its script on the page's own
 * thread, inside a `with (self)` scope shaped like a worker's (see the note
 * on WorkerImpl in polyfill.js). That keeps every protocol working that
 * does not care WHEN the worker runs -- and it breaks the one that does.
 *
 * Google's reCAPTCHA is that one. Its worker is a single importScripts() of
 * the whole 844 KB library, and evaluating that took 22 s on the device in
 * ONE task: nothing else ran meanwhile, the port messages the anchor and
 * challenge frames exchange included, and their RPC layer gives every
 * request 15 s (`oB.prototype.send`). The messages were sent, sat in the
 * queue, and arrived after both sides had already given up -- "reCAPTCHA
 * Timeout", no token, while every piece of the plumbing worked.
 *
 * So a worker now gets its own QuickJS runtime on its own ColibriOS thread,
 * and the page keeps running while it computes. Nothing is shared between
 * the two runtimes: a message crosses as a JS_WriteObject() serialisation
 * -- QuickJS's own object format, which already carries everything a
 * structured clone does (typed arrays, ArrayBuffers, Maps, Sets, Dates,
 * RegExps, cycles) -- copied into a queue and read back on the other side.
 *
 * Division of labour:
 *
 *  - this file owns the threads, the two queues per worker, the main-thread
 *    poll that drains what workers send, and the natives the worker's
 *    global scope is built on;
 *  - nsk_worker_boot.js is that global scope: events, timers, MessagePort,
 *    fetch/XMLHttpRequest/importScripts (proxied through the page), URL,
 *    TextEncoder/Decoder, crypto;
 *  - polyfill.js decides per worker whether it can go on a thread at all,
 *    and answers the page side of the protocol (__nsWorkerRecv).
 *
 * Everything the worker scope needs from the browser proper -- the network
 * above all -- goes through the page as a message, because NetSurf's own
 * machinery (the fetchers, libwapcaplet's interning, the log) belongs to
 * the main thread and is not safe to call from another.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quickjs.h"

#ifndef NSKW_HOST_HARNESS
#include "kolibrios/kolibri_thread.h"
/* mbedTLS 4: low-level crypto lives in mbedtls/private/ behind this */
#define MBEDTLS_DECLARE_PRIVATE_IDENTIFIERS
#include "mbedtls/private/sha1.h"
#include "mbedtls/private/sha256.h"
#include "mbedtls/private/sha512.h"

#include "utils/errors.h"
#include "netsurf/misc.h"
#include "desktop/gui_internal.h"
#endif

#include "javascript/quickjs/nsk_worker.h"

#ifdef _KOLIBRIOS
#include <sys/ksys.h>
#endif

/* The worker's global scope, generated from nsk_worker_boot.js. */
#include "quickjs/nsk_worker_boot.js.inc"

extern void nsk_log(const char *);
extern int nsk_random_bytes(void *out, size_t len);
extern uint64_t nsk_mono_ns(void);

/* The thread's stack. QuickJS recursion is the only deep thing on it, and
 * the engine is told to stop NSKW_STACK_RESERVE short of the end so that
 * the native frames under the deepest script call -- the RangeError throw
 * path itself among them -- still have room. */
#define NSKW_STACK		(4u * 1024u * 1024u)
#define NSKW_STACK_RESERVE	(512u * 1024u)

/* A worker is not allowed to eat the browser. Beyond this QuickJS throws
 * "out of memory" inside the worker, which is a worker error, not a dead
 * process. */
#define NSKW_MEMORY_LIMIT	(256u * 1024u * 1024u)

/* Main-thread poll interval for workers' output: fast while messages are
 * moving, slower once a worker has been quiet for a second. */
#define NSKW_POLL_BUSY_MS	10
#define NSKW_POLL_IDLE_MS	40
#define NSKW_BUSY_WINDOW_NS	(1000ull * 1000ull * 1000ull)

enum nskw_state {
	NSKW_STARTING = 0,
	NSKW_RUNNING = 1,
	NSKW_DEAD = 2
};

struct nskw_msg {
	struct nskw_msg *next;
	uint32_t tag;		/**< non-zero: the answer to a sync request */
	size_t len;
	uint8_t data[];
};

struct nskw_queue {
	struct nskw_msg *head, *tail;
};

struct nsk_worker {
	struct nsk_worker *next;	/**< main thread's list */
	int id;
	void *owner;			/**< jsthread; NULL once orphaned */

	volatile int lock;		/**< guards both queues */
	struct nskw_queue in;		/**< page -> worker */
	struct nskw_queue out;		/**< worker -> page */

	/* Futex control word: bumped on every push into `in`, so a worker
	 * that checked its queue and found it empty sleeps only if nothing
	 * arrived in between (the wait compares against what it saw). */
	volatile uint32_t in_seq;
	uint32_t futex;

	volatile int terminate;		/**< page -> worker: stop now */
	volatile int state;		/**< enum nskw_state */
	int reap_grace;			/**< polls seen DEAD before freeing */

	/* Handed to the thread, freed by it once used. */
	char *src;
	size_t src_len;
	uint8_t *init;
	size_t init_len;
	char url[160];			/**< for the log only */

	void *stack;
	uint32_t tag_seq;		/**< worker side: sync request tags */

	/* crypto.getRandomValues: SHA-256 in counter mode over a key drawn
	 * from the browser's DRBG at spawn. That DRBG is a single global
	 * mbedtls context, and not one another thread may touch. */
	uint8_t rng_key[32];
	uint32_t rng_ctr;
};

static struct nsk_worker *nskw_list;
static int nskw_next_id = 1;
static bool nskw_poll_armed;
static uint64_t nskw_last_traffic;

/* ---- queues ------------------------------------------------------------ */

static void nskw_yield(void)
{
#ifdef _KOLIBRIOS
	_ksys_thread_yield();
#endif
}

static void nskw_lock(volatile int *l)
{
	while (__sync_lock_test_and_set(l, 1)) {
		nskw_yield();
	}
}

static void nskw_unlock(volatile int *l)
{
	__sync_lock_release(l);
}

static struct nskw_msg *nskw_msg_new(const uint8_t *buf, size_t len,
				     uint32_t tag)
{
	struct nskw_msg *m = malloc(sizeof(*m) + len);

	if (m == NULL) {
		return NULL;
	}
	m->next = NULL;
	m->tag = tag;
	m->len = len;
	memcpy(m->data, buf, len);
	return m;
}

static void nskw_push(struct nsk_worker *w, struct nskw_queue *q,
		      struct nskw_msg *m)
{
	m->next = NULL;
	nskw_lock(&w->lock);
	if (q->tail != NULL) {
		q->tail->next = m;
	} else {
		q->head = m;
	}
	q->tail = m;
	nskw_unlock(&w->lock);
}

static struct nskw_msg *nskw_take_all(struct nsk_worker *w,
				      struct nskw_queue *q)
{
	struct nskw_msg *m;

	nskw_lock(&w->lock);
	m = q->head;
	q->head = q->tail = NULL;
	nskw_unlock(&w->lock);
	return m;
}

/* The first queued message carrying `tag` (0 = the first untagged one),
 * unlinked. A worker blocked on a sync request takes its answer out of the
 * middle of the queue and leaves ordinary messages where they are, to be
 * delivered in order once the request returns. */
static struct nskw_msg *nskw_take(struct nsk_worker *w, struct nskw_queue *q,
				  uint32_t tag)
{
	struct nskw_msg *m, *prev = NULL;

	nskw_lock(&w->lock);
	for (m = q->head; m != NULL; prev = m, m = m->next) {
		if (m->tag == tag) {
			if (prev != NULL) {
				prev->next = m->next;
			} else {
				q->head = m->next;
			}
			if (q->tail == m) {
				q->tail = prev;
			}
			m->next = NULL;
			break;
		}
	}
	nskw_unlock(&w->lock);
	return m;
}

/* Drop every tagged message except the answer to `keep` (0: keep none).
 *
 * Only one sync request is ever outstanding -- the worker is blocked in it
 * -- so any other tagged message is the answer to one that already gave up
 * (requestSync's timeout). Nothing takes those: the main loop takes only
 * untagged messages. An importScripts() answer that came after its 30 s
 * carried the whole script, and it sat in the queue for the worker's life,
 * walked past by every take. */
static void nskw_drop_stale(struct nsk_worker *w, struct nskw_queue *q,
			    uint32_t keep)
{
	struct nskw_msg *m, *prev = NULL, *dead = NULL;

	nskw_lock(&w->lock);
	m = q->head;
	while (m != NULL) {
		struct nskw_msg *next = m->next;

		if (m->tag != 0 && m->tag != keep) {
			if (prev != NULL) {
				prev->next = next;
			} else {
				q->head = next;
			}
			if (q->tail == m) {
				q->tail = prev;
			}
			m->next = dead;
			dead = m;
		} else {
			prev = m;
		}
		m = next;
	}
	nskw_unlock(&w->lock);

	while (dead != NULL) {
		m = dead->next;
		free(dead);
		dead = m;
	}
}

static void nskw_free_queue(struct nskw_queue *q)
{
	struct nskw_msg *m, *next;

	for (m = q->head; m != NULL; m = next) {
		next = m->next;
		free(m);
	}
	q->head = q->tail = NULL;
}

static void nskw_wake(struct nsk_worker *w)
{
	__sync_add_and_fetch(&w->in_seq, 1);
#ifdef _KOLIBRIOS
	if (w->futex != 0) {
		_ksys_futex_wake(w->futex, 1);
	}
#endif
}

/* Sleep until something is pushed into `in` or `ms` pass. */
static void nskw_sleep(struct nsk_worker *w, uint32_t seen, int ms)
{
#ifdef _KOLIBRIOS
	int ticks = (ms + 9) / 10;

	if (ticks < 1) {
		ticks = 1;
	}
	if (w->futex != 0) {
		_ksys_futex_wait(w->futex, (int) seen, ticks);
	} else {
		_ksys_delay(1);
	}
#elif defined(NSKW_HOST_HARNESS)
	(void) seen;
	nskw_host_sleep(w, ms);
#else
	(void) w;
	(void) seen;
	(void) ms;
#endif
}

static double nskw_now_ms(void)
{
	return (double) nsk_mono_ns() / 1e6;
}

/* ---- the worker thread: natives --------------------------------------- */

static struct nsk_worker *nskw_of(JSContext *ctx)
{
	return JS_GetContextOpaque(ctx);
}

static int nskw_send(JSContext *ctx, struct nsk_worker *w, JSValueConst v,
		     uint32_t tag)
{
	size_t len = 0;
	uint8_t *buf;
	struct nskw_msg *m;

	buf = JS_WriteObject(ctx, &len, v, JS_WRITE_OBJ_REFERENCE);
	if (buf == NULL) {
		return -1;
	}
	m = nskw_msg_new(buf, len, tag);
	js_free(ctx, buf);
	if (m == NULL) {
		JS_ThrowOutOfMemory(ctx);
		return -1;
	}
	nskw_push(w, &w->out, m);
	return 0;
}

/* nat.post(envelope) */
static JSValue nskw_js_post(JSContext *ctx, JSValueConst this_val,
			    int argc, JSValueConst *argv)
{
	(void) this_val;
	if (argc < 1) {
		return JS_UNDEFINED;
	}
	if (nskw_send(ctx, nskw_of(ctx), argv[0], 0) != 0) {
		return JS_EXCEPTION;
	}
	return JS_UNDEFINED;
}

/* nat.requestSync(envelope, timeoutMs) -> the page's answer, or undefined.
 *
 * What a synchronous XMLHttpRequest and a runtime importScripts() need, and
 * the one thing a worker CAN do that the page cannot: block. The request
 * goes out tagged; the page answers with the same tag; everything else that
 * arrives meanwhile stays queued behind it. */
static JSValue nskw_js_request_sync(JSContext *ctx, JSValueConst this_val,
				    int argc, JSValueConst *argv)
{
	struct nsk_worker *w = nskw_of(ctx);
	uint32_t tag;
	int32_t timeout = 30000;
	double deadline;

	(void) this_val;
	if (argc < 1) {
		return JS_UNDEFINED;
	}
	if (argc > 1) {
		JS_ToInt32(ctx, &timeout, argv[1]);
	}
	tag = ++w->tag_seq;
	if (tag == 0) {
		tag = ++w->tag_seq;
	}
	if (nskw_send(ctx, w, argv[0], tag) != 0) {
		return JS_EXCEPTION;
	}

	deadline = nskw_now_ms() + (timeout > 0 ? timeout : 30000);
	for (;;) {
		uint32_t seen = w->in_seq;
		struct nskw_msg *m;
		double left;

		nskw_drop_stale(w, &w->in, tag);
		m = nskw_take(w, &w->in, tag);

		if (m != NULL) {
			JSValue v = JS_ReadObject(ctx, m->data, m->len,
						  JS_READ_OBJ_REFERENCE);
			free(m);
			return v;
		}
		left = deadline - nskw_now_ms();
		if (w->terminate || left <= 0) {
			return JS_UNDEFINED;
		}
		nskw_sleep(w, seen, left > 100 ? 100 : (int) left);
	}
}

/* nat.now() -> monotonic milliseconds */
static JSValue nskw_js_now(JSContext *ctx, JSValueConst this_val,
			   int argc, JSValueConst *argv)
{
	(void) this_val;
	(void) argc;
	(void) argv;
	return JS_NewFloat64(ctx, nskw_now_ms());
}

/* nat.random(uint8array) -- fills it in place */
static JSValue nskw_js_random(JSContext *ctx, JSValueConst this_val,
			      int argc, JSValueConst *argv)
{
	struct nsk_worker *w = nskw_of(ctx);
	size_t len = 0, off = 0;
	uint8_t *p;

	(void) this_val;
	if (argc < 1) {
		return JS_UNDEFINED;
	}
	p = JS_GetUint8Array(ctx, &len, argv[0]);
	if (p == NULL) {
		return JS_EXCEPTION;
	}
	while (off < len) {
		uint8_t block[36], out[32];
		size_t n = len - off > 32 ? 32 : len - off;

		memcpy(block, w->rng_key, 32);
		block[32] = (uint8_t) (w->rng_ctr >> 24);
		block[33] = (uint8_t) (w->rng_ctr >> 16);
		block[34] = (uint8_t) (w->rng_ctr >> 8);
		block[35] = (uint8_t) w->rng_ctr;
		w->rng_ctr++;
		mbedtls_sha256(block, sizeof(block), out, 0);
		memcpy(p + off, out, n);
		off += n;
	}
	return JS_UNDEFINED;
}

/* nat.digest(name, uint8array) -> ArrayBuffer, or null for an unknown
 * algorithm. crypto.subtle.digest() in the worker; the rest of SubtleCrypto
 * stays on the page. */
static JSValue nskw_js_digest(JSContext *ctx, JSValueConst this_val,
			      int argc, JSValueConst *argv)
{
	const char *name;
	size_t len = 0, outlen = 0;
	uint8_t *data;
	uint8_t out[64];
	int ret = -1;

	(void) this_val;
	if (argc < 2) {
		return JS_NULL;
	}
	data = JS_GetUint8Array(ctx, &len, argv[1]);
	if (data == NULL) {
		return JS_EXCEPTION;
	}
	name = JS_ToCString(ctx, argv[0]);
	if (name == NULL) {
		return JS_EXCEPTION;
	}
	if (strcmp(name, "SHA-1") == 0) {
		ret = mbedtls_sha1(data, len, out);
		outlen = 20;
	} else if (strcmp(name, "SHA-256") == 0) {
		ret = mbedtls_sha256(data, len, out, 0);
		outlen = 32;
	} else if (strcmp(name, "SHA-384") == 0) {
		ret = mbedtls_sha512(data, len, out, 1);
		outlen = 48;
	} else if (strcmp(name, "SHA-512") == 0) {
		ret = mbedtls_sha512(data, len, out, 0);
		outlen = 64;
	}
	JS_FreeCString(ctx, name);
	if (ret != 0) {
		return JS_NULL;
	}
	return JS_NewArrayBufferCopy(ctx, out, outlen);
}

/* nat.clone(value) -- structuredClone() */
static JSValue nskw_js_clone(JSContext *ctx, JSValueConst this_val,
			     int argc, JSValueConst *argv)
{
	size_t len = 0;
	uint8_t *buf;
	JSValue v;

	(void) this_val;
	if (argc < 1) {
		return JS_UNDEFINED;
	}
	buf = JS_WriteObject(ctx, &len, argv[0], JS_WRITE_OBJ_REFERENCE);
	if (buf == NULL) {
		return JS_EXCEPTION;
	}
	v = JS_ReadObject(ctx, buf, len, JS_READ_OBJ_REFERENCE);
	js_free(ctx, buf);
	return v;
}

/* nat.close() -- self.close(): finish this task, then stop */
static JSValue nskw_js_close(JSContext *ctx, JSValueConst this_val,
			     int argc, JSValueConst *argv)
{
	(void) this_val;
	(void) argc;
	(void) argv;
	nskw_of(ctx)->terminate = 2;
	return JS_UNDEFINED;
}

static void nskw_drain_jobs(JSContext *ctx)
{
	JSRuntime *rt = JS_GetRuntime(ctx);
	JSContext *jctx;
	int n = 0;

	while (JS_IsJobPending(rt)) {
		if (JS_ExecutePendingJob(rt, &jctx) < 0) {
			JSValue e = JS_GetException(jctx);

			if (JS_IsUncatchableError(e)) {
				JS_FreeValue(jctx, e);
				return;
			}
			JS_FreeValue(jctx, e);
		}
		/* A promise chain that feeds itself for ever is the worker's
		 * business, but the terminate flag still has to be seen. */
		if ((++n & 1023) == 0 && nskw_of(ctx)->terminate) {
			return;
		}
	}
}

/* nat.drain() -- a microtask checkpoint, between two tasks */
static JSValue nskw_js_drain(JSContext *ctx, JSValueConst this_val,
			     int argc, JSValueConst *argv)
{
	(void) this_val;
	(void) argc;
	(void) argv;
	nskw_drain_jobs(ctx);
	return JS_UNDEFINED;
}

/* nat.evalScript(source, filename) -- importScripts() and the worker
 * script itself, with a file name the stack traces can show */
static JSValue nskw_js_eval(JSContext *ctx, JSValueConst this_val,
			    int argc, JSValueConst *argv)
{
	const char *src, *name;
	size_t len = 0;
	JSValue r;

	(void) this_val;
	if (argc < 2) {
		return JS_UNDEFINED;
	}
	src = JS_ToCStringLen(ctx, &len, argv[0]);
	if (src == NULL) {
		return JS_EXCEPTION;
	}
	name = JS_ToCString(ctx, argv[1]);
	if (name == NULL) {
		JS_FreeCString(ctx, src);
		return JS_EXCEPTION;
	}
	r = JS_Eval(ctx, src, len, name, JS_EVAL_TYPE_GLOBAL);
	JS_FreeCString(ctx, name);
	JS_FreeCString(ctx, src);
	return r;
}

/* nat.utf8Encode(string) -> Uint8Array */
static JSValue nskw_js_utf8_encode(JSContext *ctx, JSValueConst this_val,
				   int argc, JSValueConst *argv)
{
	const char *s;
	size_t len = 0;
	JSValue r;

	(void) this_val;
	s = JS_ToCStringLen(ctx, &len, argc > 0 ? argv[0] : JS_UNDEFINED);
	if (s == NULL) {
		return JS_EXCEPTION;
	}

	/* QuickJS keeps a lone surrogate as its WTF-8 bytes (ED A0..BF xx);
	 * TextEncoder must emit U+FFFD for it, as the page's
	 * ___nsUtf8Encode (Window.bnd) does -- the same string encoded to
	 * different bytes in a worker and on the page. Same length, so it is
	 * patched in a copy only when there is one. */
	{
		size_t i;
		uint8_t *fix = NULL;

		for (i = 0; i + 2 < len; i++) {
			if ((uint8_t) s[i] == 0xED &&
			    (uint8_t) s[i + 1] >= 0xA0 &&
			    (uint8_t) s[i + 1] <= 0xBF) {
				if (fix == NULL) {
					fix = malloc(len);
					if (fix == NULL) {
						break;
					}
					memcpy(fix, s, len);
				}
				fix[i] = 0xEF;
				fix[i + 1] = 0xBF;
				fix[i + 2] = 0xBD;
				i += 2;
			}
		}
		if (fix != NULL) {
			r = JS_NewUint8ArrayCopy(ctx, fix, len);
			free(fix);
			JS_FreeCString(ctx, s);
			return r;
		}
	}

	r = JS_NewUint8ArrayCopy(ctx, (const uint8_t *) s, len);
	JS_FreeCString(ctx, s);
	return r;
}

/* Strict UTF-8 validity, for TextDecoder's `fatal`. */
static bool nskw_utf8_valid(const uint8_t *p, size_t len)
{
	size_t i = 0;

	while (i < len) {
		uint8_t c = p[i];
		size_t n;
		uint32_t cp;

		if (c < 0x80) {
			i++;
			continue;
		} else if ((c & 0xe0) == 0xc0) {
			n = 1;
			cp = c & 0x1f;
		} else if ((c & 0xf0) == 0xe0) {
			n = 2;
			cp = c & 0x0f;
		} else if ((c & 0xf8) == 0xf0) {
			n = 3;
			cp = c & 0x07;
		} else {
			return false;
		}
		if (i + n >= len) {
			return false;	/* truncated sequence */
		}
		{
			size_t k;

			for (k = 1; k <= n; k++) {
				if ((p[i + k] & 0xc0) != 0x80) {
					return false;
				}
				cp = (cp << 6) | (p[i + k] & 0x3f);
			}
		}
		if ((n == 1 && cp < 0x80) || (n == 2 && cp < 0x800) ||
		    (n == 3 && cp < 0x10000) || cp > 0x10ffff ||
		    (cp >= 0xd800 && cp <= 0xdfff)) {
			return false;
		}
		i += n + 1;
	}
	return true;
}

/* nat.utf8Decode(uint8array, fatal) -> string; throws TypeError on bad
 * input when `fatal`, substitutes U+FFFD otherwise */
static JSValue nskw_js_utf8_decode(JSContext *ctx, JSValueConst this_val,
				   int argc, JSValueConst *argv)
{
	size_t len = 0;
	uint8_t *p;

	(void) this_val;
	if (argc < 1) {
		return JS_NewStringLen(ctx, "", 0);
	}
	p = JS_GetUint8Array(ctx, &len, argv[0]);
	if (p == NULL) {
		return JS_EXCEPTION;
	}
	if (argc > 1 && JS_ToBool(ctx, argv[1]) && !nskw_utf8_valid(p, len)) {
		return JS_ThrowTypeError(ctx,
			"The encoded data was not valid for encoding utf-8");
	}
	return JS_NewStringLen(ctx, (const char *) p, len);
}

static const JSCFunctionListEntry nskw_natives[] = {
	JS_CFUNC_DEF("post", 1, nskw_js_post),
	JS_CFUNC_DEF("requestSync", 2, nskw_js_request_sync),
	JS_CFUNC_DEF("now", 0, nskw_js_now),
	JS_CFUNC_DEF("random", 1, nskw_js_random),
	JS_CFUNC_DEF("digest", 2, nskw_js_digest),
	JS_CFUNC_DEF("clone", 1, nskw_js_clone),
	JS_CFUNC_DEF("close", 0, nskw_js_close),
	JS_CFUNC_DEF("drain", 0, nskw_js_drain),
	JS_CFUNC_DEF("evalScript", 2, nskw_js_eval),
	JS_CFUNC_DEF("utf8Encode", 1, nskw_js_utf8_encode),
	JS_CFUNC_DEF("utf8Decode", 2, nskw_js_utf8_decode),
};

/* ---- the worker thread: its loop --------------------------------------- */

static int nskw_interrupt(JSContext *jsctx, void *opaque)
{
	struct nsk_worker *w = opaque;

	(void) jsctx;
	/* 2 is self.close(): that one lets the current task finish. */
	return w->terminate == 1;
}

/* Post a {t:'log', s:...} line to the page from C. */
static void nskw_post_log(JSContext *ctx, const char *s)
{
	JSValue env = JS_NewObject(ctx);

	JS_SetPropertyStr(ctx, env, "t", JS_NewString(ctx, "log"));
	JS_SetPropertyStr(ctx, env, "s", JS_NewString(ctx, s));
	if (nskw_send(ctx, nskw_of(ctx), env, 0) != 0) {
		JS_FreeValue(ctx, JS_GetException(ctx));
	}
	JS_FreeValue(ctx, env);
}

static void nskw_rejection(JSContext *ctx, JSValueConst promise,
			   JSValueConst reason, bool is_handled, void *opaque)
{
	const char *s;
	char b[240];

	(void) promise;
	(void) opaque;
	if (is_handled) {
		return;
	}
	s = JS_ToCString(ctx, reason);
	snprintf(b, sizeof(b), "Uncaught (in promise) %.200s",
		 s != NULL ? s : "?");
	if (s != NULL) {
		JS_FreeCString(ctx, s);
	} else {
		JS_FreeValue(ctx, JS_GetException(ctx));
	}
	nskw_post_log(ctx, b);
}

/* Call api[name](arg) and swallow what it throws -- the boot script
 * reports its own errors; anything escaping it is a bug of ours, and one
 * the worker should outlive. Returns the result (owned). */
static JSValue nskw_call(JSContext *ctx, JSValueConst api, const char *name,
			 int argc, JSValueConst *argv)
{
	JSValue fn = JS_GetPropertyStr(ctx, api, name);
	JSValue r;

	if (!JS_IsFunction(ctx, fn)) {
		JS_FreeValue(ctx, fn);
		return JS_UNDEFINED;
	}
	r = JS_Call(ctx, fn, api, argc, argv);
	JS_FreeValue(ctx, fn);
	if (JS_IsException(r)) {
		JSValue e = JS_GetException(ctx);

		if (!JS_IsUncatchableError(e)) {
			const char *s = JS_ToCString(ctx, e);

			if (s != NULL) {
				char b[240];

				snprintf(b, sizeof(b), "worker %s: %.200s",
					 name, s);
				JS_FreeCString(ctx, s);
				nskw_post_log(ctx, b);
			} else {
				JS_FreeValue(ctx, JS_GetException(ctx));
			}
		}
		JS_FreeValue(ctx, e);
		return JS_UNDEFINED;
	}
	return r;
}

static void nskw_run(struct nsk_worker *w)
{
	JSRuntime *rt;
	JSContext *ctx;
	JSValue global, nat, boot, api = JS_UNDEFINED, v;
	JSValue args[2];

	rt = JS_NewRuntime();
	if (rt == NULL) {
		return;
	}
	/* The runtime was made on this thread, so the stack top QuickJS just
	 * captured is this thread's; the size is what we allocated. */
	JS_UpdateStackTop(rt);
	JS_SetMaxStackSize(rt, NSKW_STACK - NSKW_STACK_RESERVE);
	JS_SetMemoryLimit(rt, NSKW_MEMORY_LIMIT);
	JS_SetInterruptHandler(rt, nskw_interrupt, w);

	ctx = JS_NewContext(rt);
	if (ctx == NULL) {
		JS_FreeRuntime(rt);
		return;
	}
	JS_SetContextOpaque(ctx, w);
	JS_SetHostPromiseRejectionTracker(rt, nskw_rejection, w);
	w->state = NSKW_RUNNING;

	global = JS_GetGlobalObject(ctx);
	nat = JS_NewObject(ctx);
	JS_SetPropertyFunctionList(ctx, nat, nskw_natives,
				   sizeof(nskw_natives) /
					sizeof(nskw_natives[0]));

	/* JS_Eval wants its input NUL-terminated, and an xxd array is not. */
	{
		char *text = malloc(nsk_worker_boot_js_len + 1);

		if (text == NULL) {
			goto out;
		}
		memcpy(text, nsk_worker_boot_js, nsk_worker_boot_js_len);
		text[nsk_worker_boot_js_len] = '\0';
		boot = JS_Eval(ctx, text, nsk_worker_boot_js_len,
			       "nsk_worker_boot.js", JS_EVAL_TYPE_GLOBAL);
		free(text);
	}
	if (JS_IsException(boot) || !JS_IsFunction(ctx, boot)) {
		JSValue e = JS_GetException(ctx);
		const char *s = JS_ToCString(ctx, e);
		char b[240];

		snprintf(b, sizeof(b), "worker boot failed: %.200s",
			 s != NULL ? s : "?");
		if (s != NULL) {
			JS_FreeCString(ctx, s);
		}
		JS_FreeValue(ctx, e);
		nskw_post_log(ctx, b);
		JS_FreeValue(ctx, boot);
		goto out;
	}
	args[0] = global;
	args[1] = nat;
	api = JS_Call(ctx, boot, JS_UNDEFINED, 2, args);
	JS_FreeValue(ctx, boot);
	if (JS_IsException(api)) {
		JS_FreeValue(ctx, JS_GetException(ctx));
		api = JS_UNDEFINED;
		goto out;
	}

	/* The init record: URL, name, the navigator the page shows, the
	 * imports already inlined into the source. */
	v = JS_ReadObject(ctx, w->init, w->init_len, JS_READ_OBJ_REFERENCE);
	free(w->init);
	w->init = NULL;
	if (JS_IsException(v)) {
		JS_FreeValue(ctx, JS_GetException(ctx));
		v = JS_NewObject(ctx);
	}
	JS_FreeValue(ctx, nskw_call(ctx, api, "init", 1, &v));
	JS_FreeValue(ctx, v);

	/* The script itself, as one classic global script. */
	v = JS_NewStringLen(ctx, w->src, w->src_len);
	free(w->src);
	w->src = NULL;
	JS_FreeValue(ctx, nskw_call(ctx, api, "run", 1, &v));
	JS_FreeValue(ctx, v);
	nskw_drain_jobs(ctx);

	/* The event loop: messages from the page, then due timers, then the
	 * microtasks both queued; sleep until the next timer or the next
	 * message, whichever is first. */
	while (!w->terminate) {
		uint32_t seen = w->in_seq;
		struct nskw_msg *m;
		int32_t next = -1;
		bool did = false;

		nskw_drop_stale(w, &w->in, 0);
		while (!w->terminate &&
		       (m = nskw_take(w, &w->in, 0)) != NULL) {
			v = JS_ReadObject(ctx, m->data, m->len,
					  JS_READ_OBJ_REFERENCE);
			free(m);
			if (JS_IsException(v)) {
				JS_FreeValue(ctx, JS_GetException(ctx));
				v = JS_NewObject(ctx);
				JS_SetPropertyStr(ctx, v, "t",
						  JS_NewString(ctx, "msgerr"));
			}
			JS_FreeValue(ctx, nskw_call(ctx, api, "dispatch",
						    1, &v));
			JS_FreeValue(ctx, v);
			nskw_drain_jobs(ctx);
			did = true;
			seen = w->in_seq;
		}
		if (w->terminate) {
			break;
		}

		v = nskw_call(ctx, api, "tick", 0, NULL);
		if (JS_ToInt32(ctx, &next, v) != 0) {
			JS_FreeValue(ctx, JS_GetException(ctx));
			next = -1;
		}
		JS_FreeValue(ctx, v);
		nskw_drain_jobs(ctx);

		if (w->terminate || did || next == 0) {
			continue;
		}
		/* Nothing due: wait. A second at most, so a lost wake costs
		 * a second rather than the worker. */
		nskw_sleep(w, seen, next < 0 || next > 1000 ? 1000 : next);
	}

out:
	JS_FreeValue(ctx, api);
	JS_FreeValue(ctx, nat);
	JS_FreeValue(ctx, global);
	JS_FreeContext(ctx);
	JS_FreeRuntime(rt);
}

#ifdef _KOLIBRIOS
/* Thread entry: the kernel starts it with ESP at the prepared top, where
 * spawn left a zero return address and the worker pointer above it --
 * exactly a cdecl call frame. It must never return. */
static void __attribute__((noreturn, used)) nskw_entry(struct nsk_worker *w)
{
	/* libc's per-thread words before anything reaches malloc: see
	 * frontends/kolibrios/kolibri_thread.c. */
	nsk_thread_init(w->stack, (uint8_t *) w->stack + NSKW_STACK);
	nskw_run(w);
	nsk_thread_fini();

	/* Mark DEAD and leave in ONE block with no stack use after the store:
	 * the main thread is free to release this stack the moment it sees
	 * DEAD, and a call to an exit wrapper would push its return address
	 * onto memory that may already be gone. */
	__asm__ __volatile__(
		"movl $2, (%0)\n\t"
		"movl $-1, %%eax\n\t"
		"int $0x40"
		:
		: "r"(&w->state)
		: "eax", "memory");
	for (;;) {
	}
}
#endif

/* ---- the main thread --------------------------------------------------- */

static void nskw_free(struct nsk_worker *w)
{
	nskw_free_queue(&w->in);
	nskw_free_queue(&w->out);
#ifdef _KOLIBRIOS
	if (w->futex != 0) {
		_ksys_futex_destroy(w->futex);
	}
#endif
	free(w->src);
	free(w->init);
	free(w->stack);
	free(w);
}

static void nskw_poll(void *p);

static void nskw_arm(void)
{
	int ms;

	if (nskw_poll_armed || nskw_list == NULL) {
		return;
	}
	ms = (nsk_mono_ns() - nskw_last_traffic < NSKW_BUSY_WINDOW_NS) ?
		NSKW_POLL_BUSY_MS : NSKW_POLL_IDLE_MS;
	nskw_poll_armed = true;
#ifndef NSKW_HOST_HARNESS
	guit->misc->schedule(ms, nskw_poll, NULL);
#else
	(void) ms;
#endif
}

static void nskw_poll(void *p)
{
	struct nsk_worker *w, **pp;

	(void) p;
	nskw_poll_armed = false;

	/* Deliver. Script runs from here, and it may spawn (a new head on the
	 * list -- not visited this round), terminate or orphan (flags only);
	 * nothing is unlinked until the reap below, so the walk is safe. */
	for (w = nskw_list; w != NULL; w = w->next) {
		struct nskw_msg *m, *next;

		m = nskw_take_all(w, &w->out);
		if (m != NULL) {
			nskw_last_traffic = nsk_mono_ns();
		}
		for (; m != NULL; m = next) {
			next = m->next;
			if (!w->terminate && w->owner != NULL) {
				js_worker_deliver(w->owner, w->id, m->data,
						  m->len, m->tag);
			}
			free(m);
		}
	}

	/* Reap threads that have left. Two polls in a row, as a margin on
	 * top of the entry's no-stack exit. */
	pp = &nskw_list;
	while ((w = *pp) != NULL) {
		if (w->state == NSKW_DEAD && ++w->reap_grace >= 2) {
			char b[200];

			*pp = w->next;
			snprintf(b, sizeof(b), "WORKER reap id=%d %s\n",
				 w->id, w->url);
			nsk_log(b);
			nskw_free(w);
		} else {
			pp = &w->next;
		}
	}

	nskw_arm();
}

static struct nsk_worker *nskw_find(int id)
{
	struct nsk_worker *w;

	for (w = nskw_list; w != NULL; w = w->next) {
		if (w->id == id) {
			return w;
		}
	}
	return NULL;
}

/* At exit: a thread left running would outlive the process's main thread
 * on ColibriOS, spinning in a runtime whose memory is being torn down. */
static void nskw_shutdown(void)
{
	struct nsk_worker *w;
	uint64_t until = nsk_mono_ns() + 500ull * 1000ull * 1000ull;
	bool alive;

	for (w = nskw_list; w != NULL; w = w->next) {
		w->terminate = 1;
		w->owner = NULL;
		nskw_wake(w);
	}
	do {
		alive = false;
		for (w = nskw_list; w != NULL; w = w->next) {
			if (w->state != NSKW_DEAD) {
				alive = true;
			}
		}
		if (alive) {
			nskw_yield();
		}
	} while (alive && nsk_mono_ns() < until);
}

/* exported interface documented in nsk_worker.h */
int nsk_worker_spawn(void *owner, const uint8_t *init, size_t init_len,
		     const char *src, size_t src_len, const char *url)
{
#ifdef _KOLIBRIOS
	static bool atexit_done;
	struct nsk_worker *w;
	uint8_t *top;
	uint32_t *esp;
	char b[240];

	w = calloc(1, sizeof(*w));
	if (w == NULL) {
		return 0;
	}
	w->src = malloc(src_len + 1);
	w->init = malloc(init_len);
	w->stack = malloc(NSKW_STACK);
	if (w->src == NULL || w->init == NULL || w->stack == NULL) {
		nskw_free(w);
		return 0;
	}
	memcpy(w->src, src, src_len);
	w->src[src_len] = '\0';
	w->src_len = src_len;
	memcpy(w->init, init, init_len);
	w->init_len = init_len;
	snprintf(w->url, sizeof(w->url), "%s", url != NULL ? url : "");
	nsk_random_bytes(w->rng_key, sizeof(w->rng_key));

	w->futex = _ksys_futex_create((void *) &w->in_seq);
	if (w->futex == 0) {
		nskw_free(w);
		return 0;
	}

	w->owner = owner;
	w->id = nskw_next_id++;
	if (nskw_next_id <= 0) {
		nskw_next_id = 1;
	}
	w->state = NSKW_STARTING;

	/* The frame the entry expects: [esp] a return address it never
	 * uses, [esp+4] its argument -- with esp+4 16-byte aligned. */
	top = (uint8_t *) (((uintptr_t) w->stack + NSKW_STACK) & ~15u);
	top -= 16;
	esp = (uint32_t *) (top - 4);
	esp[0] = 0;
	esp[1] = (uint32_t) (uintptr_t) w;

	w->next = nskw_list;
	nskw_list = w;

	if (_ksys_create_thread((void *) nskw_entry, esp) <= 0) {
		nskw_list = w->next;
		nskw_free(w);
		nsk_log("WORKER spawn refused: no thread\n");
		return 0;
	}

	if (!atexit_done) {
		atexit_done = true;
		atexit(nskw_shutdown);
	}

	snprintf(b, sizeof(b), "WORKER spawn id=%d src=%uK %s\n",
		 w->id, (unsigned) (src_len >> 10), w->url);
	nsk_log(b);

	nskw_last_traffic = nsk_mono_ns();
	nskw_arm();
	return w->id;
#else
	(void) owner;
	(void) init;
	(void) init_len;
	(void) src;
	(void) src_len;
	(void) url;
	return 0;
#endif
}

/* exported interface documented in nsk_worker.h */
bool nsk_worker_post(int id, const uint8_t *buf, size_t len, uint32_t tag)
{
	struct nsk_worker *w = nskw_find(id);
	struct nskw_msg *m;

	if (w == NULL || w->terminate || w->state == NSKW_DEAD) {
		return false;
	}
	m = nskw_msg_new(buf, len, tag);
	if (m == NULL) {
		return false;
	}
	nskw_push(w, &w->in, m);
	nskw_wake(w);
	nskw_last_traffic = nsk_mono_ns();
	nskw_arm();
	return true;
}

/* exported interface documented in nsk_worker.h */
void nsk_worker_terminate(int id)
{
	struct nsk_worker *w = nskw_find(id);

	if (w != NULL && w->terminate != 1) {
		char b[200];

		w->terminate = 1;
		nskw_wake(w);
		snprintf(b, sizeof(b), "WORKER terminate id=%d %s\n",
			 w->id, w->url);
		nsk_log(b);
	}
}

/* exported interface documented in nsk_worker.h */
void nsk_worker_poll_now(void)
{
	if (nskw_list != NULL) {
		nskw_poll(NULL);
	}
}

/* exported interface documented in nsk_worker.h */
void nsk_worker_orphan(void *owner)
{
	struct nsk_worker *w;

	if (owner == NULL) {
		return;
	}
	for (w = nskw_list; w != NULL; w = w->next) {
		if (w->owner == owner) {
			w->owner = NULL;
			w->terminate = 1;
			nskw_wake(w);
		}
	}
}
