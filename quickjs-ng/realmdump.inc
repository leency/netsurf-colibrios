/* ColibriOS NetSurf: name what is keeping a released realm alive.
 *
 * Included at the END of quickjs.c, so it can see both the internals and the
 * static helpers (JS_AtomGetStrRT, gc_decref, gc_scan).
 *
 * The port releases a document's context at navigation, yet the realm never
 * dies: after JS_FreeContext the refcount was still 275910 and the runtime's
 * realm count grew 3 -> 6 -> 7 across two loads (JSREALM lines, 2026-08-16).
 * Three candidate holders were ruled out on the host with realmleak2.c -- a
 * function parked on another realm's global, one held in a C variable, and a
 * global `let` binding -- while an undrained promise job DOES leak (it is
 * dropped now, and that did not fix the device).
 *
 * The cycle collector keeps exactly those objects that still have a reference
 * from OUTSIDE the heap once every internal one is discounted -- i.e. from C.
 * So walking the GC list and reporting which objects of the dead realm are
 * still there, and which of those are externally referenced, says which
 * C-side holder to go and find. Every compiled function and every C function
 * object carries its realm (b->realm / u.cfunc.realm), which is what makes
 * them attributable to a document at all.
 */

/* The script a surviving bytecode came from, into a caller buffer. */
static void js_realm_bc_name(JSRuntime *rt, JSFunctionBytecode *b,
                             char *out, size_t outsz)
{
    char fbuf[96];
    char nbuf[64];

    fbuf[0] = 0;
    nbuf[0] = 0;
    JS_AtomGetStrRT(rt, fbuf, sizeof(fbuf), b->filename);
    JS_AtomGetStrRT(rt, nbuf, sizeof(nbuf), b->func_name);
    snprintf(out, outsz, "%.60s:%d %.30s", fbuf, b->line_num, nbuf);
}

/* ---- who reaches a dead realm ------------------------------------------
 *
 * A released context whose count after gc_decref is 0 has no holder outside
 * the heap, yet it survives collection after collection (2026-09-06: four
 * such contexts on the list at once, every one ext-rc=0). The collector is
 * right to keep it: it is reachable from something that IS held from
 * outside, through a chain the survivor census cannot show because every
 * link in it has a perfectly internal refcount. This walks that chain.
 *
 * Runs AFTER gc_scan has put the counts back: a breadth-first search from
 * the externally held objects (collected during the census), over the same
 * child edges mark_children uses, with a parent index per visited object so
 * the path can be printed back from the target. Visited set is an open
 * addressing table on the header pointer. Budgeted by the caller. */
struct rp_ent {
    JSGCObjectHeader *p;
    int parent;
};

static struct {
    struct rp_ent *ents;
    int n, cap;
    JSGCObjectHeader **ht;
    size_t hmask;
    int cur;            /* index of the node whose children are being read */
    int found;          /* index of the target once reached */
    JSGCObjectHeader *target;
} rp;

static int rp_lookup(JSGCObjectHeader *p, int insert)
{
    size_t h = ((uintptr_t) p >> 4) & rp.hmask;

    while (rp.ht[h] != NULL) {
        if (rp.ht[h] == p)
            return 1;
        h = (h + 1) & rp.hmask;
    }
    if (insert)
        rp.ht[h] = p;
    return 0;
}

static void rp_child(JSRuntime *rt, JSGCObjectHeader *child)
{
    (void) rt;
    if (rp.found >= 0 || rp.n >= rp.cap)
        return;
    if (rp_lookup(child, 1))
        return;
    rp.ents[rp.n].p = child;
    rp.ents[rp.n].parent = rp.cur;
    if (child == rp.target)
        rp.found = rp.n;
    rp.n++;
}

static void rp_describe(JSRuntime *rt, JSGCObjectHeader *p, char *out,
                        size_t outsz)
{
    char nm[110];

    switch (JS_GC_TYPE(p)) {
    case JS_GC_OBJ_TYPE_JS_OBJECT: {
        JSObject *o = (JSObject *) p;
        char cbuf[48];

        cbuf[0] = 0;
        if (rt->class_array != NULL && o->class_id < rt->class_count)
            JS_AtomGetStrRT(rt, cbuf, sizeof(cbuf),
                            rt->class_array[o->class_id].class_name);
        if (o->class_id == JS_CLASS_BYTECODE_FUNCTION &&
            o->u.func.function_bytecode != NULL) {
            js_realm_bc_name(rt, o->u.func.function_bytecode, nm, sizeof(nm));
            snprintf(out, outsz, "fn %s", nm);
        } else if (o->class_id == JS_CLASS_C_FUNCTION) {
            /* Whose Function.prototype this is, if anyone's. */
            struct list_head *cl;
            void *fp_of = NULL;

            list_for_each(cl, &rt->context_list) {
                JSContext *c = list_entry(cl, JSContext, link);

                if (JS_VALUE_GET_TAG(c->function_proto) == JS_TAG_OBJECT &&
                    JS_VALUE_GET_OBJ(c->function_proto) == o)
                    fp_of = c;
            }
            snprintf(out, outsz, "cfn %p realm=%p fproto-of=%p "
                     "own-proto=%p",
                     (void *) (uintptr_t) o->u.cfunc.c_function.generic,
                     (void *) o->u.cfunc.realm, fp_of,
                     (void *) o->shape->proto);
        } else {
            /* First few own property names: the object's shape says
               what it is far better than its class does. */
            JSShape *sh = o->shape;
            JSShapeProperty *prs = get_shape_prop(sh);
            int i, at;
            char keys[120];

            keys[0] = 0;
            at = 0;
            for (i = 0; i < sh->prop_count && i < 6; i++, prs++) {
                char k[40];

                if (prs->atom == JS_ATOM_NULL)
                    continue;
                k[0] = 0;
                JS_AtomGetStrRT(rt, k, sizeof(k), prs->atom);
                at += snprintf(keys + at, sizeof(keys) - at, "%s%.24s",
                               at ? "," : "", k);
                if ((size_t) at >= sizeof(keys) - 1)
                    break;
            }
            snprintf(out, outsz, "obj %.30s{%s} props=%d", cbuf, keys,
                     (int) sh->prop_count);
        }
        break;
    }
    case JS_GC_OBJ_TYPE_FUNCTION_BYTECODE:
        js_realm_bc_name(rt, (JSFunctionBytecode *) p, nm, sizeof(nm));
        snprintf(out, outsz, "bc %s", nm);
        break;
    case JS_GC_OBJ_TYPE_SHAPE:
        snprintf(out, outsz, "shape proto=%p",
                 (void *) ((JSShape *) p)->proto);
        break;
    case JS_GC_OBJ_TYPE_VAR_REF:
        snprintf(out, outsz, "var_ref");
        break;
    case JS_GC_OBJ_TYPE_ASYNC_FUNCTION:
        snprintf(out, outsz, "async_function");
        break;
    case JS_GC_OBJ_TYPE_JS_CONTEXT:
        snprintf(out, outsz, "ctx %p", (void *) p);
        break;
    default:
        snprintf(out, outsz, "type %d", (int) JS_GC_TYPE(p));
        break;
    }
}

/* Largest GC heap this walk will index. 200k objects costs a 2 MB hash
 * table and 1.6 MB of entries; ten times that is a browser whose heap is
 * already the problem, and spending tens of megabytes to describe it is
 * how the diagnostic turns a tight heap into a page fault. */
#define JS_REALM_PATH_MAX_OBJS 200000u

static void js_realm_path(JSRuntime *rt, JSGCObjectHeader **roots, int nroots,
                          JSGCObjectHeader *target, void (*emit)(const char *))
{
    struct list_head *el;
    size_t count = 0, hsz;
    char line[260], d[200];
    int i, head;

    list_for_each(el, &rt->gc_obj_list)
        count++;

    /* A diagnostic may not be the thing that kills the browser. Both
     * tables below are sized from the whole GC heap: a runtime carrying
     * millions of objects asked for a 64 MB hash table, was handed a
     * pointer for it by a heap with 4 KB actually free, and page-faulted
     * on the first probe into it (2026-09-09: exc=14 in rp_child, from
     * the walk that runs when a released realm survives). Above the cap
     * the question goes unanswered instead, which is what "out of
     * memory" already meant here. */
    if (count > JS_REALM_PATH_MAX_OBJS) {
        snprintf(line, sizeof(line),
                 "JSPATH skipped: %u GC objects over the %u cap\n",
                 (unsigned) count, (unsigned) JS_REALM_PATH_MAX_OBJS);
        emit(line);
        return;
    }

    hsz = 16;
    while (hsz < count * 2 + 16)
        hsz <<= 1;

    memset(&rp, 0, sizeof(rp));
    rp.cap = (int) count + 16;
    rp.ents = malloc(sizeof(*rp.ents) * (size_t) rp.cap);
    rp.ht = calloc(hsz, sizeof(*rp.ht));
    if (rp.ents == NULL || rp.ht == NULL) {
        free(rp.ents);
        free(rp.ht);
        emit("JSPATH out of memory\n");
        return;
    }
    rp.hmask = hsz - 1;
    rp.found = -1;
    rp.target = target;

    for (i = 0; i < nroots && rp.n < rp.cap; i++) {
        if (rp_lookup(roots[i], 1))
            continue;
        rp.ents[rp.n].p = roots[i];
        rp.ents[rp.n].parent = -1;
        if (roots[i] == target)
            rp.found = rp.n;
        rp.n++;
    }

    for (head = 0; head < rp.n && rp.found < 0; head++) {
        rp.cur = head;
        mark_children(rt, rp.ents[head].p, rp_child);
    }

    if (rp.found < 0) {
        snprintf(line, sizeof(line),
                 "JSPATH target %p not reachable from %d roots "
                 "(visited %d of %u)\n",
                 (void *) target, nroots, rp.n, (unsigned) count);
        emit(line);
    } else {
        int depth = 0, at = rp.found;

        for (at = rp.found; at >= 0; at = rp.ents[at].parent)
            depth++;
        snprintf(line, sizeof(line), "JSPATH target %p depth=%d "
                 "(root first)\n", (void *) target, depth);
        emit(line);
        /* Print root -> target: collect the indices, then walk back. */
        {
            int *chain = malloc(sizeof(int) * (size_t) depth);
            int k = depth;

            if (chain != NULL) {
                for (at = rp.found; at >= 0; at = rp.ents[at].parent)
                    chain[--k] = at;
                for (k = 0; k < depth && k < 40; k++) {
                    JSGCObjectHeader *p = rp.ents[chain[k]].p;

                    rp_describe(rt, p, d, sizeof(d));
                    snprintf(line, sizeof(line), "JSPATH  %2d %p rc=%u %s\n",
                             k, (void *) p, (unsigned) JS_REF_COUNT(p), d);
                    emit(line);
                }
                free(chain);
            }
        }
    }

    free(rp.ents);
    free(rp.ht);
}

void JS_DumpRealmSurvivors(JSRuntime *rt, JSContext *ctx,
                           void (*emit)(const char *))
{
    struct list_head *el;
    char line[220];
    unsigned counts[256];       /* surviving objects by class_id */
    unsigned bc_alive = 0, bc_ext = 0, obj_alive = 0, obj_ext = 0;
    char first_bc[110];
    char first_ext_bc[110];
    /* The first few held objects by identity, named after the scan: a
       class count says WHAT kind of holder to look for, the function's
       source position says WHICH one. */
    JSObject *held[8];
    unsigned nheld = 0;
    /* Every externally held GC object, for the path walk below. */
    static JSGCObjectHeader *roots[4096];
    int nroots = 0;
    JSGCObjectHeader *target = NULL;
    int i;

    if (rt == NULL || ctx == NULL || emit == NULL)
        return;

    memset(counts, 0, sizeof(counts));
    first_bc[0] = 0;
    first_ext_bc[0] = 0;

    /* The view the collector reasons from: after gc_decref a nonzero count
       means "still referenced from outside the heap". */
    list_for_each(el, &rt->gc_obj_list) {
        JSGCObjectHeader *p = list_entry(el, JSGCObjectHeader, link);
        JS_GC_MARK(p) = 0;
    }
    gc_decref(rt);

    list_for_each(el, &rt->gc_obj_list) {
        JSGCObjectHeader *p = list_entry(el, JSGCObjectHeader, link);

        /* Everything the embedder still holds, whatever its realm: the
           realm filter this started with was wrong -- a leaked realm is
           reached THROUGH a held object's scope, and that object is very
           often not a function at all. What C holds is the question. */
        if (JS_REF_COUNT(p) == 0)
            continue;
        if (nroots < (int) countof(roots))
            roots[nroots++] = p;

        if (JS_GC_TYPE(p) == JS_GC_OBJ_TYPE_FUNCTION_BYTECODE) {
            JSFunctionBytecode *b = (JSFunctionBytecode *)p;

            bc_ext++;
            if (b->realm == ctx)
                bc_alive++;
            if (first_ext_bc[0] == 0)
                js_realm_bc_name(rt, b, first_ext_bc, sizeof(first_ext_bc));
            else if (b->realm == ctx && first_bc[0] == 0)
                js_realm_bc_name(rt, b, first_bc, sizeof(first_bc));
        } else if (JS_GC_TYPE(p) == JS_GC_OBJ_TYPE_JS_OBJECT) {
            JSObject *o = (JSObject *)p;

            obj_ext++;
            if (o->class_id < 256)
                counts[o->class_id]++;
            if (nheld < countof(held))
                held[nheld++] = o;
            if (o->class_id == JS_CLASS_BYTECODE_FUNCTION &&
                o->u.func.function_bytecode != NULL &&
                o->u.func.function_bytecode->realm == ctx)
                obj_alive++;
        }
    }

    /* The contexts themselves, and the GC objects the walk above does not
       classify. A context whose count after decref is above the one
       reference the embedder is about to drop is held from C directly;
       a released one (rc 0 here) that is still on the list at all should
       have died in the previous collection -- and if every count reads 0
       while the list keeps growing, the holder is not a refcount at all. */
    {
        unsigned n_shape = 0, n_varref = 0, n_async = 0, n_other = 0;
        int nctx = 0;

        list_for_each(el, &rt->gc_obj_list) {
            JSGCObjectHeader *p = list_entry(el, JSGCObjectHeader, link);

            if (JS_REF_COUNT(p) == 0)
                continue;
            switch (JS_GC_TYPE(p)) {
            case JS_GC_OBJ_TYPE_JS_OBJECT:
            case JS_GC_OBJ_TYPE_FUNCTION_BYTECODE:
                break;
            case JS_GC_OBJ_TYPE_SHAPE: n_shape++; break;
            case JS_GC_OBJ_TYPE_VAR_REF: n_varref++; break;
            case JS_GC_OBJ_TYPE_ASYNC_FUNCTION: n_async++; break;
            default: n_other++; break;
            }
        }
        snprintf(line, sizeof(line),
                 "JSSURV ext-held other: shapes=%u varrefs=%u async=%u "
                 "misc=%u\n", n_shape, n_varref, n_async, n_other);
        emit(line);

        list_for_each(el, &rt->context_list) {
            JSContext *c = list_entry(el, JSContext, link);

            if (nctx++ >= 12)
                break;
            if (c != ctx && JS_REF_COUNT(&c->header) == 0 && target == NULL)
                target = &c->header;
            snprintf(line, sizeof(line),
                     "JSSURV ctx %p ext-rc=%u%s modules=%d\n",
                     (void *) c, (unsigned) JS_REF_COUNT(&c->header),
                     c == ctx ? " (dying)" : "",
                     (int) !list_empty(&c->loaded_modules));
            emit(line);
        }
    }

    /* Put the counts back: gc_scan restores everything that survives,
       exactly as a real collection would. */
    gc_scan(rt);

    /* And with the counts whole again, name the chain that keeps the
       oldest released-but-alive realm reachable. */
    {
        static int pbudget = 3;

        if (target != NULL && pbudget > 0) {
            pbudget--;
            js_realm_path(rt, roots, nroots, target, emit);
        }
    }

    snprintf(line, sizeof(line),
             "JSSURV held-by-C: bytecode=%u (this realm %u) objects=%u "
             "(funcs of this realm %u)\n",
             bc_ext, bc_alive, obj_ext, obj_alive);
    emit(line);
    if (first_ext_bc[0] != 0) {
        snprintf(line, sizeof(line), "JSSURV bc-first      %s\n",
                 first_ext_bc);
        emit(line);
    }
    if (first_bc[0] != 0) {
        snprintf(line, sizeof(line), "JSSURV bc-this-realm %s\n", first_bc);
        emit(line);
    }
    for (i = 0; i < (int) nheld; i++) {
        JSObject *o = held[i];
        char nm[110];

        nm[0] = 0;
        if (o->class_id == JS_CLASS_BYTECODE_FUNCTION &&
            o->u.func.function_bytecode != NULL) {
            JSFunctionBytecode *b = o->u.func.function_bytecode;

            js_realm_bc_name(rt, b, nm, sizeof(nm));
            snprintf(line, sizeof(line),
                     "JSSURV held #%d bytecode-fn rc=%u realm=%p%s %s\n",
                     i, (unsigned) JS_REF_COUNT(&o->header), (void *) b->realm,
                     b->realm == ctx ? "(dying)" : "", nm);
        } else if (o->class_id == JS_CLASS_C_FUNCTION) {
            snprintf(line, sizeof(line),
                     "JSSURV held #%d c-fn rc=%u realm=%p%s fn=%p\n",
                     i, (unsigned) JS_REF_COUNT(&o->header),
                     (void *) o->u.cfunc.realm,
                     o->u.cfunc.realm == ctx ? "(dying)" : "",
                     (void *) (uintptr_t) o->u.cfunc.c_function.generic);
        } else {
            char cbuf[48];

            cbuf[0] = 0;
            if (rt->class_array != NULL && o->class_id < rt->class_count)
                JS_AtomGetStrRT(rt, cbuf, sizeof(cbuf),
                                rt->class_array[o->class_id].class_name);
            snprintf(line, sizeof(line),
                     "JSSURV held #%d %.40s rc=%u\n",
                     i, cbuf, (unsigned) JS_REF_COUNT(&o->header));
        }
        emit(line);
    }
    for (i = 0; i < 256; i++) {
        char cbuf[48];

        if (counts[i] == 0)
            continue;
        cbuf[0] = 0;
        if (rt->class_array != NULL && i < rt->class_count)
            JS_AtomGetStrRT(rt, cbuf, sizeof(cbuf),
                            rt->class_array[i].class_name);
        snprintf(line, sizeof(line), "JSSURV class %.40s n=%u\n",
                 cbuf, counts[i]);
        emit(line);
    }
}
