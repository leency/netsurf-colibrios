/* QuickJS binding generation
 *
 * This file is part of nsgenbind.
 * Licensed under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 *
 * Emits native QuickJS bindings: one JSClassID per interface, private data
 * through JS_SetOpaque, prototypes as JSCFunctionListEntry tables that the
 * runtime installs per realm with JS_SetClassProto. The runtime side
 * (nsq_this, the per-realm setup, helpers) lives in NetSurf's
 * javascript/quickjs/qjs.h; this file only writes code that calls it.
 */

#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <string.h>
#include <ctype.h>

#include "options.h"
#include "utils.h"
#include "nsgenbind-ast.h"
#include "webidl-ast.h"
#include "ir.h"
#include "output.h"
#include "duk-libdom.h"
#include "qjs-libdom.h"

#define PFX "nsq"

/* ---- small helpers ---- */

static char *upper_name(const char *class_name)
{
        char *s = strdup(class_name);
        char *p;
        for (p = s; *p != 0; p++) {
                *p = toupper((unsigned char)*p);
        }
        return s;
}

static void output_class_enum(struct opctx *outc, struct ir_entry *e)
{
        char *u = upper_name(e->class_name);
        outputf(outc, "NSQ_CLASS_%s", u);
        free(u);
}

static bool is_global(struct ir_entry *e)
{
        return e->u.interface.primary_global;
}

static bool has_object(struct ir_entry *e)
{
        return (e->type == IR_ENTRY_TYPE_INTERFACE) &&
                !e->u.interface.noobject;
}

static struct genbind_node *class_method(struct ir_entry *e,
                                         enum genbind_method_type t)
{
        return genbind_node_find_method(e->class, NULL, t);
}

/**
 * Does `new X()` work: the binding gives a constructor body, or the IDL says
 * [Constructor] and the object needs nothing from C to exist (an init with no
 * parameters, or none at all) -- DOMParser, XMLSerializer.
 */
static bool has_js_ctor(struct ir_entry *e)
{
        struct genbind_node *init;

        if (is_global(e)) {
                return false;
        }
        if (class_method(e, GENBIND_METHOD_TYPE_CONSTRUCTOR) != NULL) {
                return true;
        }
        /* no class in the binding: script builds it (polyfill.js) */
        if (!e->u.interface.constructor || e->class == NULL) {
                return false;
        }
        init = class_method(e, GENBIND_METHOD_TYPE_INIT);
        return init == NULL ||
                genbind_node_find_type(genbind_node_getnode(init), NULL,
                                       GENBIND_NODE_TYPE_PARAMETER) == NULL;
}

/** last NAME of a private member is "JSValue" (and not a pointer) */
static bool private_is_jsvalue(struct genbind_node *priv_node)
{
        struct genbind_node *n;
        const char *last = NULL;

        n = genbind_node_find_type(genbind_node_getnode(priv_node),
                                   NULL, GENBIND_NODE_TYPE_NAME);
        while (n != NULL) {
                last = genbind_node_gettext(n);
                n = genbind_node_find_type(genbind_node_getnode(priv_node),
                                           n, GENBIND_NODE_TYPE_NAME);
        }
        return (last != NULL) && (strcmp(last, "JSValue") == 0);
}

static const char *private_ident(struct genbind_node *priv_node)
{
        return genbind_node_gettext(
                genbind_node_find_type(genbind_node_getnode(priv_node),
                                       NULL, GENBIND_NODE_TYPE_IDENT));
}

#define FOREACH_PRIVATE(e, n)                                           \
        for (n = genbind_node_find_type(genbind_node_getnode((e)->class), \
                                        NULL, GENBIND_NODE_TYPE_PRIVATE); \
             n != NULL;                                                 \
             n = genbind_node_find_type(genbind_node_getnode((e)->class), \
                                        n, GENBIND_NODE_TYPE_PRIVATE))

/* ---- argument shapes ---- */

/** WebIDL length: fewest arguments before the first optional/variadic */
static int operation_length(struct ir_operation_entry *op)
{
        int ov, a, best = -1;

        for (ov = 0; ov < op->overloadc; ov++) {
                struct ir_operation_overload_entry *o = op->overloadv + ov;
                int n = 0;
                for (a = 0; a < o->argumentc; a++) {
                        if (o->argumentv[a].optionalc != 0 ||
                            o->argumentv[a].elipsisc != 0) {
                                break;
                        }
                        n++;
                }
                if (best < 0 || n < best) {
                        best = n;
                }
        }
        return best < 0 ? 0 : best;
}

/** slots argv is padded to: the most non-variadic arguments of any overload */
static int operation_slots(struct ir_operation_entry *op)
{
        int ov, a, best = 0;

        for (ov = 0; ov < op->overloadc; ov++) {
                struct ir_operation_overload_entry *o = op->overloadv + ov;
                int n = 0;
                for (a = 0; a < o->argumentc; a++) {
                        if (o->argumentv[a].elipsisc != 0) {
                                break;
                        }
                        n++;
                }
                if (n > best) {
                        best = n;
                }
        }
        return best;
}

/**
 * The default for a missing argument, as a C expression. Only the single
 * overload case has well-defined defaults; everything else is undefined.
 * Sets *needs_free when the value is a fresh string.
 */
static void output_arg_default(struct opctx *outc,
                               struct ir_operation_entry *op,
                               int argidx,
                               bool *needs_free)
{
        struct ir_operation_argument_entry *arg;
        struct webidl_node *lit;

        *needs_free = false;

        if (op->overloadc != 1 || argidx >= op->overloadv->argumentc) {
                outputf(outc, "JS_UNDEFINED");
                return;
        }
        arg = op->overloadv->argumentv + argidx;
        lit = webidl_node_getnode(
                webidl_node_find_type(webidl_node_getnode(arg->node),
                                      NULL, WEBIDL_NODE_TYPE_OPTIONAL));
        if (lit == NULL) {
                outputf(outc, "JS_UNDEFINED");
                return;
        }
        switch (webidl_node_gettype(lit)) {
        case WEBIDL_NODE_TYPE_LITERAL_NULL:
                outputf(outc, "JS_NULL");
                break;
        case WEBIDL_NODE_TYPE_LITERAL_INT:
                outputf(outc, "JS_NewInt32(ctx, %d)",
                        *webidl_node_getint(lit));
                break;
        case WEBIDL_NODE_TYPE_LITERAL_BOOL:
                outputf(outc, "JS_NewBool(ctx, %d)",
                        *webidl_node_getint(lit));
                break;
        case WEBIDL_NODE_TYPE_LITERAL_STRING:
                outputf(outc, "JS_NewString(ctx, \"%s\")",
                        webidl_node_gettext(lit));
                *needs_free = true;
                break;
        default:
                outputf(outc, "JS_UNDEFINED");
                break;
        }
}

/* ---- private data access ---- */

static void output_get_priv(struct opctx *outc, struct ir_entry *e)
{
        if (is_global(e)) {
                outputf(outc,
                        "\t%s_private_t *priv = " PFX "_global_this(ctx, this_val);\n",
                        e->class_name);
        } else {
                outputf(outc,
                        "\t%s_private_t *priv = " PFX "_this(ctx, this_val, ",
                        e->class_name);
                output_class_enum(outc, e);
                outputf(outc, ");\n");
        }
        outputf(outc,
                "\tif (priv == NULL) {\n"
                "\t\treturn " PFX "_throw_illegal_invocation(ctx);\n"
                "\t}\n"
                "\t(void)priv;\n");
}

/* ---- init / fini / gc ---- */

static void output_init_params(struct opctx *outc, struct genbind_node *init)
{
        struct genbind_node *p;

        p = genbind_node_find_type(genbind_node_getnode(init),
                                   NULL, GENBIND_NODE_TYPE_PARAMETER);
        while (p != NULL) {
                outputf(outc, ", ");
                output_ctype(outc, p, true);
                p = genbind_node_find_type(genbind_node_getnode(init),
                                           p, GENBIND_NODE_TYPE_PARAMETER);
        }
}

/** argument names of the init, ", a, b" */
static void output_init_args(struct opctx *outc, struct genbind_node *init)
{
        struct genbind_node *p;

        p = genbind_node_find_type(genbind_node_getnode(init),
                                   NULL, GENBIND_NODE_TYPE_PARAMETER);
        while (p != NULL) {
                outputf(outc, ", ");
                output_cdata(outc, p, GENBIND_NODE_TYPE_IDENT);
                p = genbind_node_find_type(genbind_node_getnode(init),
                                           p, GENBIND_NODE_TYPE_PARAMETER);
        }
}

/** the init takes exactly one parameter, and it is a pointer */
static bool init_is_single_pointer(struct genbind_node *init)
{
        struct genbind_node *p, *n;
        const char *last = NULL;

        p = genbind_node_find_type(genbind_node_getnode(init),
                                   NULL, GENBIND_NODE_TYPE_PARAMETER);
        if (p == NULL ||
            genbind_node_find_type(genbind_node_getnode(init), p,
                                   GENBIND_NODE_TYPE_PARAMETER) != NULL) {
                return false;
        }
        n = genbind_node_find_type(genbind_node_getnode(p), NULL,
                                   GENBIND_NODE_TYPE_NAME);
        while (n != NULL) {
                last = genbind_node_gettext(n);
                n = genbind_node_find_type(genbind_node_getnode(p), n,
                                           GENBIND_NODE_TYPE_NAME);
        }
        return last != NULL && last[0] == '*';
}

/** zero values for each init parameter, ", (T)0, (U)0" */
static void output_init_zero_args(struct opctx *outc, struct genbind_node *init)
{
        struct genbind_node *p;

        p = genbind_node_find_type(genbind_node_getnode(init),
                                   NULL, GENBIND_NODE_TYPE_PARAMETER);
        while (p != NULL) {
                outputf(outc, ", (");
                output_ctype(outc, p, false);
                outputf(outc, ")0");
                p = genbind_node_find_type(genbind_node_getnode(init),
                                           p, GENBIND_NODE_TYPE_PARAMETER);
        }
}

static void output_init_decl(struct opctx *outc, struct ir_entry *e)
{
        outputf(outc,
                "void " PFX "_%s___init(JSContext *ctx, JSValueConst obj, %s_private_t *priv",
                e->class_name, e->class_name);
        output_init_params(outc, class_method(e, GENBIND_METHOD_TYPE_INIT));
        outputc(outc, ')');
}

static int output_parent_init_call(struct opctx *outc,
                                   struct ir_entry *e,
                                   struct ir_entry *parent)
{
        struct genbind_node *init = class_method(e, GENBIND_METHOD_TYPE_INIT);
        struct genbind_node *pinit = class_method(parent, GENBIND_METHOD_TYPE_INIT);
        struct genbind_node *pp;

        outputf(outc, "\t" PFX "_%s___init(ctx, obj, &priv->parent",
                parent->class_name);

        pp = genbind_node_find_type(genbind_node_getnode(pinit),
                                    NULL, GENBIND_NODE_TYPE_PARAMETER);
        while (pp != NULL) {
                const char *name = genbind_node_gettext(
                        genbind_node_find_type(genbind_node_getnode(pp),
                                               NULL, GENBIND_NODE_TYPE_IDENT));
                struct genbind_node *p = genbind_node_find_type_ident(
                        genbind_node_getnode(init), NULL,
                        GENBIND_NODE_TYPE_PARAMETER, name);
                if (p == NULL) {
                        fprintf(stderr,
                                "class %s: parent %s initialiser needs parameter \"%s\"\n",
                                e->name, parent->name, name);
                        return -1;
                }
                outputf(outc, ", (");
                output_ctype(outc, pp, false);
                outputf(outc, ")");
                output_cdata(outc, p, GENBIND_NODE_TYPE_IDENT);
                pp = genbind_node_find_type(genbind_node_getnode(pinit),
                                            pp, GENBIND_NODE_TYPE_PARAMETER);
        }
        outputf(outc, ");\n");
        return 0;
}

static int output_init(struct opctx *outc, struct ir_entry *e,
                       struct ir_entry *parent)
{
        struct genbind_node *n;

        output_init_decl(outc, e);
        outputf(outc, "\n{\n\t(void)ctx; (void)obj;\n");
        if (parent != NULL && output_parent_init_call(outc, e, parent) != 0) {
                return -1;
        }
        FOREACH_PRIVATE(e, n) {
                if (private_is_jsvalue(n)) {
                        outputf(outc, "\tpriv->%s = JS_UNDEFINED;\n",
                                private_ident(n));
                }
        }
        output_ccode(outc, class_method(e, GENBIND_METHOD_TYPE_INIT));
        outputf(outc, "}\n\n");
        return 0;
}

static void output_fini(struct opctx *outc, struct ir_entry *e,
                        struct ir_entry *parent)
{
        struct genbind_node *n;

        outputf(outc,
                "void " PFX "_%s___fini(JSRuntime *rt, %s_private_t *priv)\n"
                "{\n\t(void)rt;\n",
                e->class_name, e->class_name);
        output_ccode(outc, class_method(e, GENBIND_METHOD_TYPE_FINI));
        FOREACH_PRIVATE(e, n) {
                if (private_is_jsvalue(n)) {
                        outputf(outc,
                                "\tJS_FreeValueRT(rt, priv->%s);\n"
                                "\tpriv->%s = JS_UNDEFINED;\n",
                                private_ident(n), private_ident(n));
                }
        }
        if (parent != NULL) {
                outputf(outc, "\t" PFX "_%s___fini(rt, &priv->parent);\n",
                        parent->class_name);
        }
        outputf(outc, "}\n\n");
}

static void output_gc_mark(struct opctx *outc, struct ir_entry *e,
                           struct ir_entry *parent)
{
        struct genbind_node *n;

        outputf(outc,
                "void " PFX "_%s___mark(JSRuntime *rt, %s_private_t *priv, JS_MarkFunc *mark_func)\n"
                "{\n\t(void)rt; (void)priv; (void)mark_func;\n",
                e->class_name, e->class_name);
        output_ccode(outc, class_method(e, GENBIND_METHOD_TYPE_GCMARK));
        FOREACH_PRIVATE(e, n) {
                if (private_is_jsvalue(n)) {
                        outputf(outc,
                                "\tJS_MarkValue(rt, priv->%s, mark_func);\n",
                                private_ident(n));
                }
        }
        if (parent != NULL) {
                outputf(outc, "\t" PFX "_%s___mark(rt, &priv->parent, mark_func);\n",
                        parent->class_name);
        }
        outputf(outc, "}\n\n");
}

/** JSClassDef hooks and the C-side constructor (not for the global) */
static void output_object_hooks(struct opctx *outc, struct ir_entry *e)
{
        struct genbind_node *init = class_method(e, GENBIND_METHOD_TYPE_INIT);

        outputf(outc,
                "void " PFX "_%s___finalizer(JSRuntime *rt, JSValueConst val)\n"
                "{\n"
                "\t%s_private_t *priv = JS_GetOpaque(val, " PFX "_class_id[",
                e->class_name, e->class_name);
        output_class_enum(outc, e);
        outputf(outc,
                "]);\n"
                "\tif (priv == NULL) return;\n"
                "\t" PFX "_%s___fini(rt, priv);\n"
                "\tfree(priv);\n"
                "}\n\n",
                e->class_name);

        outputf(outc,
                "void " PFX "_%s___gc_mark(JSRuntime *rt, JSValueConst val, JS_MarkFunc *mark_func)\n"
                "{\n"
                "\t%s_private_t *priv = JS_GetOpaque(val, " PFX "_class_id[",
                e->class_name, e->class_name);
        output_class_enum(outc, e);
        outputf(outc,
                "]);\n"
                "\tif (priv == NULL) return;\n"
                "\t" PFX "_%s___mark(rt, priv, mark_func);\n"
                "}\n\n",
                e->class_name);

        /* wrapper creation from C */
        outputf(outc, "JSValue " PFX "_%s___new(JSContext *ctx", e->class_name);
        output_init_params(outc, init);
        outputf(outc,
                ")\n{\n"
                "\tJSValue obj = JS_NewObjectClass(ctx, " PFX "_class_id[");
        output_class_enum(outc, e);
        outputf(outc,
                "]);\n"
                "\tif (JS_IsException(obj)) return obj;\n"
                "\t%s_private_t *priv = calloc(1, sizeof(*priv));\n"
                "\tif (priv == NULL) {\n"
                "\t\tJS_FreeValue(ctx, obj);\n"
                "\t\treturn JS_ThrowOutOfMemory(ctx);\n"
                "\t}\n"
                "\tJS_SetOpaque(obj, priv);\n"
                "\t" PFX "_%s___init(ctx, obj, priv",
                e->class_name, e->class_name);
        output_init_args(outc, init);
        outputf(outc,
                ");\n"
                "\treturn obj;\n"
                "}\n\n");

        /* the same, callable through the class table */
        if (init_is_single_pointer(init)) {
                outputf(outc,
                        "JSValue " PFX "_%s___new1(JSContext *ctx, void *p)\n"
                        "{\n"
                        "\treturn " PFX "_%s___new(ctx, (",
                        e->class_name, e->class_name);
                output_ctype(outc, genbind_node_find_type(genbind_node_getnode(init), NULL, GENBIND_NODE_TYPE_PARAMETER), false);
                outputf(outc, ")p);\n}\n\n");
        }
}

/** `new X(...)` from script (see has_js_ctor) */
static void output_js_constructor(struct opctx *outc, struct ir_entry *e)
{
        struct genbind_node *ctor = class_method(e, GENBIND_METHOD_TYPE_CONSTRUCTOR);
        struct genbind_node *init = class_method(e, GENBIND_METHOD_TYPE_INIT);

        if (!has_js_ctor(e)) {
                return;
        }
        if (ctor == NULL) {
                outputf(outc,
                        "JSValue " PFX "_%s___ctor(JSContext *ctx, JSValueConst new_target, int argc, JSValueConst *argv)\n"
                        "{\n"
                        "\t(void)argc; (void)argv;\n"
                        "\tJSValue obj = " PFX "_new_from_target(ctx, new_target, ",
                        e->class_name);
                output_class_enum(outc, e);
                outputf(outc,
                        ");\n"
                        "\tif (JS_IsException(obj)) return obj;\n"
                        "\t%s_private_t *priv = calloc(1, sizeof(*priv));\n"
                        "\tif (priv == NULL) {\n"
                        "\t\tJS_FreeValue(ctx, obj);\n"
                        "\t\treturn JS_ThrowOutOfMemory(ctx);\n"
                        "\t}\n"
                        "\tJS_SetOpaque(obj, priv);\n"
                        "\t" PFX "_%s___init(ctx, obj, priv);\n"
                        "\treturn obj;\n"
                        "}\n\n",
                        e->class_name, e->class_name);
                return;
        }

        outputf(outc,
                "static JSValue " PFX "_%s___construct(JSContext *ctx, JSValueConst obj, %s_private_t *priv, int argc, JSValueConst *argv)\n"
                "{\n\t(void)obj; (void)priv; (void)argc; (void)argv;\n",
                e->class_name, e->class_name);
        output_ccode(outc, ctor);
        outputf(outc, "\treturn JS_UNDEFINED;\n}\n\n");

        outputf(outc,
                "JSValue " PFX "_%s___ctor(JSContext *ctx, JSValueConst new_target, int argc, JSValueConst *argv)\n"
                "{\n"
                "\tJSValue obj = " PFX "_new_from_target(ctx, new_target, ",
                e->class_name);
        output_class_enum(outc, e);
        outputf(outc,
                ");\n"
                "\tif (JS_IsException(obj)) return obj;\n"
                "\t%s_private_t *priv = calloc(1, sizeof(*priv));\n"
                "\tif (priv == NULL) {\n"
                "\t\tJS_FreeValue(ctx, obj);\n"
                "\t\treturn JS_ThrowOutOfMemory(ctx);\n"
                "\t}\n"
                "\tJS_SetOpaque(obj, priv);\n"
                "\t" PFX "_%s___init(ctx, obj, priv",
                e->class_name, e->class_name);
        output_init_zero_args(outc, init);
        outputf(outc,
                ");\n"
                "\tJSValue r = " PFX "_%s___construct(ctx, obj, priv, argc, argv);\n"
                "\tif (JS_IsException(r)) {\n"
                "\t\tJS_FreeValue(ctx, obj);\n"
                "\t\treturn r;\n"
                "\t}\n"
                "\tif (JS_IsObject(r)) {\n"
                "\t\tJS_FreeValue(ctx, obj);\n"
                "\t\treturn r;\n"
                "\t}\n"
                "\treturn obj;\n"
                "}\n\n",
                e->class_name);
}

/* ---- operations ---- */

/** a WebIDL `static` operation: a member of the interface object, with no
 * instance to unwrap */
static bool operation_is_static(struct ir_operation_entry *op)
{
        struct webidl_node *list, *m = NULL;

        if (op->node == NULL) {
                return false;
        }
        list = webidl_node_getnode(op->node);
        while ((m = webidl_node_find_type(list, m,
                        WEBIDL_NODE_TYPE_MODIFIER)) != NULL) {
                int *v = webidl_node_getint(m);
                if (v != NULL && *v == WEBIDL_TYPE_MODIFIER_STATIC) {
                        return true;
                }
        }
        return false;
}

static void output_operation(struct opctx *outc, struct ir_entry *e,
                             struct ir_operation_entry *op)
{
        int length, slots, i;
        bool any_free = false;
        int cdatac;

        if (op->name == NULL) {
                WARN(WARNING_UNIMPLEMENTED,
                     "Special operation on interface %s", e->name);
                return;
        }

        length = operation_length(op);
        slots = operation_slots(op);

        /* the body, with argv guaranteed to hold `slots` entries */
        outputf(outc,
                "static %sJSValue " PFX "_%s_%s%s(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)\n"
                "{\n\t(void)argc; (void)argv;\n",
                slots > length ? "inline " : "",
                e->class_name, op->name,
                slots > length ? "__body" : "");
        if (!operation_is_static(op)) {
                output_get_priv(outc, e);
        }
        cdatac = output_ccode(outc, op->method);
        if (cdatac == 0) {
                WARN(WARNING_UNIMPLEMENTED, "Unimplemented: method %s::%s();",
                     e->name, op->name);
                outputf(outc, "\treturn JS_UNDEFINED;\n");
        }
        outputf(outc, "}\n\n");

        /* QuickJS pads argv only up to the declared length; optional
         * arguments beyond it are padded here, with their IDL defaults */
        if (slots > length) {
                outputf(outc,
                        "static JSValue " PFX "_%s_%s(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)\n"
                        "{\n"
                        "\tif (argc >= %d) {\n"
                        "\t\treturn " PFX "_%s_%s__body(ctx, this_val, argc, argv);\n"
                        "\t}\n"
                        "\tJSValue args[%d];\n"
                        "\tint i;\n"
                        "\tfor (i = 0; i < argc; i++) args[i] = argv[i];\n",
                        e->class_name, op->name, slots,
                        e->class_name, op->name, slots);
                for (i = length; i < slots; i++) {
                        bool nf;
                        outputf(outc, "\tif (argc <= %d) args[%d] = ", i, i);
                        output_arg_default(outc, op, i, &nf);
                        outputf(outc, ";\n");
                        any_free |= nf;
                }
                outputf(outc,
                        "\tJSValue r = " PFX "_%s_%s__body(ctx, this_val, argc, args);\n",
                        e->class_name, op->name);
                if (any_free) {
                        outputf(outc,
                                "\tfor (i = argc; i < %d; i++) JS_FreeValue(ctx, args[i]);\n",
                                slots);
                }
                outputf(outc, "\treturn r;\n}\n\n");
        }
}

/** the function a prototype entry points at for an operation */
static void output_operation_entry(struct opctx *outc, struct ir_entry *e,
                                   struct ir_operation_entry *op,
                                   bool statics)
{
        if (op->name == NULL || operation_is_static(op) != statics) {
                return;
        }
        outputf(outc,
                "\tJS_CFUNC_DEF2(\"%s\", %d, " PFX "_%s_%s__checked, JS_PROP_WRITABLE | JS_PROP_ENUMERABLE | JS_PROP_CONFIGURABLE),\n",
                op->name, operation_length(op), e->class_name, op->name);
}

/** WebIDL: too few arguments is a TypeError before anything runs */
static void output_operation_checked(struct opctx *outc, struct ir_entry *e,
                                     struct ir_operation_entry *op)
{
        int length;

        if (op->name == NULL) {
                return;
        }
        length = operation_length(op);
        outputf(outc,
                "static JSValue " PFX "_%s_%s__checked(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)\n"
                "{\n",
                e->class_name, op->name);
        if (length > 0) {
                outputf(outc,
                        "\tif (argc < %d) {\n"
                        "\t\treturn " PFX "_throw_argc(ctx, \"%s\", \"%s\", %d, argc);\n"
                        "\t}\n",
                        length, e->name, op->name, length);
        }
        outputf(outc,
                "\treturn " PFX "_%s_%s(ctx, this_val, argc, argv);\n"
                "}\n\n",
                e->class_name, op->name);
}

/* ---- attributes ---- */

static bool is_event_handler(struct ir_attribute_entry *a)
{
        const char *t;
        size_t l;

        if (a->typec != 1 || a->typev[0].base != WEBIDL_TYPE_USER) {
                return false;
        }
        t = a->typev[0].name;
        if (t == NULL) {
                return false;
        }
        l = strlen(t);
        return (l >= 12) && (strcmp(t + l - 12, "EventHandler") == 0) &&
                a->name[0] == 'o' && a->name[1] == 'n';
}

/** generated getter body, or -1 if none can be made */
static int output_generated_getter(struct opctx *outc, struct ir_entry *e,
                                   struct ir_attribute_entry *a)
{
        const char *cast_t = e->class_name;

        if (a->typec != 1) {
                return -1;
        }
        switch (a->typev[0].base) {
        case WEBIDL_TYPE_STRING:
                outputf(outc,
                        "\tdom_string *str = NULL;\n"
                        "\tif (dom_%s_get_%s((struct dom_%s *)((node_private_t *)priv)->node, &str) != DOM_NO_ERR) {\n"
                        "\t\treturn JS_UNDEFINED;\n"
                        "\t}\n"
                        "\treturn " PFX "_dom_string_take(ctx, str, %s);\n",
                        cast_t, a->property_name, cast_t,
                        a->typev[0].nullable ? "true" : "false");
                break;
        case WEBIDL_TYPE_LONG:
        case WEBIDL_TYPE_SHORT: {
                bool u = a->typev[0].modifier == WEBIDL_TYPE_MODIFIER_UNSIGNED;
                bool l = a->typev[0].base == WEBIDL_TYPE_LONG;
                outputf(outc,
                        "\tdom_%s%s v;\n"
                        "\tif (dom_%s_get_%s((struct dom_%s *)((node_private_t *)priv)->node, &v) != DOM_NO_ERR) {\n"
                        "\t\treturn JS_UNDEFINED;\n"
                        "\t}\n"
                        "\treturn JS_NewFloat64(ctx, (double)v);\n",
                        u ? "u" : "", l ? "long" : "short",
                        cast_t, a->property_name, cast_t);
                break;
        }
        case WEBIDL_TYPE_BOOL:
                outputf(outc,
                        "\tbool b;\n"
                        "\tif (dom_%s_get_%s((struct dom_%s *)((node_private_t *)priv)->node, &b) != DOM_NO_ERR) {\n"
                        "\t\treturn JS_UNDEFINED;\n"
                        "\t}\n"
                        "\treturn JS_NewBool(ctx, b);\n",
                        cast_t, a->property_name, cast_t);
                break;
        case WEBIDL_TYPE_USER:
                if (!is_event_handler(a)) {
                        return -1;
                }
                outputf(outc,
                        "\treturn " PFX "_event_handler_get(ctx, (event_target_private_t *)priv, corestring_dom_%s);\n",
                        a->name + 2);
                break;
        default:
                return -1;
        }
        WARN(WARNING_GENERATED, "Generated: getter %s::%s();", e->name, a->name);
        return 0;
}

static int output_generated_setter(struct opctx *outc, struct ir_entry *e,
                                   struct ir_attribute_entry *a)
{
        const char *cast_t = e->class_name;

        if (a->typec != 1) {
                return -1;
        }
        switch (a->typev[0].base) {
        case WEBIDL_TYPE_STRING: {
                bool nullempty = (a->treatnullas != NULL) &&
                        (strcmp(a->treatnullas, "EmptyString") == 0);
                outputf(outc,
                        "\tdom_string *str;\n"
                        "\tif (" PFX "_to_dom_string%s(ctx, val, &str) < 0) {\n"
                        "\t\treturn JS_EXCEPTION;\n"
                        "\t}\n"
                        "\tdom_%s_set_%s((struct dom_%s *)((node_private_t *)priv)->node, str);\n"
                        "\tdom_string_unref(str);\n"
                        "\treturn JS_UNDEFINED;\n",
                        nullempty ? "_null_empty" : "",
                        cast_t, a->property_name, cast_t);
                break;
        }
        case WEBIDL_TYPE_LONG:
        case WEBIDL_TYPE_SHORT: {
                bool u = a->typev[0].modifier == WEBIDL_TYPE_MODIFIER_UNSIGNED;
                bool l = a->typev[0].base == WEBIDL_TYPE_LONG;
                outputf(outc,
                        "\t%s n;\n"
                        "\tif (JS_To%s(ctx, &n, val) < 0) {\n"
                        "\t\treturn JS_EXCEPTION;\n"
                        "\t}\n"
                        "\tdom_%s_set_%s((struct dom_%s *)((node_private_t *)priv)->node, (dom_%s%s)n);\n"
                        "\treturn JS_UNDEFINED;\n",
                        u ? "uint32_t" : "int32_t",
                        u ? "Uint32" : "Int32",
                        cast_t, a->property_name, cast_t,
                        u ? "u" : "", l ? "long" : "short");
                break;
        }
        case WEBIDL_TYPE_BOOL:
                outputf(outc,
                        "\tint b = JS_ToBool(ctx, val);\n"
                        "\tif (b < 0) {\n"
                        "\t\treturn JS_EXCEPTION;\n"
                        "\t}\n"
                        "\tdom_%s_set_%s((struct dom_%s *)((node_private_t *)priv)->node, b != 0);\n"
                        "\treturn JS_UNDEFINED;\n",
                        cast_t, a->property_name, cast_t);
                break;
        case WEBIDL_TYPE_USER:
                if (!is_event_handler(a)) {
                        return -1;
                }
                outputf(outc,
                        "\treturn " PFX "_event_handler_set(ctx, (event_target_private_t *)priv, corestring_dom_%s, val);\n",
                        a->name + 2);
                break;
        default:
                return -1;
        }
        WARN(WARNING_GENERATED, "Generated: setter %s::%s();", e->name, a->name);
        return 0;
}

static bool attribute_has_setter(struct ir_attribute_entry *a)
{
        return (a->modifier != WEBIDL_TYPE_MODIFIER_READONLY) ||
                (a->putforwards != NULL) ||
                (a->replaceable != 0);
}

static void output_getter(struct opctx *outc, struct ir_entry *e,
                          struct ir_attribute_entry *a)
{
        int res = -1;

        outputf(outc,
                "static JSValue " PFX "_%s_%s_get(JSContext *ctx, JSValueConst this_val)\n"
                "{\n",
                e->class_name, a->name);
        output_get_priv(outc, e);
        if (a->getter != NULL) {
                res = output_ccode(outc, a->getter);
                if (res == 0) {
                        res = output_generated_getter(outc, e, a);
                }
        }
        if (res < 0) {
                WARN(WARNING_UNIMPLEMENTED, "Unimplemented: getter %s::%s();",
                     e->name, a->name);
                outputf(outc, "\treturn JS_UNDEFINED;\n");
        }
        outputf(outc, "}\n\n");
}

static void output_setter(struct opctx *outc, struct ir_entry *e,
                          struct ir_attribute_entry *a)
{
        int res = -1;

        outputf(outc,
                "static JSValue " PFX "_%s_%s_set(JSContext *ctx, JSValueConst this_val, JSValueConst val)\n"
                "{\n",
                e->class_name, a->name);

        /* [Replaceable]: an own data property shadows the accessor */
        if (a->replaceable != 0 && a->setter == NULL && a->putforwards == NULL) {
                outputf(outc,
                        "\tif (JS_DefinePropertyValueStr(ctx, this_val, \"%s\", JS_DupValue(ctx, val), JS_PROP_C_W_E) < 0) {\n"
                        "\t\treturn JS_EXCEPTION;\n"
                        "\t}\n"
                        "\treturn JS_UNDEFINED;\n"
                        "}\n\n",
                        a->name);
                return;
        }

        output_get_priv(outc, e);
        if (a->setter != NULL) {
                res = output_ccode(outc, a->setter);
                if (res == 0) {
                        res = output_generated_setter(outc, e, a);
                }
        } else if (a->putforwards != NULL) {
                outputf(outc,
                        "\tJSValue target = " PFX "_%s_%s_get(ctx, this_val);\n"
                        "\tif (JS_IsException(target)) return target;\n"
                        "\tint r = JS_SetPropertyStr(ctx, target, \"%s\", JS_DupValue(ctx, val));\n"
                        "\tJS_FreeValue(ctx, target);\n"
                        "\treturn r < 0 ? JS_EXCEPTION : JS_UNDEFINED;\n",
                        e->class_name, a->name, a->putforwards);
                res = 0;
        }
        if (res < 0) {
                WARN(WARNING_UNIMPLEMENTED, "Unimplemented: setter %s::%s();",
                     e->name, a->name);
                outputf(outc, "\treturn JS_UNDEFINED;\n");
        }
        outputf(outc, "}\n\n");
}

/* ---- prototype tables ---- */

static void output_constant_entries(struct opctx *outc, struct ir_entry *e)
{
        int i;

        for (i = 0; i < e->u.interface.constantc; i++) {
                struct ir_constant_entry *c = e->u.interface.constantv + i;
                int *v = webidl_node_getint(
                        webidl_node_find_type(webidl_node_getnode(c->node),
                                              NULL,
                                              WEBIDL_NODE_TYPE_LITERAL_INT));
                if (v == NULL) {
                        continue;
                }
                outputf(outc,
                        "\tJS_PROP_INT32_DEF(\"%s\", %d, JS_PROP_ENUMERABLE),\n",
                        c->name, *v);
        }
}

static void output_tables(struct opctx *outc, struct ir_entry *e)
{
        int i;

        outputf(outc,
                "const JSCFunctionListEntry " PFX "_%s___proto_funcs[] = {\n",
                e->class_name);
        for (i = 0; i < e->u.interface.operationc; i++) {
                output_operation_entry(outc, e,
                                       e->u.interface.operationv + i, false);
        }
        for (i = 0; i < e->u.interface.attributec; i++) {
                struct ir_attribute_entry *a = e->u.interface.attributev + i;
                outputf(outc,
                        "\tJS_CGETSET_DEF2(\"%s\", " PFX "_%s_%s_get, ",
                        a->name, e->class_name, a->name);
                if (attribute_has_setter(a)) {
                        outputf(outc, PFX "_%s_%s_set", e->class_name, a->name);
                } else {
                        outputf(outc, "NULL");
                }
                outputf(outc, ", JS_PROP_ENUMERABLE | JS_PROP_CONFIGURABLE),\n");
        }
        output_constant_entries(outc, e);
        outputf(outc,
                "};\n"
                "const int " PFX "_%s___proto_funcs_len = sizeof(" PFX "_%s___proto_funcs) / sizeof(" PFX "_%s___proto_funcs[0]);\n\n",
                e->class_name, e->class_name, e->class_name);

        /* interface object: the constants again */
        outputf(outc,
                "const JSCFunctionListEntry " PFX "_%s___ctor_funcs[] = {\n",
                e->class_name);
        for (i = 0; i < e->u.interface.operationc; i++) {
                output_operation_entry(outc, e,
                                       e->u.interface.operationv + i, true);
        }
        output_constant_entries(outc, e);
        outputf(outc,
                "};\n"
                "const int " PFX "_%s___ctor_funcs_len = sizeof(" PFX "_%s___ctor_funcs) / sizeof(" PFX "_%s___ctor_funcs[0]);\n\n",
                e->class_name, e->class_name, e->class_name);
}

static void output_proto_hook(struct opctx *outc, struct ir_entry *e)
{
        struct genbind_node *p = class_method(e, GENBIND_METHOD_TYPE_PROTOTYPE);

        if (p == NULL) {
                return;
        }
        outputf(outc,
                "void " PFX "_%s___proto(JSContext *ctx, JSValueConst proto)\n"
                "{\n\t(void)ctx; (void)proto;\n",
                e->class_name);
        output_ccode(outc, p);
        outputf(outc, "}\n\n");
}

/* ---- one interface ---- */

static int output_interface_file(struct ir *ir, struct ir_entry *e)
{
        struct opctx *outc;
        struct ir_entry *parent;
        int i, res;

        res = output_open(e->filename, &outc);
        if (res != 0) {
                return res;
        }
        parent = ir_inherit_entry(ir, e);

        output_tool_preface(outc);
        output_method_cdata(outc, ir->binding_node, GENBIND_METHOD_TYPE_PREFACE);
        output_method_cdata(outc, e->class, GENBIND_METHOD_TYPE_PREFACE);
        output_tool_prologue(outc);
        output_method_cdata(outc, ir->binding_node, GENBIND_METHOD_TYPE_PROLOGUE);
        output_method_cdata(outc, e->class, GENBIND_METHOD_TYPE_PROLOGUE);
        outputf(outc, "\n");

        res = output_init(outc, e, parent);
        if (res != 0) {
                goto out;
        }
        output_fini(outc, e, parent);
        output_gc_mark(outc, e, parent);
        if (!is_global(e)) {
                output_object_hooks(outc, e);
                output_js_constructor(outc, e);
        }

        for (i = 0; i < e->u.interface.operationc; i++) {
                output_operation(outc, e, e->u.interface.operationv + i);
                output_operation_checked(outc, e, e->u.interface.operationv + i);
        }
        for (i = 0; i < e->u.interface.attributec; i++) {
                struct ir_attribute_entry *a = e->u.interface.attributev + i;
                if (a->property_name == NULL) {
                        a->property_name = gen_idl2c_name(a->name);
                }
                output_getter(outc, e, a);
                if (attribute_has_setter(a)) {
                        output_setter(outc, e, a);
                }
        }
        output_proto_hook(outc, e);
        output_tables(outc, e);

        output_method_cdata(outc, e->class, GENBIND_METHOD_TYPE_EPILOGUE);
        output_method_cdata(outc, ir->binding_node, GENBIND_METHOD_TYPE_EPILOGUE);
        output_method_cdata(outc, e->class, GENBIND_METHOD_TYPE_POSTFACE);
        output_method_cdata(outc, ir->binding_node, GENBIND_METHOD_TYPE_POSTFACE);
out:
        output_close(outc);
        return res;
}

/* ---- shared headers ---- */

static struct opctx *open_header(struct ir *ir, const char *name)
{
        char fname[64];
        struct opctx *hdrc;

        snprintf(fname, sizeof(fname), "%s.h", name);
        if (output_open(fname, &hdrc) != 0) {
                return NULL;
        }
        output_tool_preface(hdrc);
        output_method_cdata(hdrc, ir->binding_node, GENBIND_METHOD_TYPE_PREFACE);
        outputf(hdrc, "\n#ifndef " PFX "_%s_h\n#define " PFX "_%s_h\n\n",
                name, name);
        return hdrc;
}

static void close_header(struct ir *ir, struct opctx *hdrc)
{
        outputf(hdrc, "\n#endif\n");
        output_method_cdata(hdrc, ir->binding_node, GENBIND_METHOD_TYPE_POSTFACE);
        output_close(hdrc);
}

static int output_private_header(struct ir *ir)
{
        struct opctx *privc = open_header(ir, "private");
        int idx;

        if (privc == NULL) {
                return -1;
        }
        for (idx = 0; idx < ir->entryc; idx++) {
                struct ir_entry *e = ir->entries + idx;
                struct ir_entry *parent;
                struct genbind_node *n;

                if (!has_object(e)) {
                        continue;
                }
                outputf(privc, "/* Private data for %s interface */\n"
                        "typedef struct {\n", e->name);
                parent = ir_inherit_entry(ir, e);
                if (parent != NULL) {
                        outputf(privc, "\t%s_private_t parent;\n",
                                parent->class_name);
                }
                FOREACH_PRIVATE(e, n) {
                        outputc(privc, '\t');
                        output_ctype(privc, n, true);
                        outputf(privc, ";\n");
                }
                outputf(privc, "} __attribute__((aligned)) %s_private_t;\n\n",
                        e->class_name);
        }
        close_header(ir, privc);
        return 0;
}

/** interfaces with objects, parents before children */
static int topo_order(struct ir *ir, struct ir_entry ***out)
{
        struct ir_entry **order = calloc(ir->entryc, sizeof(*order));
        bool *done = calloc(ir->entryc, sizeof(bool));
        int n = 0, progress = 1, idx;

        while (progress) {
                progress = 0;
                for (idx = 0; idx < ir->entryc; idx++) {
                        struct ir_entry *e = ir->entries + idx;
                        struct ir_entry *p;
                        if (done[idx] || !has_object(e)) {
                                continue;
                        }
                        p = ir_inherit_entry(ir, e);
                        if (p != NULL && has_object(p) &&
                            !done[p - ir->entries]) {
                                continue;
                        }
                        done[idx] = true;
                        order[n++] = e;
                        progress = 1;
                }
        }
        free(done);
        *out = order;
        return n;
}

static int output_prototype_header(struct ir *ir, struct ir_entry **order, int n)
{
        struct opctx *c = open_header(ir, "prototype");
        int i;

        if (c == NULL) {
                return -1;
        }
        for (i = 0; i < n; i++) {
                struct ir_entry *e = order[i];
                outputf(c, "/* %s */\n", e->name);
                output_init_decl(c, e);
                outputf(c, ";\n");
                outputf(c,
                        "void " PFX "_%s___fini(JSRuntime *rt, %s_private_t *priv);\n"
                        "void " PFX "_%s___mark(JSRuntime *rt, %s_private_t *priv, JS_MarkFunc *mark_func);\n"
                        "extern const JSCFunctionListEntry " PFX "_%s___proto_funcs[];\n"
                        "extern const int " PFX "_%s___proto_funcs_len;\n"
                        "extern const JSCFunctionListEntry " PFX "_%s___ctor_funcs[];\n"
                        "extern const int " PFX "_%s___ctor_funcs_len;\n",
                        e->class_name, e->class_name,
                        e->class_name, e->class_name,
                        e->class_name, e->class_name,
                        e->class_name, e->class_name);
                if (!is_global(e)) {
                        outputf(c,
                                "void " PFX "_%s___finalizer(JSRuntime *rt, JSValueConst val);\n"
                                "void " PFX "_%s___gc_mark(JSRuntime *rt, JSValueConst val, JS_MarkFunc *mark_func);\n"
                                "JSValue " PFX "_%s___new(JSContext *ctx",
                                e->class_name, e->class_name, e->class_name);
                        output_init_params(c, class_method(e, GENBIND_METHOD_TYPE_INIT));
                        outputf(c, ");\n");
                        if (init_is_single_pointer(class_method(e, GENBIND_METHOD_TYPE_INIT))) {
                                outputf(c,
                                        "JSValue " PFX "_%s___new1(JSContext *ctx, void *p);\n",
                                        e->class_name);
                        }
                        if (has_js_ctor(e)) {
                                outputf(c,
                                        "JSValue " PFX "_%s___ctor(JSContext *ctx, JSValueConst new_target, int argc, JSValueConst *argv);\n",
                                        e->class_name);
                        }
                }
                if (class_method(e, GENBIND_METHOD_TYPE_PROTOTYPE) != NULL) {
                        outputf(c,
                                "void " PFX "_%s___proto(JSContext *ctx, JSValueConst proto);\n",
                                e->class_name);
                }
                outputf(c, "\n");
        }
        close_header(ir, c);
        return 0;
}

static int output_binding_header(struct ir *ir, struct ir_entry **order, int n)
{
        struct opctx *c = open_header(ir, "binding");
        int i;

        if (c == NULL) {
                return -1;
        }
        outputf(c, "/* Interfaces, parents before children */\nenum " PFX "_class {\n");
        for (i = 0; i < n; i++) {
                outputf(c, "\t");
                output_class_enum(c, order[i]);
                outputf(c, ",\n");
        }
        outputf(c,
                "\tNSQ_CLASS__COUNT\n"
                "};\n\n"
                "#define NSQ_CLASS_NONE (-1)\n\n"
                "struct " PFX "_class_info {\n"
                "\tconst char *name;\n"
                "\tint parent;\n"
                "\tconst JSCFunctionListEntry *proto_funcs;\n"
                "\tconst int *proto_funcs_len;\n"
                "\tconst JSCFunctionListEntry *ctor_funcs;\n"
                "\tconst int *ctor_funcs_len;\n"
                "\tJSClassFinalizer *finalizer;\n"
                "\tJSClassGCMark *gc_mark;\n"
                "\tvoid (*proto_hook)(JSContext *ctx, JSValueConst proto);\n"
                "\tJSValue (*ctor)(JSContext *ctx, JSValueConst new_target, int argc, JSValueConst *argv);\n"
                "\tJSValue (*new1)(JSContext *ctx, void *p);\n"
                "\tint ctor_length;\n"
                "\tbool global;\n"
                "};\n\n"
                "extern const struct " PFX "_class_info " PFX "_classes[NSQ_CLASS__COUNT];\n"
                "extern JSClassID " PFX "_class_id[NSQ_CLASS__COUNT];\n");
        close_header(ir, c);
        return 0;
}

static int output_binding_src(struct ir *ir, struct ir_entry **order, int n)
{
        struct opctx *c;
        int i;

        if (output_open("binding.c", &c) != 0) {
                return -1;
        }
        output_tool_preface(c);
        output_method_cdata(c, ir->binding_node, GENBIND_METHOD_TYPE_PREFACE);
        output_tool_prologue(c);
        outputf(c,
                "\nJSClassID " PFX "_class_id[NSQ_CLASS__COUNT];\n\n"
                "const struct " PFX "_class_info " PFX "_classes[NSQ_CLASS__COUNT] = {\n");
        for (i = 0; i < n; i++) {
                struct ir_entry *e = order[i];
                struct ir_entry *p = ir_inherit_entry(ir, e);
                const char *cn = e->class_name;

                outputf(c, "\t[");
                output_class_enum(c, e);
                outputf(c, "] = {\n\t\t.name = \"%s\",\n\t\t.parent = ", e->name);
                if (p != NULL && has_object(p)) {
                        output_class_enum(c, p);
                } else {
                        outputf(c, "NSQ_CLASS_NONE");
                }
                outputf(c,
                        ",\n"
                        "\t\t.proto_funcs = " PFX "_%s___proto_funcs,\n"
                        "\t\t.proto_funcs_len = &" PFX "_%s___proto_funcs_len,\n"
                        "\t\t.ctor_funcs = " PFX "_%s___ctor_funcs,\n"
                        "\t\t.ctor_funcs_len = &" PFX "_%s___ctor_funcs_len,\n",
                        cn, cn, cn, cn);
                if (is_global(e)) {
                        outputf(c, "\t\t.global = true,\n");
                } else {
                        outputf(c,
                                "\t\t.finalizer = " PFX "_%s___finalizer,\n"
                                "\t\t.gc_mark = " PFX "_%s___gc_mark,\n",
                                cn, cn);
                        if (has_js_ctor(e)) {
                                outputf(c, "\t\t.ctor = " PFX "_%s___ctor,\n", cn);
                        }
                        if (init_is_single_pointer(class_method(e, GENBIND_METHOD_TYPE_INIT))) {
                                outputf(c, "\t\t.new1 = " PFX "_%s___new1,\n", cn);
                        }
                }
                if (class_method(e, GENBIND_METHOD_TYPE_PROTOTYPE) != NULL) {
                        outputf(c, "\t\t.proto_hook = " PFX "_%s___proto,\n", cn);
                }
                outputf(c, "\t},\n");
        }
        outputf(c, "};\n");
        output_method_cdata(c, ir->binding_node, GENBIND_METHOD_TYPE_POSTFACE);
        output_close(c);
        return 0;
}

static int output_makefile(struct ir *ir, struct ir_entry **order, int n)
{
        FILE *makef = genb_fopen_tmp("Makefile");
        int i;

        (void)ir;
        if (makef == NULL) {
                return -1;
        }
        fprintf(makef, "# qjs libdom makefile fragment\n\nNSGENBIND_SOURCES:=binding.c ");
        for (i = 0; i < n; i++) {
                fprintf(makef, "%s ", order[i]->filename);
        }
        fprintf(makef, "\nNSGENBIND_PREFIX:=%s\n", options->outdirname);
        genb_fclose_tmp(makef, "Makefile");
        return 0;
}

int qjs_libdom_output(struct ir *ir)
{
        struct ir_entry **order;
        int n, i, idx, res;

        for (idx = 0; idx < ir->entryc; idx++) {
                struct ir_entry *e = ir->entries + idx;
                e->class_name = gen_idl2c_name(e->name);
                if (e->class_name != NULL) {
                        size_t l = strlen(e->class_name) + 4;
                        e->filename = malloc(l);
                        snprintf(e->filename, l, "%s.c", e->class_name);
                }
        }

        n = topo_order(ir, &order);

        for (i = 0; i < n; i++) {
                res = output_interface_file(ir, order[i]);
                if (res != 0) {
                        return res;
                }
        }
        if ((res = output_private_header(ir)) != 0) return res;
        if ((res = output_prototype_header(ir, order, n)) != 0) return res;
        if ((res = output_binding_header(ir, order, n)) != 0) return res;
        if ((res = output_binding_src(ir, order, n)) != 0) return res;
        res = output_makefile(ir, order, n);
        free(order);
        return res;
}
