#!/bin/sh
# Build the worker-thread host harness (workertest.c) with mingw-w64 gcc.
# See workertest.c for what it covers. Run ./fetch-mingw.sh first if
# mingw32/ is missing.
set -eu
cd "$(dirname "$0")"

Q=../quickjs-ng
# fdlibm behind the NSK_FD Math wrappers in quickjs.c (e_rem_pio2.c is
# #included by s_sin/s_cos/s_tan)
FD=$(ls "$Q"/fdlibm/*.c | grep -v e_rem_pio2)
NS=../netsurf-all-3.11/netsurf/content/handlers
CC=./mingw32/bin/gcc.exe
GEN=./workertest-gen

mkdir -p "$GEN/quickjs"
python - "$NS/javascript/quickjs/nsk_worker_boot.js" \
	"$GEN/quickjs/nsk_worker_boot.js.inc" <<'PY'
import sys
data = open(sys.argv[1], 'rb').read()
out = ['unsigned char nsk_worker_boot_js[] = {']
for i in range(0, len(data), 12):
    out.append('  ' + ', '.join('0x%02x' % b for b in data[i:i + 12]) + ',')
out.append('};')
out.append('unsigned int nsk_worker_boot_js_len = %d;' % len(data))
open(sys.argv[2], 'w').write('\n'.join(out) + '\n')
PY

$CC -O1 -g -fno-strict-aliasing -I"$Q" -I"$NS" -I"$GEN" -o workertest.exe \
	workertest.c "$Q/quickjs.c" "$Q/libregexp.c" "$Q/libunicode.c" \
	"$Q/dtoa.c" "$Q/nsk_pow.c" $FD

echo "built workertest.exe"
