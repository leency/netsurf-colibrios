/* Host harness: would this sheet make the late-sheet delta go WIDE?
 *
 * When a stylesheet lands after the document is boxed,
 * html_css_late_sheet_cb() asks libcss for the sheets' SUBJECT KEYS -- the
 * tag/class/id a rule's subject is keyed on -- and drops only the cached
 * selections of elements carrying one of them. If that key set cannot be
 * captured the delta is "wide": the whole style cache is flushed and the
 * document is re-boxed from scratch. On ibm.com that is 1200 selects and
 * ~3 seconds, six times over a load.
 *
 * Two things make it wide (css.c, nsk_sheet_delta_add):
 *   - a subject with no usable name at all (a bare `*`), reported as a NULL
 *     name;
 *   - more than NSK_SHEET_DELTA_MAX distinct names, the fill cap of the
 *     1024-slot open-addressed table.
 *
 * This prints both numbers for a sheet, so the cap can be set from what real
 * component CSS actually carries rather than guessed.
 *
 *   ./build-featscan.sh && ./featscan.exe sheet.css [more.css ...]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <libcss/libcss.h>

#define SLOTS 65536u

struct census {
	lwc_string *names[SLOTS];
	unsigned int n;
	unsigned int nulls;
	unsigned int reports;
};

static css_error resolve_url(void *pw, const char *base,
		lwc_string *rel, lwc_string **abs)
{
	(void) pw; (void) base;
	*abs = lwc_string_ref(rel);
	return CSS_OK;
}

static void add(struct census *c, lwc_string *name)
{
	lwc_hash hash;
	unsigned int probe, i;

	if (lwc_string_caseless_hash_value(name, &hash) != lwc_error_ok)
		return;

	for (probe = 0; probe < SLOTS; probe++) {
		i = (hash + probe) & (SLOTS - 1);
		if (c->names[i] == NULL) {
			c->names[i] = lwc_string_ref(name);
			c->n++;
			return;
		}
		{
			bool eq = false;

			if (lwc_string_caseless_isequal(c->names[i], name,
					&eq) == lwc_error_ok && eq)
				return;
		}
	}
}

static css_error feature_cb(void *pw, css_selector_feature feature,
		lwc_string *name, int32_t a, int32_t b)
{
	struct census *c = pw;

	(void) a; (void) b;
	if (feature != CSS_SELECTOR_FEATURE_SUBJECT_KEY)
		return CSS_OK;

	c->reports++;
	if (name == NULL)
		c->nulls++;
	else
		add(c, name);

	return CSS_OK;
}

static int one(const char *path)
{
	css_stylesheet_params params;
	css_stylesheet *sheet = NULL;
	struct census c;
	FILE *f = fopen(path, "rb");
	char *buf;
	long sz;
	size_t n;

	if (f == NULL) {
		perror(path);
		return 2;
	}
	fseek(f, 0, SEEK_END);
	sz = ftell(f);
	fseek(f, 0, SEEK_SET);
	buf = malloc(sz + 1);
	n = fread(buf, 1, sz, f);
	buf[n] = '\0';
	fclose(f);

	memset(&params, 0, sizeof(params));
	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_DEFAULT;
	params.charset = "UTF-8";
	params.url = "http://example.com/";
	params.resolve = resolve_url;

	if (css_stylesheet_create(&params, &sheet) != CSS_OK) {
		fprintf(stderr, "%s: create failed\n", path);
		return 2;
	}
	css_stylesheet_append_data(sheet, (const uint8_t *) buf, n);
	css_stylesheet_data_done(sheet);

	memset(&c, 0, sizeof(c));
	if (css_stylesheet_scan_features(sheet, feature_cb, &c) != CSS_OK) {
		printf("%-34s scan FAILED -> wide\n", path);
	} else {
		printf("%-34s %7u bytes  subjects=%-6u distinct keys=%-5u "
			"unkeyable=%-4u  -> %s (cap 768)\n",
			path, (unsigned) n, c.reports, c.n, c.nulls,
			(c.nulls > 0 || c.n > 768) ? "WIDE" : "narrow");
	}

	{
		unsigned int i;

		for (i = 0; i < SLOTS; i++)
			if (c.names[i] != NULL)
				lwc_string_unref(c.names[i]);
	}
	css_stylesheet_destroy(sheet);
	free(buf);
	return 0;
}

int main(int argc, char **argv)
{
	int i, rc = 0;

	if (argc < 2) {
		fprintf(stderr, "usage: featscan <sheet.css> [...]\n");
		return 2;
	}
	for (i = 1; i < argc; i++)
		rc |= one(argv[i]);
	return rc;
}
