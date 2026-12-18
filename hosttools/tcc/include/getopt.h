/* Minimal getopt() for host tools built with tcc (Windows has no getopt).
 * nsgenbind only uses plain short-option getopt() + optarg/optind/optopt. */
#ifndef NSK_SHIM_GETOPT_H
#define NSK_SHIM_GETOPT_H
extern char *optarg;
extern int optind, opterr, optopt;
int getopt(int argc, char *const argv[], const char *optstring);
#endif
