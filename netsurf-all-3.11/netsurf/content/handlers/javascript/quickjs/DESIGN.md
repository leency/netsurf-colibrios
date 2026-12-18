# Native QuickJS bindings

Replaces `duktape/` + `qjs/duk_compat.c`. No Duktape API, no stack emulation.

## Transition

- New tree: `javascript/quickjs/` (converted `.bnd`, `qjs_core.c`, glue).
- Build switch `NETSURF_JS_NATIVE=YES`; old `duktape/` stays default until
  `tests/` pass on the new one, then `duktape/` and `qjs/duk_compat.*` go.
- Fixes landing in `duktape/*.bnd` meanwhile: port by `git log` since the
  fork commit (recorded below).

Fork commit: 23e7b3786 (duktape/ and qjs/ as of 2026-12-13)

## Model

| Thing | Duktape-era | Native |
|---|---|---|
| Window heap | duk heap | `JSRuntime` |
| Document | duk thread, globals copied in | own `JSContext` (realm) |
| Prototypes | built once, copied per page | `JS_SetClassProto` per context |
| Private data | hidden prop holding a pointer | `JS_SetOpaque`, class-checked |
| Inheritance check | `dukky_instanceof` by proto walk | `nsq_parent[class_id]` table |
| Methods/getters | `duk_def_prop` per entry | `JSCFunctionListEntry[]` |
| Errors | longjmp | `return JS_Throw*()` |
| Finalizer | hidden-prop destructor | `JSClassDef.finalizer` |
| Hidden state | `\xFF` keys on objects | C fields in priv (+`gc_mark`) |
| Node → wrapper | global table keyed by pointer | C hash per realm, strong ref |

Window: global object is a plain object whose prototype is Window.prototype.
Its private is the realm's `jsthread` (`JS_GetContextOpaque`), so
`nsq_unwrap(Window)` accepts the realm's own global.

Classes: one `JSClassID` per interface, registered once per runtime.
Generated `nsq_classes[]` (topological order): name, parent id, proto
function list, constructor, init/fini, private size.

## Body signatures (generated wrappers, bodies from .bnd)

```c
/* method */  JSValue (JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
/* getter */  JSValue (JSContext *ctx, JSValueConst this_val)
/* setter */  JSValue (JSContext *ctx, JSValueConst this_val, JSValueConst val)
```

`priv` is unwrapped by the wrapper (TypeError "Illegal invocation" on
mismatch). `argv` is padded to the declared length with `undefined`.

## Helpers (qjs_core.h)

- `nsq_node(ctx, dom_node *)` → new reference to the wrapper (or null).
- `nsq_unwrap(ctx, v, NSQ_CLASS_X)` → priv or NULL.
- `nsq_str(ctx, dom_string *)`, `nsq_to_dom_string(ctx, v, &ds)`.
- `nsq_throw_dom(ctx, dom_exception, what)`.
- `nsq_call(ctx, fn, this, argc, argv)` with timeout/job bookkeeping.

## polyfill.js

`\x01\x01NSK_*` slots stay (plain JS convention) until each is moved to a
module-private Symbol. The prototype re-homing and hidden-key filtering go
with the first realm-correct build.

## Status / log

- nsgenbind: `qjs-libdom.c` backend, `constructor X()` keyword, `new1`
  (single-pointer init) in the class table. Builds via `build-nsgenbind.sh`.
- `netsurf.bnd` here says `binding qjs_libdom`. Its preface must include
  only `quickjs.h` + libdom (headers re-enter it); `qjs.h` goes in prologue.
- argv padding: generated wrappers pad argv to the most non-variadic
  args of any overload (IDL defaults for optional), real `argc` kept.
- Core files: `qjs.h` (contract), `qjs_internal.h`, `qjs_core.c`
  (classes, realm setup, node map, strings, errors, newheap).
- dukky.c map (old line numbers): lifecycle 2207-2335, 3835-4530;
  enter/leave/jobs/timeout 4575-5420; js_exec 5485-5660; modules
  5675-7046; events 7049-8420; CE 2343-3240; post message / window
  proxies / workers 8642-9850; window events 9847-10400.
- TODO core: thread lifecycle, exec/timeout/jobs, modules, events,
  CE, proxies/postMessage/workers, nsq_event, nsq_stylesheet,
  generics lookup, DOMException capture after polyfill.
