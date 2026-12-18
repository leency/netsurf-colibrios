/*
 * Host harness for the worker thread (content/handlers/javascript/quickjs/
 * nsk_worker.c + nsk_worker_boot.js), built by build-workertest.sh.
 *
 * The worker half is the real code: nsk_worker.c is #included below and its
 * nskw_run() runs on a Windows thread against the real boot script, with the
 * real queues and JS_WriteObject serialisation. The PAGE half is a second
 * QuickJS runtime on the main thread running a script that plays the part
 * of polyfill.js: it gets every envelope the worker sends through recv(env,
 * tag) and answers with post(env, tag). The page script decides when the
 * test is over (done()).
 *
 *   workertest.exe <worker.js> <page.js> [timeout_ms]
 *
 * Not covered here: the ColibriOS thread entry and futex, and the main-
 * thread poll -- nskw_poll() needs NetSurf's scheduler.
 */

#define NSKW_HOST_HARNESS 1

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <windows.h>

#include "quickjs.h"

struct nsk_worker;
static void nskw_host_sleep(struct nsk_worker *w, int ms);

/* ---- what NetSurf would provide --------------------------------------- */

void nsk_log(const char *msg)
{
	fputs("[log] ", stdout);
	fputs(msg, stdout);
	fflush(stdout);
}

int nsk_random_bytes(void *out, size_t len)
{
	size_t i;

	for (i = 0; i < len; i++) {
		((uint8_t *) out)[i] = (uint8_t) rand();
	}
	return 0;
}

uint64_t nsk_mono_ns(void)
{
	LARGE_INTEGER f, c;

	QueryPerformanceFrequency(&f);
	QueryPerformanceCounter(&c);
	return (uint64_t) ((double) c.QuadPart * 1e9 / (double) f.QuadPart);
}

/* Not cryptography: the harness checks plumbing, not digests. */
int mbedtls_sha256(const unsigned char *in, size_t len, unsigned char *out,
		   int is224)
{
	uint32_t h = 2166136261u;
	size_t i;

	(void) is224;
	for (i = 0; i < len; i++) {
		h = (h ^ in[i]) * 16777619u;
	}
	for (i = 0; i < 32; i++) {
		h = (h ^ (uint32_t) i) * 16777619u;
		out[i] = (unsigned char) (h >> 24);
	}
	return 0;
}

int mbedtls_sha1(const unsigned char *in, size_t len, unsigned char *out)
{
	return mbedtls_sha256(in, len, out, 0);
}

int mbedtls_sha512(const unsigned char *in, size_t len, unsigned char *out,
		   int is384)
{
	mbedtls_sha256(in, len, out, 0);
	return mbedtls_sha256(out, 32, out + 32, is384);
}

void js_worker_deliver(void *owner, int id, const uint8_t *buf, size_t len,
		       uint32_t tag)
{
	(void) owner; (void) id; (void) buf; (void) len; (void) tag;
}

#include "javascript/quickjs/nsk_worker.c"

static void nskw_host_sleep(struct nsk_worker *w, int ms)
{
	(void) w;
	Sleep(ms > 5 ? 5 : (ms < 1 ? 1 : ms));
}

/* ---- the page side ----------------------------------------------------- */

static struct nsk_worker *W;
static int page_done;

static char *slurp(const char *path, size_t *plen)
{
	FILE *f = fopen(path, "rb");
	char *buf;
	long n;

	if (f == NULL) {
		fprintf(stderr, "workertest: cannot open %s\n", path);
		exit(2);
	}
	fseek(f, 0, SEEK_END);
	n = ftell(f);
	fseek(f, 0, SEEK_SET);
	buf = malloc(n + 1);
	fread(buf, 1, n, f);
	buf[n] = '\0';
	fclose(f);
	*plen = (size_t) n;
	return buf;
}

static void dump_exception(JSContext *ctx, const char *where)
{
	JSValue e = JS_GetException(ctx);
	const char *s = JS_ToCString(ctx, e);
	JSValue st = JS_GetPropertyStr(ctx, e, "stack");
	const char *ss = JS_ToCString(ctx, st);

	printf("[page] %s threw: %s\n%s\n", where, s ? s : "?", ss ? ss : "");
	JS_FreeCString(ctx, s);
	JS_FreeCString(ctx, ss);
	JS_FreeValue(ctx, st);
	JS_FreeValue(ctx, e);
}

/* post(env, tag) -- page -> worker */
static JSValue page_post(JSContext *ctx, JSValueConst this_val, int argc,
			 JSValueConst *argv)
{
	size_t len = 0;
	uint8_t *buf;
	uint32_t tag = 0;
	struct nskw_msg *m;

	(void) this_val;
	if (argc > 1) {
		JS_ToUint32(ctx, &tag, argv[1]);
	}
	buf = JS_WriteObject(ctx, &len, argv[0], JS_WRITE_OBJ_REFERENCE);
	if (buf == NULL) {
		return JS_EXCEPTION;
	}
	m = nskw_msg_new(buf, len, tag);
	js_free(ctx, buf);
	nskw_push(W, &W->in, m);
	nskw_wake(W);
	return JS_TRUE;
}

static JSValue page_print(JSContext *ctx, JSValueConst this_val, int argc,
			  JSValueConst *argv)
{
	int i;

	(void) this_val;
	fputs("[page] ", stdout);
	for (i = 0; i < argc; i++) {
		const char *s = JS_ToCString(ctx, argv[i]);

		fputs(i ? " " : "", stdout);
		fputs(s ? s : "?", stdout);
		JS_FreeCString(ctx, s);
	}
	fputs("\n", stdout);
	fflush(stdout);
	return JS_UNDEFINED;
}

static JSValue page_done_fn(JSContext *ctx, JSValueConst this_val, int argc,
			    JSValueConst *argv)
{
	(void) ctx;
	(void) this_val;
	(void) argc;
	(void) argv;
	page_done = 1;
	return JS_UNDEFINED;
}

static JSValue page_now(JSContext *ctx, JSValueConst this_val, int argc,
			JSValueConst *argv)
{
	(void) this_val;
	(void) argc;
	(void) argv;
	return JS_NewFloat64(ctx, (double) nsk_mono_ns() / 1e6);
}

static DWORD WINAPI worker_thread(LPVOID p)
{
	nskw_run((struct nsk_worker *) p);
	W->state = NSKW_DEAD;
	return 0;
}

int main(int argc, char **argv)
{
	JSRuntime *rt;
	JSContext *ctx;
	JSValue global, v, recv;
	char *wsrc, *psrc;
	size_t wlen, plen, ilen;
	uint8_t *ibuf;
	double t0, limit;

	if (argc < 3) {
		fprintf(stderr, "usage: workertest worker.js page.js [ms]\n");
		return 2;
	}
	limit = argc > 3 ? atof(argv[3]) : 20000;
	wsrc = slurp(argv[1], &wlen);
	psrc = slurp(argv[2], &plen);

	rt = JS_NewRuntime();
	ctx = JS_NewContext(rt);
	global = JS_GetGlobalObject(ctx);
	JS_SetPropertyStr(ctx, global, "post",
			  JS_NewCFunction(ctx, page_post, "post", 2));
	JS_SetPropertyStr(ctx, global, "print",
			  JS_NewCFunction(ctx, page_print, "print", 1));
	JS_SetPropertyStr(ctx, global, "done",
			  JS_NewCFunction(ctx, page_done_fn, "done", 0));
	JS_SetPropertyStr(ctx, global, "now",
			  JS_NewCFunction(ctx, page_now, "now", 0));

	v = JS_Eval(ctx, psrc, plen, argv[2], JS_EVAL_TYPE_GLOBAL);
	if (JS_IsException(v)) {
		dump_exception(ctx, "page script");
		return 1;
	}
	JS_FreeValue(ctx, v);

	/* The init record, as polyfill.js builds it. */
	v = JS_GetPropertyStr(ctx, global, "INIT");
	ibuf = JS_WriteObject(ctx, &ilen, v, JS_WRITE_OBJ_REFERENCE);
	JS_FreeValue(ctx, v);

	W = calloc(1, sizeof(*W));
	W->id = 1;
	W->src = wsrc;
	W->src_len = wlen;
	W->init = malloc(ilen);
	memcpy(W->init, ibuf, ilen);
	W->init_len = ilen;
	js_free(ctx, ibuf);
	snprintf(W->url, sizeof(W->url), "%s", argv[1]);

	t0 = (double) nsk_mono_ns() / 1e6;
	CreateThread(NULL, 8u * 1024u * 1024u, worker_thread, W, 0, NULL);

	recv = JS_GetPropertyStr(ctx, global, "recv");
	while (!page_done) {
		struct nskw_msg *m, *next;
		double now = (double) nsk_mono_ns() / 1e6;

		if (now - t0 > limit) {
			printf("[page] TIMEOUT after %.0f ms\n", now - t0);
			break;
		}
		m = nskw_take_all(W, &W->out);
		for (; m != NULL; m = next) {
			JSValue args[2];

			next = m->next;
			args[0] = JS_ReadObject(ctx, m->data, m->len,
						JS_READ_OBJ_REFERENCE);
			args[1] = JS_NewUint32(ctx, m->tag);
			free(m);
			if (JS_IsException(args[0])) {
				dump_exception(ctx, "read");
				continue;
			}
			v = JS_Call(ctx, recv, JS_UNDEFINED, 2, args);
			if (JS_IsException(v)) {
				dump_exception(ctx, "recv");
			}
			JS_FreeValue(ctx, v);
			JS_FreeValue(ctx, args[0]);
		}
		{
			JSContext *c2;

			while (JS_IsJobPending(rt)) {
				if (JS_ExecutePendingJob(rt, &c2) < 0) {
					dump_exception(c2, "job");
				}
			}
		}
		if (W->state == NSKW_DEAD && W->out.head == NULL) {
			printf("[page] worker thread exited\n");
			break;
		}
		Sleep(2);
	}

	W->terminate = 1;
	nskw_wake(W);
	{
		int i;

		for (i = 0; i < 400 && W->state != NSKW_DEAD; i++) {
			Sleep(5);
		}
		printf("[page] worker %s after terminate (%.0f ms total)\n",
		       W->state == NSKW_DEAD ? "stopped" : "STILL RUNNING",
		       (double) nsk_mono_ns() / 1e6 - t0);
	}
	return page_done ? 0 : 1;
}
