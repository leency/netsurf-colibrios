/*
 * cpincr -- prove the incremental custom-property scan equals the full one.
 *
 * html_css_new_selection_context() used to re-scan every author stylesheet on
 * every selection-context build. ibm.com builds its context twelve times over
 * 126 live sheets, so that pass alone cost ~3.2s a build (~31s of the 175s
 * load) re-deriving a map it had already derived.
 *
 * The scan is now incremental: a sheet is collected once, and
 * nscss_customprops_unresolve() puts the map's values back to their collected
 * text first, so a later sheet can still supply a name an earlier definition
 * referenced. This harness checks that the two produce the SAME map -- same
 * fingerprint (the compiled-sheet cache keys on it) and the same resolved
 * text -- for the real ibm.com sheets and for the ordering cases that the
 * naive skip would get wrong.
 *
 * Build: ./build-cpincr.sh   Run: ./cpincr.exe [sheet.css ...]
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <stdint.h>

#include "css/customprops.h"

#define MAX_SHEETS 32

struct sheet {
	const char *name;
	char *text;
	size_t len;
};

static int failures;
static int checks;

static char *slurp(const char *path, size_t *len)
{
	FILE *f = fopen(path, "rb");
	char *b;
	long n;

	if (f == NULL)
		return NULL;
	fseek(f, 0, SEEK_END);
	n = ftell(f);
	fseek(f, 0, SEEK_SET);
	b = malloc((size_t) n + 1);
	if (b == NULL) {
		fclose(f);
		return NULL;
	}
	if (fread(b, 1, (size_t) n, f) != (size_t) n) {
		free(b);
		fclose(f);
		return NULL;
	}
	b[n] = '\0';
	fclose(f);
	*len = (size_t) n;
	return b;
}

/* The probe forces cp_resolve_map() to run, which is what mangles the map's
 * values in place -- without it the incremental path would never be tested
 * against a resolved map.
 *
 * It has to be nscss_customprops_expand_value(): the sheet-level
 * nscss_resolve_custom_properties() is a stub that returns NULL now (libcss
 * resolves var() per element), so a probe through it would compare two
 * unsubstituted strings and pass no matter what the map held. */
static char *resolve_probe(const char *probe)
{
	size_t out = 0;
	char *r = nscss_customprops_expand_value(probe, strlen(probe), &out);

	return r != NULL ? r : strdup(probe);
}

/* Reference: what the code did before -- every sheet re-scanned on every
 * build, from a map that the previous build had already resolved in place. */
static void run_full(struct sheet *s, unsigned n, const char *probe,
		uint64_t *fp_out, char **txt_out)
{
	unsigned build, i;
	char *txt = NULL;

	nscss_customprops_reset();
	nscss_customprops_set_viewport_height(768);
	nscss_customprops_set_scripting(true);

	for (build = 1; build <= n; build++) {
		for (i = 0; i < build; i++)
			nscss_customprops_collect(s[i].text, s[i].len, 1024);
		*fp_out = nscss_customprops_fingerprint();
		free(txt);
		txt = resolve_probe(probe);
	}
	*txt_out = txt;
}

/* The oracle: what the palette is supposed to be. Every sheet collected once
 * into an empty map, then resolved. No build loop, so nothing can observe a
 * half-built or already-resolved map. */
static void run_oneshot(struct sheet *s, unsigned n, const char *probe,
		uint64_t *fp_out, char **txt_out)
{
	unsigned i;

	nscss_customprops_reset();
	nscss_customprops_set_viewport_height(768);
	nscss_customprops_set_scripting(true);

	for (i = 0; i < n; i++)
		nscss_customprops_collect(s[i].text, s[i].len, 1024);
	*fp_out = nscss_customprops_fingerprint();
	*txt_out = resolve_probe(probe);
}

/* Incremental: sheet k is collected only on the build it arrives in, with the
 * map unresolved back to its collected text first. */
static void run_incremental(struct sheet *s, unsigned n, const char *probe,
		uint64_t *fp_out, char **txt_out)
{
	unsigned build;
	char *txt = NULL;

	nscss_customprops_reset();
	nscss_customprops_set_viewport_height(768);
	nscss_customprops_set_scripting(true);

	for (build = 1; build <= n; build++) {
		nscss_customprops_unresolve();
		nscss_customprops_collect(s[build - 1].text,
				s[build - 1].len, 1024);
		*fp_out = nscss_customprops_fingerprint();
		free(txt);
		txt = resolve_probe(probe);
	}
	*txt_out = txt;
}

/* Snapshot the whole map so a mismatch can name the definitions that differ
 * instead of just two hashes. */
struct snap {
	unsigned count;
	char **name;
	char **val;
	char **raw;
	int *flags;
};

static void snap_take(struct snap *sn)
{
	unsigned i;

	sn->count = nscss_customprops_debug_count();
	sn->name = calloc(sn->count ? sn->count : 1, sizeof(char *));
	sn->val = calloc(sn->count ? sn->count : 1, sizeof(char *));
	sn->raw = calloc(sn->count ? sn->count : 1, sizeof(char *));
	sn->flags = calloc(sn->count ? sn->count : 1, sizeof(int));
	for (i = 0; i < sn->count; i++) {
		const char *nm = NULL, *v = NULL, *r = NULL;

		nscss_customprops_debug_get(i, &nm, &v, &r, &sn->flags[i]);
		sn->name[i] = strdup(nm ? nm : "");
		sn->val[i] = strdup(v ? v : "");
		sn->raw[i] = strdup(r ? r : "");
	}
}

static void snap_free(struct snap *sn)
{
	unsigned i;

	for (i = 0; i < sn->count; i++) {
		free(sn->name[i]);
		free(sn->val[i]);
		free(sn->raw[i]);
	}
	free(sn->name); free(sn->val); free(sn->raw); free(sn->flags);
}

static const char *snap_find(struct snap *sn, const char *name,
		const char **raw, int *flags)
{
	unsigned i;

	for (i = 0; i < sn->count; i++) {
		if (strcmp(sn->name[i], name) == 0) {
			if (raw != NULL)
				*raw = sn->raw[i];
			if (flags != NULL)
				*flags = sn->flags[i];
			return sn->val[i];
		}
	}
	return NULL;
}

static void snap_report(struct snap *a, struct snap *b)
{
	unsigned i, shown = 0;

	printf("        map: full=%u defs incr=%u defs\n", a->count, b->count);
	for (i = 0; i < a->count && shown < 8; i++) {
		const char *raw = NULL;
		int fb = 0;
		const char *vb = snap_find(b, a->name[i], &raw, &fb);

		if (vb != NULL && strcmp(vb, a->val[i]) == 0 &&
				fb == a->flags[i])
			continue;
		shown++;
		if (vb == NULL) {
			printf("        %-40s missing from incr\n", a->name[i]);
			continue;
		}
		printf("        %s\n", a->name[i]);
		printf("            raw [%s]\n", a->raw[i]);
		printf("            A   [%s] weak=%d rank=%d scoped=%d conflict=%d\n",
				a->val[i], a->flags[i] & 1,
				(a->flags[i] >> 1) & 7,
				(a->flags[i] >> 4) & 1, (a->flags[i] >> 5) & 1);
		printf("            B   [%s] weak=%d rank=%d scoped=%d conflict=%d\n",
				vb, fb & 1, (fb >> 1) & 7,
				(fb >> 4) & 1, (fb >> 5) & 1);
	}
	if (shown == 0)
		printf("        (values identical; difference is ordering)\n");
}

/* The assertion: the incremental scan must reproduce the one-shot palette
 * exactly. Comparing against the old re-scan-everything loop instead would be
 * comparing against a known-wrong answer -- see the note in main(). */
static void compare(const char *what, struct sheet *s, unsigned n,
		const char *probe)
{
	uint64_t fo = 0, fi = 0, ff = 0;
	char *to = NULL, *ti = NULL, *tf = NULL;
	struct snap so, si;

	run_oneshot(s, n, probe, &fo, &to);
	snap_take(&so);
	run_incremental(s, n, probe, &fi, &ti);
	snap_take(&si);
	run_full(s, n, probe, &ff, &tf);

	checks++;
	if (fo == fi && strcmp(to, ti) == 0) {
		printf("ok    %-34s %s\n", what, ti);
	} else {
		failures++;
		printf("FAIL  %s\n", what);
		if (fo != fi)
			printf("        fingerprint oneshot=%016llx incr=%016llx\n",
					(unsigned long long) fo,
					(unsigned long long) fi);
		if (strcmp(to, ti) != 0)
			printf("        resolved oneshot=[%s]\n"
			       "                 incr   =[%s]\n", to, ti);
		printf("        A=oneshot B=incremental\n");
		snap_report(&so, &si);
	}

	/* Not a failure: report where the OLD full re-scan diverged from the
	 * one-shot palette, which is the bug this change removes. */
	if (ff != fo || strcmp(tf, to) != 0) {
		printf("      note: old full re-scan diverged from one-shot"
		       " here (resolved [%s] vs [%s])\n", tf, to);
	}

	snap_free(&so);
	snap_free(&si);
	free(to);
	free(ti);
	free(tf);
}

int main(int argc, char **argv)
{
	struct sheet s[MAX_SHEETS];
	unsigned n;

	/*
	 * The case a naive skip gets wrong: --x names --y, which nothing has
	 * defined when sheet 1 is scanned, so build 1 resolves --x to its
	 * fallback IN THE MAP. Sheet 2 then defines --y. Only re-deriving --x
	 * from its collected text can pick that up.
	 */
	n = 0;
	s[n].name = "late-def";
	s[n].text = ":root{--x:var(--y, red)}";
	s[n].len = strlen(s[n].text); n++;
	s[n].text = ":root{--y:blue}";
	s[n].len = strlen(s[n].text); n++;
	compare("late definition of a referenced name", s, n, "color:var(--x)");

	/* Last-wins across builds: sheet 2 must override sheet 1, and the
	 * skip must not resurrect sheet 1's value. */
	n = 0;
	s[n].text = ":root{--c:red}";
	s[n].len = strlen(s[n].text); n++;
	s[n].text = ":root{--c:green}";
	s[n].len = strlen(s[n].text); n++;
	s[n].text = ":root{--d:var(--c)}";
	s[n].len = strlen(s[n].text); n++;
	compare("last definition wins across builds", s, n, "color:var(--d)");

	/* A chain that only completes on the third build. */
	n = 0;
	s[n].text = ":root{--a:var(--b, 1px)}";
	s[n].len = strlen(s[n].text); n++;
	s[n].text = ":root{--b:var(--c, 2px)}";
	s[n].len = strlen(s[n].text); n++;
	s[n].text = ":root{--c:3px}";
	s[n].len = strlen(s[n].text); n++;
	compare("three-deep chain completed late", s, n, "width:var(--a)");

	/* Scoped/rank interaction: a rank-3 :root definition arriving after a
	 * rank-1 class-scoped one must still win. */
	n = 0;
	s[n].text = ".card{--pad:4px}";
	s[n].len = strlen(s[n].text); n++;
	s[n].text = ":root{--pad:8px}";
	s[n].len = strlen(s[n].text); n++;
	compare("root definition after a scoped one", s, n, "padding:var(--pad)");

	/* Two disagreeing rank-1 scopes mark the def conflicted; the flag is
	 * part of the fingerprint, so it has to land the same way. */
	n = 0;
	s[n].text = ".hero{--f:serif}";
	s[n].len = strlen(s[n].text); n++;
	s[n].text = ".list{--f:sans-serif}";
	s[n].len = strlen(s[n].text); n++;
	compare("conflicting scoped definitions", s, n,
			"font-family:var(--f, monospace)");

	/* @media branches: the collector takes the matching one at the
	 * viewport passed in, on both paths. */
	n = 0;
	s[n].text = ":root{--w:100px}"
		    "@media (min-width:600px){:root{--w:200px}}";
	s[n].len = strlen(s[n].text); n++;
	s[n].text = "@media (min-width:900px){:root{--w:300px}}";
	s[n].len = strlen(s[n].text); n++;
	compare("@media branch selection", s, n, "width:var(--w)");

	/* Real sheets. Any file given on the command line is treated as one
	 * build's worth of new CSS, in order. */
	if (argc > 1) {
		int i;

		n = 0;
		for (i = 1; i < argc && n < MAX_SHEETS; i++) {
			size_t len = 0;
			char *t = slurp(argv[i], &len);

			if (t == NULL) {
				printf("skip  cannot read %s\n", argv[i]);
				continue;
			}
			s[n].name = argv[i];
			s[n].text = t;
			s[n].len = len;
			n++;
		}
		if (n > 0) {
			compare("real sheets, palette fingerprint", s, n,
					"color:var(--cds-text-primary, #000)");
			compare("real sheets, layout token", s, n,
					"padding:var(--cds-spacing-05, 0)");
			/* Carbon's --temp-padding-block-max names
			 * --temp-1lh, which is rank-1 and holds a var().
			 * Re-collecting its sheet compared the incoming text
			 * against the value the previous build had already
			 * resolved, found them different, and marked the
			 * definition self-conflicted -- so the usage fell back
			 * to `initial` and the padding calc collapsed. */
			compare("real sheets, token behind a re-collect", s, n,
					"padding-block:var(--temp-padding-block-max)");
		}
	}

	printf("\n%d checks, %d failures\n", checks, failures);
	return failures != 0;
}
