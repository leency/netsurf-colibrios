#include "utils/nsurl.h"
#include "utils/corestrings.h"
#include "http_kolibri.h"
#include "kolibrios/kolibri_http.h"
#include "kolibrios/kolibri_time.h"
#include "nsk_cenc.h"

#include "content/fetch.h"
#include "utils/useragent.h"
#include "nsk_request.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* Persistent on-disk debug log (frontends/kolibrios/kolibri_debug.c). */
extern void nsk_log(const char *str);

/* Map the ColibriOS system language (fn 26, subfn 5: 1=en 2=fi 3=de 4=ru)
 * to an Accept-Language header value, so plain-HTTP requests advertise the
 * OS language just like the https fetcher does (e.g. kolibrios.org serves
 * /ru instead of /en when the system is set to Russian). */
/* http.obj unconditionally appends its own
 *     "User-Agent: ColibriOS libHTTP/1.1\r\nConnection: <close|keep-alive>"
 * (str_close/str_keep in programs/develop/libraries/http/http.asm) right after
 * the caller's add_header block, and there is no way to switch it off.  Since
 * we also send a User-Agent of our own (the Firefox masquerade in
 * utils/useragent.c, needed so search engines/CDNs hand us plain HTML), the
 * request went out with TWO User-Agent fields.  User-Agent is not a list-valued
 * header, so strict servers reject the duplicate with 400 Bad Request --
 * menuetos.net does exactly that (verified: single UA -> 200, double UA -> 400).
 *
 * Fix without touching the shared system library: end our header block with an
 * unterminated dummy field, so http.obj's UA line is swallowed as that field's
 * *value* instead of starting a second User-Agent header.  The bytes on the
 * wire become:
 *     User-Agent: Mozilla/5.0 ...\r\n
 *     X-Absorbed-UA: User-Agent: ColibriOS libHTTP/1.1\r\n
 *     Connection: close\r\n\r\n
 * i.e. exactly one User-Agent, and Connection is left intact.  This relies on
 * add_header being immediately followed by str_close/str_keep, which holds for
 * both the GET and POST paths in http.asm. */
#define NSK_UA_ABSORB "X-Absorbed-UA: "

/* Per-host request policy (UA with kolibrios.org token, Accept-Language)
 * lives in nsk_request.c -- shared with https_kolibri.c so a rule can never
 * again be patched into one transport and missed in another. */
static void nsk_policy_for_url(nsurl *url, struct nsk_req_policy *pol)
{
  lwc_string *host = (url != NULL) ?
      nsurl_get_component(url, NSURL_HOST) : NULL;

  nsk_request_policy(host != NULL ? lwc_string_data(host) : NULL, pol);
  if (host != NULL)
    lwc_string_unref(host);
}

/* TODO: Make these symbols static as they don't need to be exported. Only the register function needs to be non static */

int global_poll_counter = 0;

char *post_multipart_boundary = "-----------------------------55554652820854685881745586916\r\n";
char *post_type_urlencoded = "application/x-www-form-urlencoded";
char *post_type_multipart = "multipart/form-data; boundary=-----------------------------55554652820854685881745586916";

bool HEADER_DEBUG = false;   /* header dump off: it floods the BOARD buffer */

typedef enum {SEND, RECEIEVE} http_direction;
typedef enum {HTTP_GET, HTTP_POST} http_type;

/* Upload read/send granularity. Small enough to keep peak RSS low on a machine
   with a handful of megabytes free, large enough not to syscall per byte. */
#define NSK_UPLOAD_CHUNK 16384

struct multipart_data_fragment {
  bool is_file;
  char *header_line;
  char *data_or_filename;
  int length_header;
  int length;
  struct multipart_data_fragment *next;
};

/* FIXME: Reorder this struct members logically  */
struct kolibri_fetch {
  struct fetch *fetch_handle;
  struct http_msg *http_handle;
  struct kolibri_fetch *next_kolibri_fetch;
  char *urlenc_data;
  struct multipart_data_fragment *multipart_data;
  int multipart_content_length;
  char *headers;
  http_type fetch_type;
  http_direction transfer_direction; /* Drop this and handle POST and GET in a similar fashion  */
  char *url_string;
  char *location;  /* Only useful when redirected. */
  char *cookie_string;
  char *realm;
  size_t url_length;
  int content_length;
  unsigned int content_transferred;
  bool redirected;
  bool abort;
  bool finished;
  bool data_processed;
  bool transfer_complete;
  bool headers_processed;
  /* Set when fetch_http_kolibri_free() ran while a poll pass was walking
     the ring: the struct must stay walkable (next pointer intact) until
     the next poll entry reaps it. Freeing it immediately left the walker
     on freed memory -> reused by the next http_msg -> garbage counters
     (recv=27MB for a 13KB page) -> page fault. */
  bool dead;
  /* The core asks for this on sub-resources (images, CSS, scripts): only a
     2xx response is usable there, so anything else is an error. On a normal
     page navigation it is false and the body of a 404/403 must be rendered
     like any other page -- that is the server's own error page. */
  bool only_2xx;
  /* Non-2xx response on a page navigation: whether to render its body or
     report an error is decided at completion, once the body size is known. */
  bool non2xx;
  unsigned int non2xx_code;
  /* Backing store for the FETCH_ERROR text, which is a plain const char *
     the core does not copy: "HTTP 403 Forbidden" and friends are built per
     fetch, so they cannot live in a shared/static buffer. */
  char errbuf[256];
  /* Set from the response's Content-Encoding header. When it is anything but
     NSK_CE_NONE, the mid-transfer streaming fast path below is skipped (it
     can only hand out raw, still-compressed bytes) and the whole body is
     decompressed in one shot at HTTP_GOT_ALL_DATA instead. */
  enum nsk_content_encoding content_encoding;
  struct kolibri_fetch *next_dead;
  /* Stall watchdog: last time (centiseconds, ColibriOS fn 26.9) at which
     content_received advanced, plus the value it had then. A started fetch
     that makes no progress for NSK_STALL_CS is errored so one dead
     keep-alive connection can't hang the page (and the throbber) forever. */
  unsigned int last_received;
  unsigned int last_progress_cs;
};

/* Monotonic time in 1/100 s (ColibriOS fn 26.9). Wraps roughly every ~497
   days, which the unsigned subtraction below tolerates. */
static unsigned int nsk_now_cs(void)
{
  unsigned int t;
  __asm__ __volatile__("int $0x40" : "=a"(t) : "a"(26), "b"(9));
  return t;
}

/* Free RAM in KiB (ColibriOS fn 18.16). Only used for diagnostics: when
   http_get_asm() refuses to build a request there is no error code to read,
   so the two candidate causes -- out of memory, or out of sockets/handles --
   have to be told apart from the outside. */
static unsigned int nsk_free_ram_kb(void)
{
  unsigned int kb;
  __asm__ __volatile__("int $0x40" : "=a"(kb) : "a"(18), "b"(16));
  return kb;
}

/* Negative host cache.
 *
 * DNS for http:// happens inside http_get_asm(), so it cannot be cached
 * here -- but its FAILURE can. A dead host costs two blocking DNS timeouts
 * per fetch (the immediate retry below), and a page that references it
 * several times pays that every time: board.kolibrios.org's viewtopic
 * embeds foto.mail.ru images and lost seconds to a host that no longer
 * resolves. After both attempts fail the host is parked for
 * NSK_DEADHOST_TTL_CS and every further GET to it fails instantly.
 *
 * The TTL is deliberately short (one page load, not a browsing session):
 * http_get_asm() returns NULL with no error code, and the double failure
 * can also be a transient local resource shortage on a perfectly live
 * host (see the retry comment below) -- a long park would then blacklist
 * the very site being read. POSTs never consult the cache: they are user
 * actions, and failing a form submit on the strength of a failed image
 * fetch is not acceptable. */
#define NSK_DEADHOST_N      8
#define NSK_DEADHOST_LEN    64
#define NSK_DEADHOST_TTL_CS 3000 /* 30 s */

static struct {
  char host[NSK_DEADHOST_LEN];
  size_t len;                /* 0 = slot empty */
  unsigned int at_cs;
} nsk_deadhost[NSK_DEADHOST_N];
static unsigned int nsk_deadhost_next;

/* scheme://host[:port]/... -> host span; 0 if it cannot be found */
static size_t nsk_url_host(const char *url, const char **host)
{
  const char *p = strstr(url, "://");
  size_t n = 0;

  if (p == NULL)
    return 0;
  p += 3;
  while (p[n] != '\0' && p[n] != '/' && p[n] != ':' &&
         p[n] != '?' && p[n] != '#')
    n++;
  *host = p;
  return n;
}

static bool nsk_deadhost_check(const char *url)
{
  const char *host;
  size_t n = nsk_url_host(url, &host);
  unsigned int now = nsk_now_cs();
  int i;

  if (n == 0 || n >= NSK_DEADHOST_LEN)
    return false;

  for (i = 0; i < NSK_DEADHOST_N; i++) {
    if (nsk_deadhost[i].len == n &&
        memcmp(nsk_deadhost[i].host, host, n) == 0) {
      if (now - nsk_deadhost[i].at_cs < NSK_DEADHOST_TTL_CS)
        return true;
      nsk_deadhost[i].len = 0; /* expired */
      return false;
    }
  }
  return false;
}

static void nsk_deadhost_note(const char *url)
{
  const char *host;
  size_t n = nsk_url_host(url, &host);
  int i;

  if (n == 0 || n >= NSK_DEADHOST_LEN)
    return;

  for (i = 0; i < NSK_DEADHOST_N; i++) {
    if (nsk_deadhost[i].len == n &&
        memcmp(nsk_deadhost[i].host, host, n) == 0) {
      nsk_deadhost[i].at_cs = nsk_now_cs();
      return;
    }
  }
  i = nsk_deadhost_next++ % NSK_DEADHOST_N;
  memcpy(nsk_deadhost[i].host, host, n);
  nsk_deadhost[i].len = n;
  nsk_deadhost[i].at_cs = nsk_now_cs();
}

/* Live entries in the fetch ring, i.e. how many requests are in flight when a
   GET is refused. Reaped ("dead") entries are excluded -- they hold no socket.
   Defined below, once the ring head exists. */
static unsigned int nsk_ring_live(void);

/* Every GET this session, so a failure can be placed in the sequence (the
   suspicion is that it is the Nth concurrent request that gets refused, not a
   particular URL). */
static unsigned int nsk_get_seq;

/* No-progress timeout: 30 s. Long enough never to kill a slow-but-alive
   transfer (http.obj advances content_received per TCP segment), short
   enough to unstick a genuinely dead connection. */
#define NSK_STALL_CS 3000u

/* Hosts recently given the automatic http->https upgrade (see the non2xx
   handling in poll). Consulted so the upgrade fires at most once per host:
   without this, a site whose https side redirects back to http (aspero.pro's
   anti-bot guard) ping-pongs schemes until the core redirect limit aborts
   the navigation. Entries expire so a later manual retry gets one fresh
   upgrade attempt again. */
#define NSK_UPGRADE_SLOTS   8
#define NSK_UPGRADE_HOST_SZ 64
#define NSK_UPGRADE_TTL_CS  1500u   /* 15 s: outlives one redirect chain */
static struct {
  char host[NSK_UPGRADE_HOST_SZ];
  unsigned int when_cs;
} nsk_upgrade_log[NSK_UPGRADE_SLOTS];
static unsigned int nsk_upgrade_next;

/* rest = URL text after "http://". Returns true if this host was already
   upgraded within the TTL; records it otherwise. */
static bool nsk_upgrade_seen(const char *rest)
{
  char host[NSK_UPGRADE_HOST_SZ];
  size_t n = 0;
  unsigned int now = nsk_now_cs();
  int i;

  while (rest[n] != '\0' && rest[n] != '/' && rest[n] != ':' &&
         rest[n] != '?' && n < sizeof(host) - 1) {
    /* hostnames are case-insensitive */
    char c = rest[n];
    host[n] = (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
    n++;
  }
  host[n] = '\0';
  if (n == 0)
    return false;

  for (i = 0; i < NSK_UPGRADE_SLOTS; i++) {
    if (nsk_upgrade_log[i].host[0] != '\0' &&
        strcmp(nsk_upgrade_log[i].host, host) == 0 &&
        (now - nsk_upgrade_log[i].when_cs) < NSK_UPGRADE_TTL_CS)
      return true;
  }

  strcpy(nsk_upgrade_log[nsk_upgrade_next].host, host);
  nsk_upgrade_log[nsk_upgrade_next].when_cs = now;
  nsk_upgrade_next = (nsk_upgrade_next + 1) % NSK_UPGRADE_SLOTS;
  return false;
}

/* Body bytes actually present AND decoded in http.obj's buffer right now.

   content_received must NOT be used for pointer arithmetic mid-transfer:
   for chunked responses http.obj's running counter re-adds the whole
   buffer tail for every chunkline it consumes (http.asm, chunk_loop), so
   when several chunks arrive together it overcounts by orders of
   magnitude (observed: 42 MB "received" for an 83 KB gitea page); only
   the final recompute at GOT_ALL_DATA (chunk_ptr - content_ptr) is exact.
   Streaming content_received bytes mid-transfer read far past the real
   buffer and page-faulted in core's memcpy on back-navigation.

   The trustworthy bound comes from the pointers themselves: bytes below
   chunk_ptr are decoded chunk data, bytes in [chunk_ptr, write_ptr) are
   still raw (unconsumed chunkline + partial chunk), so the deliverable
   count is min(chunk_ptr, write_ptr) - content_ptr for chunked transfers
   and write_ptr - content_ptr otherwise; content_received caps it. */
static unsigned int nsk_body_avail(struct http_msg *h)
{
  unsigned int cp = (unsigned int)h->content_ptr;
  unsigned int lim, present;

  if (cp == 0)
    return 0;
  lim = h->write_ptr;
  if ((h->flags & HTTP_CHUNKED) && h->chunk_ptr < lim)
    lim = h->chunk_ptr;
  if (lim <= cp)
    return 0;
  present = lim - cp;
  if (h->content_received < present)
    present = h->content_received;
  return present;
}

void process_headers(struct kolibri_fetch *);
struct multipart_data_fragment* multipart_convert(const struct fetch_multipart_data *control, int *content_length);
void remove_fetcher_from_ring(struct kolibri_fetch *kfetch_to_free);

struct kolibri_fetch *fetcher_head;
/* http_handle for this dummy pointer is always NULL */

/* Deferred-free machinery: >0 while fetch_http_kolibri_poll() walks the
   ring; structs released during that window go onto nsk_dead_list and are
   actually free()d at the start of the next poll pass. */
static int nsk_in_poll = 0;
static struct kolibri_fetch *nsk_dead_list = NULL;

struct http_kolibri_multi_handle* fetch_http_kolibri_multi;

/* In case we need to do something fancy for setting up the http handle */
bool http_kolibri_handle_init(void)
{
  /* Do stuff about setting up the HTTP handle here */
  /* Since http.obj just allocates a handle with http_get, I think we can rely on the lib to provide a handle */
  /* The problem is that we need to return a new handle here.. or maybe not. */

  return true;
}

/* void print_linked_list(void) { */
/*   debug_board_write_str("Start of LL: \n"); */
/*   struct kolibri_fetch *f = fetcher_head; */
/*   char addp[40]; */

/*   while(f!=NULL) { */
/*     sprintf(addp, "%p\n", (void *)f); */
/*     debug_board_write_str(addp); */
/*     f = f->next_kolibri_fetch; */
/*   } */

/*   debug_board_write_str("end of LL: \n====\n"); */
/* } */


int http_kolibri_multi_fdset(struct http_kolibri_multi_handle *multi_handle,
			   fd_set *read_fd_set,
			   fd_set *write_fd_set,
			   fd_set *exc_fd_set, int *max_fd)
{

}


static unsigned int nsk_ring_live(void)
{
  struct kolibri_fetch *f;
  unsigned int n = 0;

  if (fetcher_head == NULL)
    return 0;

  for (f = fetcher_head->next_kolibri_fetch; f != NULL;
       f = f->next_kolibri_fetch) {
    if (f->dead == false)
      n++;
  }

  return n;
}


bool fetch_http_kolibri_initialise(lwc_string *scheme) {
  //debug_board_write_str("Initializing HTTP fetcher for Netsurf on Colibri.\n");

  /* Should these be in register() instead? . Depends on if register is called once or this is called once */

  fetcher_head = malloc(sizeof(struct kolibri_fetch));
  if(fetcher_head == NULL) { debug_board_write_str("Failed to allocate fetcher head. Aborting \n"); /* int3 debug trap removed */ }
  fetcher_head -> http_handle = NULL;
  fetcher_head -> next_kolibri_fetch = NULL;

  char addr[30];
  sprintf(addr, "[init]fetcher_head: %p\n", (void *)fetcher_head);
  //debug_board_write_str(addr);


  //debug_board_write_str("Initialed HTTP fetcher for Netsurf on Colibri.\n");
  return true;
}

bool fetch_http_kolibri_can_fetch(const struct nsurl *url) {

  /* This simply means that we want to make sure NSURL has a HOST component */
  /*FIXME  : 1 is NSURL_SCHEME_HTTP. The enum should be accessible from nsurl.h IMO.*/

  /* FIXME : Use lwc_string_equals or something here for accurate results. */

 if(nsurl_get_component(url, NSURL_SCHEME) == corestring_lwc_http)
    return true;
  else {
    debug_board_write_str("Error: Only HTTP scheme supported. No HTTPS!");
    /* __asm__ __volatile__("int3"); */
    return false;
    }
}

void * fetch_http_kolibri_setup(struct fetch *parent_fetch, struct nsurl *url,
		bool only_2xx, bool downgrade_tls, const char *post_urlenc,
		const struct fetch_multipart_data *post_multipart,
		const char **headers) {

  struct kolibri_fetch *new_kfetcher = malloc(sizeof(struct kolibri_fetch));
  if(new_kfetcher == NULL) { debug_board_write_str("Failed to allocate new_kfetcher. Aborting \n"); /* int3 debug trap removed */ }

  new_kfetcher -> next_kolibri_fetch = NULL;
  new_kfetcher -> fetch_handle = parent_fetch;
  new_kfetcher -> http_handle = NULL;
  new_kfetcher -> finished = false;
  new_kfetcher -> abort = false;
  new_kfetcher -> data_processed = false;
  new_kfetcher -> transfer_complete = false;
  new_kfetcher -> headers_processed = false;
  new_kfetcher -> url_string = NULL;
  new_kfetcher -> redirected = false;
  new_kfetcher -> cookie_string = NULL;
  new_kfetcher -> location = NULL;
  new_kfetcher -> realm = NULL;
  new_kfetcher -> content_transferred = 0;
  new_kfetcher -> multipart_data = NULL;
  new_kfetcher -> multipart_content_length = 0;
  new_kfetcher -> urlenc_data = NULL;
  /* This struct is malloc'd (not calloc'd) and every field is initialised
     by hand here — new fields MUST be added to this list. A forgotten
     'dead' once carried heap garbage, so poll silently skipped fresh
     fetches forever (pages never even started loading). */
  new_kfetcher -> dead = false;
  new_kfetcher -> only_2xx = only_2xx;
  new_kfetcher -> non2xx = false;
  new_kfetcher -> non2xx_code = 0;
  new_kfetcher -> errbuf[0] = '\0';
  new_kfetcher -> content_encoding = NSK_CE_NONE;
  new_kfetcher -> next_dead = NULL;
  new_kfetcher -> last_received = 0;
  new_kfetcher -> last_progress_cs = 0; /* armed on first poll */

 /* FIXME: Add referrer header , Check curl fetcher */
 /*    FIXME: Add cookie for all known hosts to post requests as well */

  char *header_creator = new_kfetcher->headers;
  int total_length_headers = 0;
  int header_count = 0;

  for (header_count = 0; headers[header_count] != NULL; header_count++)
    total_length_headers += strlen(headers[header_count]);

  /* Always build the header string, even when the core supplied no extra
     headers (header_count == 0) — otherwise the per-URL cookie would never be
     retrieved or sent (so sessions/logins never worked), and new_kfetcher->
     headers would be left uninitialised. */
  {
    int j;
    struct nsk_req_policy pol;

    nsk_policy_for_url(url, &pol);
    { debug_board_write_str("HTTP-POLICY ua="); debug_board_write_str(pol.ua);
      debug_board_write_str("\n"); }

    /*Include CRLF for each header line */
    /* +1 for the NULL byte */

    total_length_headers += (2*header_count + 1);

    /* Room for our "User-Agent: <ua>\r\n". The core doesn't add a UA to the
       fetcher headers (curl set it via CURLOPT_USERAGENT); without it some
       sites reject the request as a bot (e.g. reddit "network policy"). */
    total_length_headers += 12 + strlen(pol.ua) + 2;

    /* Room for our "Accept-Language: <lang>\r\n" (prefix is 17 chars). */
    total_length_headers += 17 + strlen(pol.accept_lang) + 2;

    /* Room for "Accept-Encoding: gzip, deflate, br\r\n" (36 chars). */
    total_length_headers += 36;

    /* Room for the trailing UA absorber (see NSK_UA_ABSORB below); no CRLF. */
    total_length_headers += strlen(NSK_UA_ABSORB);

    new_kfetcher->cookie_string = urldb_get_cookie(url, true);
    { debug_board_write_str("GETCOOKIE -> ");
      debug_board_write_str(new_kfetcher->cookie_string ?
                            new_kfetcher->cookie_string : "(null)");
      debug_board_write_str("\n"); }

    if(new_kfetcher->cookie_string)
      total_length_headers += (8 + strlen(new_kfetcher->cookie_string) + 2);

    header_creator = (char *)malloc(total_length_headers);

    if(header_creator == NULL) {
      debug_board_write_str("Error: Could not allocate header string.\n");
      /* int3 debug trap removed */

      return NULL;
    }

    new_kfetcher -> headers = header_creator;

    //debug_board_write_str("Setting up headers.\n");

    /* FIXME: Eliminate this call to strlen as we already did it once bfore */
    for(j = 0; headers[j] != NULL; j++) {
      int headerlen;
      /* Drop the ones we set ourselves just below, so a core-supplied copy
         cannot produce a duplicate header line. Skipping only ever shortens
         the string, so the size computed above still holds. */
      if (!strncasecmp(headers[j], "Accept-Encoding:", 16) ||
          !strncasecmp(headers[j], "Accept-Language:", 16) ||
          !strncasecmp(headers[j], "User-Agent:", 11))
        continue;
      headerlen = strlen(headers[j]);
      strncpy(header_creator, headers[j], headerlen);
      header_creator+=headerlen;
      *header_creator = '\r';
      header_creator++;
      *header_creator = '\n';
      header_creator++;
    }

    /* Add our User-Agent (see sizing note above). */
    {
      const char *ua = pol.ua;
      strcpy(header_creator, "User-Agent: ");
      header_creator += 12;
      strcpy(header_creator, ua);
      header_creator += strlen(ua);
      *header_creator++ = '\r';
      *header_creator++ = '\n';
    }

    /* Add Accept-Language derived from the system language. */
    {
      const char *al = pol.accept_lang;
      strcpy(header_creator, "Accept-Language: ");
      header_creator += 17;
      strcpy(header_creator, al);
      header_creator += strlen(al);
      *header_creator++ = '\r';
      *header_creator++ = '\n';
    }

    /* Ask for compression. The response path already decodes gzip/deflate
       and brotli (some CDNs compress unasked -- see nsk_gzip.c), so this
       only changes
       what we advertise. Beyond the bandwidth win it matters for content
       negotiation: bing.com serves a cut-down homepage to clients that do
       not send Accept-Encoding, and that variant references globals its own
       bootstrap never defines (ReferenceError: _w is not defined), leaving
       the page blank. The https fetcher has always sent this header, so only
       plain HTTP saw the stripped build.

       Trade-off: fetch_poll() cannot stream a compressed body to the core in
       chunks (the inflate is one-shot at completion), so transfers over the
       256 KB streaming threshold no longer show progress while they run. */
    {
      strcpy(header_creator, "Accept-Encoding: gzip, deflate, br\r\n");
      header_creator += 36;
    }

    //debug_board_write_str("Looking for cookie now.\n");

    /* If we have a cookie set for this URL, use it */
    if(new_kfetcher->cookie_string) {
      //debug_board_write_str("Found cookie!");
      //debug_board_write_str(new_kfetcher->cookie_string);
      //debug_board_write_str("\n");

      /* __asm__ __volatile__("int3"); */

      strcpy(header_creator, "Cookie: ");
      header_creator += 8;
      strcpy(header_creator, new_kfetcher->cookie_string);
      header_creator += strlen(new_kfetcher->cookie_string);
      /* Terminate the Cookie header line. Every other header above is written
         with a trailing CRLF and the buffer was sized with +2 for exactly
         this, but the CRLF was never written -> a malformed request that the
         server ignored, so cookies (e.g. saved settings) never took effect. */
      *header_creator++ = '\r';
      *header_creator++ = '\n';
      debug_board_write_str("COOKIE sent: ");
      debug_board_write_str(new_kfetcher->cookie_string);
      debug_board_write_str("\n");
    }

    /* MUST be last: swallows http.obj's hardcoded User-Agent line. */
    strcpy(header_creator, NSK_UA_ABSORB);
    header_creator += strlen(NSK_UA_ABSORB);

    *header_creator = 0;

    /* char datax[500]; */
    /* sprintf(datax, "header_creator address : %p\n", header_creator); */
    /* debug_board_write_str(datax); */
    /* sprintf(datax, "new_kfetcher->headers address : %p\n", new_kfetcher -> headers); */
    /* debug_board_write_str(datax); */
    /* debug_board_write_str(new_kfetcher -> headers); */

    /* __asm__ __volatile__("int3"); */
  }

  /* If we have either of these, we need to do a post request */
  /* FIXME: Add multipart data as well */

  if(post_multipart) {
    debug_board_write_str("Setting up multipart.\n\n");
    /* __asm__ __volatile__("int3"); */
    new_kfetcher -> fetch_type = HTTP_POST;
    new_kfetcher -> multipart_data = multipart_convert(post_multipart, &(new_kfetcher->multipart_content_length));
    new_kfetcher -> transfer_direction = SEND;
    debug_board_write_str("Done with setting multipart.\n\n");

    /* __asm__ __volatile__("int3"); */
  }
  else if (post_urlenc) {
    int i;
    new_kfetcher -> fetch_type = HTTP_POST;
    new_kfetcher -> urlenc_data = strdup(post_urlenc);
    new_kfetcher -> transfer_direction = SEND;
    new_kfetcher -> content_length = strlen(post_urlenc);
  }
  else {
    new_kfetcher -> fetch_type = HTTP_GET;
    new_kfetcher -> urlenc_data = NULL;
    new_kfetcher -> transfer_direction = RECEIEVE;
    new_kfetcher -> content_length = 0;
  }

  /* We will initilize the HTTP handle in _start() function later when required */

  /* Set the URL for the new kolibri fetch*/
  char *url_safety = new_kfetcher->url_string;
  size_t url_len;

  if(nsurl_get_utf8(url, &url_safety, &url_len) != NSERROR_OK)
    {
      debug_board_write_str("nsurl_get_utf8 failed!");
      exit(3);
    }

  new_kfetcher->url_length = url_len;
  new_kfetcher->url_string = url_safety;

  /* sprintf(addr, "[Setup hh]Address: %p\n", (void *)(new_kfetcher->http_handle)); */
  /* debug_board_write_str(addr); */

  return new_kfetcher;
}

bool fetch_http_kolibri_start(void *kfetch) {
  struct kolibri_fetch *fetch = (struct kolibri_fetch *)kfetch;

  /* NOTE on the failure contract: returning false makes fetch.c requeue
     this fetch and retry start() forever (fetch_dispatch_job), spinning on
     a fetch llcache already saw fail. Instead we report FETCH_ERROR, mark
     the fetch aborted, still add it to our ring and return true — the poll
     loop then performs the normal one-shot teardown. */

  if (fetch->abort || fetch->dead)
    return true;

  if(fetch -> urlenc_data) {

    nsk_log("POST urlenc -> ");
    nsk_log(fetch->url_string);
    nsk_log("\n");
    { char b[96]; sprintf(b, "POST body len=%d bytes=[%.40s]\n",
        fetch->content_length, fetch->urlenc_data); nsk_log(b); }

    fetch->http_handle = http_post_asm(fetch->url_string, NULL, 0, fetch->headers,
				       post_type_urlencoded,
				       strlen(fetch->urlenc_data));

    if(fetch -> http_handle == NULL) {
      fetch_msg msg;
      nsk_log("POST: http_post_asm returned NULL\n");
      msg.type = FETCH_ERROR;
      msg.data.error = "POST failed (could not connect)";
      fetch_send_callback(&msg, fetch->fetch_handle);
      fetch->abort = true;
    }
    else {
      nsk_log("POST: http_send body...\n");
      http_send(fetch->http_handle, fetch->urlenc_data, fetch->content_length);
      nsk_log("POST: body sent\n");
    }

  }
  else if(fetch -> multipart_data) {

    fetch->http_handle = http_post_asm(fetch->url_string, NULL, 0, fetch->headers,
				       post_type_multipart,
				       fetch->multipart_content_length);

    { nsk_log("POSTHDR ct="); nsk_log(post_type_multipart); nsk_log("\n");
      nsk_log("POSTHDR block=[");
      nsk_log(fetch->headers ? fetch->headers : "(null)");
      nsk_log("]\n"); }

    if(fetch -> http_handle == NULL) {
      fetch_msg msg;
      debug_board_write_str("HTTPLIB: Cannot do MULTIPART POST. Aborting.\n");
      msg.type = FETCH_ERROR;
      msg.data.error = "POST failed (could not connect)";
      fetch_send_callback(&msg, fetch->fetch_handle);
      fetch->abort = true;
    }

    int mpart_sent = 0;

    while(fetch->http_handle != NULL && fetch->multipart_data) {

      struct multipart_data_fragment *fragment = fetch->multipart_data;
      int body_length = fragment->length - fragment->length_header;

      mpart_sent += http_send(fetch->http_handle, fragment->header_line,
                              fragment->length_header);

      if (fragment->is_file) {
        /* Stream the file itself. multipart_convert() sized content_length
           from the same file, so send exactly body_length-2 bytes however the
           file reads back, then the terminating CRLF. */
        int remaining = body_length - 2;
        FILE *fp = (fragment->data_or_filename == NULL ||
                    fragment->data_or_filename[0] == '\0') ? NULL :
                   fopen(fragment->data_or_filename, "rb");
        char *chunk = remaining > 0 ? malloc(NSK_UPLOAD_CHUNK) : NULL;

        while (remaining > 0 && chunk != NULL) {
          size_t want = remaining < NSK_UPLOAD_CHUNK ? (size_t)remaining
                                                     : (size_t)NSK_UPLOAD_CHUNK;
          size_t got = fp != NULL ? fread(chunk, 1, want, fp) : 0;

          if (got == 0) {
            /* File shrank or vanished mid-send: pad so the byte count still
               matches the Content-Length we promised. */
            memset(chunk, 0, want);
            got = want;
          }
          mpart_sent += http_send(fetch->http_handle, chunk, (int)got);
          remaining -= (int)got;
        }

        free(chunk);
        if (fp != NULL)
          fclose(fp);
        {
          char crlf[3] = "\r\n";	/* http_send() takes a non-const char * */
          mpart_sent += http_send(fetch->http_handle, crlf, 2);
        }
      }
      else {
        char *data_with_crlf = malloc(body_length + 1);

        if (data_with_crlf == NULL) {
          debug_board_write_str("data with crlf failed to allocate. Aborting \n");
        }
        else {
          snprintf(data_with_crlf, body_length + 1, "%s\r\n",
                   fragment->data_or_filename == NULL ? "" : fragment->data_or_filename);
          mpart_sent += http_send(fetch->http_handle, data_with_crlf, body_length);
          free(data_with_crlf);
        }
      }

      fetch->multipart_data = fragment->next;

      free(fragment->header_line);
      free(fragment->data_or_filename);
      free(fragment);
    }

    /* We need to send : --(boundary-string without last 2 characters)--\r\n

    /* +2 for 2 prefixed dashes . Add it later. */
    int remaining_length = strlen(post_multipart_boundary) + 4;
    char *end_of_multipart = malloc(remaining_length + 1);

  if(end_of_multipart == NULL) { debug_board_write_str("Failed to allocate endhfetcher_head . Aborting \n"); /* int3 debug trap removed */ }

  sprintf(end_of_multipart, "--%s", post_multipart_boundary);
  int i = strlen(post_multipart_boundary);

  end_of_multipart[i++] = '-';
  end_of_multipart[i++] = '-';
  end_of_multipart[i++] = '\r';
  end_of_multipart[i++] = '\n';
  end_of_multipart[i++] = '\0';

  if (fetch->http_handle != NULL)
    mpart_sent += http_send(fetch->http_handle, end_of_multipart, remaining_length);
  { char b[96]; snprintf(b, sizeof(b), "MPART body sent bytes=%d announced=%d\n",
      mpart_sent, fetch->multipart_content_length); nsk_log(b); }
  free(end_of_multipart);
  }
  else {
    debug_board_write_str("HTTP GET: ");
    debug_board_write_str(fetch->url_string);
    debug_board_write_str("\n");

    nsk_get_seq++;

    /* A host that just burned both attempts on (presumably) DNS is not
       asked again for the TTL -- fail this fetch at queue cost. */
    if (nsk_deadhost_check(fetch->url_string)) {
      fetch_msg msg;
      { char b[240]; snprintf(b, sizeof(b), "DNSNEG skip seq=%u %.180s\n",
          nsk_get_seq, fetch->url_string); nsk_log(b); }
      msg.type = FETCH_ERROR;
      msg.data.error = "Could not connect (DNS or network error)";
      fetch_send_callback(&msg, fetch->fetch_handle);
      fetch->abort = true;
      goto ring_add; /* poll loop performs the one-shot teardown */
    }

    fetch->http_handle = http_get_asm(fetch->url_string, 0, 0, fetch->headers);

    /* http_get_asm() returning NULL carries no error code, and the failure is
       not tied to a particular URL: on board.kolibrios.org exactly one of the
       four @import GETs fired back-to-back from the same stylesheet was
       refused (prosilver.css, 156KB), while its siblings went through and the
       server serves it 200 to curl. So retry once, immediately, before giving
       up -- if the refusal is a transient resource shortage this recovers the
       sheet, and if it is deterministic the second GETFAIL line proves that. */
    if (fetch->http_handle == NULL) {
      { char b[280]; snprintf(b, sizeof(b),
          "GETFAIL try=1 seq=%u ring=%u ram=%uK urllen=%u hdrlen=%u %.180s\n",
          nsk_get_seq, nsk_ring_live(), nsk_free_ram_kb(),
          (unsigned) (fetch->url_string ? strlen(fetch->url_string) : 0),
          (unsigned) (fetch->headers ? strlen(fetch->headers) : 0),
          fetch->url_string ? fetch->url_string : "?"); nsk_log(b); }

      fetch->http_handle = http_get_asm(fetch->url_string, 0, 0,
                                        fetch->headers);

      if (fetch->http_handle != NULL)
        nsk_log("GETRETRY ok\n");
    }

    if(fetch -> http_handle == NULL) {
      fetch_msg msg;
      debug_board_write_str("HTTPLIB: Cannot do HTTP GET. Aborting.\n");
      { char b[280]; snprintf(b, sizeof(b),
          "GETFAIL try=2 seq=%u ring=%u ram=%uK urllen=%u hdrlen=%u %.180s\n",
          nsk_get_seq, nsk_ring_live(), nsk_free_ram_kb(),
          (unsigned) (fetch->url_string ? strlen(fetch->url_string) : 0),
          (unsigned) (fetch->headers ? strlen(fetch->headers) : 0),
          fetch->url_string ? fetch->url_string : "?"); nsk_log(b); }
      if (fetch->url_string != NULL)
        nsk_deadhost_note(fetch->url_string);
      /* Tell the core the fetch failed, otherwise the browser keeps the
         throbber spinning forever (no FETCH_ERROR/FINISHED is ever sent). */
      msg.type = FETCH_ERROR;
      msg.data.error = "Could not connect (DNS or network error)";
      fetch_send_callback(&msg, fetch->fetch_handle);
      fetch->abort = true;
    }
  }

  /* Add this fetcher to the fetch ring */
ring_add:;
  struct kolibri_fetch *f = fetcher_head;
  while(f->next_kolibri_fetch!=NULL)
    f = f->next_kolibri_fetch;

  f->next_kolibri_fetch = kfetch;

  return true;
}

void fetch_http_kolibri_abort(void *fetch) {

  struct kolibri_fetch* f = (struct kolibri_fetch *)fetch;

  assert(f);

  /* Flag only, like fetch_curl_abort(): the poll loop performs the whole
     teardown (fetch_remove_from_queues + fetch_free) exactly once when it
     next sees the flag. The old version removed the entry from our ring
     here, so poll could never reach it again and the struct fetch, the
     http.obj handle and the socket leaked on every user stop/navigation;
     combined with an abort delivered from inside a poll callback it also
     double-removed ring nodes. */
  f->abort = true;
}

void remove_fetcher_from_ring(struct kolibri_fetch *kfetch_to_free) {

  /* We don't free the fetcher here or change it's next member */
  /*   We do this so that the caller can still use the next member to traverse the list ahead */

  struct kolibri_fetch *delete_ptr = fetcher_head;


  /* Remove this fetcher handle from the linked list */

  while(delete_ptr!=NULL) {
    if(delete_ptr->next_kolibri_fetch == kfetch_to_free)
      {
	delete_ptr->next_kolibri_fetch = kfetch_to_free->next_kolibri_fetch;
	break;
      }

    delete_ptr=delete_ptr->next_kolibri_fetch;
  }
}


void fetch_http_kolibri_free(void *kfetch) {

  struct kolibri_fetch *kfetch_to_free = (struct kolibri_fetch *)kfetch;

  if(!kfetch_to_free || kfetch_to_free->dead)
    return;

  kfetch_to_free->dead = true;
  kfetch_to_free->finished = true;

  remove_fetcher_from_ring(kfetch_to_free);

  if(kfetch_to_free->http_handle) {
    void *hh = kfetch_to_free->http_handle;
    /* Null the handle *first* so a re-entrant/second free is a no-op
       (guards against a double fetch_free -> double socket close). */
    kfetch_to_free->http_handle = NULL;
    http_disconnect_asm(hh);
    http_free_asm(hh);
  }

  if (nsk_in_poll > 0) {
    /* A poll pass is walking the ring and may still hold a pointer to
       this struct (its cached next, or the current node when the free
       arrives from inside fetch_send_callback). Defer the actual free
       to the next poll entry; the node's next pointer stays intact. */
    kfetch_to_free->next_dead = nsk_dead_list;
    nsk_dead_list = kfetch_to_free;
    return;
  }

  free(kfetch_to_free);
}

void fetch_http_kolibri_poll(lwc_string *scheme) {

  /* Reap structs whose free was deferred while a previous pass walked the
     ring. Doing it before the walk (and only when not nested) guarantees
     nothing on the dead list can still be referenced by a walker. */
  if (nsk_in_poll == 0) {
    while (nsk_dead_list != NULL) {
      struct kolibri_fetch *d = nsk_dead_list;
      nsk_dead_list = d->next_dead;
      free(d);
    }
  }

  nsk_in_poll++;

  struct kolibri_fetch *poller = fetcher_head -> next_kolibri_fetch;

  while(poller!=NULL)
    {
      /* Cache the successor up front: any fetch_send_callback below can
         re-enter this fetcher (abort/free) for this or another node. Freed
         structs are only queued on nsk_dead_list (see
         fetch_http_kolibri_free), so 'next' stays readable for the whole
         iteration. */
      struct kolibri_fetch *next = poller->next_kolibri_fetch;

      if(poller->dead || poller->finished) {
	poller = next;
	continue;
      }

      if(poller->abort || poller->http_handle == NULL) {
	/* Externally aborted (user stop / navigation) or the connection
	   never came up: finish the teardown here exactly once, like
	   fetch_curl_stopped() does. Skipping aborted entries forever (the
	   old behaviour) leaked the struct fetch, the http handle and the
	   socket on every abort. */
	poller->finished = true;
	fetch_remove_from_queues(poller->fetch_handle);
	fetch_free(poller->fetch_handle); /* -> our free(); struct is deferred */
	poller = next;
	continue;
      }

      /* Disarm http.obj's own idle timer for POSTs. It fires a fixed 500
         centiseconds (TIMEOUT in http.asm) after the last byte received and
         then closes the socket with FLAG_TIMEOUT_ERROR. That is a reasonable
         bound on a GET, where the server starts streaming at once, but not on
         a POST: the server has to consume the whole body and do real work
         before it says anything. Posting to phpBB with an attachment died
         here every time -- measured elapsed_cs=499, recv=0, i.e. the library
         killed a connection whose only sin was being quiet while the forum
         processed the upload. The progress-based watchdog directly below
         (NSK_STALL_CS, 30 s) is the better bound, so let it be the authority
         for POSTs and keep the library's timer permanently fresh. */
      if (poller->fetch_type == HTTP_POST)
        poller->http_handle->timestamp = nsk_now_cs();

      int x = http_receive_asm(poller->http_handle);
      (void)x; /* completion is decided by the flags below, not by this return */

      /* Stall watchdog. Reset the timer whenever the received byte count
         advances (or the first time we see this fetch); otherwise, if no
         progress for NSK_STALL_CS, treat it as a dead connection and error
         it so the page can finish and the throbber can stop. */
      {
        unsigned int now = nsk_now_cs();
        if (poller->last_progress_cs == 0 ||
            poller->http_handle->content_received != poller->last_received) {
          poller->last_received = poller->http_handle->content_received;
          poller->last_progress_cs = now;
        } else if ((now - poller->last_progress_cs) > NSK_STALL_CS &&
                   !(poller->http_handle->flags & HTTP_GOT_ALL_DATA)) {
          fetch_msg msg;
          { char b[128]; sprintf(b, "STALL url=%.60s recv=%u\n",
              poller->url_string ? poller->url_string : "?",
              poller->http_handle->content_received); nsk_log(b); }
          msg.type = FETCH_ERROR;
          msg.data.error = "Fetch stalled (no data)";
          fetch_send_callback(&msg, poller->fetch_handle);
          poller->finished = true;
          fetch_remove_from_queues(poller->fetch_handle);
          fetch_free(poller->fetch_handle);
          poller = next;
          continue;
        }
      }

      if(!poller->headers_processed && (poller->http_handle->flags & HTTP_GOT_HEADER)) {
	  process_headers(poller);

	  /* process_headers may have dispatched FETCH_REDIRECT / FETCH_AUTH /
	     FETCH_ERROR, and llcache may have aborted this fetch in response.
	     In all those cases the fetch is over and the body must NOT be
	     delivered as page data (the old code streamed the body of an
	     aborted/redirected fetch into llcache, whose fetch pointer is
	     already NULL -> crash). */
	  if (poller->abort || poller->redirected || poller->dead) {
	    poller->finished = true;
	    fetch_remove_from_queues(poller->fetch_handle);
	    fetch_free(poller->fetch_handle);
	    poller = next;
	    continue;
	  }
      }

      /* Transfer-level failures (including http.obj failing to grow its
         buffer: HTTP_NO_RAM) end the fetch with an error. The old code fell
         through and delivered the partial body as a successful page. */
      if (poller->http_handle->flags &
          (HTTP_TRANSFER_FAILED | HTTP_SOCKET_ERROR |
           HTTP_TIMEOUT_ERROR | HTTP_NO_RAM)) {
	fetch_msg msg;
	{ char b[192]; snprintf(b, sizeof(b),
	    "XFERR url=%.50s flags=%x elapsed_cs=%u recv=%u status=%u hdrlen=%u\n",
	    poller->url_string ? poller->url_string : "?",
	    poller->http_handle->flags,
	    poller->last_progress_cs ? (nsk_now_cs() - poller->last_progress_cs) : 0,
	    poller->http_handle->content_received,
	    poller->http_handle->status,
	    poller->http_handle->header_length); nsk_log(b); }
	msg.type = FETCH_ERROR;
	msg.data.error = "HTTP transfer failed";
	fetch_send_callback(&msg, poller->fetch_handle);
	poller->finished = true;
	fetch_remove_from_queues(poller->fetch_handle);
	fetch_free(poller->fetch_handle);
	poller = next;
	continue;
      }

      /* Sanity-check http.obj's pointers before doing arithmetic on them.
         A pointer pair that is impossible in any valid state (data reported
         with no buffer, or write cursor below the buffer start) means the
         handle is corrupt: kill the fetch instead of streaming garbage.
         Deliberately NOT checked: content_received against the buffer
         extent -- mid-transfer it legitimately exceeds the present bytes on
         chunked responses (running-counter overcount in stock http.obj, see
         nsk_body_avail above), which is precisely why all the delivery code
         below uses nsk_body_avail() rather than content_received. */
      if (poller->headers_processed &&
          ((poller->http_handle->content_received > 0 &&
            poller->http_handle->content_ptr == NULL) ||
           poller->http_handle->write_ptr <
               (unsigned int)(poller->http_handle->content_ptr))) {
	fetch_msg msg;
	{ char b[160]; sprintf(b, "HTTPBAD url=%.60s recv=%u wp=%u cp=%u\n",
	    poller->url_string ? poller->url_string : "?",
	    poller->http_handle->content_received,
	    poller->http_handle->write_ptr,
	    (unsigned int)(poller->http_handle->content_ptr)); nsk_log(b); }
	msg.type = FETCH_ERROR;
	msg.data.error = "Inconsistent HTTP fetch state";
	fetch_send_callback(&msg, poller->fetch_handle);
	poller->finished = true;
	fetch_remove_from_queues(poller->fetch_handle);
	fetch_free(poller->fetch_handle);
	poller = next;
	continue;
      }

      /* Stream large transfers to the core in coarse (>=256 KB) chunks so the
         browser shows progress on big downloads, WITHOUT paying the per-chunk
         core+redraw cost on every 10 ms poll (that throttled http_receive and
         made downloads ~10x slower). Small resources (pages, images, CSS) stay
         under the threshold and are delivered in one shot at completion below,
         exactly as before — so their speed is unchanged. */
      if (poller->headers_processed &&
          poller->content_encoding == NSK_CE_NONE &&
          !poller->non2xx) {
        /* non2xx is excluded: nothing of an error response may be handed to
           the core before completion decides whether it is a page at all. */
        unsigned int avail = nsk_body_avail(poller->http_handle);
        if (avail > poller->content_transferred &&
            avail - poller->content_transferred >= (256u * 1024u)) {
        fetch_msg dmsg;
        dmsg.type = FETCH_DATA;
        dmsg.data.header_or_data.buf = (const uint8_t *)
            (poller->http_handle->content_ptr + poller->content_transferred);
        dmsg.data.header_or_data.len = avail - poller->content_transferred;
        fetch_send_callback(&dmsg, poller->fetch_handle);
        poller->content_transferred = avail;

        /* The callback may have aborted/freed us (e.g. content type turned
           out unacceptable, or the window navigated away). */
        if (poller->abort || poller->dead) {
	  poller->finished = true;
	  fetch_remove_from_queues(poller->fetch_handle);
	  fetch_free(poller->fetch_handle);
	  poller = next;
	  continue;
        }
        }
      }

      /* Completion is signalled by http.obj's HTTP_GOT_ALL_DATA flag, NOT
         by http_receive_asm() returning 0. A 0 return only means "no data
         available in this poll" (would-block), which happens between TCP
         segments of a large HTTP/1.1 keepalive response. Using x==0 as
         "done" truncated every resource larger than one segment (~2.5 KB). */
      if(poller->http_handle->flags & HTTP_GOT_ALL_DATA) {

	poller->transfer_complete = true;

	/* Non-2xx on a page navigation: now that the whole body is in, decide
	   whether it is a real error page worth rendering. A substantial body
	   (the site's own styled 404/403) is delivered normally; a stub too
	   small to be a page -- an anti-bot <script>, an empty body -- becomes
	   an error naming the status AND quoting what the server actually
	   sent, which is strictly more than a blank window conveys. */
	if (poller->non2xx) {
	  unsigned int blen = nsk_body_avail(poller->http_handle);

	  if (blen < NSK_NON2XX_MIN_BODY) {
	    const char *body = poller->http_handle->content_ptr;
	    fetch_msg msg;

	    /* Before giving up: retry over TLS.
	     *
	     * Sites that are HTTPS-only routinely answer plain HTTP with a
	     * stub error instead of a redirect -- http://twitter.com/ returns
	     * Cloudflare's 16-byte "error code: 520". Mainstream browsers never
	     * see it: twitter.com is in the HSTS preload list, so they rewrite
	     * the scheme to https BEFORE sending anything, even when the user
	     * typed http:// explicitly. We ship no preload list, so reach the
	     * same place from the other end -- once the plain-HTTP attempt has
	     * demonstrably failed, redirect to the https URL and let the core
	     * re-fetch it (which lands on https://x.com/ here).
	     *
	     * Reported as FETCH_REDIRECT, not retried behind the scenes, so the
	     * core applies its own redirect limit and the address bar shows the
	     * https URL actually being displayed.
	     *
	     * 5xx ONLY. The HSTS-shaped failure is always a server-side stub
	     * (Cloudflare answers plain HTTP for twitter.com with 520); a 4xx
	     * stub means the client itself was rejected -- aspero.pro's
	     * anti-bot 456 -- and retrying it over TLS doesn't help: the guard
	     * rejects that too (or worse, bounces through redirects into a tiny
	     * 200 challenge page, which renders as a blank window instead of
	     * the error report the user should have seen). 4xx goes straight
	     * to the error page below, code + server reply quoted.
	     *
	     * And at most ONCE per host (nsk_upgrade_seen): if the https side
	     * redirects back to http, re-upgrading would ping-pong schemes
	     * until the core's redirect limit kills the navigation blank. */
	    if (poller->url_string != NULL &&
	        strncasecmp(poller->url_string, "http://", 7) == 0 &&
	        poller->location == NULL &&
	        poller->non2xx_code >= 500 &&
	        nsk_upgrade_seen(poller->url_string + 7) == false) {
	      size_t ulen = strlen(poller->url_string);
	      char *upgraded = malloc(ulen + 2);

	      if (upgraded != NULL) {
	        /* "http://rest" -> "https://rest" */
	        memcpy(upgraded, "https://", 8);
	        strcpy(upgraded + 8, poller->url_string + 7);

	        { char b[300]; snprintf(b, sizeof(b),
	            "NON2XX %u -> retrying over TLS: %.200s\n",
	            poller->non2xx_code, upgraded); nsk_log(b); }

	        poller->location = upgraded;	/* freed with the fetch */
	        poller->redirected = true;
	        msg.type = FETCH_REDIRECT;
	        msg.data.redirect = upgraded;
	        fetch_send_callback(&msg, poller->fetch_handle);
	        poller->finished = true;
	        fetch_remove_from_queues(poller->fetch_handle);
	        fetch_free(poller->fetch_handle);
	        poller = next;
	        continue;
	      }
	    }

	    nsk_format_stub_error(poller->errbuf, sizeof(poller->errbuf),
	                          poller->non2xx_code, body, blen);

	    { char b[320]; snprintf(b, sizeof(b), "NON2XX stub url=%.120s %s\n",
	        poller->url_string ? poller->url_string : "?",
	        poller->errbuf); nsk_log(b); }

	    msg.type = FETCH_ERROR;
	    msg.data.error = poller->errbuf;
	    fetch_send_callback(&msg, poller->fetch_handle);
	    poller->abort = true;
	    poller->finished = true;
	    fetch_remove_from_queues(poller->fetch_handle);
	    fetch_free(poller->fetch_handle);
	    poller = next;
	    continue;
	  }
	}

	/* Deliver any bytes not already streamed above (e.g. when headers and
	   the entire body arrived within a single poll). At GOT_ALL_DATA
	   content_received has been recomputed exactly by http.obj, so
	   nsk_body_avail() equals it -- but go through the helper anyway so a
	   corrupt counter can never drive the pointer arithmetic. */
	{
	unsigned int avail = nsk_body_avail(poller->http_handle);
	if(avail > poller->content_transferred) {
	  fetch_msg msg;
	  const uint8_t *body = (const uint8_t *)
	      (poller->http_handle->content_ptr + poller->content_transferred);
	  unsigned int body_len = avail - poller->content_transferred;
	  unsigned char *inflated = NULL;
	  size_t inflated_len = 0;

	  if (poller->content_encoding != NSK_CE_NONE) {
	    if (nsk_content_decode(poller->content_encoding,
	                          (const unsigned char *)body, body_len,
	                          &inflated, &inflated_len)) {
	      body = inflated;
	      body_len = (unsigned int)inflated_len;
	    } else {
	      /* Handing the raw compressed stream to the parser renders as
	         garbage, so name the fetch: now that we ask for compression
	         on every plain-HTTP request, this is the path a decoder bug
	         would show up on. */
	      char b[300];
	      sprintf(b, "HTTP: decode failed (enc=%d, %u bytes), "
	                 "showing raw body url=%.220s\n",
	              (int)poller->content_encoding, body_len,
	              poller->url_string ? poller->url_string : "(null)");
	      nsk_log(b);
	    }
	  }

	  msg.type = FETCH_DATA;
	  msg.data.header_or_data.buf = body;
	  msg.data.header_or_data.len = body_len;
	  fetch_send_callback(&msg, poller->fetch_handle);
	  poller->content_transferred = avail;

	  free(inflated);
	}
	}

	/* The FETCH_DATA callback may have killed the fetch. */
	if (poller->abort || poller->dead) {
	  poller->finished = true;
	  fetch_remove_from_queues(poller->fetch_handle);
	  fetch_free(poller->fetch_handle);
	  poller = next;
	  continue;
	}

	{ char b[300]; sprintf(b, "DONE url=%.220s recv=%u len=%u flags=%x\n",
	    poller->url_string ? poller->url_string : "(null)",
	    poller->http_handle->content_received,
	    poller->http_handle->content_length,
	    poller->http_handle->flags); nsk_log(b); }

	/* Peek at the delivered body: sanitized first 96 + last 48 bytes.
	   Bounded by what was actually delivered, not content_received. */
	{ const unsigned char *cp = (const unsigned char *)poller->http_handle->content_ptr;
	  unsigned int n = poller->content_transferred;
	  char b[300]; int k = 0; unsigned int i;
	  k += sprintf(b+k, "  HEAD[");
	  for (i = 0; i < n && i < 96 && k < 240; i++) {
	    unsigned char c = cp[i];
	    b[k++] = (c >= 32 && c < 127) ? c : (c=='\n'?'|':(c=='\r'?'^':'.'));
	  }
	  k += sprintf(b+k, "]\n"); nsk_log(b);
	  if (n > 96) {
	    k = 0; k += sprintf(b+k, "  TAIL[");
	    unsigned int s = (n > 48) ? n - 48 : 0;
	    for (i = s; i < n && k < 240; i++) {
	      unsigned char c = cp[i];
	      b[k++] = (c >= 32 && c < 127) ? c : (c=='\n'?'|':(c=='\r'?'^':'.'));
	    }
	    k += sprintf(b+k, "]\n"); nsk_log(b);
	  }
	}

	fetch_msg msg;
	msg.type = FETCH_FINISHED;
	fetch_send_callback(&msg, poller->fetch_handle);
	poller->finished = true;
	fetch_remove_from_queues(poller->fetch_handle);
	fetch_free(poller->fetch_handle); /* struct release deferred to next poll */
	poller = next;
      }
      else
	poller = next;
    }

  nsk_in_poll--;
}

void fetch_http_kolibri_finalise(lwc_string *scheme) {
  debug_board_write_str("Finalize fetch called!\n");
  //  /* int3 debug trap removed */
}

nserror fetch_http_kolibri_register(void)
{
	const struct fetcher_operation_table kolibri_http_ops = {
		.initialise = fetch_http_kolibri_initialise,
		.acceptable = fetch_http_kolibri_can_fetch,
		.setup = fetch_http_kolibri_setup,
		.start = fetch_http_kolibri_start,
		.abort = fetch_http_kolibri_abort,
		.free = fetch_http_kolibri_free,
		.poll = fetch_http_kolibri_poll,
		.finalise = fetch_http_kolibri_finalise
	};

	/* Register the fetcher operation table above for HTTP */

	return fetcher_add(lwc_string_ref(corestring_lwc_http), &kolibri_http_ops);

	/* TODO: Since ColibriOS does not have an HTTPS implementation yet,
	   add it later using a similar approach to HTTP. */

	return NSERROR_OK;
}

time_t kolibri_getdate(char *datestring)
{

  /* debug_board_write_str("Converting : "); */
  /* debug_board_write_str(datestring); */
  /* debug_board_write_str("\n"); */

  struct tm converted_time;
  if (strncmp(datestring, "Mon", 3) == 0)
    converted_time.tm_wday = 1;
  else  if (strncmp(datestring, "Tue", 3) == 0)
    converted_time.tm_wday = 2;
  else  if (strncmp(datestring, "Wed", 3) == 0)
    converted_time.tm_wday = 3;
  else  if (strncmp(datestring, "Thu", 3) == 0)
    converted_time.tm_wday = 4;
  else  if (strncmp(datestring, "Fri", 3) == 0)
    converted_time.tm_wday = 5;
  else  if (strncmp(datestring, "Sat", 3) == 0)
    converted_time.tm_wday = 6;
  else  if (strncmp(datestring, "Sun", 3) == 0)
    converted_time.tm_wday = 0;
  else {
    debug_board_write_str("Unhandled day! : ");
    debug_board_write_str(datestring);
    debug_board_write_str("\n");
    return (time_t)(-1);
  }

  datestring+=3;

  for(;*datestring == ',' || *datestring == ' ';datestring++);

  int day_val = 0;

  for(;isdigit(*datestring);datestring++)
    day_val=(day_val*10) + *datestring - '0';

  for(;*datestring == ',' || *datestring == ' ';datestring++);

  if (strncmp(datestring, "Jan", 3) == 0)
    converted_time.tm_mon = 0;
  else  if (strncmp(datestring, "Feb", 3) == 0)
    converted_time.tm_mon = 1;
  else  if (strncmp(datestring, "Mar", 3) == 0)
    converted_time.tm_mon = 2;
  else  if (strncmp(datestring, "Apr", 3) == 0)
    converted_time.tm_mon = 3;
  else  if (strncmp(datestring, "May", 3) == 0)
    converted_time.tm_mon = 4;
  else  if (strncmp(datestring, "Jun", 3) == 0)
    converted_time.tm_mon = 5;
  else  if (strncmp(datestring, "Jul", 3) == 0)
    converted_time.tm_mon = 6;
  else  if (strncmp(datestring, "Aug", 3) == 0)
    converted_time.tm_mon = 7;
  else  if (strncmp(datestring, "Sep", 3) == 0)
    converted_time.tm_mon = 8;
  else  if (strncmp(datestring, "Oct", 3) == 0)
    converted_time.tm_mon = 9;
  else  if (strncmp(datestring, "Nov", 3) == 0)
    converted_time.tm_mon = 10;
  else  if (strncmp(datestring, "Dec", 3) == 0)
    converted_time.tm_mon = 11;
  else {
    debug_board_write_str("Unhandled month!\n");
    return (time_t)(-1);
  }

  datestring+=3;

  for(;*datestring == ',' || *datestring == ' ';datestring++);

  int year_val = 0;
  for(;isdigit(*datestring) && *datestring;datestring++)
    year_val=(year_val*10) + *datestring - '0';

  for(;*datestring == ',' || *datestring == ' ';datestring++);

  int hh_val = (*datestring-'0') * 10;
  datestring++;
  hh_val += *datestring - '0';

  datestring++; //Skip the separator between HH and MM (usually :)
  datestring++;

  int mm_val = (*datestring-'0') * 10;
  datestring++;
  mm_val += *datestring - '0';

  datestring++;
  datestring++; //Skip the separator between MM and SS (usually :)

  int ss_val = (*datestring-'0') * 10;
  datestring++;
  ss_val += *datestring - '0';

  int days_in_month[12]; /* Index 0 = Jan */
  /* Populate correct number of days in a month */
  days_in_month[0] = 31;

  if(year_val % 4 == 0)
    days_in_month[1] = 29;
  else
    days_in_month[1] = 28;

  days_in_month[2] = 31;
  days_in_month[3] = 30;
  days_in_month[4] = 31;
  days_in_month[5] = 30;
  days_in_month[6] = 30;
  days_in_month[7] = 31;
  days_in_month[8] = 30;
  days_in_month[9] = 31;
  days_in_month[10] = 30;
  days_in_month[11] = 31;

  /* "Sun, 03 Apr 2016 05:28:33 GMT" */
  /* "Wed Jun 30 21:49:08 1993\n" */

  /* Set up member values now for tm struct  */

  converted_time.tm_sec = ss_val;
  converted_time.tm_min = mm_val;    /* Minutes (0-59) */
  converted_time.tm_hour = hh_val;   /* Hours (0-23) */
  converted_time.tm_mday = day_val;   /* Day of the month (1-31) */
  /* converted_time.tm_mon = ;    Month (0-11) Already set. */
  converted_time.tm_year = year_val - 1900;   /* Year - 1900 */
  /* converted_time.tm_wday = ;   Day of the week (0-6, Sunday = 0) Already set*/

  int yday = 0;
  int i;
  for(i=0; i<converted_time.tm_mon; i++)
    yday += days_in_month[i];

  yday+=day_val;

  converted_time.tm_yday = yday;   /* Day in the year (0-365, 1 Jan = 0) */
  converted_time.tm_isdst = 0;  /* Daylight saving time */

  /* FIXME: We do not handle time zones yet and assume everything is in GMT */
  /* char ff[100]; */
  /* strftime(ff, 100, "%s", &converted_time); */

  return mktime(&converted_time);
}

/* Reason phrase for the status codes that actually reach the error path, so
   the user sees "HTTP 403 Forbidden" instead of a bare number. Anything not
   listed falls back to the class ("Client error"/"Server error"). */
const char *nsk_http_reason(unsigned int code)
{
  switch (code) {
  case 400: return "Bad Request";
  case 401: return "Unauthorized";
  case 402: return "Payment Required";
  case 403: return "Forbidden";
  case 404: return "Not Found";
  case 405: return "Method Not Allowed";
  case 406: return "Not Acceptable";
  case 407: return "Proxy Authentication Required";
  case 408: return "Request Timeout";
  case 409: return "Conflict";
  case 410: return "Gone";
  case 411: return "Length Required";
  case 413: return "Payload Too Large";
  case 414: return "URI Too Long";
  case 415: return "Unsupported Media Type";
  case 418: return "I'm a teapot";
  case 421: return "Misdirected Request";
  case 422: return "Unprocessable Content";
  case 425: return "Too Early";
  case 426: return "Upgrade Required";
  case 429: return "Too Many Requests";
  case 431: return "Request Header Fields Too Large";
  case 451: return "Unavailable For Legal Reasons";
  case 500: return "Internal Server Error";
  case 501: return "Not Implemented";
  case 502: return "Bad Gateway";
  case 503: return "Service Unavailable";
  case 504: return "Gateway Timeout";
  case 505: return "HTTP Version Not Supported";
  case 507: return "Insufficient Storage";
  case 508: return "Loop Detected";
  case 511: return "Network Authentication Required";
  }

  if (code >= 500) return "Server error";
  if (code >= 400) return "Client error";
  if (code >= 300) return "Unexpected redirect";
  if (code == 0)   return "No status line";
  return "Unexpected status";
}

/* exported in http_kolibri.h; used by the TLS fetcher too */
void nsk_format_stub_error(char *buf, size_t buflen, unsigned int code,
                           const void *body, unsigned int blen)
{
  const unsigned char *p = (const unsigned char *)body;
  int n;

  n = snprintf(buf, buflen, "HTTP %u %s", code, nsk_http_reason(code));
  if (n < 0)
    return;

  if (p != NULL && blen > 0 && (size_t)n + 6 < buflen) {
    unsigned int i;
    int o = n;
    bool sp = false;

    o += snprintf(buf + o, buflen - o, " -- ");
    for (i = 0; i < blen && (size_t)o < buflen - 1; i++) {
      unsigned char ch = p[i];

      if (ch <= ' ') {
        /* collapse runs of whitespace, never lead with one */
        if (!sp && o > n + 4)
          buf[o++] = ' ';
        sp = true;
        continue;
      }
      sp = false;
      buf[o++] = (ch < 127) ? (char)ch : '.';
    }
    while (o > 0 && buf[o - 1] == ' ')
      o--;
    buf[o] = '\0';
  }
}

void process_headers(struct kolibri_fetch *poller) {

  fetch_msg msg;

  if(poller->headers_processed == false) {
    int i, newline;
    size_t header_length;
    char *header;

    msg.type = FETCH_HEADER;

    char *headers_copy = NULL;
    if(headers_copy = (char *)malloc(poller->http_handle->header_length + 1)) {
  if(headers_copy == NULL) { debug_board_write_str("Failed to allocate headers_copy. Aborting \n"); /* int3 debug trap removed */ }
      strncpy(headers_copy, (&(poller->http_handle->http_header)), poller->http_handle->header_length);
      headers_copy[poller->http_handle->header_length] = '\0';

      char *foo = strtok(headers_copy, "\r\n");

      while(foo!=NULL) {
	/* debug_board_write_str(foo); */
	/* debug_board_write_str("\n"); */

	if(HEADER_DEBUG) {   /* was 'HEADER_DEBUG = true' (assignment bug) */
	debug_board_write_str(foo);
	debug_board_write_str("\n");
	}


	msg.data.header_or_data.len = strlen(foo);
	msg.data.header_or_data.buf = (const uint8_t *) foo;
	fetch_send_callback(&msg, poller->fetch_handle);

	/* Header names are case-insensitive (RFC 7230); real servers send
	   "Set-Cookie:"/"Location:", which the old lowercase strncmp never
	   matched — cookies were dropped and 301/302 never redirected. */
	if(!strncasecmp("date:", foo, 5)) {
	    char *v = foo + 5;
	    while (*v == ' ' || *v == '\t') v++;
	    nsk_clock_note_server_date(v);
	}
	else if(!strncasecmp("set-cookie:", foo, 11)) {
	    char *v = foo + 11;
	    while (*v == ' ' || *v == '\t') v++;
	    debug_board_write_str("SET-COOKIE hdr: ");
	    debug_board_write_str(foo);
	    debug_board_write_str("\n");
	    fetch_set_cookie(poller->fetch_handle, v);
	}
	else if(!strncasecmp("location:", foo, 9))
	  {
	    char *v = foo + 9;
	    while (*v == ' ' || *v == '\t') v++;
	    poller->location = strdup(v);
	  }
	else if(!strncasecmp("realm:", foo, 6)) {
	    char *v = foo + 6;
	    while (*v == ' ' || *v == '\t') v++;
	    poller->realm = strdup(v);
	}
	else if(!strncasecmp("content-encoding:", foo, 17)) {
	    char *v = foo + 17;
	    while (*v == ' ' || *v == '\t') v++;
	    poller->content_encoding = nsk_content_encoding_parse(v);
	}

	foo = strtok(NULL, "\r\n");
      }

      free(headers_copy);

    }
    else {
      debug_board_write_str("Can't parse headers. Malloc failed.\n");
    }
    /* __asm__ __volatile__("int3"); */
  }

  unsigned int http_code = poller->http_handle->status;
  /* %.220s: long URLs (mediawiki load.php is 300+ chars) smashed the stack
   * with plain %s and a fixed buffer -- EIP ended up inside the log text */
  { char b[300]; sprintf(b, "FETCH url=%.220s status=%u recv=%u hdrlen=%u\n",
      poller->url_string ? poller->url_string : "(null)", http_code,
      poller->http_handle->content_received,
      poller->http_handle->header_length); nsk_log(b); }
  fetch_set_http_code(poller->fetch_handle, http_code);

  if(http_code >= 200 && http_code < 300 ) {
    /* Good case . Mark nothing */
  }
  else if(http_code == 304 && poller->fetch_type == HTTP_GET) {
    /* Not Modified reply to llcache's conditional GET (If-Modified-Since/
       If-None-Match): the cached copy is fresh. Report FETCH_NOTMODIFIED —
       llcache moves the users onto the cached object and fetch_abort()s us;
       the post-process_headers guard in poll then finishes the teardown.
       Treating 304 as a generic error (the old behaviour) dropped every
       revalidated stylesheet, so styles randomly vanished on revisits. */
    msg.type = FETCH_NOTMODIFIED;
    fetch_send_callback(&msg, poller->fetch_handle);
  }
  else if(http_code == 301 || http_code == 302 || http_code == 303 ||
          http_code == 307 || http_code == 308) {
    if(poller->location) {
      poller->redirected = true;
      msg.type = FETCH_REDIRECT;
      msg.data.redirect = poller->location;
      fetch_send_callback(&msg, poller->fetch_handle);
    }
    else {
      /* Redirect without a Location header is unrecoverable. */
      poller->abort = true;
      msg.type = FETCH_ERROR;
      msg.data.error = "Redirect response without Location header";
      fetch_send_callback(&msg, poller->fetch_handle);
    }
  }
  else if(http_code == 401) {
    poller->abort = true;
    msg.type = FETCH_AUTH;
    /* msg.data must be filled: the union still holds the last header
       pointer (freed above) otherwise, and llcache dereferences it. */
    msg.data.auth.realm = poller->realm ? poller->realm : "";
    fetch_send_callback(&msg, poller->fetch_handle);
  }
  else if (poller->only_2xx == false) {
    /* A normal page navigation: the body of a 4xx/5xx is usually the page to
       show (the site's own "404 Not Found"), which is what fetch_curl does --
       it only errors out when only_2xx is set. But the decision cannot be
       made from the headers: a chunked reply announces no length, and a tiny
       body is no page at all (aspero.pro answers 456 with 47 bytes holding
       just an anti-bot <script>, which renders as a blank window and tells
       the user less than an error would). So defer it: remember the status,
       let the body accumulate, and choose at completion in the poll loop --
       see the non2xx handling at HTTP_GOT_ALL_DATA. */
    poller->non2xx = true;
    poller->non2xx_code = http_code;
  }
  else {
    poller->abort = true;
    msg.type = FETCH_ERROR;
    /* Name the actual status: the old text was the same single line for
       every failure, which said nothing about what the server replied. */
    snprintf(poller->errbuf, sizeof(poller->errbuf), "HTTP %u %s",
             http_code, nsk_http_reason(http_code));
    msg.data.error = poller->errbuf;
    fetch_send_callback(&msg, poller->fetch_handle);
  }

  poller->headers_processed = true;
}

/* The file gadget stores the full system path ("/hd0/1/shot.png"); the part
   header must carry only the leaf, which is what every other browser sends and
   what phpBB shows as the attachment name. */
static const char *multipart_leafname(const char *path)
{
  const char *leaf;
  const char *p;

  if (path == NULL)
    return "";

  leaf = path;
  for (p = path; *p != '\0'; p++) {
    if (*p == '/' || *p == '\\')
      leaf = p + 1;
  }
  return leaf;
}

/* Size of an on-disk file, or -1 if it cannot be opened. stat() is not usable
   in this newlib port, so seek to the end instead. */
static long multipart_file_size(const char *path)
{
  FILE *f;
  long size;

  /* An <input type=file> the user never filled in has an empty path. It must
     not reach fopen(): this newlib port happily opens "" (it becomes a bare
     fn70 call with no name, which the FAT driver answers with the raw
     volume), so the part was sized to the whole 1.44M image and the send loop
     then fread()'d that phantom stream and page-faulted. */
  if (path == NULL || path[0] == '\0')
    return -1;

  f = fopen(path, "rb");
  if (f == NULL)
    return -1;
  if (fseek(f, 0, SEEK_END) != 0) {
    fclose(f);
    return -1;
  }
  size = ftell(f);
  fclose(f);
  return size < 0 ? -1 : size;
}

struct multipart_data_fragment* multipart_convert(const struct fetch_multipart_data *control, int *content_length)
{
  struct multipart_data_fragment head = { false, NULL, NULL, 0, 0, NULL };
  struct multipart_data_fragment *tail = &head;
  struct multipart_data_fragment *creator = NULL;

  for (; control; control = control->next) {
    creator = calloc(1, sizeof(struct multipart_data_fragment));
    if(creator == NULL) { debug_board_write_str("Failed to allocate creator. Aborting \n"); break; }

    if(control->file) {
      /* --<boundary>Content-Disposition: form-data; name="img"; filename="a.png"
         Content-Type: application/octet-stream

         Every literal below is counted explicitly: the old arithmetic left out
         the leading "--", the CRLF after the closing quote and the whole
         Content-Type line (42 bytes), so sprintf() ran off the end of the
         allocation and shredded the next malloc header. */
      static const char fmt_file[] =
        "--%sContent-Disposition: form-data; name=\"%s\"; filename=\"%s\"\r\n"
        "Content-Type: application/octet-stream\r\n\r\n";
      const char *leaf = multipart_leafname(control->rawfile);
      long fsize = multipart_file_size(control->rawfile);
      size_t need = sizeof(fmt_file) + strlen(post_multipart_boundary) +
                    strlen(control->name) + strlen(leaf);

      if (fsize < 0) {
        /* Unreadable file: send an empty part rather than a wrong
           Content-Length, which would wedge the connection. */
        debug_board_write_str("MULTIPART: cannot read file, sending empty part\n");
        fsize = 0;
      }

      creator->header_line = (char *)malloc(need);
      if(creator->header_line == NULL) { debug_board_write_str("Failed to allocate creator->header_line. Aborting \n"); free(creator); break; }

      snprintf(creator->header_line, need, fmt_file,
               post_multipart_boundary, control->name, leaf);

      creator->is_file = true;
      creator->data_or_filename = strdup(control->rawfile);
      creator->length_header = strlen(creator->header_line);
      /* +2 for the CRLF that terminates the part body */
      creator->length = creator->length_header + (int)fsize + 2;
      *content_length += creator->length;

      { char b[160]; snprintf(b, sizeof(b), "MPART file name=%.32s path=%.60s size=%ld hdr=%d\n",
          control->name, control->rawfile, fsize, creator->length_header); nsk_log(b); }
    }
    else {
      /* --<boundary>Content-Disposition: form-data; name="foo"\r\n\r\n */
      static const char fmt_data[] =
        "--%sContent-Disposition: form-data; name=\"%s\"\r\n\r\n";
      size_t need = sizeof(fmt_data) + strlen(post_multipart_boundary) +
                    strlen(control->name);

      creator->header_line = (char *)malloc(need);
      if(creator->header_line == NULL) { debug_board_write_str("Failed to allocate creator->header_line. Aborting \n"); free(creator); break; }

      snprintf(creator->header_line, need, fmt_data,
               post_multipart_boundary, control->name);

      creator->is_file = false;
      creator->data_or_filename = strdup(control->value);
      creator->length_header = strlen(creator->header_line);
      creator->length = creator->length_header +
                        (int)strlen(creator->data_or_filename) + 2;
      *content_length += creator->length;

      { char b[160]; snprintf(b, sizeof(b), "MPART data name=%.40s len=%d val=%.48s\n",
          control->name, (int)strlen(creator->data_or_filename),
          creator->data_or_filename); nsk_log(b); }
    }
    creator->next = NULL;

    tail->next = creator;
    tail = creator;
  }

  /*Compensate for ending boundary and --\r\n to be sent over the network */
  /* -2 because we don't want a CRLF after end of boundary at end of multipart */
  /* +2 because we want equal number of dashes as others  */
  *content_length += strlen(post_multipart_boundary) + 4 - 2 + 2;

  { char b[80]; snprintf(b, sizeof(b), "MPART total content_length=%d\n", *content_length); nsk_log(b); }

  return head.next;
}
