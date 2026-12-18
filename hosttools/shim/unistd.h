/* Minimal POSIX <unistd.h> for building host tools (nsgenbind) with tcc on
 * Windows. tcc ships MinGW headers but no unistd.h; the POSIX file ops it
 * needs (close/read/write/unlink/access/dup/isatty) are declared in <io.h>,
 * and process bits in <process.h>. */
#ifndef NSK_SHIM_UNISTD_H
#define NSK_SHIM_UNISTD_H
#include <io.h>
#include <process.h>
#include <getopt.h>
#endif
