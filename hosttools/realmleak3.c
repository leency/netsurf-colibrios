/* Round 3: does a released context die AT ALL?
 *
 * On the device (2026-09-06) every per-document realm survives its release
 * with JS_GetContextRefCount == 801 after our drop and JS_CountContexts
 * climbing by one per document, while JS_DumpRealmSurvivors finds NOTHING of
 * the dead realm referenced from C. 801 is about the number of built-in C
 * function objects a fresh context owns (Array.prototype.map and friends each
 * hold their realm: u.cfunc.realm = JS_DupContext), i.e. the context and its
 * own class prototypes form one big cycle. That cycle is the collector's job
 * -- JSContext is a GC object and JS_MarkContext walks class_proto -- so this
 * asks the engine directly, on the host, with no port code in the way:
 *
 *     for each document: new context, run a script, strip the global,
 *     JS_RunGC x2, JS_FreeContext (our only reference), JS_RunGC.
 *     print JS_CountContexts and JS_GetContextRefCount of the released one
 *     (read BEFORE the drop, the drop may free it).
 *
 * If the count climbs here too, the leak is in the engine's handling of a
 * context in a cycle and the port cannot fix it from outside.
 *
 * Build (hosttools/):
 *   ./mingw32/bin/gcc.exe -O1 -g -fno-strict-aliasing -I../quickjs-ng \
 *     -o realmleak3.exe realmleak3.c ../quickjs-ng/quickjs.c \
 *     ../quickjs-ng/libregexp.c ../quickjs-ng/libunicode.c \
 *     ../quickjs-ng/dtoa.c ../quickjs-ng/nsk_pow.c
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "quickjs.h"

static void emit(const char *s) { printf("      %s", s); }

static void strip(JSContext *ctx)
{
	JSValue g = JS_GetGlobalObject(ctx);
	JSPropertyEnum *p = NULL;
	uint32_t n = 0, i;

	if (JS_GetOwnPropertyNames(ctx, &p, &n, g,
			JS_GPN_STRING_MASK | JS_GPN_SYMBOL_MASK |
			JS_GPN_PRIVATE_MASK) == 0) {
		for (i = 0; i < n; i++) {
			JS_DeleteProperty(ctx, g, p[i].atom, 0);
		}
		JS_FreePropertyEnum(ctx, p, n);
	}
	JS_FreeValue(ctx, g);
}

static const char *variant_name[] = {
	"empty context, no script at all",
	"a script with functions and a class",
	"script + a resolved promise (job drained)",
	"script + a function parked on the ROOT global, deleted before release",
	"script that touched a builtin (Array.prototype.map) via eval",
	"a function parked on the ROOT global and LEFT there (known leak: the path walk must name it)",
};

int main(int argc, char **argv)
{
	int variant = argc > 1 ? atoi(argv[1]) : 0;
	JSRuntime *rt = JS_NewRuntime();
	JSContext *root = JS_NewContext(rt);
	int doc;

	printf("variant %d: %s\n", variant, variant_name[variant]);

	for (doc = 0; doc < 4; doc++) {
		JSContext *ctx = JS_NewContext(rt);
		JSValue r;
		int rc_before, dump;

		if (variant >= 1) {
			const char *src =
				"var reg=[];"
				"for (var i=0;i<200;i++){ reg.push(function(a){return a+i;}); }"
				"class K { m(){ return 1; } static s(){ return 2; } }"
				"reg.push(K); var k = new K(); k.m();"
				"(function(){ var closure = 5; reg.push(()=>closure); })();"
				"reg.length;";
			r = JS_Eval(ctx, src, strlen(src), "doc.js", JS_EVAL_TYPE_GLOBAL);
			JS_FreeValue(ctx, r);
		}
		if (variant == 2) {
			const char *src = "Promise.resolve(1).then(v => v + 1); 0";
			JSContext *jc;
			r = JS_Eval(ctx, src, strlen(src), "p.js", JS_EVAL_TYPE_GLOBAL);
			JS_FreeValue(ctx, r);
			while (JS_ExecutePendingJob(rt, &jc) > 0)
				;
		}
		if (variant == 3 || variant == 5) {
			JSValue g = JS_GetGlobalObject(ctx);
			JSValue f = JS_GetPropertyStr(ctx, g, "reg");
			JSValue rg = JS_GetGlobalObject(root);
			char key[32];

			/* One key per document for the leaking variant, so the
			 * earlier realms stay pinned and the path walk has a
			 * released-but-alive target to find. */
			snprintf(key, sizeof(key), variant == 5 ? "parked%d" : "parked", doc);
			JS_SetPropertyStr(root, rg, key, f);
			JS_FreeValue(ctx, g);
			JS_FreeValue(root, rg);
		}
		if (variant == 4) {
			const char *src = "[1,2,3].map(x=>x*2); Object.keys(Math); 0";
			r = JS_Eval(ctx, src, strlen(src), "b.js", JS_EVAL_TYPE_GLOBAL);
			JS_FreeValue(ctx, r);
		}

		if (variant == 3) {
			JSValue rg = JS_GetGlobalObject(root);
			JSAtom a = JS_NewAtom(root, "parked");
			JS_DeleteProperty(root, rg, a, 0);
			JS_FreeAtom(root, a);
			JS_FreeValue(root, rg);
		}

		strip(ctx);
		JS_RunGC(rt);
		JS_RunGC(rt);
		rc_before = JS_GetContextRefCount(ctx);
		dump = (rc_before > 1);
		if (dump)
			JS_DumpRealmSurvivors(rt, ctx, emit);
		JS_FreeContext(ctx);
		printf("  doc %d: rc before drop=%d  contexts after drop=%d",
		       doc, rc_before, JS_CountContexts(rt));
		JS_RunGC(rt);
		printf("  after one more GC=%d\n", JS_CountContexts(rt));
	}

	JS_FreeContext(root);
	JS_FreeRuntime(rt);
	return 0;
}
