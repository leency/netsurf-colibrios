/* Time hubbub+libdom on one HTML file: parsebench FILE [daf]
 * With "daf", a default-action fetcher like the browser's is installed, so
 * every mutation event is created and dispatched. */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <dom/dom.h>
#include <parser.h>
#include "sampler.h"

static unsigned long nev;
static void msg_stub(uint32_t s, void *c, const char *m, ...) { (void)s; (void)c; (void)m; }
static void cb(struct dom_event *e, void *pw) { (void)e; (void)pw; nev++; }
static dom_default_action_callback daf(dom_string *type,
		dom_default_action_phase phase, void **pw)
{ (void)type; (void)pw; return phase == DOM_DEFAULT_ACTION_END ? cb : NULL; }

int main(int argc, char **argv)
{
	FILE *f = fopen(argv[1], "rb");
	long n; char *buf; clock_t t0, t1;
	dom_hubbub_parser_params p;
	dom_hubbub_parser *parser = NULL;
	dom_document *doc = NULL;

	fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
	buf = malloc(n); fread(buf, 1, n, f); fclose(f);
	memset(&p, 0, sizeof p);
	p.enc = "UTF-8"; p.fix_enc = true; p.msg = msg_stub;
	p.daf = (argc > 2) ? daf : NULL;
	if (getenv("SAMP")) samp_start();
	t0 = clock();
	dom_hubbub_parser_create(&p, &parser, &doc);
	dom_hubbub_parser_parse_chunk(parser, (const uint8_t *)buf, n);
	dom_hubbub_parser_completed(parser);
	t1 = clock();
	if (getenv("SAMP")) samp_dump("samples.txt");
	printf("%ld bytes, %.1f ms, events=%lu\n", n,
	       (t1 - t0) * 1000.0 / CLOCKS_PER_SEC, nev);
	return 0;
}
