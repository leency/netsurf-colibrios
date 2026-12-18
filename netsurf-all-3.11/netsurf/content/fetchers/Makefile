# Content fetchers sources

S_FETCHERS_YES := data.c resource.c
S_FETCHERS_NO :=
S_FETCHERS_$(NETSURF_USE_CURL) += curl.c

# ColibriOS http:// and https:// fetchers (replace libcurl). Both schemes are
# served by https_kolibri.c: one non-blocking state machine on raw fn-75
# sockets, with the TLS steps skipped for http. The old http.obj-based
# http_kolibri.c is kept in the tree for reference but no longer built -- its
# http_get() blocked the event loop on DNS and connect.
ifeq ($(TARGET),kolibrios)
S_FETCHERS_YES += https_kolibri.c
# DNS wire format for the fetcher's async resolver (HS_RESOLVE). Pure
# byte-buffer functions so hosttools/dnstest.c can test them on the host.
S_FETCHERS_YES += nsk_dns.c
# [proxy] from network.ini: absolute-URI http, CONNECT tunnels for the rest.
S_FETCHERS_YES += nsk_proxy.c
S_FETCHERS_YES += nsk_request.c
S_FETCHERS_YES += kosicon.c
S_FETCHERS_YES += blob.c
S_FETCHERS_YES += nsk_gzip.c
# Content-Encoding: br. Not optional -- some CDNs (rozetka.ua's xl-static)
# answer "br" no matter what Accept-Encoding says. Needs inst/lib/libbrotlidec.a
# from ../../build-brotli.sh. nsk_cenc.c picks between the two decoders.
S_FETCHERS_YES += nsk_brotli.c
S_FETCHERS_YES += nsk_cenc.c
S_FETCHERS_YES += nsk_framing.c
S_FETCHERS_YES += nsk_secfetch.c
S_FETCHERS_YES += nsk_status.c
# multipart/form-data body encoding (file uploads), kept out of the fetcher so
# hosttools/mptest.c can hold its two sizing passes to each other on the host.
S_FETCHERS_YES += nsk_multipart.c
# RFC 6455 WebSocket client, sharing the socket layer and the TLS
# configuration with the HTTPS fetcher (see nsk_sock.h).
S_FETCHERS_YES += nsk_websocket.c
endif

S_FETCHERS := $(addprefix fetchers/,$(S_FETCHERS_YES))

# about fetcher
include content/fetchers/about/Makefile
S_FETCHERS += $(addprefix fetchers/about/,$(S_FETCHER_ABOUT))

# file fetcher
include content/fetchers/file/Makefile
S_FETCHERS += $(addprefix fetchers/file/,$(S_FETCHER_FILE))
