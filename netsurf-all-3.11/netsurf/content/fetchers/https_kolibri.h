#ifndef NETSURF_CONTENT_FETCHERS_HTTPS_KOLIBRI_H
#define NETSURF_CONTENT_FETCHERS_HTTPS_KOLIBRI_H

/* Register the ColibriOS HTTPS scheme fetcher (TLS via mbedTLS over fn-75
   sockets). Call once at startup. */
nserror fetch_https_kolibri_register(void);

/* Register the plain http:// scheme against the same state machine, minus
   TLS. MUST be called after fetch_https_kolibri_register(): the shared fetch
   ring is allocated by that fetcher's initialise(). */
nserror fetch_httpplain_kolibri_register(void);

/* The shared client TLS configuration with ALPN pinned to http/1.1.
 *
 * That is what a WebSocket wants: the opening handshake is an HTTP/1.1
 * Upgrade, and offering h2 would invite a server to negotiate a protocol the
 * upgrade cannot travel over. Returns NULL if TLS could not be initialised.
 * The configuration is shared and read-only once built.
 */
struct mbedtls_ssl_config *nsk_tls_config_h1(void);

/* Opportunistic, bounded, delivery-free drain of the live h2 connections,
 * so downloads keep flowing while a long callback (a script executing, a
 * conversion pass) holds the main loop. Rate-limited internally (~30ms)
 * and a no-op while the fetcher poll is on the stack, so it is safe -- and
 * cheap -- to call from anywhere on the main thread: the QuickJS interrupt
 * tick and the scheduler's between-callbacks gap both do. Nothing is
 * delivered to the core from here; completion is still discovered by the
 * owning fetch's next real poll. */
void nsk_net_drain_maybe(void);

/* Drain totals for the NETIDLE load summary. */
void nsk_net_drain_counters(unsigned int *calls, unsigned long long *bytes);

/* Always-on CPU accounting for the fetcher, printed as the NETCPU line of
 * the load summary. The "Download" phase is a residual, and SCHEDTOP can
 * only say that fetcher_poll ate it -- these buckets say on WHAT. The F12
 * zones cover the same sites but are off in a normal run. */
enum nsk_netcpu_bucket {
	NSK_NETCPU_POLL,	/* one whole fetcher poll pass, outermost */
	NSK_NETCPU_HS,		/* mbedtls_ssl_handshake */
	NSK_NETCPU_RD,		/* socket read + TLS record decrypt */
	NSK_NETCPU_H2,		/* nghttp2 frame processing */
	NSK_NETCPU_GZ,		/* content-encoding inflate */
	NSK_NETCPU_EM,		/* https_emit: response into the core, and
				 * everything the core does inside that call */
	NSK_NETCPU_DRAIN,	/* opportunistic drain (runs OUTSIDE the poll;
				 * its reads/frames are charged here only) */
	/* Inside NSK_NETCPU_EM -- where the emit itself went. */
	NSK_NETCPU_EM_HDR,	/* status/header walk: cookies, FETCH_HEADER */
	NSK_NETCPU_EM_DATA,	/* the FETCH_DATA delivery of the whole body */
	NSK_NETCPU_EM_FIN,	/* FETCH_FINISHED + teardown */
	NSK_NETCPU_COUNT
};

/* Copies the running nanosecond totals out; hs_n counts handshake steps. */
void nsk_netcpu_counters(unsigned long long out[/*NSK_NETCPU_COUNT*/],
			 unsigned int *hs_n);

void nsk_fetch_timing_counters(unsigned int *n, unsigned int *pooled,
	unsigned long *connect, unsigned long *tls, unsigned long *wait,
	unsigned long *body);
void nsk_fetch_timing_reset(void);
void nsk_fetch_traffic_dump(void);
void nsk_fetch_traffic_reset(void);
void nsk_tls_recv_counters(unsigned int *calls, unsigned int *empty,
	unsigned long long *bytes);
void nsk_tls_recv_reset(void);

#endif
