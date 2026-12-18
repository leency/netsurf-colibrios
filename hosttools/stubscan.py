#!/usr/bin/env python3
"""Find JS bindings that exist but do nothing.

nsgenbind emits one C function per IDL attribute/operation whether or not the
.bnd file supplies an implementation.  When it does not, the generated function
is boilerplate followed by a bare `return 0;` -- so the property IS defined on
the prototype, `'foo' in obj` is true, and reading it yields `undefined`.  That
is worse than a missing property: feature detection passes and the failure
surfaces one step later, in the caller.

Detection needs two things to agree, because either alone lies.  nsgenbind
wraps .bnd-supplied code in a `#line N "Foo.bnd"` marker, so a body without one
had no implementation written for it -- but nsgenbind also generates real code
from the IDL itself for a few constructs (`[PutForwards]` is the common one),
and that carries no marker while doing actual work.  So a function counts as a
stub only when it has no marker AND nothing survives stripping the boilerplate
except `return 0;`.

Usage (from the repo root, after a build):

    python hosttools/stubscan.py                 # live stubs, grouped
    python hosttools/stubscan.py --all           # include unreachable ifaces
    python hosttools/stubscan.py --iface Element # filter
    python hosttools/stubscan.py --json          # machine readable
    python hosttools/stubscan.py --orphans       # .bnd code nsgenbind dropped

Exit status is 0 always; this is a report, not a gate.
"""

import argparse
import json
import os
import re
import sys

DEFAULT_BUILD = os.path.join(
    "netsurf-all-3.11", "netsurf", "build", "windows-kolibrios", "duktape")
POLYFILLS = [
    os.path.join("netsurf-all-3.11", "netsurf", "content", "handlers",
                 "javascript", "duktape", "polyfill.js"),
    os.path.join("netsurf-all-3.11", "netsurf", "content", "handlers",
                 "javascript", "duktape", "generics.js"),
]

# A generated function: everything from the signature to the closing brace that
# sits in column 0.  Bodies never contain a column-0 '}' of their own.
FUNC_RE = re.compile(
    r"^static duk_ret_t (dukky_\w+)\(duk_context \*ctx\)\n\{\n(.*?)\n\}$",
    re.S | re.M)
BND_LINE_RE = re.compile(r'^#line \d+ "[^"]+\.bnd"', re.M)

# nsgenbind emits a generated function in a fixed order: argument
# marshalling, then per-argument type coercion, then the private-data fetch,
# and only then the implementation.  Cutting at the last prelude present
# leaves exactly the implementation, which makes "does this do anything" a
# question about what remains -- rather than about matching every prelude
# shape, and the coercion block is one `if` per argument, which no single
# regex strips reliably.
PRIV_TAIL_RE = re.compile(r"duk_pop_2\(ctx\);\s*"
                          r"(?:if \(priv == NULL\) \{[^}]*\}\s*)?")
TYPECHECK_RE = re.compile(
    r"/\* check types of passed arguments are correct \*/")
COMMENT_RE = re.compile(r"/\*.*?\*/", re.S)
LINE_RE = re.compile(r"^#line .*$", re.M)


def is_stub(body):
    """True when the generated function does nothing at all.

    Two things have to agree, because either alone lies.  A body with no
    `#line "Foo.bnd"` marker had no implementation written for it in a .bnd
    -- but nsgenbind also generates working code straight from the IDL for a
    few constructs, `[PutForwards]` being the common one, and that carries no
    marker.  So also require that nothing survives the preludes.
    """
    if BND_LINE_RE.search(body):
        return False

    tail = body
    last = None
    for last in PRIV_TAIL_RE.finditer(body):
        pass
    if last is not None:
        tail = body[last.end():]
    else:
        m = TYPECHECK_RE.search(body)
        if m is not None:
            tail = body[m.end():]

    tail = LINE_RE.sub("", COMMENT_RE.sub("", tail))
    tail = " ".join(tail.split())
    return tail in ("", "return 0;")

PROTO_RE = re.compile(
    r"dukky_create_prototype\(ctx,\s*dukky_(\w+?)___proto\s*,[^,]+,\s*\"(\w+)\"\)")

# How a property gets registered, so we can recover the real JS name and tell
# getters from setters from methods.  These sit in the ___proto function.
REG_GET_RE = re.compile(
    r'duk_push_string\(ctx, "([^"]+)"\);\n'
    r'\tduk_push_c_function\(ctx, (dukky_\w+?)_getter, 0\);'
    r'(?:\n\tduk_push_c_function\(ctx, (dukky_\w+?)_setter, 1\);)?')
REG_METH_RE = re.compile(
    r'duk_push_string\(ctx, "([^"]+)"\);\n'
    r'\tduk_push_c_function\(ctx, (dukky_\w+?), (?:DUK_VARARGS|\d+)\);')

# Property names the polyfill layer defines for real, so a dead C stub may be
# harmless.  Matches Foo.prototype.bar = / defineProperty(x, 'bar' / 'bar': {get
POLY_DEFS = [
    re.compile(r"\.prototype\.(\w+)\s*="),
    re.compile(r"defineProperty\([^,]+,\s*['\"](\w+)['\"]"),
    re.compile(r"^\s*(\w+)\s*:\s*\{\s*(?:get|value)\b", re.M),
    re.compile(r"\b(?:global|globalThis|window|self|document)\.(\w+)\s*="),
    # polyfill.js routes almost everything through two helpers of its own
    re.compile(r"\bdefOn\([^,]+,\s*['\"](\w+)['\"]"),
    re.compile(r"\bdef\(\s*['\"](\w+)['\"]"),
]

# Interfaces nsgenbind builds from the bundled IDL whose stubs no page can
# reach.  Two different reasons live in this one list, and the second is the
# subtle one:
#
#   * nothing exposes them at all -- no constructor, no prototype
#     registration reachable from content (the worker family, keygen,
#     application_cache, canvas_proxy, external, menu_item);
#   * the prototype IS reachable, but only as the borrowed prototype of a
#     hand-built stand-in object -- navigator.plugins, window.toolbar, a
#     media element's track lists (see dukky_set_iface_prototype).  Those
#     objects carry every member of the interface as an OWN property, so
#     each stub on the prototype is shadowed and never read.  That is a
#     property of the .bnd code, not of this scanner, so it is guarded by
#     tests/jsstubs.html: noStubFallthrough() there fails the moment a
#     member stops being shadowed and starts answering from a stub.
DEAD_PREFIXES = (
    "worker", "shared_worker", "dedicated_worker", "service_worker",
    "application_cache", "plugin", "mime_type", "audio_track", "video_track",
    "text_track", "media_controller", "track_event", "keygen",
    "canvas_proxy", "image_bitmap", "autocomplete_error_event",
    "bar_prop", "external", "command", "menu_item",
)


# Properties that exist only because the bundled WebIDL predates their
# removal, suppressed here so the default report stays about things a page
# can touch.  --all shows them anyway.
#
# Retired 2026-08-28 and deliberately left empty.  Suppressing a name is a
# blunt instrument: it hides that name on EVERY interface, so `compact` in
# this list would have gone on hiding a regression in <ul>/<ol>/<dl>/<menu>
# long after those were implemented for real.  The 37 names it used to carry
# were deleted from the WebIDL instead (Chrome has none of them), which is
# both quieter and checkable -- tests/jsstubs.html asserts each one is
# genuinely ABSENT rather than present-and-undefined.  The four that were
# left over all sit on interfaces dukky.c withholds from the global, so the
# reachability rule already covers them.
#
# Add a name back only for a property that must stay in the IDL, is stubbed
# on purpose, and sits on an interface a page CAN reach; say which one.
DEAD_PROPS = frozenset()


# polyfill.js replaces some globals outright (`def('Range', RangeCtor)`),
# at which point the generated C prototype for that interface is unreachable
# and its stubs cannot be hit.  Detected rather than listed, so the two stay
# in step.
IFACE_REPLACED_RE = re.compile(r"^\s*def\('([A-Z]\w+)'", re.M)


def load_replaced_ifaces(root):
    names = set()
    for rel in POLYFILLS:
        try:
            src = open(os.path.join(root, rel), encoding="utf8",
                       errors="replace").read()
        except OSError:
            continue
        names.update(IFACE_REPLACED_RE.findall(src))
    return names


# dukky.c withholds some interface objects from the global entirely
# (dukky_unimplemented_interfaces): `typeof EventSource` is "undefined" and a
# page cannot construct one, so a stub on such an interface is unreachable.
# Parsed from the source rather than listed, so the two stay in step.
HIDDEN_LIST_RE = re.compile(
    r"dukky_unimplemented_interfaces\[\]\s*=\s*\{(.*?)\};", re.S)
HIDDEN_NAME_RE = re.compile(r'"(\w+)"')


def load_hidden_ifaces(root):
    path = os.path.join(root, "netsurf-all-3.11", "netsurf", "content",
                        "handlers", "javascript", "duktape", "dukky.c")
    try:
        src = open(path, encoding="utf8", errors="replace").read()
    except OSError:
        return set()
    m = HIDDEN_LIST_RE.search(src)
    if m is None:
        return set()
    return set(HIDDEN_NAME_RE.findall(m.group(1)))


# Interfaces nothing ever constructs: the feature works, but its answer is a
# plain object (or a different class), so the generated prototype and its
# stubs are unreachable.  Hand-listed because reachability is a whole-program
# property the scanner cannot see; each entry says where the real answer
# comes from, so a wrong entry is easy to challenge.
NEVER_CONSTRUCTED = {
    "TextMetrics": "measureText() returns a plain object",
    "StyleSheet": "sheets are CSSStyleSheet, which restates every member",
    "StyleSheetList": "document.styleSheets is a plain array",
    "RadioNodeList": "form.elements named access predates it here",
    "MediaList": "sheet.media is a plain mediaText-carrying object",
    "CSSMarginRule": "margin rules live inside @page; the top-level scan"
                     " never vends one",
    "ValidityState": "input.validity is a plain object (also hidden)",
    "MessageEvent": "polyfill class replaced it",
    "StorageEvent": "polyfill class replaced it",
    "ErrorEvent": "polyfill class replaced it",
    "CloseEvent": "polyfill class replaced it",
    "CanvasGradient": "createLinearGradient returns a plain object wearing"
                      " this prototype; every member is its own",
    "CanvasPattern": "createPattern returns a plain object wearing this"
                     " prototype; every member is its own",
    "EventListener": "callback interface; scripts pass functions",
}


def load_polyfill_names(root):
    names = set()
    for rel in POLYFILLS:
        path = os.path.join(root, rel)
        try:
            src = open(path, encoding="utf8", errors="replace").read()
        except OSError:
            continue
        for pat in POLY_DEFS:
            names.update(pat.findall(src))
    return names


def scan_file(path):
    """Return {c_function_name: is_stub} plus the raw source."""
    src = open(path, encoding="utf8", errors="replace").read()
    stubs = {}
    for name, body in FUNC_RE.findall(src):
        stubs[name] = is_stub(body)
    return stubs, src


def registrations(src):
    """Recover (js_name, c_function, kind) triples from the ___proto builder."""
    out = []
    for js, getter, setter in REG_GET_RE.findall(src):
        out.append((js, getter + "_getter", "getter"))
        if setter:
            out.append((js, setter + "_setter", "setter"))
    for js, fn in REG_METH_RE.findall(src):
        if fn.endswith("_getter") or fn.endswith("_setter"):
            continue
        out.append((js, fn, "method"))
    return out


# A getter/setter/method line in a .bnd file.  nsgenbind matches these against
# the IDL by interface and name, and when nothing matches it says NOTHING and
# emits no code -- the implementation is simply dropped.  Two ways to hit it:
# implementing an attribute on the derived interface when the IDL declares it
# on the base, and a stray C function between .bnd constructs, which makes the
# parser swallow the construct after it.
BND_DECL_RE = re.compile(
    r"^(getter|setter|method)\s+(\w+)::(\w+)\s*\(", re.M)


def find_orphans(root, build, live):
    """.bnd implementations that produced no generated code."""
    bnddir = os.path.join(root, "netsurf-all-3.11", "netsurf", "content",
                          "handlers", "javascript", "duktape")
    if not os.path.isdir(bnddir):
        return []

    # Every function nsgenbind actually emitted, by (interface, property).
    emitted = set()
    prefix_of = {}
    for prefix, iface in live.items():
        prefix_of[iface] = prefix
    for fn in os.listdir(build):
        if not fn.endswith(".c"):
            continue
        iface = live.get(fn[:-2])
        if iface is None:
            continue
        src = open(os.path.join(build, fn), encoding="utf8",
                   errors="replace").read()
        for js, cfn, kind in registrations(src):
            emitted.add((iface, js, kind))

    out = []
    for fn in sorted(os.listdir(bnddir)):
        if not fn.endswith(".bnd"):
            continue
        src = open(os.path.join(bnddir, fn), encoding="utf8",
                   errors="replace").read()
        for kind, iface, prop in BND_DECL_RE.findall(src):
            if iface not in prefix_of:
                # Interface the port does not expose at all; the .bnd code
                # is dead for a different and more obvious reason.
                continue
            if (iface, prop, kind) not in emitted:
                out.append((fn, iface, prop, kind))
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--build", default=DEFAULT_BUILD,
                    help="generated duktape build dir (default: %(default)s)")
    ap.add_argument("--root", default=".", help="repo root")
    ap.add_argument("--all", action="store_true",
                    help="include interfaces the port never exposes")
    ap.add_argument("--hide-shadowed", action="store_true",
                    help="drop stubs a polyfill appears to cover (heuristic)")
    ap.add_argument("--iface", help="only interfaces matching this regex")
    ap.add_argument("--prop", help="only properties matching this regex")
    ap.add_argument("--json", action="store_true", help="machine readable")
    ap.add_argument("--orphans", action="store_true",
                    help="list .bnd implementations nsgenbind dropped")
    args = ap.parse_args()

    build = os.path.join(args.root, args.build)
    if not os.path.isdir(build):
        sys.exit("no such build dir: %s (build the port first)" % build)

    binding = os.path.join(build, "binding.c")
    live = {}
    if os.path.exists(binding):
        src = open(binding, encoding="utf8", errors="replace").read()
        live = dict(PROTO_RE.findall(src))  # file prefix -> JS interface name

    if args.orphans:
        orphans = find_orphans(args.root, build, live)
        for fn, iface, prop, kind in orphans:
            print("%-32s %s::%s (%s)" % (fn, iface, prop, kind))
        print("\n%d .bnd implementation(s) produced no code -- nsgenbind "
              "matched them\nagainst no IDL operation and said nothing."
              % len(orphans))
        return

    poly = load_polyfill_names(args.root)
    replaced = load_replaced_ifaces(args.root)
    replaced |= load_hidden_ifaces(args.root)
    replaced |= set(NEVER_CONSTRUCTED)
    iface_re = re.compile(args.iface, re.I) if args.iface else None
    prop_re = re.compile(args.prop, re.I) if args.prop else None

    found = {}
    total = shadowed = unreachable = obsolete = 0

    for fn in sorted(os.listdir(build)):
        if not fn.endswith(".c") or fn in ("binding.c",):
            continue
        prefix = fn[:-2]
        path = os.path.join(build, fn)
        stubs, src = scan_file(path)
        if not stubs:
            continue
        iface = live.get(prefix)
        reachable = iface is not None and not prefix.startswith(DEAD_PREFIXES)
        if iface is None:
            iface = prefix
        if iface in replaced:
            reachable = False
        if iface_re and not iface_re.search(iface):
            continue

        for js, cfn, kind in registrations(src):
            if not stubs.get(cfn, False):
                continue
            if prop_re and not prop_re.search(js):
                continue
            total += 1
            if js in DEAD_PROPS:
                obsolete += 1
                if not args.all:
                    continue
            if not reachable:
                unreachable += 1
                if not args.all:
                    continue
            in_poly = js in poly
            if in_poly:
                shadowed += 1
                if args.hide_shadowed:
                    continue
            found.setdefault(iface, []).append(
                {"property": js, "kind": kind, "function": cfn,
                 "file": fn, "polyfilled": in_poly,
                 "reachable": reachable})

    if args.json:
        json.dump(found, sys.stdout, indent=2, sort_keys=True)
        sys.stdout.write("\n")
    else:
        shown = 0
        for iface in sorted(found):
            entries = sorted(found[iface], key=lambda e: (e["property"], e["kind"]))
            shown += len(entries)
            print("%s  (%d)" % (iface, len(entries)))
            for e in entries:
                flags = []
                if e["polyfilled"]:
                    flags.append("polyfill?")
                if not e["reachable"]:
                    flags.append("unreachable")
                print("    %-28s %-7s%s" % (
                    e["property"], e["kind"],
                    "  [" + ",".join(flags) + "]" if flags else ""))
            print()
        print("%d shown; %d stubs total (%d on unexposed interfaces, "
              "%d from withdrawn specs, %d covered by a polyfill)"
              % (shown, total, unreachable, obsolete, shadowed))
        if not args.all:
            print("re-run with --all to include unexposed interfaces")
        print("[polyfill?] means a JS shim defines the same name -- verify, "
              "the match is by name only")


if __name__ == "__main__":
    main()
