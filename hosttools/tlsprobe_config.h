/* The ColibriOS mbedTLS config, minus the bits a tcc host build cannot do.
 * None of the removals change the ClientHello. */
#include "mbedtls/config.h"
#undef MBEDTLS_HAVE_ASM
#undef MBEDTLS_AESNI_C
#undef MBEDTLS_PADLOCK_C
#undef MBEDTLS_TIMING_C
#undef MBEDTLS_NET_C
#undef MBEDTLS_HAVEGE_C
#undef MBEDTLS_ENTROPY_C
#undef MBEDTLS_SELF_TEST
#undef MBEDTLS_FS_IO
#undef MBEDTLS_ENTROPY_NV_SEED
#undef MBEDTLS_PSA_ITS_FILE_C
#undef MBEDTLS_PSA_CRYPTO_STORAGE_C
#undef MBEDTLS_CTR_DRBG_C

/* The ColibriOS config.h #undefs _WIN32 (it is not Windows over there);
 * put it back so tcc's mingw headers work on the host. */
#ifndef _WIN32
#define _WIN32 1
#endif
