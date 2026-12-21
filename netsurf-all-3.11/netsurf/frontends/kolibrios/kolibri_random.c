/*
 * The port's cryptographic random source.
 *
 * ColibriOS exposes no CSPRNG and no /dev/urandom, so the entropy has to be
 * scraped out of the machine here and then stretched by a DRBG. The layering
 * is the standard one:
 *
 *   platform samples -> SHA-256 conditioner -> mbedTLS entropy accumulator
 *                    -> CTR_DRBG -> callers
 *
 * WHAT THE SAMPLES ARE. Nothing on this machine is a true entropy source, so
 * the poll takes many small, weakly-independent measurements and lets SHA-256
 * concentrate whatever unpredictability they collectively hold:
 *
 *   - RDTSC, sampled repeatedly with a syscall in between. The *deltas* are
 *     the useful part: they vary with interrupt timing, cache state and what
 *     else the machine is doing.
 *   - the kernel tick counter and wall-clock time (fn 26.9, fn 3)
 *   - free and allocated heap (fn 18.16 / 18.17), which move with every other
 *     process's allocations
 *   - the mouse position (fn 37), i.e. actual user input
 *   - the process table entry for this task (fn 9): CPU-usage counters,
 *     window geometry, slot number
 *   - a stack address and a fresh heap address, for whatever layout variation
 *     the loader provides
 *
 * On a freshly booted, idle machine that is thin, and it is honest to say so:
 * this is as good as the platform allows, not as good as a hardware RNG. The
 * DRBG's automatic reseed keeps folding in later polls, which are much better
 * once the browser has been running (timers, network, user input).
 *
 * WHY IT IS SHARED. TLS and crypto.getRandomValues() both come here. Two
 * generators would mean two thin seedings; one means every consumer's traffic
 * drives the same reseed counter.
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ksys.h>

/* mbedTLS 4: low-level crypto lives in mbedtls/private/ behind this */
#define MBEDTLS_DECLARE_PRIVATE_IDENTIFIERS
#include "mbedtls/private/ctr_drbg.h"
#include "mbedtls/private/entropy.h"
#include "mbedtls/private/sha256.h"
#include "psa/crypto.h"

#include "kolibrios/kolibri_random.h"
#include "kolibrios/kolibri_time.h"
#include "kolibrios/kolibri_thread.h"
#include "kolibrios/kolibri_debug.h"

/* ---- platform samples --------------------------------------------------- */



/* fn 3: system time, BCD, hh:mm:ss packed low-to-high. */
static uint32_t kos_clock(void)
{
	uint32_t t;

	__asm__ __volatile__ ("int $0x40" : "=a"(t) : "a"(3));

	return t;
}

/* fn 18.16 / 18.17: free and allocated memory, in kilobytes. */
static uint32_t kos_meminfo(uint32_t which)
{
	uint32_t v;

	__asm__ __volatile__ ("int $0x40" : "=a"(v) : "a"(18), "b"(which));

	return v;
}

/* fn 37.0: mouse position relative to the screen, (x << 16) | y. */
static uint32_t kos_mouse_pos(void)
{
	uint32_t p;

	__asm__ __volatile__ ("int $0x40" : "=a"(p) : "a"(37), "b"(0));

	return p;
}

/* fn 9: process information for this task (slot -1) into a 1024-byte block.
 * Carries CPU usage counters and window geometry, both of which move. */
static void kos_procinfo(unsigned char buf[1024])
{
	__asm__ __volatile__ ("int $0x40"
			      :
			      : "a"(9), "b"(buf), "c"(-1)
			      : "memory");
}

/* One raw measurement block. Layout is irrelevant -- it is hashed. */
struct nsk_entropy_sample {
	uint32_t tsc[16];
	uint32_t ticks;
	uint32_t clock;
	uint32_t mem_free;
	uint32_t mem_used;
	uint32_t mouse;
	uint32_t counter;
	uintptr_t stack_addr;
	uintptr_t heap_addr;
	unsigned char proc[1024];
};

static void nsk_entropy_sample(struct nsk_entropy_sample *s, uint32_t counter)
{
	void *heap;
	int i;

	/* Interleave RDTSC with syscalls: back-to-back reads differ by a
	 * near-constant, whereas a read either side of a kernel entry picks up
	 * scheduling and interrupt jitter. */
	for (i = 0; i < (int)(sizeof(s->tsc) / sizeof(s->tsc[0])); i++) {
		s->tsc[i] = (uint32_t) nsk_rdtsc();
		s->ticks = nsk_ticks_cs();
	}

	s->clock = kos_clock();
	s->mem_free = kos_meminfo(16);
	s->mem_used = kos_meminfo(17);
	s->mouse = kos_mouse_pos();
	s->counter = counter;
	s->stack_addr = (uintptr_t)&heap;

	heap = malloc(1 + (counter & 63));
	s->heap_addr = (uintptr_t)heap;
	free(heap);

	kos_procinfo(s->proc);
}

/* mbedTLS entropy callback: fill len bytes by hashing a fresh sample block per
 * 32-byte chunk, the counter making each chunk a different hash of a
 * re-measured machine. */
static int nsk_entropy_poll(void *data, unsigned char *out, size_t len,
			    size_t *olen)
{
	struct nsk_entropy_sample *s;
	unsigned char digest[32];
	uint32_t counter = 0;
	size_t done = 0;

	(void)data;

	/* 1 KiB of process info makes this too big for the stack of a
	 * ColibriOS thread. */
	s = malloc(sizeof(*s));
	if (s == NULL) {
		*olen = 0;
		return MBEDTLS_ERR_ENTROPY_SOURCE_FAILED;
	}

	while (done < len) {
		size_t chunk = len - done;

		memset(s, 0, sizeof(*s));
		nsk_entropy_sample(s, counter++);

		if (mbedtls_sha256((const unsigned char *)s, sizeof(*s),
				       digest, 0) != 0) {
			free(s);
			*olen = 0;
			return MBEDTLS_ERR_ENTROPY_SOURCE_FAILED;
		}

		if (chunk > sizeof(digest)) {
			chunk = sizeof(digest);
		}
		memcpy(out + done, digest, chunk);
		done += chunk;
	}

	memset(digest, 0, sizeof(digest));
	memset(s, 0, sizeof(*s));
	free(s);

	*olen = len;
	return 0;
}

/* ---- the PSA seed ------------------------------------------------------- */

/* PSA seeds its own DRBG through kos_rng.c, from jitterentropy: 2.5-3 s of
 * CPU under QEMU/TCG, which every new process paid on its first DNS query
 * or TLS handshake (autotest 2026-12-14: "Download" +61 %). So the profile
 * keeps a seed. Each start hashes it, with a fresh sample, into this
 * process's key and into the next file, and rewrites the file before the
 * key is used. No file yet: jitterentropy runs in a thread while the
 * browser starts, and the first PSA call waits only if it is not done. */

/* libs/mbedtls-4.1.0/tf-psa-crypto/platform/kos_rng.c */
void kos_rng_set_source(int (*fn)(unsigned char *out, size_t len));
int kos_rng_collect(unsigned char *out, size_t len);

#define NSK_SEED_LEN 64
#define NSK_SEED_STACK (64u * 1024u)

static char nsk_seed_path[300];
static unsigned char nsk_seed_key[32];
static uint32_t nsk_seed_ctr;
/* 0 none, 1 thread running, 2 key ready, -1 thread failed */
static volatile int nsk_seed_state;
static volatile uint32_t nsk_seed_thread_cs;
static int nsk_psa_armed;
static uint8_t nsk_seed_stack[NSK_SEED_STACK] __attribute__((aligned(16)));

/* SHA-256(label, in, a fresh sample) */
static int nsk_seed_hash(const char *label, const unsigned char *in,
			 size_t inlen, uint32_t ctr, unsigned char out[32])
{
	struct nsk_entropy_sample *s = malloc(sizeof(*s));
	mbedtls_sha256_context c;
	int ret;

	if (s == NULL)
		return -1;
	memset(s, 0, sizeof(*s));
	nsk_entropy_sample(s, ctr);

	mbedtls_sha256_init(&c);
	ret = mbedtls_sha256_starts(&c, 0);
	if (ret == 0)
		ret = mbedtls_sha256_update(&c, (const unsigned char *)label,
					    strlen(label) + 1);
	if (ret == 0)
		ret = mbedtls_sha256_update(&c, in, inlen);
	if (ret == 0)
		ret = mbedtls_sha256_update(&c, (const unsigned char *)s,
					    sizeof(*s));
	if (ret == 0)
		ret = mbedtls_sha256_finish(&c, out);
	mbedtls_sha256_free(&c);

	memset(s, 0, sizeof(*s));
	free(s);
	return ret;
}

/* Seed material -> the next file, then this process's key. Different
 * labels: the file left on disc says nothing about the key. need_write:
 * a seed read from the file must not be used unless it was replaced. */
static int nsk_seed_take(const unsigned char in[NSK_SEED_LEN], int need_write)
{
	unsigned char next[NSK_SEED_LEN];
	int wrote = 0;
	int ret = -1;

	if (nsk_seed_hash("next0", in, NSK_SEED_LEN, 0, next) == 0 &&
	    nsk_seed_hash("next1", in, NSK_SEED_LEN, 1, next + 32) == 0 &&
	    _ksys_file_create(nsk_seed_path).status == 0 &&
	    _ksys_file_write(nsk_seed_path, 0, NSK_SEED_LEN,
			     next).status == 0)
		wrote = 1;
	if ((wrote || !need_write) &&
	    nsk_seed_hash("key", in, NSK_SEED_LEN, 2, nsk_seed_key) == 0)
		ret = 0;

	memset(next, 0, sizeof(next));
	return ret;
}

/* kos_rng.c's source once the key is ready */
static int nsk_seed_source(unsigned char *out, size_t len)
{
	unsigned char d[32];

	while (len > 0) {
		size_t n = len < sizeof(d) ? len : sizeof(d);

		if (nsk_seed_hash("psa", nsk_seed_key, sizeof(nsk_seed_key),
				  nsk_seed_ctr++, d) != 0)
			return -1;
		memcpy(out, d, n);
		out += n;
		len -= n;
	}
	memset(d, 0, sizeof(d));
	return 0;
}

/* No seed file: jitterentropy off the main thread. Raw syscalls for the
 * file, like the other NetSurf threads. */
static void nsk_seed_thread(void)
{
	unsigned char in[NSK_SEED_LEN];
	uint32_t t0;
	int ok;

	nsk_thread_init(nsk_seed_stack, nsk_seed_stack + NSK_SEED_STACK);
	t0 = nsk_ticks_cs();

	ok = kos_rng_collect(in, sizeof(in)) == 0 &&
	     nsk_seed_take(in, 0) == 0;
	memset(in, 0, sizeof(in));

	nsk_seed_thread_cs = nsk_ticks_cs() - t0;
	nsk_thread_fini();
	__asm__ __volatile__("" ::: "memory");
	nsk_seed_state = ok ? 2 : -1;
	_ksys_exit();
}

void nsk_random_early(const char *profile_dir)
{
	unsigned char in[NSK_SEED_LEN];
	ksys_file_status_t st;

	if (nsk_psa_armed || nsk_seed_state != 0 || profile_dir == NULL ||
	    strlen(profile_dir) + sizeof("rngseed.bin") > sizeof(nsk_seed_path))
		return;
	strcpy(nsk_seed_path, profile_dir);
	strcat(nsk_seed_path, "rngseed.bin");

	st = _ksys_file_read(nsk_seed_path, 0, sizeof(in), in);
	if ((st.status == 0 || st.status == 6) && st.rw_bytes == sizeof(in) &&
	    nsk_seed_take(in, 1) == 0) {
		nsk_seed_state = 2;
		nsk_log("RNGSEED file\n");
	} else {
		nsk_seed_state = 1;
		if (_ksys_create_thread(nsk_seed_thread,
					nsk_seed_stack + NSK_SEED_STACK) <= 0) {
			nsk_seed_state = 0;
			nsk_log("RNGSEED no file, no thread\n");
		} else {
			nsk_log("RNGSEED no file, thread\n");
		}
	}
	memset(in, 0, sizeof(in));
}

int nsk_psa_init(void)
{
	if (!nsk_psa_armed) {
		char b[80];

		nsk_psa_armed = 1;
		if (nsk_seed_state == 1) {
			uint32_t t0 = nsk_ticks_cs();

			/* 30 s cap: a thread that died never reports */
			while (nsk_seed_state == 1 &&
			       nsk_ticks_cs() - t0 < 3000)
				_ksys_delay(1);
			snprintf(b, sizeof(b), "RNGSEED waited %ucs st=%d\n",
				 (unsigned)(nsk_ticks_cs() - t0),
				 nsk_seed_state);
			nsk_log(b);
		}
		if (nsk_seed_thread_cs != 0) {
			snprintf(b, sizeof(b), "RNGSEED thread %ucs st=%d\n",
				 (unsigned)nsk_seed_thread_cs,
				 nsk_seed_state);
			nsk_log(b);
		}
		if (nsk_seed_state == 2)
			kos_rng_set_source(nsk_seed_source);
	}
	return psa_crypto_init() == PSA_SUCCESS ? 0 : -1;
}

/* ---- the generator ------------------------------------------------------ */

static mbedtls_entropy_context g_entropy;
static mbedtls_ctr_drbg_context g_drbg;
static int g_state;		/* 0 unseeded, 1 ready, -1 failed */

static const unsigned char nsk_drbg_pers[] = "nskolibrios/random";

static int nsk_random_init(void)
{
	if (g_state != 0) {
		return g_state == 1 ? 0 : -1;
	}

	/* mbedTLS 4 runs CTR_DRBG's AES through PSA */
	if (nsk_psa_init() != 0) {
		g_state = -1;
		return -1;
	}

	mbedtls_entropy_init(&g_entropy);
	mbedtls_ctr_drbg_init(&g_drbg);

	/* Threshold 32: never seed from fewer than 32 bytes of this source.
	 * STRONG says the accumulator may seed from it alone -- there is no
	 * second source to wait for. */
	if (mbedtls_entropy_add_source(&g_entropy, nsk_entropy_poll, NULL, 32,
				       MBEDTLS_ENTROPY_SOURCE_STRONG) != 0) {
		g_state = -1;
		return -1;
	}

	if (mbedtls_ctr_drbg_seed(&g_drbg, mbedtls_entropy_func, &g_entropy,
				  nsk_drbg_pers,
				  sizeof(nsk_drbg_pers) - 1) != 0) {
		g_state = -1;
		return -1;
	}

	/* Reseed from a fresh poll every 4096 requests rather than mbedTLS's
	 * default 10000: polls get better the longer the browser runs, so
	 * pulling them in sooner is worth the cost, and the cost is a few
	 * syscalls a few times an hour. */
	mbedtls_ctr_drbg_set_reseed_interval(&g_drbg, 4096);

	g_state = 1;
	return 0;
}

int nsk_random_bytes(void *out, size_t len)
{
	if (len == 0) {
		return 0;
	}

	if (nsk_random_init() != 0) {
		return -1;
	}

	/* CTR_DRBG caps a single request; loop rather than making callers
	 * care, since a page asking for a big buffer is not an error. */
	while (len > 0) {
		size_t chunk = len;

		if (chunk > MBEDTLS_CTR_DRBG_MAX_REQUEST) {
			chunk = MBEDTLS_CTR_DRBG_MAX_REQUEST;
		}
		if (mbedtls_ctr_drbg_random(&g_drbg, out, chunk) != 0) {
			return -1;
		}
		out = (unsigned char *)out + chunk;
		len -= chunk;
	}

	return 0;
}
