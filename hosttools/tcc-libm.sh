#!/bin/sh
# tcc for the host tests off Windows (run-all.sh's default TCC there): glibc
# keeps the math functions in libm, which tcc does not link unasked, and tcc
# refuses -l together with -c.
for a; do
	[ "$a" = -c ] && exec tcc "$@"
done
exec tcc -lm "$@"
