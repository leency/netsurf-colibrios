/* Minimal <arpa/inet.h> for the host testcases built with tcc.
 * libparserutils' cscodec-utf16 test wants htonl/ntohl and nothing else;
 * the host is little-endian, so a byte swap is the whole story. Off Windows
 * the system header. */
#ifndef _WIN32
#include_next <arpa/inet.h>
#elif !defined(shim_arpa_inet_h_)
#define shim_arpa_inet_h_

#include <stdint.h>

static inline uint32_t htonl(uint32_t v)
{
	return ((v & 0xffu) << 24) | ((v & 0xff00u) << 8) |
	       ((v >> 8) & 0xff00u) | ((v >> 24) & 0xffu);
}

static inline uint32_t ntohl(uint32_t v) { return htonl(v); }

static inline uint16_t htons(uint16_t v)
{
	return (uint16_t) (((v & 0xffu) << 8) | ((v >> 8) & 0xffu));
}

static inline uint16_t ntohs(uint16_t v) { return htons(v); }

#endif
