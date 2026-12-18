/* Host harness for the libcss query API (src/query.c).
 *
 * css_supports() is what `CSS.supports()` and every `element.style` write
 * are routed through, so a wrong answer here is a wrong answer everywhere in
 * CSSOM at once. Checking it on the host costs a second; checking it on the
 * device costs a boot.
 *
 * Build with ./build-qtest.sh. With no arguments it runs the self-checks
 * below; given a file it evaluates one condition per line and prints
 * `1`/`0`/`E` and the condition, which is how the css3test property, value
 * and selector groups are checked in bulk without a browser.
 */

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <libcss/libcss.h>

static int failures;
static int checks;

static void expect(const char *cond, bool want)
{
	bool got = false;
	css_error error;

	checks++;

	error = css_supports(cond, strlen(cond), NULL, NULL, &got);
	if (error != CSS_OK) {
		printf("FAIL  %-52s error %d (wanted %s)\n",
		       cond, error, want ? "true" : "false");
		failures++;
		return;
	}

	if (got != want) {
		printf("FAIL  %-52s got %-5s wanted %s\n",
		       cond, got ? "true" : "false", want ? "true" : "false");
		failures++;
		return;
	}

	printf("ok    %-52s %s\n", cond, got ? "true" : "false");
}

/** A condition that is not a condition at all must be rejected, not false. */
static void expect_invalid(const char *cond)
{
	bool got = false;
	css_error error;

	checks++;

	error = css_supports(cond, strlen(cond), NULL, NULL, &got);
	if (error == CSS_OK) {
		printf("FAIL  %-52s parsed as %s, wanted CSS_INVALID\n",
		       cond, got ? "true" : "false");
		failures++;
		return;
	}

	printf("ok    %-52s invalid\n", cond);
}

static void property_list(void)
{
	uint32_t count = css_property_count();
	uint32_t i;
	bool seen_width = false;
	bool seen_display = false;

	printf("\n-- css_property_count() = %u\n", count);

	if (count == 0) {
		printf("FAIL  property list is empty\n");
		failures++;
		checks++;
		return;
	}

	for (i = 0; i < count; i++) {
		const char *name;
		size_t len;

		if (css_property_name(i, &name, &len) != CSS_OK) {
			printf("FAIL  css_property_name(%u) failed\n", i);
			failures++;
			checks++;
			return;
		}

		if (len == 5 && memcmp(name, "width", 5) == 0)
			seen_width = true;
		if (len == 7 && memcmp(name, "display", 7) == 0)
			seen_display = true;
	}

	checks += 3;
	if (!seen_width) {
		printf("FAIL  'width' missing from the property list\n");
		failures++;
	}
	if (!seen_display) {
		printf("FAIL  'display' missing from the property list\n");
		failures++;
	}

	/* Out of range must be refused rather than read past the table. */
	{
		const char *name;
		size_t len;

		if (css_property_name(count, &name, &len) == CSS_OK) {
			printf("FAIL  css_property_name(%u) accepted an out of "
			       "range index\n", count);
			failures++;
		}
	}

	printf("ok    property list has %u entries, width and display among "
	       "them\n", count);
}

/**
 * Evaluate one condition per line of a file.
 *
 * Lines are raw condition text -- `(width: 10px)`, `selector(a:has(b))` --
 * and the answer is printed ahead of the line it belongs to so the output can
 * be joined back onto whatever generated the list.
 */
static int run_file(const char *path)
{
	char line[4096];
	FILE *fh;

	fh = fopen(path, "rb");
	if (fh == NULL) {
		fprintf(stderr, "qtest: cannot open %s\n", path);
		return 2;
	}

	while (fgets(line, sizeof(line), fh) != NULL) {
		size_t len = strlen(line);
		bool got = false;
		css_error error;

		while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r'))
			line[--len] = '\0';

		if (len == 0)
			continue;

		error = css_supports(line, len, NULL, NULL, &got);
		printf("%s\t%s\n",
		       error != CSS_OK ? "E" : (got ? "1" : "0"), line);
	}

	fclose(fh);

	return 0;
}

/** Print the property list, one name per line. */
static int print_props(void)
{
	uint32_t count = css_property_count();
	uint32_t i;

	for (i = 0; i < count; i++) {
		const char *name;
		size_t len;

		if (css_property_name(i, &name, &len) != CSS_OK)
			return 2;

		printf("%.*s\n", (int) len, name);
	}

	return 0;
}

int main(int argc, char **argv)
{
	if (argc > 1 && strcmp(argv[1], "--props") == 0)
		return print_props();

	if (argc > 1)
		return run_file(argv[1]);

	printf("-- declarations the engine parses\n");
	expect("(display: block)", true);
	expect("(display: flex)", true);
	expect("(display: grid)", true);
	expect("(color: red)", true);
	expect("(color: #abc)", true);
	expect("(color: rgba(1, 2, 3, 0.5))", true);
	expect("(width: 10px)", true);
	expect("(width: calc(100% - 10px))", true);
	expect("(background-color: transparent)", true);
	expect("(margin: 0 auto)", true);

	printf("\n-- declarations it does not\n");
	/* A property nobody has: false, and emphatically not an error. */
	expect("(nonesuch-property: 1)", false);
	/* A known property given a value outside its grammar. This is the
	 * case element.style leans on: the assignment must be dropped. */
	expect("(display: notakeyword)", false);
	expect("(width: red)", false);
	expect("(color: 42)", false);

	printf("\n-- boolean algebra\n");
	expect("(display: block) and (color: red)", true);
	expect("(display: block) and (nonesuch: 1)", false);
	expect("(display: block) or (nonesuch: 1)", true);
	expect("(nonesuch: 1) or (alsonone: 2)", false);
	expect("not (nonesuch: 1)", true);
	expect("not (display: block)", false);
	expect("((display: block))", true);

	printf("\n-- selector()\n");
	expect("selector(a)", true);
	expect("selector(.cls)", true);
	expect("selector(a:hover)", true);
	expect("selector(div > p)", true);
	expect("selector(:is(a, b))", true);
	expect("selector(:has(> img))", true);
	expect("selector(:nonesuch-pseudo)", false);

	printf("\n-- malformed\n");
	expect_invalid("");
	expect_invalid("display: block");

	property_list();

	printf("\n%d checks, %d failures\n", checks, failures);

	return failures == 0 ? 0 : 1;
}
