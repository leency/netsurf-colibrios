#!/bin/sh
# decltime.c built with the OPTIMISING host compiler, 32-bit like the device.
#
# The tcc build (build-decltime.sh) is convenient but tcc does no optimisation
# at all, while the device is kos32-gcc -O2. That difference is not neutral
# across a profile: call-heavy code (the hidden-idiom predicates run ten
# cp_memstr_ci() calls per block) is charged full price by tcc and largely
# inlined by gcc, so tcc reports a shape the device does not have. Compare the
# two before trusting either.
set -eu
cd "$(dirname "$0")"
B=../netsurf-all-3.11
GCC=./mingw32/bin/gcc.exe
rm -f decltime-o2.exe
$GCC -O2 -m32 -o decltime-o2.exe -DNDEBUG -D_ALIGNED= -Ishimh \
	-I$B/netsurf -I$B/netsurf/include -I$B/netsurf/content/handlers \
	-I$B/libcss/include -I$B/libwapcaplet/include \
	-Wno-implicit-function-declaration -Wno-int-conversion \
	decltime.c $B/netsurf/content/handlers/css/customprops.c cssregstub.c \
	$B/netsurf/content/handlers/html/gradient.c \
	$B/netsurf/utils/talloc.c 2>&1 | grep -vE 'warning:|note:|^ ' || true
test -f decltime-o2.exe || { echo "decltime-o2.exe FAILED to build" >&2; exit 1; }
echo "built decltime-o2.exe"
