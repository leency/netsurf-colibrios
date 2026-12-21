#!/bin/sh
# Run the JS engine tests against the QuickJS host harness.
#
# The syntax matrix is the case for replacing Duktape: measured against
# hosttools' Duktape 2.7 (duktape.c as shipped in netsurf-all-3.11), every one
# of these is a SyntaxError -- 0 of 11 -- so any site whose scripts are not
# transpiled down to ES5 fails to execute entirely, not partially.
set -eu
cd "$(dirname "$0")"

T=../tests/js
Q=./qjstest.exe
TMP=.jstest.tmp.js

if [ ! -x "$Q" ]; then
	echo "$Q missing -- run ./build-qjstest.sh first." >&2
	exit 1
fi

fail=0

# Run a script through the harness. The harness exits 0 as long as nothing was
# thrown, so a test file that prints its own FAIL lines has to be caught by
# reading the output -- notfn.js sat broken behind a green suite until this
# checked.
run() {
	if ! out=$("$Q" "$@" 2>&1); then
		printf '%s
' "$out"
		fail=$((fail + 1))
		return
	fi
	printf '%s
' "$out"
	case $out in
	*FAIL*) fail=$((fail + 1)) ;;
	esac
}

# syntax <name> <snippet>: does the engine parse it at all?
syntax() {
	printf '%s\n' "$2" > "$TMP"
	if out=$("$Q" -c "$TMP" 2>&1) && [ "$out" = "COMPILE OK" ]; then
		printf '  ok   %s\n' "$1"
	else
		printf '  FAIL %s: %s\n' "$1" "$out"
		fail=$((fail + 1))
	fi
}

echo "ES6+ syntax (Duktape 2.7 fails all of these):"
syntax "arrow function"    'var f = (a, b) => a + b;'
syntax "async/await"       'async function f(){ await 1; }'
syntax "class"             'class A { m(){} }'
syntax "template literal"  'var s = `x${1}y`;'
syntax "let/const"         'let a = 1; const b = 2;'
syntax "destructuring"     'var {a, b} = obj;'
syntax "spread/rest"       'function f(...a){} f(...[1, 2]);'
syntax "default args"      'function f(a = 1){}'
syntax "for..of"           'for (var x of [1, 2]) {}'
syntax "generator"         'function* g(){ yield 1; }'
syntax "optional chaining" 'var x = a?.b;'
rm -f "$TMP"

echo
run "$T/reddit-challenge.js" "$T/reddit-challenge-check.js"

echo
run "$T/notfn.js"

# Inline caches: every cached access must notice the change that makes it
# stale. Twice -- once from source, once through the bytecode round trip
# the browser's disk cache makes, which carries the cache slot numbers.
echo
run "$T/inline-cache.js"
run -b "$T/inline-cache.js"

# polyfill.js is an IIFE that installs nothing inspectable, so the setup has to
# run before it and the assertions after it, in the same script. P is the
# file with its polyfill/*.js sections, as the browser hands them over.
echo
P=.jstest.polyfill.js
node ../tools/polyfillsrc.mjs > "$P"
cat "$T/polyfill-report-pre.js" "$P" "$T/polyfill-report-check.js" > "$TMP"
run "$TMP"
rm -f "$TMP"

# Same trick for the SVG measuring methods: the setup builds the prototype
# chain the C side gives the polyfill (__nsSvgProto), the checks then measure
# fake shapes against their closed forms.
echo
cat "$T/svglen-pre.js" "$P" "$T/svglen-check.js" > "$TMP"
run "$TMP"
rm -f "$TMP" "$P"

# generics.js installs the interface objects; HTMLDocument is the legacy alias
# among them. Same concatenation trick as the polyfill test -- the file sets
# `var NetSurf = (...)()` and the checks drive NetSurf.ceInstall() directly.
echo
G=../netsurf-all-3.11/netsurf/content/handlers/javascript/quickjs/generics.js
cat "$G" "$T/htmldocument-check.js" > "$TMP"
run "$TMP"
rm -f "$TMP"

# The rest of the HTMLDocument surface is native, so it cannot be exercised
# off-guest: these members need libdom and a real html_content. What is
# checkable here is that the binding still declares them -- each one that goes
# missing is a TypeError on a page, and the alias above makes them reachable
# under both names. Kept as a list rather than a comment so a deletion fails
# the suite instead of being noticed by a website.
echo
echo "Document binding: legacy HTMLDocument members:"
D=../netsurf-all-3.11/netsurf/content/handlers/javascript/quickjs/Document.bnd
for m in \
	"getter anchors" "getter applets" \
	"method open" "method close" "method clear" \
	"method captureEvents" "method releaseEvents" \
	"getter designMode" "setter designMode" \
	"getter dir" "setter dir" \
	"getter bgColor" "setter bgColor" \
	"getter fgColor" "setter fgColor" \
	"getter linkColor" "setter linkColor" \
	"getter vlinkColor" "setter vlinkColor" \
	"getter alinkColor" "setter alinkColor" \
	"method write" "method writeln" "getter links" "getter forms" \
	"getter images" "getter cookie" "getter referrer" \
	"getter lastModified" "getter compatMode" "getter body"
do
	kind=${m% *}
	name=${m#* }
	if grep -q "^$kind Document::$name *(" "$D"; then
		printf '  ok   document.%s (%s)\n' "$name" "$kind"
	else
		printf '  FAIL document.%s (%s) is not bound\n' "$name" "$kind"
		fail=$((fail + 1))
	fi
done

echo
if [ "$fail" -eq 0 ]; then
	echo "all JS tests passed"
else
	echo "$fail JS test(s) failed"
	exit 1
fi
