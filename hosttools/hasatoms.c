/* Host harness for the :has() atom reporting (css_stylesheet_scan_features).
 *
 * Parses a CSS file and prints every HAS_ATOM / HAS_ATOM_REACH emission in
 * order, with the plain features around them for context -- which is how an
 * unexpected NULL ("unbounded") report gets traced back to the selector that
 * produced it. Built by build-hasatoms.sh with tcc, libcss straight from
 * source, same as adcsstest.
 *
 * Usage: hasatoms.exe <sheet.css> [-v]
 *   default: only HAS_ATOM* lines and a summary
 *   -v:      every feature emission
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <libcss/libcss.h>

static css_error resolve_url(void *pw, const char *base,
		lwc_string *rel, lwc_string **abs)
{
	(void) pw; (void) base;
	*abs = lwc_string_ref(rel);
	return CSS_OK;
}

static int verbose;
static unsigned counts[64];
static unsigned reach_null, subj_null, hover_null, state_null;

static const char *feature_name(css_selector_feature f)
{
	switch (f) {
	case CSS_SELECTOR_FEATURE_CLASS: return "class";
	case CSS_SELECTOR_FEATURE_ID: return "id";
	case CSS_SELECTOR_FEATURE_ATTRIBUTE: return "attr";
	case CSS_SELECTOR_FEATURE_PSEUDO_CLASS: return "pseudo";
	case CSS_SELECTOR_FEATURE_SIBLING: return "sibling";
	case CSS_SELECTOR_FEATURE_PSEUDO_CLASS_NON_SUBJECT: return "pseudo-ns";
	case CSS_SELECTOR_FEATURE_CLASS_NON_SUBJECT: return "class-ns";
	case CSS_SELECTOR_FEATURE_ID_NON_SUBJECT: return "id-ns";
	case CSS_SELECTOR_FEATURE_ATTRIBUTE_NON_SUBJECT: return "attr-ns";
	case CSS_SELECTOR_FEATURE_SIBLING_NON_SUBJECT: return "sibling-ns";
	case CSS_SELECTOR_FEATURE_CLASS_SIBLING: return "class-sib";
	case CSS_SELECTOR_FEATURE_ID_SIBLING: return "id-sib";
	case CSS_SELECTOR_FEATURE_ATTRIBUTE_SIBLING: return "attr-sib";
	case CSS_SELECTOR_FEATURE_HAS_ATOM: return "HAS-ATOM";
	case CSS_SELECTOR_FEATURE_HAS_ATOM_REACH: return "HAS-REACH";
	case CSS_SELECTOR_FEATURE_HOVER_ATOM: return "HOVER-ATOM";
	case CSS_SELECTOR_FEATURE_HOVER_ATOM_TAG: return "HOVER-TAG";
	case CSS_SELECTOR_FEATURE_HAS_STATE: return "HAS-STATE";
	default: return "?";
	}
}

/* Ring of the most recent plain features, dumped when a NULL atom lands so
 * the offending selector can be recognised. */
static char ring[16][96];
static int ring_n;

static css_error feature_cb(void *pw, css_selector_feature feature,
		lwc_string *name, int32_t a, int32_t b)
{
	char line[96];

	(void) pw; (void) a; (void) b;

	snprintf(line, sizeof(line), "%-10s %s", feature_name(feature),
		 name != NULL ? lwc_string_data(name) : "(NULL)");

	if ((int) feature < 64)
		counts[feature]++;

	if (feature == CSS_SELECTOR_FEATURE_HOVER_ATOM ||
	    feature == CSS_SELECTOR_FEATURE_HOVER_ATOM_TAG) {
		if (name == NULL) {
			int i;

			hover_null++;
			printf("---- NULL hover atom; recent context: ----\n");
			for (i = 0; i < 16; i++)
				printf("  %s\n", ring[(ring_n + i) & 15]);
			printf("  %s   <<<<\n", line);
		} else {
			printf("%s\n", line);
		}
	} else if (feature == CSS_SELECTOR_FEATURE_HAS_STATE) {
		/* Which STATES a :has() argument can see. Unlike the atoms,
		 * a NULL here is not a failure to report on -- it is the
		 * answer "an argument hides something", and the caller that
		 * asks about checkedness must then assume the worst. */
		if (name == NULL)
			state_null++;
		printf("%s\n", line);
	} else if (feature == CSS_SELECTOR_FEATURE_HAS_ATOM ||
	    feature == CSS_SELECTOR_FEATURE_HAS_ATOM_REACH) {
		if (name == NULL) {
			int i;

			if (feature == CSS_SELECTOR_FEATURE_HAS_ATOM_REACH)
				reach_null++;
			else
				subj_null++;
			printf("---- NULL atom; recent context: ----\n");
			for (i = 0; i < 16; i++)
				printf("  %s\n",
				       ring[(ring_n + i) & 15]);
			printf("  %s   <<<<\n", line);
		} else if (verbose) {
			printf("%s\n", line);
		}
	} else if (verbose) {
		printf("%s\n", line);
	}

	snprintf(ring[ring_n & 15], sizeof(ring[0]), "%s", line);
	ring_n++;

	return CSS_OK;
}

int main(int argc, char **argv)
{
	css_stylesheet_params params;
	css_stylesheet *sheet;
	FILE *f;
	char *buf;
	long n;

	if (argc < 2) {
		fprintf(stderr, "usage: hasatoms <sheet.css> [-v]\n");
		return 2;
	}
	verbose = argc > 2 && strcmp(argv[2], "-v") == 0;

	f = fopen(argv[1], "rb");
	if (f == NULL) { perror(argv[1]); return 2; }
	fseek(f, 0, SEEK_END);
	n = ftell(f);
	fseek(f, 0, SEEK_SET);
	buf = malloc(n + 1);
	if (fread(buf, 1, n, f) != (size_t) n) { perror("read"); return 2; }
	buf[n] = '\0';
	fclose(f);

	memset(&params, 0, sizeof(params));
	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_DEFAULT;
	params.url = "http://test/";
	params.resolve = resolve_url;

	if (css_stylesheet_create(&params, &sheet) != CSS_OK) {
		fprintf(stderr, "create failed\n");
		return 2;
	}
	{
		css_error e = css_stylesheet_append_data(sheet,
				(const uint8_t *) buf, n);
		if (e != CSS_OK && e != CSS_NEEDDATA)
			fprintf(stderr, "append: %d\n", (int) e);
		e = css_stylesheet_data_done(sheet);
		if (e != CSS_OK) {
			fprintf(stderr, "data_done: %d (IMPORTS_PENDING=%d)\n",
				(int) e, (int) CSS_IMPORTS_PENDING);
			if (e != CSS_IMPORTS_PENDING)
				return 2;
		}
	}

	if (css_stylesheet_scan_features(sheet, feature_cb, NULL) != CSS_OK) {
		fprintf(stderr, "scan failed\n");
		return 2;
	}

	printf("\nsummary: HAS-ATOM=%u (null %u)  HAS-REACH=%u (null %u)  "
	       "HOVER-ATOM=%u (null %u)  HAS-STATE=%u (null %u)\n",
	       counts[CSS_SELECTOR_FEATURE_HAS_ATOM],
	       subj_null,
	       counts[CSS_SELECTOR_FEATURE_HAS_ATOM_REACH],
	       reach_null,
	       counts[CSS_SELECTOR_FEATURE_HOVER_ATOM] +
	       counts[CSS_SELECTOR_FEATURE_HOVER_ATOM_TAG],
	       hover_null,
	       counts[CSS_SELECTOR_FEATURE_HAS_STATE], state_null);

	css_stylesheet_destroy(sheet);
	free(buf);
	return 0;
}
