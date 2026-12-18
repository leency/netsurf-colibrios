#!/bin/sh
# Build tlsprobe.exe: the port's mbedTLS handshake, on the host, with tcc.
set -eu
cd "$(dirname "$0")"

M=/c/Kolibri/git/programs/develop/libraries/kos_mbedtls
TCC=./tcc/tcc.exe
WORK=obj-tlsprobe

mkdir -p "$WORK"

SRC=""
for f in "$M"/library/*.c; do
	case "$(basename "$f")" in
	net_sockets.c|timing.c|havege.c|entropy.c|entropy_poll.c|\
	ctr_drbg.c|certs.c|self_test.c) continue ;;
	esac
	SRC="$SRC $f"
done

$TCC -o tlsprobe.exe \
	-DMBEDTLS_CONFIG_FILE='"tlsprobe_config.h"' \
	-I. -I"$M/include" \
	tlsprobe.c $SRC \
	-lws2_32
echo "built tlsprobe.exe"
