/* Enough of <sys/select.h> for a host harness that never selects.
 *
 * utils/inet.h reaches for it on the ColibriOS branch (content/fetch.c wants
 * fd_set); tcc's Windows headers do not have it. Off Windows the system's. */
#ifndef _WIN32
#include_next <sys/select.h>
#elif !defined(NSK_SHIM_SYS_SELECT_H)
#define NSK_SHIM_SYS_SELECT_H

#define FD_SETSIZE 64

typedef struct { unsigned long fds_bits[2]; } fd_set;

#endif
