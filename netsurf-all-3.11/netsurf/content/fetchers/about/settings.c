/*
 * Copyright 2026 NetSurf/KolibriOS port
 *
 * This file is part of NetSurf.
 *
 * NetSurf is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; version 2 of the License.
 *
 * NetSurf is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

/**
 * \file
 * content generator for the about:settings page.
 *
 * about:config lists every option the core has, unsorted and undocumented.
 * This page lists only the ones the port actually exposes -- the keys in
 * res/settings.cfg -- with the explanation that stands above each of them in
 * that file, and the value in force right now beside it. The file is the
 * single source of truth for both the list and the prose: adding a key with a
 * comment block above it makes it appear here, no C change needed.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#include "netsurf/inttypes.h"
#include "netsurf/types.h"

#include "utils/errors.h"
#include "utils/file.h"
#include "utils/nsurl.h"
#include "utils/nsoption.h"
#include "utils/utils.h"

#include "netsurf/fetch.h"
#include "desktop/gui_internal.h"
#include "content/fetch.h"

#include "private.h"
#include "settings.h"

/** longest comment block reproduced as a description */
#define SETTINGS_DESC_LEN 1024
/** one line of settings.cfg */
#define SETTINGS_LINE_LEN 512


/**
 * How each section of the file is dressed.
 *
 * The icon is an index into the KolibriOS system icon strip, reached through
 * the port's `kosicon:N` scheme -- the desktop's own icons rather than
 * anything shipped with the browser, so the page looks like the system it
 * runs on. The two colours are the band the heading sits in.
 *
 * Matched on the section name as it is spelled in settings.cfg; the last
 * entry has no name and catches anything a future section is called, so a
 * renamed or added banner comes out plain rather than broken.
 */
static const struct settings_section {
	const char *name;
	int icon;
	const char *accent; /**< the bar down the left of the band */
	const char *tint;   /**< the band's wash, white at the top */
} settings_sections[] = {
	{ "content",     12, "#2f6fd0", "#e8f0fd" }, /* globe */
	{ "rendering",    6, "#8a4fc4", "#f2ebfb" }, /* picture */
	{ "performance", 47, "#2e9457", "#e7f6ed" }, /* bar chart */
	{ "fonts",       59, "#d1791f", "#fdf0e2" }, /* letter tile */
	{ "diagnostics",  3, "#5b6675", "#eef0f3" }, /* lined page */
	{ NULL,          60, "#5b6675", "#eef0f3" }  /* gears */
};

#define SETTINGS_SECTION_COUNT \
	(sizeof(settings_sections) / sizeof(settings_sections[0]))


/**
 * The settings a running browser cannot pick up.
 *
 * Everything else on this page takes effect the moment it is saved, or at the
 * latest on the next page load -- the frontend re-reads what it caches (see
 * nsk_settings_applied), and the per-document options are read afresh each
 * time a document is created. These four are different in kind: the cache
 * sizes are handed to netsurf_init() once and the caches built around them,
 * and the font switches are baked into the FreeType load mode at startup with
 * a glyph cache already full of the glyphs they would have changed.
 *
 * Anything listed here is badged on the page and named in the banner after a
 * save, so "I changed it and nothing happened" is answered before it is
 * asked. Keep it honest in both directions: a key here that a running browser
 * could in fact apply is a restart the user did not need.
 */
static const char * const settings_restart_keys[] = {
	"memory_cache",
	"disc_cache_mb",
	"fb_font_monochrome",
	"fb_font_subpixel",
	"fb_font_subpixel_bgr"
};

#define SETTINGS_RESTART_COUNT \
	(sizeof(settings_restart_keys) / sizeof(settings_restart_keys[0]))
/** a cache size or a 0/1: nothing here is long */
#define SETTINGS_RESTART_VALUE_LEN 64


/**
 * The settings fast mode overrides, as they are spelled in settings.cfg.
 *
 * Fast mode does not write to these -- that is the point of it, see the
 * fast_mode commentary in desktop/options.h -- so while it is on the page
 * shows the user's own value beside behaviour that is not following it. Say
 * so on the row rather than leaving them to work it out from a page that
 * looks like it is lying.
 *
 * Only the ones this file lists: the bundle also covers background_images and
 * incremental_reflow, which have no key here and so no row to annotate.
 */
static const char * const settings_fast_keys[] = {
	"enable_webfonts",
	"enable_svg",
	"enable_avif",
	"enable_video",
	"animate_images",
	"img_smoothing",
	"enable_hover",
	"enable_border_radius"
};

#define SETTINGS_FAST_COUNT \
	(sizeof(settings_fast_keys) / sizeof(settings_fast_keys[0]))


/**
 * The values settings.cfg ships with, generated from res/settings.cfg at
 * build time (see about/Makefile). A key commented out there is not listed:
 * its factory value is the built-in default.
 */
static const struct {
	const char *key;
	const char *value;
} settings_factory[] = {
#include "settings_defaults.h"
	{ NULL, NULL }
};


/** Is this setting one fast mode is currently overriding? */
static bool settings_overridden(const char *key)
{
	unsigned int i;

	if (nsoption_bool(fast_mode) == false) {
		return false;
	}

	for (i = 0; i < SETTINGS_FAST_COUNT; i++) {
		if (strcmp(settings_fast_keys[i], key) == 0) {
			return true;
		}
	}

	return false;
}


/** Is this one of the settings that needs the browser restarted? */
static bool settings_needs_restart(const char *key)
{
	unsigned int i;

	for (i = 0; i < SETTINGS_RESTART_COUNT; i++) {
		if (strcmp(settings_restart_keys[i], key) == 0) {
			return true;
		}
	}

	return false;
}


/**
 * Index into settings_sections[] for a section name; the last entry, which
 * has no name, catches everything else.
 */
static unsigned int settings_section_style(const char *name)
{
	unsigned int i;

	for (i = 0; i + 1 < SETTINGS_SECTION_COUNT; i++) {
		if (strcasecmp(settings_sections[i].name, name) == 0) {
			return i;
		}
	}

	return i;
}


/**
 * Copy \a in into \a out with the HTML metacharacters escaped.
 *
 * Truncates rather than overflowing; the output is always terminated.
 */
static void settings_escape(const char *in, char *out, size_t outlen)
{
	size_t o = 0;
	const char *rep;
	size_t replen;

	if (outlen == 0) {
		return;
	}

	while ((*in != 0) && (o + 1 < outlen)) {
		switch (*in) {
		case '<': rep = "&lt;"; break;
		case '>': rep = "&gt;"; break;
		case '&': rep = "&amp;"; break;
		case '"': rep = "&quot;"; break;
		default: rep = NULL; break;
		}

		if (rep == NULL) {
			out[o++] = *in;
		} else {
			replen = strlen(rep);
			if (o + replen + 1 > outlen) {
				break;
			}
			memcpy(out + o, rep, replen);
			o += replen;
		}
		in++;
	}

	out[o] = 0;
}


/**
 * Strip leading and trailing whitespace from \a s in place.
 *
 * \return the first non-space character of \a s.
 */
static char *settings_trim(char *s)
{
	char *end;

	while (isspace((unsigned char)*s)) {
		s++;
	}

	end = s + strlen(s);
	while ((end > s) && isspace((unsigned char)end[-1])) {
		end--;
	}
	*end = 0;

	return s;
}


/**
 * Look an option up by the key spelling used in settings.cfg.
 *
 * \return the option table index, or -1 if the core has no such option.
 */
static int settings_option_index(const char *key)
{
	unsigned int idx;

	if (nsoptions == NULL) {
		return -1;
	}

	for (idx = 0; idx < NSOPTION_LISTEND; idx++) {
		if ((nsoptions[idx].key != NULL) &&
		    (strcmp(nsoptions[idx].key, key) == 0)) {
			return (int)idx;
		}
	}

	return -1;
}


/**
 * Render an option's live value the way it would be written in settings.cfg.
 *
 * Unset strings come back as an empty buffer so the caller can label them.
 */
static void settings_value(int idx, char *out, size_t outlen)
{
	struct nsoption_s *option;
	colour rgbcolour;

	out[0] = 0;

	if (idx < 0) {
		return;
	}
	option = &nsoptions[idx];

	switch (option->type) {
	case OPTION_BOOL:
		snprintf(out, outlen, "%s", option->value.b ? "1" : "0");
		break;

	case OPTION_INTEGER:
		snprintf(out, outlen, "%d", option->value.i);
		break;

	case OPTION_UINT:
		snprintf(out, outlen, "%u", option->value.u);
		break;

	case OPTION_COLOUR:
		rgbcolour = (((0x000000FF & option->value.c) << 16) |
			     ((0x0000FF00 & option->value.c) << 0) |
			     ((0x00FF0000 & option->value.c) >> 16));
		snprintf(out, outlen, "%06"PRIx32, rgbcolour);
		break;

	case OPTION_STRING:
		if (option->value.s != NULL) {
			snprintf(out, outlen, "%s", option->value.s);
		}
		break;
	}
}


/**
 * How wide to make a text field, in characters.
 *
 * By what it holds, not by its type: `memory_cache` is a string option but
 * carries "30%", and giving every string the width a path needs left it
 * stretched across the page beside the numbers it belongs with. A path or a
 * URL still gets room, and an empty one gets room to type into.
 */
static int settings_field_size(const struct nsoption_s *option,
			       const char *value)
{
	size_t len;

	/* Five characters takes any of these: a page zoom, a cache size in
	 * megabytes, a timeout in seconds. It is also what keeps the column
	 * they sit in narrow -- a stated width below what the field inside it
	 * needs is simply ignored, so the field is the real lower bound. */
	if (option->type != OPTION_STRING) {
		return 5;
	}

	len = strlen(value);
	if (len == 0) {
		return 24; /* nothing to measure; assume a path or a URL */
	}

	len += 2; /* a little room to grow before it scrolls */
	if (len < 5) {
		len = 5; /* a short string is a number in all but type */
	}
	if (len > 32) {
		len = 32;
	}

	return (int)len;
}


/**
 * Emit one settings row.
 *
 * The value cell is the control that edits the setting: a checkbox for a
 * boolean, a text field for everything else. Both carry the option's own key
 * as their name, so the POST that comes back needs no mapping table -- the
 * field name is the option name.
 *
 * \param ctx      fetch context
 * \param even     row parity, for the banding
 * \param key      the settings.cfg key
 * \param filevalue the value written in the file, or NULL if the key is
 *                  commented out there
 * \param desc     the comment block that stood above the key
 */
static nserror
settings_row(struct fetch_about_context *ctx,
	     bool even,
	     const char *key,
	     const char *filevalue,
	     const char *desc)
{
	int idx;
	char value[SETTINGS_LINE_LEN];
	char ekey[128];
	char evalue[SETTINGS_LINE_LEN * 2];
	char widget[SETTINGS_LINE_LEN * 2 + 256];
	char edesc[SETTINGS_DESC_LEN * 2];
	char note[SETTINGS_LINE_LEN * 2 + 64];
	char provenance[32];
	bool wide = false;

	idx = settings_option_index(key);

	settings_escape(key, ekey, sizeof(ekey));
	settings_escape(desc, edesc, sizeof(edesc));

	note[0] = 0;

	if (idx < 0) {
		/* A key in the file the core does not know: the file is
		 * telling the user about something that will be ignored, so
		 * say that rather than offering a control that does nothing. */
		snprintf(widget, sizeof(widget),
			 "<span class=\"unset\">not a known option</span>");
	} else {
		settings_value(idx, value, sizeof(value));
		settings_escape(value, evalue, sizeof(evalue));

		if (nsoptions[idx].type == OPTION_BOOL) {
			/* A clear checkbox submits nothing at all, which is
			 * indistinguishable from a field that was never on the
			 * form. The hidden partner makes the off state
			 * explicit; the handler treats any 1 as on, so the
			 * order the two arrive in does not matter. */
			snprintf(widget, sizeof(widget),
				 "<input type=\"hidden\" name=\"%s\" "
					"value=\"0\">"
				 "<input type=\"checkbox\" name=\"%s\" "
					"value=\"1\"%s>",
				 ekey, ekey,
				 nsoptions[idx].value.b ? " checked" : "");
		} else {
			int size = settings_field_size(&nsoptions[idx], value);

			/* The one thing that decides how wide this column
			 * ends up: a table of checkboxes and two-digit
			 * numbers has no business reserving the width a path
			 * needs. See the width rules in the stylesheet. */
			wide = (size > 5);

			snprintf(widget, sizeof(widget),
				 "<input type=\"text\" name=\"%s\" "
					"value=\"%s\" size=\"%d\">",
				 ekey, evalue, size);
		}

		if (filevalue == NULL) {
			/* commented out in the file: whatever is in force came
			 * from the built-in default or the command line. Saving
			 * a value that differs writes the line out for real. */
			if (nsoption_snoptionf(provenance, sizeof(provenance),
					       (enum nsoption_e)idx,
					       "%p") > 0) {
				snprintf(note, sizeof(note),
					 " <span class=\"prov\">(%s)</span>",
					 provenance);
			}
		} else if (strcmp(filevalue, value) != 0) {
			/* the live value has moved away from the file: a
			 * runtime toggle (F1, F2, the JS button) or a
			 * --key=value on the command line */
			char efile[SETTINGS_LINE_LEN * 2];
			settings_escape(filevalue, efile, sizeof(efile));
			snprintf(note, sizeof(note),
				 " <span class=\"prov\">"
				 "(settings.cfg: %s)</span>",
				 efile);
		}
	}

	/* A star on the key, and one line about what it means at the foot of
	 * the page: the same note repeated in five descriptions crowded out
	 * the prose it was sitting next to. */
	return fetch_about_ssenddataf(ctx,
			"<tr%s>"
			"<th>%s%s</th>"
			"<td class=\"value%s\">%s%s</td>"
			"<td class=\"desc\">%s%s%s</td>"
			"</tr>\n",
			even ? " class=\"alt\"" : "",
			ekey,
			settings_needs_restart(key) ?
				"<span class=\"star\">*</span>" : "",
			wide ? " wide" : "", widget, note, edesc,
			/* The file's prose is escaped, so the warning cannot
			 * live in settings.cfg -- it has to be markup here. */
			(strcmp(key, "enable_js") == 0) ?
				"<span class=\"danger\">Warning: JavaScript "
				"support is highly unstable and still being "
				"worked on. Use at your own risk.</span>"
				: "",
			settings_overridden(key) ?
				"<span class=\"override\">Overridden right now "
				"by <b>fast_mode</b>, which forces this off. "
				"Your value here is kept and comes back when "
				"fast mode is switched off.</span>"
				: "");
}


/**
 * Is \a line a `# ---- section ----` banner?
 *
 * \return the section name with the dashes trimmed off, or NULL.
 */
static char *settings_section(char *line)
{
	char *p = line + 1; /* past the '#' */
	char *end;
	int dashes = 0;

	while (isspace((unsigned char)*p)) {
		p++;
	}
	while (p[dashes] == '-') {
		dashes++;
	}

	/* A banner is dashed at BOTH ends and opens with a run of them:
	 * `# ---- content ----`. One leading dash was the whole test until a
	 * wrapped sentence began with a dash pair -- `# -- what it buys is
	 * that a page cannot take the machine over uninvited` -- and turned
	 * that line into a section heading of its own, one that swallowed the
	 * keys under it. */
	if (dashes < 3) {
		return NULL;
	}
	p = settings_trim(p + dashes);

	end = p + strlen(p);
	if (end > p) {
		if (end[-1] != '-') {
			return NULL;
		}
		while ((end > p) && (end[-1] == '-')) {
			end--;
		}
	}
	*end = 0;

	return settings_trim(p);
}


/**
 * Is \a line a commented-out `#key:value` rather than prose?
 *
 * The file uses `# ` for prose and `#key:value` for a key left at its
 * default, so the space after the hash is the whole discriminator -- but
 * check the key spelling too, so a comment that happens to lack the space
 * is not mistaken for a setting.
 */
static bool settings_commented_key(const char *line)
{
	const char *p = line + 1;

	if (!isalpha((unsigned char)*p)) {
		return false;
	}

	while ((*p != 0) && (*p != ':')) {
		if ((isalnum((unsigned char)*p) == 0) && (*p != '_')) {
			return false;
		}
		p++;
	}

	return *p == ':';
}


/**
 * Where the settings file is, resolved the same way the startup read
 * resolves it. Caller frees.
 */
static char *settings_path(void)
{
	nsurl *resource_url;
	char *path = NULL;

	resource_url = guit->fetch->get_resource_url("settings.cfg");
	if (resource_url != NULL) {
		if (netsurf_nsurl_to_path(resource_url, &path) != NSERROR_OK) {
			path = NULL;
		}
		nsurl_unref(resource_url);
	}

	return path;
}


/** what the Save on the last request did, for the banner at the top */
enum settings_saved {
	SETTINGS_NO_POST,     /**< an ordinary GET */
	SETTINGS_SAVED,       /**< applied and written back */
	SETTINGS_RESET,       /**< factory values applied and written back */
	SETTINGS_WRITE_FAILED /**< applied, but the file would not take it */
};


/** Put one option back to its factory value. */
static void settings_reset_one(int idx)
{
	struct nsoption_s *def;
	unsigned int i;

	for (i = 0; settings_factory[i].key != NULL; i++) {
		if (strcmp(settings_factory[i].key, nsoptions[idx].key) == 0) {
			nsoption_set_str(NULL, (enum nsoption_e)idx,
					 settings_factory[i].value);
			return;
		}
	}

	def = &nsoptions_default[idx];
	if (nsoptions[idx].type == OPTION_STRING) {
		nsoption_set_tbl_charp(nsoptions, (enum nsoption_e)idx,
				       (def->value.s != NULL) ?
				       strdup(def->value.s) : NULL);
	} else {
		nsoptions[idx].value = def->value;
	}
}


/**
 * Reset every setting the page shows -- each key in the file, written or
 * commented out. enable_log is left alone: the release package ships it off
 * and the dev tree on, so neither is "the" default.
 */
static void settings_reset(const char *path)
{
	char line[SETTINGS_LINE_LEN];
	FILE *fp;

	fp = (path == NULL) ? NULL : fopen(path, "r");
	if (fp == NULL) {
		return;
	}

	while (fgets(line, sizeof(line), fp) != NULL) {
		char *p = settings_trim(line);
		char *colon;
		int idx;

		if (*p == '#') {
			if (settings_commented_key(p) == false) {
				continue;
			}
			p++;
		}

		colon = strchr(p, ':');
		if (colon == NULL) {
			continue;
		}
		*colon = 0;
		p = settings_trim(p);

		if (strcmp(p, "enable_log") == 0) {
			continue;
		}

		idx = settings_option_index(p);
		if (idx >= 0) {
			settings_reset_one(idx);
		}
	}

	fclose(fp);
}


/**
 * Apply a submitted form and write it back to the settings file.
 *
 * Every control on the page is named after the option it edits, so this is
 * just a walk of the POST data. The values are applied to the live option
 * table first and saved second: a read-only settings.cfg then still gets the
 * user the change for this session, and says so.
 */
static enum settings_saved
settings_apply(struct fetch_about_context *ctx,
	       const char *path,
	       char *restarted,
	       size_t restartedlen)
{
	const struct fetch_multipart_data *md;
	const struct fetch_multipart_data *m;
	char before[SETTINGS_RESTART_COUNT][SETTINGS_RESTART_VALUE_LEN];
	char after[SETTINGS_RESTART_VALUE_LEN];
	bool *seen;
	bool reset = false;
	unsigned int i;

	restarted[0] = 0;

	md = fetch_about_get_multipart(ctx);
	if (md == NULL) {
		return SETTINGS_NO_POST;
	}

	seen = calloc(NSOPTION_LISTEND, sizeof(bool));
	if (seen == NULL) {
		return SETTINGS_WRITE_FAILED;
	}

	/* Snapshot the ones a running browser cannot pick up, so the banner
	 * names the ones that actually moved rather than warning about a
	 * restart every time anything at all is saved. */
	for (i = 0; i < SETTINGS_RESTART_COUNT; i++) {
		settings_value(settings_option_index(settings_restart_keys[i]),
			       before[i], sizeof(before[i]));
	}

	/* the Reset button: the rest of the form is ignored */
	for (m = md; m != NULL; m = m->next) {
		if ((m->name != NULL) && (strcmp(m->name, "reset") == 0)) {
			reset = true;
		}
	}
	if (reset) {
		settings_reset(path);
		md = NULL;
	}

	for (; md != NULL; md = md->next) {
		int idx;

		if ((md->name == NULL) || (md->value == NULL)) {
			continue;
		}

		idx = settings_option_index(md->name);
		if (idx < 0) {
			continue; /* the Save button, mostly */
		}

		if (nsoptions[idx].type == OPTION_BOOL) {
			/* the hidden partner of each checkbox (see
			 * settings_row) means every boolean arrives at least
			 * once; on is whichever of the pair carries the 1 */
			if (seen[idx] == false) {
				nsoption_set_str(NULL, (enum nsoption_e)idx,
						 "0");
				seen[idx] = true;
			}
			if (md->value[0] == '1') {
				nsoption_set_str(NULL, (enum nsoption_e)idx,
						 "1");
			}
		} else {
			nsoption_set_str(NULL, (enum nsoption_e)idx,
					 md->value);
		}
	}

	free(seen);

	/* Which of the restart-only settings actually moved. */
	for (i = 0; i < SETTINGS_RESTART_COUNT; i++) {
		settings_value(settings_option_index(settings_restart_keys[i]),
			       after, sizeof(after));

		if (strcmp(before[i], after) == 0) {
			continue;
		}

		if (restarted[0] != 0) {
			strncat(restarted, ", ",
				restartedlen - strlen(restarted) - 1);
		}
		strncat(restarted, settings_restart_keys[i],
			restartedlen - strlen(restarted) - 1);
	}

	/* The cosmetic ad blocker is a core option under a different name;
	 * main() copies css_adblock into it at startup, so keep the two in
	 * step here rather than leaving the page lying about what is on. */
	nsoption_set_bool(block_advertisements, nsoption_bool(css_adblock));

	/* Moving the option is not enough for the settings the frontend
	 * copies out of the table at startup -- the download directory, the
	 * JavaScript switch behind the toolbar icon, smoothing, the log, the
	 * blocker. Without this, turning JavaScript off here left the toolbar
	 * still showing it on and a new download_path was ignored until the
	 * next launch. Declared here rather than included: this is core code,
	 * the same way core css.c reaches nsk_log(). */
	{
		extern void nsk_settings_applied(void);

		nsk_settings_applied();
	}

	if (path == NULL) {
		return SETTINGS_WRITE_FAILED;
	}

	if (nsoption_update(path, NULL, NULL, NULL) != NSERROR_OK) {
		return SETTINGS_WRITE_FAILED;
	}

	return reset ? SETTINGS_RESET : SETTINGS_SAVED;
}


/* exported interface documented in about/settings.h */
bool fetch_about_settings_handler(struct fetch_about_context *ctx)
{
	FILE *fp;
	char *path;
	char *epath;
	char line[SETTINGS_LINE_LEN];
	char desc[SETTINGS_DESC_LEN];
	size_t desclen = 0;
	bool table_open = false;
	bool even = false;
	enum settings_saved saved;
	char restarted[SETTINGS_RESTART_COUNT * SETTINGS_RESTART_VALUE_LEN];
	nserror res;

	path = settings_path();

	/* A POST is the Save on this page coming back. Do it before the file
	 * is read for rendering: the write has to be finished before the read
	 * starts, and the page that comes back should show the new values. */
	saved = settings_apply(ctx, path, restarted, sizeof(restarted));

	fp = (path == NULL) ? NULL : fopen(path, "r");
	if (fp == NULL) {
		/* Without the file there is no list and no prose to show;
		 * the generic error body at least names the URL. */
		free(path);
		return fetch_about_srverror(ctx);
	}

	fetch_about_set_http_code(ctx, 200);

	if (fetch_about_send_header(ctx, "Content-Type: text/html")) {
		goto aborted;
	}

	epath = malloc(strlen(path) * 6 + 1);
	if (epath == NULL) {
		goto aborted;
	}
	settings_escape(path, epath, strlen(path) * 6 + 1);

	res = fetch_about_ssenddataf(ctx,
		"<html>\n<head>\n"
		"<title>NetSurf Settings</title>\n"
		"<link rel=\"stylesheet\" type=\"text/css\" "
		"href=\"resource:internal.css\">\n"
		"<style>\n"
		/* This page paints its own light palette rather than the
		 * system one the other internal pages wear: the sections are
		 * told apart by colour, and a skin's window colours underneath
		 * them would fight that. internal.css frames the body and
		 * insets it from a coloured surround; both go, so the page is
		 * plain white to the window edge with the masthead bleeding
		 * across it the way the start page's does. */
		"html {"
			"background-color: #ffffff;"
			"padding: 0; }\n"
		"body#settingslist {"
			"max-width: none;"
			"margin: 0;"
			"background-color: #ffffff;"
			"color: #1a1d21;"
			"border-style: none; }\n"
		/* The start page's masthead, restated: same band height, same
		 * blue-to-white wash, same logo at the same offset. Keep them
		 * in step with res/welcome.html -- two pages the user reaches
		 * by name should not disagree about what the browser looks
		 * like. The word beside the logo is positioned off the centre
		 * line rather than laid out beside it, so it cannot push the
		 * logo off centre however long it gets. */
		"body#settingslist div.masthead {"
			"position: relative;"
			"width: 100%%;"
			"height: 146px;"
			"text-align: center;"
			"background-color: #83a8ff;"
			"background-image: linear-gradient(#83a8ff,#ffffff); }\n"
		"body#settingslist div.masthead img {"
			"padding-top: 35px; }\n"
		"body#settingslist span.title {"
			"position: absolute;"
			"left: 50%%;"
			"margin-left: 142px;" /* half the 266px logo, plus a gap */
			"top: 50px;"
			"font-size: 30px;"
			"font-weight: bold;"
			"color: #20458a; }\n"
		/* Everything below the masthead is held to a readable measure
		 * and centred; the masthead itself is not, so it bleeds. */
		"body#settingslist div.page {"
			"max-width: 64em;"
			"margin: 0 auto;"
			"padding: 0 5mm 2em; }\n"
		"body#settingslist h2 {"
			"font-size: 112%%;"
			"margin: 1.7em 0 0;"
			"padding: 0.5em 0.8em;"
			"border-top-style: none;"
			"border-left-width: 5px;"
			"border-left-style: solid; }\n"
		"body#settingslist h2 kosicon {"
			"margin-right: 0.45em; }\n"
		"body#settingslist table.settings {"
			"border-spacing: 0;"
			"margin: 0;"
			"width: auto;"
			"font-size: 104%%; }\n"
		"body#settingslist table.settings th,"
		"body#settingslist table.settings td {"
			"text-align: left;"
			"vertical-align: top;"
			"padding: 0.5em 0.9em 0.5em 0.8em;"
			"border-bottom-width: 1px;"
			"border-bottom-style: solid;"
			"border-bottom-color: #e6e9ee; }\n"
		/* Each section is its own table, so left to itself every one
		 * sizes its columns to its own longest key and widest field
		 * and the page comes out ragged. `table-layout: fixed` is
		 * parsed but never read by this layout, so the alignment has
		 * to come from widths on the cells: a column takes the
		 * MAXIMUM of the widths its cells state.
		 *
		 * The key column is pinned everywhere, wide enough for the
		 * longest key there is (fb_font_subpixel_bgr), so every table
		 * on the page starts its controls at the same edge.
		 *
		 * The control column is not: only a row holding a long text
		 * field asks for `wide`, so the section with the path and the
		 * URL in it gets the room and the tables under it -- nothing
		 * but checkboxes and two-digit numbers -- stay narrow and
		 * agree with each other, because none of their cells ever
		 * asks for more.
		 *
		 * Each width is its column's content plus a few pixels, taken
		 * off a screenshot of the rendered page: at this font the
		 * longest key measures 141px, the short field about 46px and
		 * the 24-character one about 182px -- both fields including
		 * the 12px of frame the rule further down adds -- over 21px of
		 * cell padding. Go under those and nothing bad happens
		 * visually -- a stated width below min-content is ignored --
		 * but the columns stop agreeing, because each table then
		 * falls back to its OWN longest key. That is the whole reason
		 * these are stated at all. */
		"body#settingslist table.settings th {"
			"width: 14.5em;" /* the longest key, plus its star */
			"font-family: monospace;"
			"font-weight: bold;"
			"color: #16428c;"
			"white-space: nowrap; }\n"
		"body#settingslist table.settings td.value {"
			"width: 6em; }\n"
		"body#settingslist table.settings td.wide {"
			"width: 17.5em; }\n"
		/* Under the field, not beside it: a "(default)" or a
		 * "(settings.cfg: ...)" sitting on the same line is what
		 * pushes a narrow column wide again. */
		"body#settingslist table.settings td.value .prov {"
			"display: block;"
			"margin-top: 0.3em; }\n"
		"body#settingslist table.settings td.desc {"
			"color: #333a44;"
			"line-height: 1.45; }\n"
		/* A checkbox with `width: auto` is laid out as 1em square
		 * (see layout.c), which at this table's size is a couple of
		 * pixels smaller than the thing is comfortable to hit. State
		 * it, and state the height with it -- the two are one square
		 * and only the width has the auto rule behind it. */
		"body#settingslist input[type=checkbox] {"
			"width: 17px;"
			"height: 17px; }\n"
		"body#settingslist tr.alt th,"
		"body#settingslist tr.alt td {"
			"background-color: #f6f8fb; }\n"
		"body#settingslist .unset,"
		"body#settingslist .prov {"
			"font-style: italic;"
			"font-family: sans-serif;"
			"font-weight: normal;"
			"color: #7b8593; }\n"
		"body#settingslist p.where,"
		"body#settingslist p.status {"
			"font-size: 90%%;"
			"line-height: 1.5; }\n"
		/* The same size as the tables it introduces -- it reads as
		 * part of the page, not as small print under the masthead. */
		"body#settingslist p.where {"
			"font-size: 104%%;"
			"color: #333a44;"
			"margin: 1.2em 0; }\n"
		"body#settingslist p.where code,"
		"body#settingslist p.status code {"
			"font-family: monospace; }\n"
		"body#settingslist p.status {"
			"margin: 1.2em 0;"
			"padding: 0.7em 1em;"
			"border-left-width: 5px;"
			"border-left-style: solid; }\n"
		"body#settingslist p.ok {"
			"background-color: #e7f6ed;"
			"border-left-color: #2e9457; }\n"
		"body#settingslist p.bad {"
			"background-color: #fdeaea;"
			"border-left-color: #c0392b; }\n"
		"body#settingslist p.warn {"
			"background-color: #fdf5e2;"
			"border-left-color: #d1791f; }\n"
		"body#settingslist .star {"
			"color: #d1791f;"
			"font-weight: bold; }\n"
		/* Loud on purpose: the JS engine is the one setting on this
		 * page that can take a page down with it. */
		"body#settingslist table.settings td.desc .danger {"
			"display: block;"
			"margin-top: 0.4em;"
			"color: #c0392b; }\n"
		/* Quieter than .danger: this is an explanation, not a
		 * warning -- nothing is wrong, the row is simply not the
		 * thing deciding the behaviour at the moment. Same green as
		 * the performance section the switch itself lives in. */
		"body#settingslist table.settings td.desc .override {"
			"display: block;"
			"margin-top: 0.4em;"
			"color: #1f6b40; }\n"
		/* Out of the flow entirely, pinned to the left edge of the
		 * band: the button is centred on the band itself, so the note
		 * must not take part in that centring or it pushes the button
		 * off to the right by half its own width. */
		"body#settingslist p.footnote {"
			"position: absolute;"
			"left: 5mm;"
			"top: 50%%;"
			"margin: -0.7em 0 0;"
			"text-align: left;"
			"font-size: 90%%;"
			"color: #7a4f10; }\n"
		"body#settingslist div.buttons {"
			"position: relative;" /* the footnote pins to this */
			"margin: 2.2em 0 1em;"
			"padding: 1.4em 5mm;"
			"text-align: center;"
			"background-color: #f6f8fb;"
			"border-top-width: 1px;"
			"border-top-style: solid;"
			"border-top-color: #e6e9ee; }\n"
		/* Nothing about the face is stated: the ramp and bevel
		 * box_construct paints are gated on the exact default face
		 * colour, so any recolouring here would flatten the button.
		 * Only the metrics are ours. */
		"body#settingslist input.save-action {"
			"padding: 5px 26px;"
			"vertical-align: middle;"
			"margin: 0; }\n"
		/* Pinned right, out of the flow, so Save stays centred. */
		"body#settingslist input.reset-action {"
			"position: absolute;"
			"right: 5mm;"
			"top: 50%%;"
			"margin-top: -14px; }\n"
		/* Twelve pixels wider than the size= asks for.
		 *
		 * `size=N` arrives as a presentational hint of `width: N ex`,
		 * and default.css puts every input in border-box -- so the
		 * borders and padding come OUT of those N characters and the
		 * text sits in less room than it was given. content-box hands
		 * the N characters back to the text and puts the frame around
		 * the outside: 4px of padding and 2px of border on each side
		 * is the 12. Height is untouched, being auto, which box-sizing
		 * does not reach. Change either number and the column widths
		 * above have to move with it. */
		"body#settingslist input[type=text] {"
			"box-sizing: content-box;"
			"padding: 4px;"
			"border-width: 2px;"
			"border-color: #b8c0cc; }\n");

	if (res != NSERROR_OK) {
		free(epath);
		goto aborted;
	}

	/* One rule per section, from the same table the icons come from.
	 * These carry a gradient, and a gradient only reaches the renderer
	 * through the source rewrite that runs over stylesheets -- a `style=`
	 * attribute would take a different path and paint nothing, so the
	 * per-section colours have to be rules rather than inline. */
	{
		unsigned int i;

		for (i = 0; i < SETTINGS_SECTION_COUNT; i++) {
			res = fetch_about_ssenddataf(ctx,
				"body#settingslist h2.sec%u {"
					"border-left-color: %s;"
					"background-color: %s;"
					"background-image: "
					"linear-gradient(#ffffff,%s); }\n",
				i,
				settings_sections[i].accent,
				settings_sections[i].tint,
				settings_sections[i].tint);
			if (res != NSERROR_OK) {
				free(epath);
				goto aborted;
			}
		}
	}

	res = fetch_about_ssenddataf(ctx,
		"</style>\n"
		"</head>\n"
		"<body id=\"settingslist\">\n"
		"<div class=\"masthead\">"
		"<img src=\"about:logo\" width=\"266\" height=\"61\">"
		"<span class=\"title\">Settings</span>"
		"</div>\n"
		"<div class=\"page\">\n"
		"<p class=\"where\">Change anything below and press "
		"<b>Save</b>: it takes effect straight away and is written "
		"back to <code>%s</code>, so it survives a restart. The few "
		"that a running browser cannot pick up are marked "
		"<span class=\"star\">*</span> and named again after you save; "
		"the rest "
		"of the page needs nothing, at most a reload of the page you "
		"were on. A value passed on the command line "
		"(<code>netsurf --enable_js=1</code>) still wins until the "
		"next Save. <a href=\"about:config\">about:config</a> lists "
		"every option the core has, including the ones this port does "
		"not use.</p>\n",
		epath);

	if (res != NSERROR_OK) {
		free(epath);
		goto aborted;
	}

	switch (saved) {
	case SETTINGS_SAVED:
		res = fetch_about_ssenddataf(ctx,
			"<p class=\"status ok\">"
			"<kosicon n=\"5\"> Saved to <code>%s</code>.</p>\n",
			epath);
		break;

	case SETTINGS_RESET:
		res = fetch_about_ssenddataf(ctx,
			"<p class=\"status ok\">"
			"<kosicon n=\"5\"> Settings reset to defaults and "
			"saved to <code>%s</code>.</p>\n",
			epath);
		break;

	case SETTINGS_WRITE_FAILED:
		res = fetch_about_ssenddataf(ctx,
			"<p class=\"status bad\">"
			"<kosicon n=\"68\"> <b>Could not write "
			"<code>%s</code>.</b> The values below are applied "
			"for this session only.</p>\n",
			epath);
		break;

	case SETTINGS_NO_POST:
		res = NSERROR_OK;
		break;
	}

	free(epath);

	if (res != NSERROR_OK) {
		goto aborted;
	}

	/* Named, not just warned about: the user should not have to work out
	 * which of the things they just changed is the one still asleep. */
	if (restarted[0] != 0) {
		res = fetch_about_ssenddataf(ctx,
			"<p class=\"status warn\">"
			"<kosicon n=\"68\"> Restart NetSurf for "
			"<code>%s</code> to take effect. Everything else "
			"you changed is already in force.</p>\n",
			restarted);
		if (res != NSERROR_OK) {
			goto aborted;
		}
	}

	res = fetch_about_ssenddataf(ctx,
			"<form method=\"post\" "
			"enctype=\"multipart/form-data\">\n");
	if (res != NSERROR_OK) {
		goto aborted;
	}

	while (fgets(line, sizeof(line), fp) != NULL) {
		char *p = settings_trim(line);
		char *colon;
		char *key;
		char *value;
		char *section;

		if (*p == 0) {
			/* a blank line ends a comment block that belongs to
			 * nothing -- the file preamble, mostly */
			desclen = 0;
			desc[0] = 0;
			continue;
		}

		if (*p == '#') {
			section = settings_section(p);
			if (section != NULL) {
				if (table_open) {
					res = fetch_about_ssenddataf(ctx,
							"</table>\n");
					if (res != NSERROR_OK) {
						goto aborted;
					}
					table_open = false;
				}

				if (*section != 0) {
					unsigned int sty;
					char esec[128];

					sty = settings_section_style(section);
					settings_escape(section, esec,
							sizeof(esec));
					esec[0] = toupper((unsigned char)esec[0]);
					res = fetch_about_ssenddataf(ctx,
						"<h2 class=\"sec%u\">"
						"<kosicon n=\"%d\"> %s</h2>\n",
						sty,
						settings_sections[sty].icon,
						esec);
					if (res != NSERROR_OK) {
						goto aborted;
					}
				}

				desclen = 0;
				desc[0] = 0;
				continue;
			}

			if (settings_commented_key(p)) {
				/* a key left at its default, still worth a
				 * row: the prose above it explains a knob
				 * that exists whether or not it is written */
				p++;
				colon = strchr(p, ':');
				*colon = 0;
				key = settings_trim(p);

				if (settings_option_index(key) < 0) {
					/* prose that merely looked like a
					 * key ("#Note: ..."); put it back */
					*colon = ':';
					p--;
					goto settings_prose;
				}

				if (table_open == false) {
					res = fetch_about_ssenddataf(ctx,
						"<table class=\"settings\">\n");
					if (res != NSERROR_OK) {
						goto aborted;
					}
					table_open = true;
					even = false;
				}

				res = settings_row(ctx, even, key, NULL, desc);
				if (res != NSERROR_OK) {
					goto aborted;
				}
				even = !even;
				desclen = 0;
				desc[0] = 0;
				continue;
			}

		settings_prose:
			/* prose: accumulate, unwrapping the file's hard wrap */
			p++;
			p = settings_trim(p);
			if (*p != 0) {
				size_t plen = strlen(p);
				if (desclen != 0 &&
				    desclen + 1 < sizeof(desc)) {
					desc[desclen++] = ' ';
				}
				if (desclen + plen < sizeof(desc)) {
					memcpy(desc + desclen, p, plen);
					desclen += plen;
				}
				desc[desclen] = 0;
			}
			continue;
		}

		colon = strchr(p, ':');
		if (colon == NULL) {
			continue; /* not a key line; nothing to show */
		}

		*colon = 0;
		key = settings_trim(p);
		value = settings_trim(colon + 1);

		if (table_open == false) {
			res = fetch_about_ssenddataf(ctx,
					"<table class=\"settings\">\n");
			if (res != NSERROR_OK) {
				goto aborted;
			}
			table_open = true;
			even = false;
		}

		res = settings_row(ctx, even, key, value, desc);
		if (res != NSERROR_OK) {
			goto aborted;
		}
		even = !even;
		desclen = 0;
		desc[0] = 0;
	}

	fclose(fp);
	free(path);

	res = fetch_about_ssenddataf(ctx,
			"%s"
			"<div class=\"buttons\">"
			"<p class=\"footnote\"><kosicon n=\"68\"> "
			"<span class=\"star\">*</span> Takes effect after a "
			"browser restart.</p>"
			"<input type=\"submit\" name=\"save\" value=\"Save\" "
			"class=\"save-action\">"
			"<input type=\"submit\" name=\"reset\" "
			"value=\"Reset to defaults\" "
			"class=\"save-action reset-action\">"
			"</div>\n"
			"</form>\n"
			"</div>\n"
			"</body>\n</html>\n",
			table_open ? "</table>\n" : "");
	if (res != NSERROR_OK) {
		return false;
	}

	fetch_about_send_finished(ctx);

	return true;

aborted:
	fclose(fp);
	free(path);
	return false;
}
