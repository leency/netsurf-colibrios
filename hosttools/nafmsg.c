/* "not a function" message harness.
 *
 * Two local changes to the vendored quickjs-ng name the callee of a failed
 * call: MCALL_NAME()/js_name_not_a_function() rewrite the message from the
 * bytecode's atom, and JS_ThrowTypeErrorNotAFunction() describes a primitive
 * callee where no name exists. Both are error-path only and easy to break
 * silently -- a wrong name is worse than none -- so pin the exact text here.
 *
 * Build and run: hosttools/build-nafmsg.sh
 */
#include <stdio.h>
#include <string.h>
#include "quickjs.h"

static int failures;

static void check(JSContext *ctx, const char *src, const char *want)
{
    JSValue v, exc, msg;
    const char *got;

    v = JS_Eval(ctx, src, strlen(src), "<t>", JS_EVAL_TYPE_GLOBAL);
    if (!JS_IsException(v)) {
        printf("FAIL  %-46s  no exception\n", src);
        failures++;
        JS_FreeValue(ctx, v);
        return;
    }
    JS_FreeValue(ctx, v);
    exc = JS_GetException(ctx);
    msg = JS_GetPropertyStr(ctx, exc, "message");
    got = JS_ToCString(ctx, msg);
    if (!got || strcmp(got, want) != 0) {
        printf("FAIL  %-46s  want \"%s\"  got \"%s\"\n", src, want,
               got ? got : "(none)");
        failures++;
    } else {
        printf("ok    %-46s  %s\n", src, got);
    }
    if (got)
        JS_FreeCString(ctx, got);
    JS_FreeValue(ctx, msg);
    JS_FreeValue(ctx, exc);
}

int main(void)
{
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);

    /* named callees: the MCALL path */
    check(ctx, "var x = 42; x();", "x is not a function");
    check(ctx, "var o = {}; o.foo();", "Object.foo is not a function");
    check(ctx, "(function(){ var l = 1; l(); })();",
          "l is not a function");
    check(ctx, "(function(a){ a(); })(7);", "a is not a function");
    check(ctx, "(function(){ var c = 1; return function(){ c(); }; })()();",
          "c is not a function");
    check(ctx, "nosuchglobal();", "nosuchglobal is not defined");
    check(ctx, "var d = new Date(); d.nope();",
          "Date.nope is not a function");

    /* the receiver is named by its runtime class, not by source text --
     * `HTMLDivElement.appendChild` is the shape this exists for */
    check(ctx, "var e = [1,2]; e.nope();", "Array.nope is not a function");
    check(ctx, "class Foo {}; new Foo().nope();",
          "Foo.nope is not a function");
    /* a primitive receiver names its value instead */
    check(ctx, "var s = 'ab'; s.nope();", "\"ab\".nope is not a function");
    check(ctx, "var n = 7; n.nope();", "7.nope is not a function");

    /* no name to be had: the value fallback */
    check(ctx, "var o2 = {k: undefined}, k = 'k'; o2[k]();",
          "undefined is not a function");
    check(ctx, "var o3 = {k: null}, k3 = 'k'; o3[k3]();",
          "null is not a function");
    check(ctx, "var o4 = {k: 5}, k4 = 'k'; o4[k4]();",
          "5 is not a function");
    check(ctx, "var o5 = {k: 'hi'}, k5 = 'k'; o5[k5]();",
          "\"hi\" is not a function");
    check(ctx, "var o6 = {k: true}, k6 = 'k'; o6[k6]();",
          "true is not a function");

    /* the four C sites that had no name and no value before */
    check(ctx, "[1].map(null);", "null is not a function");
    check(ctx, "Reflect.apply(123, null, []);", "123 is not a function");
    check(ctx, "new Proxy({}, {}).call ? 0 : 0; "
               "Function.prototype.apply.call(new Proxy({}, {}), null, []);",
          "not a function");

    /* an object callee stays generic: naming it would need its toString() */
    check(ctx, "var o7 = {k: {}}, k7 = 'k'; o7[k7]();", "not a function");

    /* A getter on the receiver's constructor must NOT run while we describe
     * it: it is page script, and it would run mid-unwind with the exception
     * we are labelling held out of the context. Refusing it costs the name --
     * "object" is the honest answer here. */
    check(ctx,
          "var ran = false;"
          "function C(){}"
          "Object.defineProperty(C, 'name', {get: function(){ ran = true;"
          "  throw new Error('boom'); }});"
          "var i = new C(); try { i.nope(); } catch (e) {"
          "  if (ran) throw new Error('getter ran: ' + e.message); throw e; }",
          "object.nope is not a function");
    check(ctx,
          "var ran2 = false;"
          "var pr = new Proxy({}, {getOwnPropertyDescriptor: function(){"
          "  ran2 = true; throw new Error('trap'); }});"
          "try { pr.nope(); } catch (e) {"
          "  if (ran2) throw new Error('trap ran: ' + e.message); throw e; }",
          "object.nope is not a function");

    /* an error thrown BY a callable callee is never relabelled */
    check(ctx, "var f8 = function(){ throw new TypeError('mine'); }; f8();",
          "mine");
    check(ctx,
          "var o9 = {m: function(){ throw new TypeError('not a function'); }};"
          "o9.m();", "not a function");

    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    printf(failures ? "\n%d FAILED\n" : "\nall passed\n", failures);
    return failures != 0;
}
