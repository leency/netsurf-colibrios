#ifndef KOLIBRI_RANDOM_H
#define KOLIBRI_RANDOM_H

#include <stddef.h>

/* The port's single cryptographic random source.
 *
 * ColibriOS has no /dev/urandom and no kernel CSPRNG, so this is it: an
 * mbedTLS CTR_DRBG seeded from what the machine can be made to tell us about
 * itself (see kolibri_random.c). TLS handshakes and crypto.getRandomValues()
 * share it deliberately -- one seeded generator is both less code and better
 * seeded than two, since every consumer's requests keep the reseed counter
 * moving.
 *
 * Seeding happens on first use; callers do not initialise anything.
 */

/**
 * Fill a buffer with cryptographically-random bytes.
 *
 * \return 0 on success, non-zero if the generator could not be seeded, in
 *         which case the buffer is untouched -- callers must NOT fall back to
 *         anything weaker, they must fail.
 */
int nsk_random_bytes(void *out, size_t len);

/**
 * Start seeding PSA from profile_dir/rngseed.bin, or, without one, from
 * jitterentropy in a thread. Early in main(), once per process.
 */
void nsk_random_early(const char *profile_dir);

/**
 * psa_crypto_init() after the seed above is ready. Use it instead of
 * psa_crypto_init(). 0 = ok.
 */
int nsk_psa_init(void);

#endif /* KOLIBRI_RANDOM_H */
