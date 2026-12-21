/* Host harness for the about:settings generator (about/settings.c).
 *
 * The page is a parser: it reads res/settings.cfg, turns the comment block
 * above each key into that key's description, and pairs it with the value the
 * option holds right now. Everything that can go wrong -- a section banner
 * mistaken for prose, a commented-out key mistaken for a comment, a
 * description that runs on into the next key -- shows up as wrong HTML, which
 * on the device means booting ColibriOS to look at a page. Here it is stdout.
 *
 * It compiles the REAL about/settings.c against the REAL utils/nsoption.c and
 * feeds it the REAL frontends/kolibrios/res/settings.cfg, so the harness
 * cannot drift from what ships. The fetch context is a stand-in that appends
 * to a buffer; everything else the generator touches is stubbed below.
 *
 * Build: sh hosttools/build-settest.sh
 * Run:   ./hosttools/settest.exe            (prints the page)
 *        ./hosttools/settest.exe --check    (assertions only)
 */

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "utils/errors.h"
#include "utils/nsoption.h"

#define SRC "../netsurf-all-3.11/netsurf/frontends/kolibrios/res/settings.cfg"
/* Save rewrites the file it renders, so the harness works on a copy. */
#define CFG "settest-tmp.cfg"

/* ---- the page buffer the stubbed fetch context writes into ---- */

static char *page;
static size_t page_len;
static size_t page_alloc;
static long http_code;

static void page_append(const char *buf, size_t len)
{
	if (page_len + len + 1 > page_alloc) {
		page_alloc = (page_len + len + 1) * 2;
		page = realloc(page, page_alloc);
		if (page == NULL) {
			fprintf(stderr, "out of memory\n");
			exit(1);
		}
	}
	memcpy(page + page_len, buf, len);
	page_len += len;
	page[page_len] = 0;
}

/* ---- about fetcher stubs (content/fetchers/about/private.h) ---- */

struct fetch_about_context;

bool fetch_about_set_http_code(struct fetch_about_context *ctx, long code)
{
	(void)ctx;
	http_code = code;
	return false;
}

bool fetch_about_send_header(struct fetch_about_context *ctx, const char *fmt, ...)
{
	(void)ctx;
	(void)fmt;
	return false;
}

nserror
fetch_about_senddata(struct fetch_about_context *ctx,
		     const uint8_t *data,
		     size_t data_len)
{
	(void)ctx;
	page_append((const char *)data, data_len);
	return NSERROR_OK;
}

nserror
fetch_about_ssenddataf(struct fetch_about_context *ctx, const char *fmt, ...)
{
	char *buf;
	int len;
	va_list ap;

	(void)ctx;

	va_start(ap, fmt);
	len = vsnprintf(NULL, 0, fmt, ap);
	va_end(ap);

	if (len < 0) {
		return NSERROR_INVALID;
	}

	buf = malloc(len + 1);
	if (buf == NULL) {
		return NSERROR_NOSPACE;
	}

	va_start(ap, fmt);
	vsnprintf(buf, len + 1, fmt, ap);
	va_end(ap);

	page_append(buf, len);
	free(buf);

	return NSERROR_OK;
}

bool fetch_about_send_finished(struct fetch_about_context *ctx)
{
	(void)ctx;
	return false;
}

bool fetch_about_srverror(struct fetch_about_context *ctx)
{
	(void)ctx;
	http_code = 500;
	return true;
}

/* ---- resource lookup: hand back the tree's own settings.cfg ---- */

struct nsurl;

static char fake_url[] = CFG;

static struct nsurl *stub_get_resource_url(const char *path)
{
	if (strcmp(path, "settings.cfg") != 0) {
		return NULL;
	}
	return (struct nsurl *)fake_url;
}

void nsurl_unref(struct nsurl *url)
{
	(void)url;
}

nserror netsurf_nsurl_to_path(struct nsurl *url, char **path_out)
{
	*path_out = strdup((const char *)url);
	return (*path_out == NULL) ? NSERROR_NOMEM : NSERROR_OK;
}

/* guit->fetch->get_resource_url is the only table entry the generator uses,
 * so the tables here are just deep enough to reach it. The real structures
 * have many more members; the generator never looks past this one. */
struct stub_fetch_table {
	void *filetype;
	struct nsurl *(*get_resource_url)(const char *path);
};

struct stub_netsurf_table {
	void *misc;
	void *window;
	void *download;
	void *clipboard;
	struct stub_fetch_table *fetch;
};

static struct stub_fetch_table stub_fetch = {
	NULL,
	stub_get_resource_url
};

static struct stub_netsurf_table stub_table = {
	NULL, NULL, NULL, NULL, &stub_fetch
};

struct stub_netsurf_table *guit = &stub_table;

/* ---- logging: NSLOG without WITH_NSLOG lands here ---- */

void nslog_log(const char *file, const char *func, int ln, const char *format, ...)
{
	(void)file;
	(void)func;
	(void)ln;
	(void)format;
}

/* nsoption_read() re-applies the log filter after loading */
nserror nslog_set_filter_by_options(void)
{
	return NSERROR_OK;
}

/* ---- the frontend hook a save calls ---- */

static int applied_calls;

void nsk_settings_applied(void)
{
	applied_calls++;
}

/* ---- the POST the Save button sends ---- */

#include "content/fetch.h"

static struct fetch_multipart_data *post;

const struct fetch_multipart_data *
fetch_about_get_multipart(struct fetch_about_context *ctx)
{
	(void)ctx;
	return post;
}

/** append a field, keeping submission order */
static void post_add(const char *name, const char *value)
{
	struct fetch_multipart_data *md = calloc(1, sizeof(*md));
	struct fetch_multipart_data **tail = &post;

	md->name = strdup(name);
	md->value = strdup(value);

	while (*tail != NULL) {
		tail = &(*tail)->next;
	}
	*tail = md;
}

static void post_clear(void)
{
	while (post != NULL) {
		struct fetch_multipart_data *next = post->next;
		free(post->name);
		free(post->value);
		free(post);
		post = next;
	}
}

/* ---- the thing under test ---- */

bool fetch_about_settings_handler(struct fetch_about_context *ctx);

/* ---- checks ---- */

static int failures;

static void want(const char *what, bool ok)
{
	printf("%-58s %s\n", what, ok ? "ok" : "FAIL");
	if (!ok) {
		failures++;
	}
}

/** does the page contain \a needle? */
static bool has(const char *needle)
{
	return strstr(page, needle) != NULL;
}

/** how many times does \a needle occur? */
static int count(const char *needle)
{
	const char *p = page;
	size_t nlen = strlen(needle);
	int n = 0;

	while ((p = strstr(p, needle)) != NULL) {
		n++;
		p += nlen;
	}

	return n;
}

/**
 * How many keys does settings.cfg actually declare?
 *
 * Counted here by a rule deliberately unlike the generator's, so the two
 * agreeing means something: any line whose first non-space character starts a
 * word followed by a colon, hash or not.
 */
static int cfg_key_count(void)
{
	FILE *fp = fopen(CFG, "r");
	char line[512];
	int n = 0;

	if (fp == NULL) {
		return -1;
	}

	while (fgets(line, sizeof(line), fp) != NULL) {
		char *p = line;
		size_t i;

		if (*p == '#') {
			p++;
		}
		if (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') {
			continue; /* prose or blank */
		}

		for (i = 0; p[i] != 0; i++) {
			if (p[i] == ':') {
				n++;
				break;
			}
			if (((p[i] >= 'a') && (p[i] <= 'z')) ||
			    ((p[i] >= '0') && (p[i] <= '9')) ||
			    (p[i] == '_')) {
				continue;
			}
			break;
		}
	}

	fclose(fp);
	return n;
}

/** slurp a file; caller frees */
static char *slurp(const char *path)
{
	FILE *fp = fopen(path, "rb");
	char *buf;
	long len;

	if (fp == NULL) {
		return NULL;
	}
	fseek(fp, 0, SEEK_END);
	len = ftell(fp);
	fseek(fp, 0, SEEK_SET);

	buf = malloc(len + 1);
	if (buf != NULL) {
		len = fread(buf, 1, len, fp);
		buf[len] = 0;
	}
	fclose(fp);

	return buf;
}

/** start each round from the shipped file, so the checks are order-free */
static void reset_cfg(void)
{
	char *src = slurp(SRC);
	FILE *fp;

	if (src == NULL) {
		fprintf(stderr, "cannot read %s\n", SRC);
		exit(1);
	}

	fp = fopen(CFG, "wb");
	if (fp == NULL) {
		fprintf(stderr, "cannot write %s\n", CFG);
		exit(1);
	}
	fwrite(src, 1, strlen(src), fp);
	fclose(fp);
	free(src);
}

int main(int argc, char **argv)
{
	bool quiet = (argc > 1) && (strcmp(argv[1], "--check") == 0);
	int keys;
	char *saved;
	nserror res;

	reset_cfg();

	res = nsoption_init(NULL, NULL, NULL);
	if (res != NSERROR_OK) {
		fprintf(stderr, "nsoption_init failed\n");
		return 1;
	}

	/* the same file the generator will read, through the real reader:
	 * the values on the page then are the ones a real startup produces */
	nsoption_read(CFG, NULL);

	if (fetch_about_settings_handler(NULL) == false) {
		fprintf(stderr, "handler aborted\n");
		return 1;
	}

	if (!quiet) {
		fputs(page, stdout);
		fputs("\n---- checks ----\n", stderr);
	}

	want("http 200", http_code == 200);

	keys = cfg_key_count();
	printf("%-58s %d in file, %d rows\n", "keys", keys, count("<td class=\"desc\">"));
	want("every key in settings.cfg has a row",
	     (keys > 0) && (count("<td class=\"desc\">") == keys));

	want("sections became headings", count("<h2") == 5);
	want("diagnostics is the last section",
	     strstr(page, " Diagnostics</h2>") > strstr(page, " Fonts</h2>"));

	want("no dashes left in a heading", strstr(page, "----</h2>") == NULL);
	want("no key row says 'not a known option'",
	     !has("not a known option"));

	/* every setting is editable: a checkbox for a bool, a field for the
	 * rest, each named after the option it edits */
	want("every key got exactly one control",
	     count("type=\"checkbox\"") + count("type=\"text\"") == keys);
	want("bools became checkboxes", count("type=\"checkbox\"") == 24);
	want("every checkbox has its hidden off partner",
	     count("type=\"hidden\"") == count("type=\"checkbox\""));
	want("the rest became text fields", count("type=\"text\"") == 8);
	want("Save and Reset buttons", count("type=\"submit\"") == 2);
	want("the form posts multipart",
	     has("<form method=\"post\" enctype=\"multipart/form-data\">"));
	want("form is closed", has("</form>"));

	/* enable_js:1 in the file -> the live option is true -> checked */
	want("enable_js checkbox is checked",
	     has("<input type=\"checkbox\" name=\"enable_js\" "
		 "value=\"1\" checked>"));
	want("img_smoothing checkbox is clear",
	     has("<input type=\"checkbox\" name=\"img_smoothing\" "
		 "value=\"1\">"));

	/* memory_cache is a string option, but it carries "30%": it must be
	 * sized by what it holds, not by its type, or it stretches across the
	 * page beside the numbers it belongs with */
	want("memory_cache field is as narrow as the numbers under it",
	     has("<input type=\"text\" name=\"memory_cache\" "
		 "value=\"30%\" size=\"5\">"));
	want("scale field is a narrow number field",
	     has("<input type=\"text\" name=\"scale\" "
		 "value=\"100\" size=\"5\">"));
	want("a path still gets room",
	     has("<input type=\"text\" name=\"download_path\" "
		 "value=\"/tmp0/1/Downloads\" size=\"19\">"));

	/* every section is badged with a system icon and its own accent */
	want("each section heading carries a kosicon",
	     count("<h2 class=\"sec") == 5 && count("</h2>") == 5);
	/* the gradient wash must be a rule, not a style= attribute: only
	 * stylesheets go through the rewrite that paints gradients */
	want("section colours are rules, not inline styles",
	     count("h2.sec") == 6 && !has("<h2 style="));
	want("content section uses the globe",
	     has("<kosicon n=\"12\"> Content</h2>"));
	want("rendering section uses the picture",
	     has("<kosicon n=\"6\"> Rendering</h2>"));
	want("performance section uses the chart",
	     has("<kosicon n=\"47\"> Performance</h2>"));
	want("fonts section uses the letter tile",
	     has("<kosicon n=\"59\"> Fonts</h2>"));
	want("diagnostics section uses the lined page",
	     has("<kosicon n=\"3\"> Diagnostics</h2>"));
	want("sections are tinted apart",
	     has("border-left-color: #2f6fd0") &&
	     has("border-left-color: #8a4fc4") &&
	     has("border-left-color: #2e9457"));
	want("each section band is a gradient",
	     count("linear-gradient(#ffffff,") == 6);

	/* The Save button keeps the DEFAULT face: the page states its metrics
	 * and nothing about its colour, because box_construct's ramp and
	 * bevel are gated on the exact face colour and any recolouring here
	 * would flatten the button. The class is still there for the metrics
	 * rule to hang off. */
	want("Save wears the save-action class", has("class=\"save-action\""));
	want("the Save button states no face colour",
	     !has("input.save-action {background-color") &&
	     !has("background-color: #ffcccc"));

	/* homepage_url is commented out: empty field, marked as a default */
	want("homepage_url row is present", has(">homepage_url</th>"));
	want("homepage_url field is empty",
	     has("<input type=\"text\" name=\"homepage_url\" value=\"\""));
	want("homepage_url marked default", has("<span class=\"prov\">(default)"));

	want("no save banner on a plain GET", !has("class=\"status"));
	/* the masthead is the start page's, and the word beside the logo is
	 * placed off the centre line so it cannot push the logo off centre */
	want("the start page's masthead, not a heading",
	     !has("<h1") &&
	     has("<img src=\"about:logo\" width=\"266\" height=\"61\">") &&
	     has("<span class=\"title\">Settings</span>") &&
	     has("linear-gradient(#83a8ff,#ffffff)") &&
	     has("span.title {position: absolute;"));
	want("white to the window edge, no frame",
	     has("html {background-color: #ffffff;padding: 0; }") &&
	     has("border-style: none;"));
	want("the content below is held to a measure",
	     count("<div class=\"page\">") == 1 &&
	     has("div.page {max-width: 64em;"));
	want("the key column is pinned so every table lines up",
	     has("table.settings th {width: 14.5em;"));
	want("only a long field widens its column",
	     has("table.settings td.value {width: 6em; }") &&
	     has("table.settings td.wide {width: 17.5em; }"));
	/* size=N is a `width: N ex` hint against border-box, so the frame
	 * comes out of those N characters; content-box puts it back outside,
	 * 4px of padding and 2px of border a side = the 12 asked for */
	want("text fields are 12px wider than their size=",
	     has("input[type=text] {box-sizing: content-box;padding: 4px;"
		 "border-width: 2px;"));
	/* Content holds the URL and the path, so its control column is the
	 * wide one; every table under it has nothing but checkboxes and
	 * two-digit numbers and must stay narrow. */
	want("only Content asks for the wide column",
	     count("class=\"value wide\"") == 3 &&
	     strstr(page, "class=\"value wide\"") < strstr(page, " Rendering</h2>"));
	want("the notes sit under the field, not beside it",
	     has("td.value .prov {display: block;"));
	want("a plain GET does not disturb the frontend",
	     applied_calls == 0);
	/* the settings a running browser genuinely cannot pick up: the cache
	 * sizes netsurf_init() built its caches around, and the FreeType load
	 * mode baked in at startup behind a warm glyph cache */
	want("restart-only settings are starred, and only those",
	     count("<span class=\"star\">*</span></th>") == 5 &&
	     has(">memory_cache<span class=\"star\">") &&
	     has(">fb_font_subpixel_bgr<span class=\"star\">"));
	want("a live setting carries no star",
	     has(">enable_js</th>") && has(">scale</th>"));
	want("the note is one line by the Save button",
	     count("class=\"footnote\"") == 1 &&
	     strstr(page, "class=\"footnote\"") >
	     strstr(page, " Diagnostics</h2>") &&
	     has("<kosicon n=\"68\"> <span class=\"star\">*</span> Takes "
		 "effect after a browser restart.</p>"));

	/* the description is the whole comment block, unwrapped, and stops
	 * at the key it belongs to */
	want("description is joined across lines",
	     has("JavaScript. Off by default: most pages render faster and "
		 "more stably without it."));
	want("description does not run into the next key",
	     !has("The JS button in the toolbar toggles it per session. "
		  "Start page"));

	/* the file preamble is not anybody's description */
	want("preamble is not attached to enable_log",
	     !has("Read once at startup from &lt;exe dir&gt;"));

	want("html closed", has("</form>\n</div>\n</body>\n</html>"));

	/* ---- round two: press Save with some things changed ---- */

	page_len = 0;
	page[0] = 0;

	/* what the browser sends: the hidden partner always, the checkbox
	 * only when it is ticked. enable_js goes off, enable_hover comes on. */
	post_add("enable_js", "0");
	post_add("img_smoothing", "0");
	post_add("img_smoothing", "1");
	post_add("enable_hover", "0");
	post_add("enable_hover", "1");
	post_add("scale", "125");
	post_add("homepage_url", "https://kolibrios.org/");
	post_add("memory_cache", "48");
	post_add("save", "Save");

	if (fetch_about_settings_handler(NULL) == false) {
		fprintf(stderr, "handler aborted on save\n");
		return 1;
	}
	post_clear();

	printf("\n---- after save ----\n");
	want("save reported", has("Saved to <code>"));
	want("enable_js is now off in the live table",
	     nsoption_bool(enable_js) == false);
	want("a checkbox with only a hidden 0 turns off",
	     has("<input type=\"checkbox\" name=\"enable_js\" value=\"1\">"));
	want("a checkbox with a 1 turns on regardless of order",
	     nsoption_bool(enable_hover) == true &&
	     nsoption_bool(img_smoothing) == true);
	want("text fields applied",
	     nsoption_int(scale) == 125 &&
	     strcmp(nsoption_charp(memory_cache), "48") == 0);
	want("css_adblock still mirrored into block_advertisements",
	     nsoption_bool(block_advertisements) == nsoption_bool(css_adblock));
	/* without this the toolbar keeps showing JavaScript on and the old
	 * download directory stays in force until the next launch */
	want("the frontend was told to re-read what it caches",
	     applied_calls == 1);
	/* memory_cache was among the saved values and is one of the few a
	 * running browser cannot pick up; the banner must name it rather than
	 * warning about a restart on every save */
	want("the restart banner names what actually moved",
	     has("<kosicon n=\"68\"> Restart NetSurf for "
		 "<code>memory_cache</code>"));
	want("and does not name the ones that took effect",
	     !has("<code>memory_cache, ") &&
	     !has("scale</code> to take effect"));

	saved = slurp(CFG);
	if (saved == NULL) {
		fprintf(stderr, "cannot read back %s\n", CFG);
		return 1;
	}

	want("values written to the file",
	     (strstr(saved, "\nenable_js:0\n") != NULL) &&
	     (strstr(saved, "\nscale:125\n") != NULL) &&
	     (strstr(saved, "\nmemory_cache:48\n") != NULL) &&
	     (strstr(saved, "\nenable_hover:1\n") != NULL));
	want("a commented key that got a value is activated",
	     (strstr(saved, "\nhomepage_url:https://kolibrios.org/\n") != NULL) &&
	     (strstr(saved, "\n#homepage_url:") == NULL));
	want("comments survived the write",
	     (strstr(saved, "# Page zoom, per cent. 100 = 1:1.") != NULL) &&
	     (strstr(saved, "# ---- diagnostics ---") != NULL) &&
	     (strstr(saved, "# NetSurf/ColibriOS settings.") != NULL));
	want("untouched keys keep their value",
	     strstr(saved, "\nenable_log:1\n") != NULL);
	want("nothing was appended past the last key",
	     strstr(saved, "\nsys_colour_") == NULL);
	free(saved);

	/* ---- round three: the single-key save the JS button does ---- */

	reset_cfg();
	nsoption_set_bool(enable_js, false);
	nsoption_set_int(scale, 175);
	res = nsoption_update(CFG, NULL, NULL, "enable_js");

	saved = slurp(CFG);
	want("single-key save wrote its key",
	     (res == NSERROR_OK) && (saved != NULL) &&
	     (strstr(saved, "\nenable_js:0\n") != NULL));
	want("single-key save left the other keys alone",
	     (saved != NULL) && (strstr(saved, "\nscale:100\n") != NULL));
	free(saved);

	printf("\n%s: %d failure(s)\n", failures ? "FAILED" : "PASSED",
	       failures);

	return failures != 0;
}
