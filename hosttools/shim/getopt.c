/* Compact public-domain-style getopt() for host tools (tcc/Windows).
 * Supports the short-option subset nsgenbind uses, including "x::" optional
 * arguments (GNU-style: value must be attached, -Dall not -D all). */
#include <stdio.h>
#include <string.h>

char *optarg = 0;
int optind = 1;
int opterr = 1;
int optopt = 0;

int getopt(int argc, char *const argv[], const char *optstring)
{
	static int pos = 1;              /* char index within argv[optind] */
	char *arg, *spec;
	int c;

	optarg = 0;

	if (optind >= argc)
		return -1;
	arg = argv[optind];
	if (arg[0] != '-' || arg[1] == '\0')
		return -1;               /* not an option */
	if (arg[1] == '-' && arg[2] == '\0') {   /* "--" ends options */
		optind++;
		return -1;
	}

	c = arg[pos];
	spec = strchr(optstring, c);
	if (c == ':' || spec == 0) {
		if (opterr)
			fprintf(stderr, "%s: invalid option -- '%c'\n", argv[0], c);
		optopt = c;
		if (arg[++pos] == '\0') { optind++; pos = 1; }
		return '?';
	}

	if (spec[1] == ':') {
		/* option takes an argument */
		if (arg[pos + 1] != '\0') {
			optarg = &arg[pos + 1];          /* attached: -Ifoo */
			optind++;
			pos = 1;
		} else if (spec[2] == ':') {
			optarg = 0;                      /* optional, none given */
			optind++;
			pos = 1;
		} else if (optind + 1 < argc) {
			optarg = argv[++optind];         /* separate: -I foo */
			optind++;
			pos = 1;
		} else {
			optopt = c;
			optind++;
			pos = 1;
			return (optstring[0] == ':') ? ':' : '?';
		}
	} else {
		/* plain flag */
		if (arg[++pos] == '\0') { optind++; pos = 1; }
	}
	return c;
}


/* strtof: tcc's msvcrt has strtod but not strtof. */
double strtod(const char *, char **);
float strtof(const char *s, char **endp) { return (float)strtod(s, endp); }

/* MSVCRT's _snprintf/_vsnprintf (what tcc maps snprintf/vsnprintf to) do NOT
 * null-terminate on truncation, leaving uninitialised-heap garbage in the
 * buffer. nsgenbind builds temp-file names with a slightly undersized buffer,
 * so this produced corrupted output filenames. Wrap them to always terminate. */
#include <stdarg.h>
int nsk_vsnprintf(char *b, size_t n, const char *f, va_list ap)
{
	int r = _vsnprintf(b, n, f, ap);
	if (n) b[n - 1] = 0;
	return r;
}
int nsk_snprintf(char *b, size_t n, const char *f, ...)
{
	va_list ap; int r;
	va_start(ap, f);
	r = nsk_vsnprintf(b, n, f, ap);
	va_end(ap);
	return r;
}
