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
#include <stdlib.h>
#include <string.h>

/* mbedTLS 4: low-level crypto lives in mbedtls/private/ behind this */
#define MBEDTLS_DECLARE_PRIVATE_IDENTIFIERS
#include "mbedtls/private/ctr_drbg.h"
#include "mbedtls/private/entropy.h"
#include "mbedtls/private/sha256.h"
#include "psa/crypto.h"

#include "kolibrios/kolibri_random.h"
#include "kolibrios/kolibri_time.h"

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
	if (psa_crypto_init() != PSA_SUCCESS) {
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
