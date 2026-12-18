#!/bin/sh
# Build nsgenbind as a native (host) tool with tcc + win_flex/win_bison.
# NetSurf's own buildsystem refuses tcc (its toolchain probe only knows
# gcc/clang), so we drive the flex/bison generation and the tcc compile by
# hand. Produces hosttools/nsgenbind.exe, used to generate the DOM<->JS
# QuickJS bindings.
set -eu
cd "$(dirname "$0")"
. ./env.sh

# env.sh injects the ColibriOS newlib headers via CPATH so the CROSS compiler
# finds them. nsgenbind is a HOST tool built with tcc and must use tcc's own
# native Windows headers instead, so scrub the cross-target include env.
unset CPATH
unset C_INCLUDE_PATH 2>/dev/null || true

NG="$BUNDLE/nsgenbind"
SRC="$NG/src"
FLEX="$HOSTTOOLS/wfb/win_flex.exe"
BISON="$HOSTTOOLS/wfb/win_bison.exe"
TCC="$HOSTTOOLS/tcc/tcc.exe"
GEN="$NG/gen"
rm -rf "$GEN"; mkdir -p "$GEN"

echo "== bison =="
# The two grammars both use the default yyparse/yylex/yyerror names; the code
# calls them as nsgenbind_parse / webidl_parse, so bison must rename via -p
# (the .y comment explains api.prefix was avoided for bison 2.5/2.6 portability).
# The matching flex %option prefix= already produces nsgenbind_lex / webidl_lex.
"$BISON" -d -p nsgenbind_ -o "$GEN/nsgenbind-parser.c" "$SRC/nsgenbind-parser.y"
"$BISON" -d -p webidl_    -o "$GEN/webidl-parser.c"    "$SRC/webidl-parser.y"

echo "== flex =="
"$FLEX" --header-file="$GEN/nsgenbind-lexer.h" -o "$GEN/nsgenbind-lexer.c" "$SRC/nsgenbind-lexer.l"
"$FLEX" --header-file="$GEN/webidl-lexer.h"    -o "$GEN/webidl-lexer.c"    "$SRC/webidl-lexer.l"

echo "== tcc compile =="
# generated parsers/lexers live in $GEN and #include each other + the src *.h
SRCS="nsgenbind.c nsgenbind-ast.c webidl-ast.c ir.c utils.c output.c \
      duk-libdom.c duk-libdom-common.c duk-libdom-interface.c \
      duk-libdom-dictionary.c duk-libdom-generated.c qjs-libdom.c"
OBJS=""
for f in $SRCS; do OBJS="$OBJS \"$SRC/$f\""; done
GENC="$GEN/nsgenbind-parser.c $GEN/nsgenbind-lexer.c $GEN/webidl-parser.c $GEN/webidl-lexer.c"

eval "\"$TCC\" -o \"$HOSTTOOLS/nsgenbind.exe\" \
  -I\"$HOSTTOOLS/shim\" -I\"$SRC\" -I\"$GEN\" -I\"$NG/include\" \
  -D_BSD_SOURCE -D_DEFAULT_SOURCE -D_POSIX_C_SOURCE=200809L \
  -DYYENABLE_NLS=0 -DYYLTYPE_IS_TRIVIAL=1 -DYYDEBUG=1 -Dsnprintf=nsk_snprintf -Dvsnprintf=nsk_vsnprintf \
  $OBJS $GENC \"$HOSTTOOLS/shim/getopt.c\""

echo ">>> built: $HOSTTOOLS/nsgenbind.exe"
"$HOSTTOOLS/nsgenbind.exe" --help 2>&1 | head -5 || true
