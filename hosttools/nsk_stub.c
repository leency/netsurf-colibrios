#include <stdio.h>
void nsk_log(const char *s){fputs(s,stderr);}

/* gradient.c consults nsoption_bool(fast_mode) now; a zeroed table answers
 * false for every option, which is the browser's default. */
struct nsoption_stub_s {
	const char *key;
	int key_len;
	int type;
	union { int b; int i; unsigned u; char *s; const char *cs; unsigned c; } value;
};
struct nsoption_stub_s nsoptions_stub_table[512];
struct nsoption_stub_s *nsoptions = nsoptions_stub_table;
