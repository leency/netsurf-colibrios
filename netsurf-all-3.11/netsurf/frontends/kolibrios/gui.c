/*
 * Copyright 2008, 2014 Vincent Sanders <vince@netsurf-browser.org>
 *
 * This file is part of NetSurf, http://www.netsurf-browser.org/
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

#include <stdint.h>
#include <limits.h>
#include <getopt.h>
#include <assert.h>
#include <string.h>
#include <stdbool.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/ksys.h>
#include <nsutils/time.h>

#include <libnsfb.h>
#include <libnsfb_plot.h>
#include <libnsfb_event.h>

#include "utils/utils.h"

/* Wall clock of the last page paint, for the REDRAWFB end line. */
static unsigned nsk_redraw_last_ms;
#include "utils/nsoption.h"
#include "utils/file.h"
#include "utils/filepath.h"
#include "utils/log.h"
#include "utils/messages.h"
#include "utils/utf8.h"
#include "css/utils.h"
#include "netsurf/browser_window.h"
#include "javascript/webstorage.h"
#include "netsurf/content_type.h"
#include "netsurf/keypress.h"
#include "desktop/browser_history.h"
#include "desktop/search.h"
#include "netsurf/plotters.h"
#include "netsurf/window.h"
#include "netsurf/misc.h"
#include "netsurf/search.h"
#include "netsurf/netsurf.h"
#include "netsurf/cookie_db.h"
#include "content/hlcache.h"
#include "html/html.h"
#include "content/fetch.h"
#include "content/llcache.h"
#include "content/backing_store.h"

#include "kolibrios/gui.h"
#include "kolibrios/fbtk.h"
#include "kolibrios/framebuffer.h"
#include "kolibrios/schedule.h"
#include "content/fetchers/nsk_websocket.h"
#include "content/fetchers/https_kolibri.h"
#include "kolibrios/findfile.h"
#include "kolibrios/image_data.h"
#include "kolibrios/font.h"
#include "kolibrios/clipboard.h"
#include "kolibrios/fetch.h"
#include "kolibrios/bitmap.h"
#include "kolibrios/local_history.h"

/* ColibriOS glue */
#include "kolibrios/kolibri_debug.h"   /* debug_board_write_str */
#include "kolibrios/kolibri_cpu.h"     /* nsk_cpu_detect, nsk_cpu_has_sse2 */
#include "kolibrios/kolibri_prof.h"    /* nsk_prof_* zone profiler */
#include "kolibrios/kolibri_status.h"  /* nsk_activity: status bar detail */
#include "kolibrios/download_table.h"  /* kolibri_download_table */
#include "kolibrios/kolibri_cursors.h" /* native hardware cursors (fn 37) */
#include "kolibrios/screenshot.h"      /* nsk_screenshot_save (autotest) */
#include "kolibrios/kolibri_opendialog.h" /* system file picker (proc_lib) */
#include "kolibrios/kolibri_syscolors.h"  /* chrome colours from the skin */
#include "kolibrios/kolibri_time.h"       /* nsk_clock_raw: the honest clock */
#include "kolibrios/kolibri_adblock.h"    /* third-party request blocklist */
#include "kolibrios/kolibri_ctxmenu.h"    /* right-click context menu */
#include "kolibrios/kolibri_kostext.h"    /* kernel-font glyphs (fn 4) */
#include "kolibrios/kolibri_chrome.h"     /* hamburger + load progress bar */
#include "kolibrios/kolibri_split.h"      /* two-process browser */


/* Toolbar layout: dropped 'l' (local history) and 'c' (close window) buttons;
 * widgets are placed sequentially from this string, so removing them collapses
 * the freed space automatically. The 'r' slot is a single combined
 * stop/reload button (shows Stop while loading, Reload when idle), so 's' is
 * not listed separately. 'j' is the JS enable/disable toggle and 'd' the
 * downloads-folder button, both sat just left of the hamburger.
 * 't' is the rightmost slot. It used to hold the spinning throbber; the load
 * indicator now lives in the tab strip (nsk_progress_*) and the slot holds the
 * hamburger. The letter is kept because it appears in saved settings.cfg
 * files.
 * b=back f=forward s=stop r=reload u=url j=js-toggle d=downloads t=hamburger. */
#define NSFB_TOOLBAR_DEFAULT_LAYOUT "bfrujdt"

/* Gap after a toolbar item, walking away from it. The right-hand icons are the
 * same size as the left-hand ones, so they take the same plain padding, plus
 * two pixels of air on each side of every icon: four between neighbouring
 * icons, two where the group meets the url bar or the window border. On the
 * left only the reload button, against the url bar, gets a single pixel more. */
static int nsk_toolbar_gap(char item, int xdir, int padding)
{
	/* The turnaround at the url bar rewinds itmtype to the layout string's
	 * terminator before the gap is charged, so '\0' -- not 'u' -- is what
	 * arrives here for the very first step of the right-hand walk. That step
	 * starts at the toolbar's own width, so this gap is the hamburger's inset
	 * from the window border, and it is tighter than the icon spacing. */
	if (item == '\0')
		return padding + 3;
	if (xdir != -1)
		return padding + (item == 'r' ? 1 : 0);
	/* 'j' is the last icon before the url bar, so only its own left pair
	 * lands here; between two icons both pairs do, less a pixel by eye --
	 * and the downloads/JS pair sits a further pixel tighter. */
	return padding + ((item == 'j' || item == 'd') ? 2 : 3);
}

/* WebView-style tab strip. Geometry in pixels; colours come from the
 * ColibriOS skin (kolibri_syscolors.c), so they are runtime lookups rather
 * than constants and cannot appear in static initialisers. */
#define NSK_TABBAR_HEIGHT (nsk_split_role == NSK_SPLIT_WORKER ? 21 : 22) /* split: SPLIT_TABBAR_H */
#define NSK_TAB_MAXW      250	/* preferred tab width */
#define NSK_TAB_MINW      48	/* shrink no further than this */
#define NSK_TAB_CLOSE_BOX 14	/* the close button's click area */
#define NSK_TAB_CLOSE_GAP 3	/* its inset from the tab's right edge */
/* Reserved on the right of the label: the box, its gap, and enough clearance
 * that the title does not end right against the box. */
#define NSK_TAB_CLOSE_W   (NSK_TAB_CLOSE_BOX + NSK_TAB_CLOSE_GAP + 4)
#define NSK_NEWTAB_W      26	/* width of the [+] button */
#define NSK_TABBAR_BG     (nsk_col.dark)	/* strip background */
#define NSK_TAB_ACTIVE    (nsk_col.work)	/* selected tab */
#define NSK_TAB_INACTIVE  (nsk_col.dark)
#define NSK_TAB_SEP       (nsk_col.line)	/* separators */
#define NSK_TAB_CLOSE_FG  (nsk_col.line)	/* close 'x', border colour as in C-- */
#define NSK_TAB_FONT_SMALLER 3		/* tab labels this many points smaller */
#define NSK_STATUS_FONT_SMALLER 1	/* status bar text, likewise */
/* The 'x' and '+' are drawn with the kernel's own bitmap font (fn 4) rather
 * than FreeType -- see kolibri_kostext.c. 0x80 is the small 6x9 face, 0x90 the
 * large 8x16 one, exactly as WebView uses them. */
/* Toolbar breathing room: the widgets keep their old size and the bar grows a
 * pixel above and below them, so the buttons no longer touch the tab strip or
 * the page. NSK_TOOLBAR_EXTRA must be 2 * (padding - 2) to keep that true. */
/* The vertical scrollbar is this much narrower than the horizontal one; the
 * page and the bottom-right corner follow it, so nothing is left unpainted. */
#define NSK_VSCROLL_NARROWER 1
/* The horizontal bar is this much shorter than the bottom furniture and sits on
 * its UPPER edge, so the spare row falls at the very bottom of the window where
 * the skin's frame meets it. hscroll_bg still spans the full furniture height,
 * so that row is painted rather than left stale. */
#define NSK_HSCROLL_SHORTER 1
/* Columns kept clear along the right edge of the client area: the skin's frame
 * overlaps the last one, and a scrollbar border drawn there is half eaten by
 * it. The strip is painted (gw->right_edge) so it never shows stale pixels. */
#define NSK_RIGHT_MARGIN (nsk_split_role == NSK_SPLIT_WORKER ? 0 : 1)
/* (split: the window has no skin, its 1px frame lands on the scrollbar's
 * own border instead of doubling it) */
#define NSK_TOOLBAR_PADDING 4
/* split: the window process's toolbar is 2px taller (kolibri_split.c,
 * SPLIT_TOOLBAR_EXTRA), and the page starts below it */
#define NSK_TOOLBAR_EXTRA   (nsk_split_role == NSK_SPLIT_WORKER ? 6 : 4)
#define NSK_URL_FONT_SMALLER 2		/* url bar text this many points smaller */

fbtk_widget_t *fbtk;

static bool fb_complete = false;

struct gui_window *input_window = NULL;
struct gui_window *search_current_window;
struct gui_window *window_list = NULL;

/* The tab currently shown; all other tabs' widget trees are unmapped. */
static struct gui_window *active_gw = NULL;
/* The shared strip that lists the tabs, plus the widgets it currently owns
 * (rebuilt wholesale on every change). */
static fbtk_widget_t *tabbar = NULL;
#define TAB_WIDGETS_MAX 192
static fbtk_widget_t *tab_widgets[TAB_WIDGETS_MAX];
static int tab_nwidgets = 0;

/* A tab-strip click cannot mutate the widget tree synchronously: it runs
 * inside fbtk's click dispatch for one of those very widgets, and rebuilding
 * the strip would free the widget fbtk is about to touch again (use-after-
 * free -> wild EIP). So a click only RECORDS the intent here; framebuffer_run()
 * performs it one step later, outside the dispatch. */
enum tab_action { TAB_ACT_NONE, TAB_ACT_SWITCH, TAB_ACT_CLOSE, TAB_ACT_NEW,
		  TAB_ACT_NEXT, TAB_ACT_SETTINGS };
static enum tab_action tab_pending_action = TAB_ACT_NONE;
static struct gui_window *tab_pending_gw = NULL;
static void tab_run_pending(void);
static void tab_request(enum tab_action act, struct gui_window *gw);

/* Implemented in libnsfb's ColibriOS surface: how long the last mouse button
 * transition sat between being sampled and being delivered. */
extern unsigned nsk_btn_lag_ms;

/* Set when a press dismissed the context menu, so the button-up that follows
 * is dropped rather than delivered to the page underneath. */
static bool ctxmenu_swallow_up = false;
/* A right press was delivered to the page; its release is owed. */
static bool page_rpress = false;

/* Full path of this exe (fn70.7-runnable), captured from argv[0] in main;
 * used by Ctrl+N to launch a fresh browser process. */
static char nsk_exe_path[256] = "";
static int kolibri_run(const char *path, const char *params);

/* Find-in-page bar (floats along the bottom; hidden until Ctrl+F). */
#define NSK_SEARCH_H 26
#define NSK_SEARCH_W 470
static fbtk_widget_t *search_bar = NULL;
static fbtk_widget_t *search_input = NULL;
static fbtk_widget_t *search_status = NULL;
static bool search_shown = false;
static void search_show(void);
static void search_hide(void);
static void search_toggle(void);
static void fb_update_back_forward(struct gui_window *gw);
static void nsk_notify(struct gui_window *gw, const char *msg);
static void nsk_notify_sticky(struct gui_window *gw, const char *msg);

/* Halves of the Tab focus cycle. The fbtk one is declared here rather than
 * picked up from a header because the fbtk.h on this file's include path is
 * the stock framebuffer copy, not the port's. */
extern fbtk_widget_t *fbtk_get_focus(fbtk_widget_t *widget);
extern bool nsk_focus_text_input(struct hlcache_handle *h, int dir,
				 bool from_outside);

/* private data for browser user widget */
struct browser_widget_s {
	struct browser_window *bw; /**< The browser window connected to this gui window */
	int scrollx, scrolly; /**< scroll offsets. */

	/* Pending window redraw state. */
	bool redraw_required; /**< flag indicating the foreground loop
			       * needs to redraw the browser widget.
			       */
	bbox_t redraw_box; /**< Area requiring redraw. */
	/* A second area, painted in its own pass when folding it into
	 * redraw_box would paint far more than both: websdr.org updates its
	 * waterfall canvas and an S-meter bar 300 px below it in the same
	 * frame, and the bounding box of the two was the whole panel. */
	bbox_t redraw_box2;
	bool redraw2;
	bool pan_required; /**< flag indicating the foreground loop
			    * needs to pan the window.
			    */
	int panx, pany; /**< Panning required. */
};

static struct gui_drag {
	enum state {
		GUI_DRAG_NONE,
		GUI_DRAG_PRESSED,
		GUI_DRAG_DRAG
	} state;
	int button;
	int x;
	int y;
	bool grabbed_pointer;
} gui_drag;


/**
 * Cause an abnormal program termination.
 *
 * \note This never returns and is intended to terminate without any cleanup.
 *
 * \param error The message to display to the user.
 */
static void nsk_board(const char *str);

static void die(const char *error)
{
	nsk_log("DIE: ");
	nsk_log(error);
	nsk_log("\n");
	/* also mirror to the kernel debug board: the on-disk log may not be
	 * writable at all, and then a die() is completely silent */
	nsk_board("NS DIE: ");
	nsk_board(error);
	nsk_board("\n");
	exit(1);
}

/* Show a download progress/status line in the browser window's status bar.
 * Called from the ColibriOS in-process downloader (download_table.h). */
/* The line a download in flight wants on screen, and whether one is running.
 * Global rather than per-window: the fetch behind the download keeps the tab's
 * load flag set, so nsk_status_paint() would otherwise stamp "Loading
 * files: 1 file..." over the progress on the very next tick -- and it paints
 * whichever tab is on screen, which need not be the one that started the
 * download. */
static char nsk_dl_line[128];
static bool nsk_dl_running;

static bool gw_in_list(struct gui_window *gw);

void kolibri_download_status(struct gui_window *gw, const char *text)
{
	struct gui_window *show;

	snprintf(nsk_dl_line, sizeof(nsk_dl_line), "%s",
		 text != NULL ? text : "");
	nsk_dl_running = true;

	/* Paint on the tab the user is looking at. The window that started the
	 * download is not necessarily it -- a download link opened in its own
	 * tab leaves that tab blank, and it may already have been closed, in
	 * which case the pointer the core handed us is dead. */
	nsk_log("DL status: ");
	nsk_log(nsk_dl_line);
	nsk_log("\n");

	show = active_gw;
	if (show == NULL && gw != NULL && gw_in_list(gw))
		show = gw;

	if (show != NULL && show->status != NULL) {
		/* Also the text the bar falls back to, so a phase update or a
		 * timed-out message does not wipe the download progress. */
		snprintf(show->status_text, sizeof(show->status_text), "%s",
			 nsk_dl_line);
		fbtk_set_text(show->status, show->status_text);
	}
}

/* Release the status bar after a download finished or failed. The final text
 * stays in status_text, so the next paint keeps showing it. */
void kolibri_download_status_end(struct gui_window *gw)
{
	(void)gw;
	nsk_dl_running = false;
	nsk_dl_line[0] = '\0';
}


/**
 * Warn the user of an event.
 *
 * \param[in] warning A warning looked up in the message translation table
 * \param[in] detail Additional text to be displayed or NULL.
 * \return NSERROR_OK on success or error code if there was a
 *           faliure displaying the message to the user.
 */
static nserror fb_warn_user(const char *warning, const char *detail)
{
	NSLOG(netsurf, INFO, "%s %s", warning, detail);
	return NSERROR_OK;
}

/* queue a redraw operation, co-ordinates are relative to the window */
static void
fb_queue_redraw(struct fbtk_widget_s *widget, int x0, int y0, int x1, int y1)
{
	struct browser_widget_s *bwidget = fbtk_get_userpw(widget);
	const bbox_t *b1 = &bwidget->redraw_box;

	if (bwidget->redraw_required && b1->x1 > b1->x0 && b1->y1 > b1->y0 &&
	    x1 > x0 && y1 > y0) {
		long a1 = (long) (b1->x1 - b1->x0) * (b1->y1 - b1->y0);
		long an = (long) (x1 - x0) * (y1 - y0);
		long au = (long) (max(b1->x1, x1) - min(b1->x0, x0)) *
			  (max(b1->y1, y1) - min(b1->y0, y0));

		if (au > (a1 + an) * 5 / 4) {
			bbox_t *b2 = &bwidget->redraw_box2;

			if (bwidget->redraw2) {
				x0 = min(b2->x0, x0);
				y0 = min(b2->y0, y0);
				x1 = max(b2->x1, x1);
				y1 = max(b2->y1, y1);
			}
			b2->x0 = x0;
			b2->y0 = y0;
			b2->x1 = x1;
			b2->y1 = y1;
			if (fbtk_clip_to_widget(widget, b2)) {
				bwidget->redraw2 = true;
				fbtk_request_redraw(widget);
			}
			return;
		}
	}

	bwidget->redraw_box.x0 = min(bwidget->redraw_box.x0, x0);
	bwidget->redraw_box.y0 = min(bwidget->redraw_box.y0, y0);
	bwidget->redraw_box.x1 = max(bwidget->redraw_box.x1, x1);
	bwidget->redraw_box.y1 = max(bwidget->redraw_box.y1, y1);

	if (fbtk_clip_to_widget(widget, &bwidget->redraw_box)) {
		bwidget->redraw_required = true;
		fbtk_request_redraw(widget);
	} else {
		bwidget->redraw_box.y0 = bwidget->redraw_box.x0 = INT_MAX;
		bwidget->redraw_box.y1 = bwidget->redraw_box.x1 = -(INT_MAX);
		bwidget->redraw_required = false;
	}
}

/* exported function documented in framebuffer/gui.h */
void
kolibri_browser_queue_redraw(struct gui_window *gw,
			     int x0, int y0, int x1, int y1)
{
	if (gw != NULL && gw->browser != NULL)
		fb_queue_redraw(gw->browser, x0, y0, x1, y1);
}

/* Tell the page its window changed size.
 *
 * Responsive scripts recompute their breakpoints in a `resize` handler, and
 * nothing here ever fired one -- so a page kept whatever layout it chose at
 * load however the window was dragged. */
static void
kolibri_fire_resize_event(struct gui_window *gw)
{
	struct hlcache_handle *h;

	if (gw == NULL || gw->bw == NULL)
		return;

	h = browser_window_get_content(gw->bw);
	if (h == NULL)
		return;

	html_fire_resize_event(hlcache_handle_get_content(h));
}


/* Tell the page its viewport moved.
 *
 * Every "load what is on screen now" implementation listens for `scroll`,
 * and nothing in this port ever fired one -- so a lazily-loaded image below
 * the first screen stayed blank however far the user scrolled (samsung.com's
 * two carousels, and the whole second half of that page). */
static void
kolibri_fire_scroll_event(struct gui_window *gw)
{
	struct hlcache_handle *h;
	struct content *c;

	if (gw == NULL || gw->bw == NULL)
		return;

	h = browser_window_get_content(gw->bw);
	if (h == NULL)
		return;

	c = hlcache_handle_get_content(h);
	if (c == NULL)
		return;

	/* content_get_type() is NOT the check to make here: it takes an
	 * hlcache_handle and dereferences it before reading the handler, so
	 * handing it a struct content * calls through whatever the content's
	 * own first word points at. html_fire_scroll_event() vets the content
	 * itself. */
	html_fire_scroll_event(c);
}

/* queue a window scroll */
static void
widget_scroll_y(struct gui_window *gw, int y, bool abs)
{
	struct browser_widget_s *bwidget = fbtk_get_userpw(gw->browser);
	int content_width, content_height;
	int height;

	NSLOG(netsurf, DEEPDEBUG, "window scroll");
	if (abs) {
		bwidget->pany = y - bwidget->scrolly;
	} else {
		bwidget->pany += y;
	}

	browser_window_get_extents(gw->bw, true,
			&content_width, &content_height);

	height = fbtk_get_height(gw->browser);

	/* dont pan off the top */
	if ((bwidget->scrolly + bwidget->pany) < 0)
		bwidget->pany = -bwidget->scrolly;

	/* do not pan off the bottom of the content (when the content is
	 * shorter than the viewport there is nowhere to scroll at all, so
	 * the limit is 0 rather than a negative offset) */
	if (content_height < height)
		content_height = height;
	if ((bwidget->scrolly + bwidget->pany) > (content_height - height))
		bwidget->pany = (content_height - height) - bwidget->scrolly;

	if (bwidget->pany == 0)
		return;

	bwidget->pan_required = true;

	fbtk_request_redraw(gw->browser);

	fbtk_set_scroll_position(gw->vscroll, bwidget->scrolly + bwidget->pany);

	kolibri_fire_scroll_event(gw);
}

/* queue a window scroll */
static void
widget_scroll_x(struct gui_window *gw, int x, bool abs)
{
	struct browser_widget_s *bwidget = fbtk_get_userpw(gw->browser);
	int content_width, content_height;
	int width;

	if (abs) {
		bwidget->panx = x - bwidget->scrollx;
	} else {
		bwidget->panx += x;
	}

	browser_window_get_extents(gw->bw, true,
			&content_width, &content_height);

	width = fbtk_get_width(gw->browser);

	/* dont pan off the left */
	if ((bwidget->scrollx + bwidget->panx) < 0)
		bwidget->panx = - bwidget->scrollx;

	/* do not pan off the right of the content */
	if (content_width < width)
		content_width = width;
	if ((bwidget->scrollx + bwidget->panx) > (content_width - width))
		bwidget->panx = (content_width - width) - bwidget->scrollx;

	if (bwidget->panx == 0)
		return;

	bwidget->pan_required = true;

	fbtk_request_redraw(gw->browser);

	fbtk_set_scroll_position(gw->hscroll, bwidget->scrollx + bwidget->panx);

	kolibri_fire_scroll_event(gw);
}

/**
 * Count how much of the browser widget's framebuffer is not white.
 *
 * The pan path moves the still-visible pixels with a memmove inside libnsfb's
 * own buffer and then blits the moved region, so "the page turns white after
 * a scroll" has two entirely different causes: the buffer really holding
 * white (the copy is wrong) or the buffer holding the page while the window
 * never gets told (the blit is wrong). Sampling three rows either side of the
 * copy tells them apart -- and nothing else in the log can.
 */
static void nsk_log_pixels(nsfb_t *nsfb, const char *when, int y0, int height)
{
	enum nsfb_format_e fmt;
	uint8_t *ptr = NULL;
	int linelen = 0;
	int fw = 0, fh = 0;
	int rows[3];
	char b[192];
	int i;

	if (nsfb_get_buffer(nsfb, &ptr, &linelen) != 0 || ptr == NULL)
		return;
	if (nsfb_get_geometry(nsfb, &fw, &fh, &fmt) != 0 || fw <= 0)
		return;

	rows[0] = y0 + 10;
	rows[1] = y0 + height / 2;
	rows[2] = y0 + height - 10;

	for (i = 0; i < 3; i++) {
		const uint32_t *row;
		int x, nonwhite = 0;

		if (rows[i] < 0 || rows[i] >= fh)
			continue;

		row = (const uint32_t *) (void *) (ptr + rows[i] * linelen);
		for (x = 0; x < fw; x++)
			if ((row[x] & 0x00ffffff) != 0x00ffffff)
				nonwhite++;

		sprintf(b, "PIX %s row=%d nonwhite=%d/%d first=%06lx\n",
			when, rows[i], nonwhite, fw,
			(unsigned long) (row[fw / 2] & 0x00ffffff));
		nsk_log_hot(b);
	}
}


/* Does the page in BW hold a `position: fixed` box? See fb_pan(). */
static bool
fb_content_has_fixed(struct browser_window *bw)
{
	struct hlcache_handle *h;
	struct content *c;

	if (bw == NULL) {
		return false;
	}

	h = browser_window_get_content(bw);
	if (h == NULL) {
		return false;
	}

	/* content_get_type() takes an hlcache_handle and dereferences it
	 * before reading the handler; html_has_fixed_boxes() vets the content
	 * itself, the same way kolibri_fire_scroll_event() does. */
	c = hlcache_handle_get_content(h);
	if (c == NULL) {
		return false;
	}

	return html_has_fixed_boxes(c);
}

static void
fb_pan(fbtk_widget_t *widget,
       struct browser_widget_s *bwidget,
       struct browser_window *bw)
{
	int x;
	int y;
	int width;
	int height;
	nsfb_bbox_t srcbox;
	nsfb_bbox_t dstbox;

	nsfb_t *nsfb = fbtk_get_nsfb(widget);

	height = fbtk_get_height(widget);
	width = fbtk_get_width(widget);

	NSLOG(netsurf, DEEPDEBUG, "panning %d, %d",
			bwidget->panx, bwidget->pany);

	x = fbtk_get_absx(widget);
	y = fbtk_get_absy(widget);

	if (nsk_log_hot_enabled) {
		char b[192];
		nsk_log_pixels(nsfb, "before-copy", y, height);
		sprintf(b, "PAN in pan=%d,%d scroll=%d,%d view=%dx%d at %d,%d\n",
			bwidget->panx, bwidget->pany,
			bwidget->scrollx, bwidget->scrolly,
			width, height, x, y);
		nsk_log_hot(b);
	}

	/* if the pan exceeds the viewport size just redraw the whole area --
	 * and likewise when the page holds a `position: fixed` box, because
	 * the blit below moves every pixel it copies and a fixed box is the
	 * one thing that must not move. Copying it and then repainting only
	 * the newly exposed strip smears it down the page. */
	if (bwidget->pany >= height || bwidget->pany <= -height ||
	    bwidget->panx >= width || bwidget->panx <= -width ||
	    fb_content_has_fixed(bw)) {

		bwidget->scrolly += bwidget->pany;
		bwidget->scrollx += bwidget->panx;
		fb_queue_redraw(widget, 0, 0, width, height);

		/* ensure we don't try to scroll again */
		bwidget->panx = 0;
		bwidget->pany = 0;
		bwidget->pan_required = false;
		return;
	}

	if (bwidget->pany < 0) {
		/* pan up by less then viewport height */
		srcbox.x0 = x;
		srcbox.y0 = y;
		srcbox.x1 = srcbox.x0 + width;
		srcbox.y1 = srcbox.y0 + height + bwidget->pany;

		dstbox.x0 = x;
		dstbox.y0 = y - bwidget->pany;
		dstbox.x1 = dstbox.x0 + width;
		dstbox.y1 = dstbox.y0 + height + bwidget->pany;

		/* move part that remains visible up */
		nsfb_plot_copy(nsfb, &srcbox, nsfb, &dstbox);

		/* redraw newly exposed area */
		bwidget->scrolly += bwidget->pany;
		fb_queue_redraw(widget, 0, 0, width, - bwidget->pany);

	} else if (bwidget->pany > 0) {
		/* pan down by less then viewport height */
		srcbox.x0 = x;
		srcbox.y0 = y + bwidget->pany;
		srcbox.x1 = srcbox.x0 + width;
		srcbox.y1 = srcbox.y0 + height - bwidget->pany;

		dstbox.x0 = x;
		dstbox.y0 = y;
		dstbox.x1 = dstbox.x0 + width;
		dstbox.y1 = dstbox.y0 + height - bwidget->pany;

		/* move part that remains visible down */
		nsfb_plot_copy(nsfb, &srcbox, nsfb, &dstbox);

		/* redraw newly exposed area */
		bwidget->scrolly += bwidget->pany;
		fb_queue_redraw(widget, 0, height - bwidget->pany,
				width, height);
	}

	if (bwidget->panx < 0) {
		/* pan left by less then viewport width */
		srcbox.x0 = x;
		srcbox.y0 = y;
		srcbox.x1 = srcbox.x0 + width + bwidget->panx;
		srcbox.y1 = srcbox.y0 + height;

		dstbox.x0 = x - bwidget->panx;
		dstbox.y0 = y;
		dstbox.x1 = dstbox.x0 + width + bwidget->panx;
		dstbox.y1 = dstbox.y0 + height;

		/* move part that remains visible left */
		nsfb_plot_copy(nsfb, &srcbox, nsfb, &dstbox);

		/* redraw newly exposed area */
		bwidget->scrollx += bwidget->panx;
		fb_queue_redraw(widget, 0, 0, -bwidget->panx, height);

	} else if (bwidget->panx > 0) {
		/* pan right by less then viewport width */
		srcbox.x0 = x + bwidget->panx;
		srcbox.y0 = y;
		srcbox.x1 = srcbox.x0 + width - bwidget->panx;
		srcbox.y1 = srcbox.y0 + height;

		dstbox.x0 = x;
		dstbox.y0 = y;
		dstbox.x1 = dstbox.x0 + width - bwidget->panx;
		dstbox.y1 = dstbox.y0 + height;

		/* move part that remains visible right */
		nsfb_plot_copy(nsfb, &srcbox, nsfb, &dstbox);

		/* redraw newly exposed area */
		bwidget->scrollx += bwidget->panx;
		fb_queue_redraw(widget, width - bwidget->panx, 0,
				width, height);
	}

	bwidget->pan_required = false;
	bwidget->panx = 0;
	bwidget->pany = 0;

	if (nsk_log_hot_enabled) {
		char b[192];
		sprintf(b, "PAN out scroll=%d,%d queued=%d,%d,%d,%d\n",
			bwidget->scrollx, bwidget->scrolly,
			bwidget->redraw_box.x0, bwidget->redraw_box.y0,
			bwidget->redraw_box.x1, bwidget->redraw_box.y1);
		nsk_log_hot(b);
		nsk_log_pixels(nsfb, "after-copy", y, height);
	}
}

/* Non-zero while browser_window_redraw() is on the stack. A page paint owns
 * the global framebuffer surface and the knockout session, so anything that
 * would take either -- a history thumbnail, notably -- has to stand down.
 * Reached from bitmap_render() in bitmap.c. */
int nsk_in_paint = 0;

/* HUNTING (chatgpt thread bar flickers while the answer streams). Set by
 * html_redraw_box_impl() where the tallest in-page vertical scrollbar of a
 * frame is plotted; fb_redraw() reads those pixels back afterwards. */
int nsk_barprobe_x = 0, nsk_barprobe_y = 0, nsk_barprobe_len = 0;
int nsk_barprobe_drawn = 0;

/* Log the bar's pixels (near the top, middle and bottom of its column) when
 * they differ from the previous frame's, with whether this frame plotted the
 * bar at all and the clip it painted: "not drawn" and "drawn, then painted
 * over" read differently here and identically on screen. */
static void nsk_barprobe_check(nsfb_t *nsfb, const struct rect *clip)
{
	static uint32_t last[3];
	static int last_drawn = -1, budget = 400;
	enum nsfb_format_e fmt;
	uint8_t *ptr = NULL;
	int linelen = 0, fw = 0, fh = 0;
	int rows[3], i, px, changed = 0, drawn;
	uint32_t now[3] = { 0, 0, 0 };
	char b[200];

	drawn = nsk_barprobe_drawn;
	nsk_barprobe_drawn = 0;
	if (nsk_barprobe_len <= 0 || budget <= 0)
		return;
	if (nsfb_get_buffer(nsfb, &ptr, &linelen) != 0 || ptr == NULL)
		return;
	if (nsfb_get_geometry(nsfb, &fw, &fh, &fmt) != 0 || fw <= 0)
		return;

	px = nsk_barprobe_x + 8;
	rows[0] = nsk_barprobe_y + 24;
	rows[1] = nsk_barprobe_y + nsk_barprobe_len / 2;
	rows[2] = nsk_barprobe_y + nsk_barprobe_len - 24;
	if (px < 0 || px >= fw)
		return;

	for (i = 0; i < 3; i++) {
		if (rows[i] < 0 || rows[i] >= fh)
			continue;
		now[i] = ((const uint32_t *) (void *)
			  (ptr + rows[i] * linelen))[px] & 0x00ffffff;
		if (now[i] != last[i])
			changed = 1;
	}
	if (!changed && (drawn != 0) == (last_drawn != 0))
		return;
	budget--;
	snprintf(b, sizeof(b),
		 "BARPIX drawn=%d at=%d,%d len=%d clip=%d,%d,%d,%d "
		 "top=%06lx mid=%06lx bot=%06lx\n",
		 drawn, px, nsk_barprobe_y, nsk_barprobe_len,
		 clip->x0, clip->y0, clip->x1, clip->y1,
		 (unsigned long) now[0], (unsigned long) now[1],
		 (unsigned long) now[2]);
	nsk_log(b);
	for (i = 0; i < 3; i++)
		last[i] = now[i];
	last_drawn = drawn;
}

static void
fb_redraw(fbtk_widget_t *widget,
	  struct browser_widget_s *bwidget,
	  struct browser_window *bw)
{
	int x;
	int y;
	int caret_x, caret_y, caret_h;
	struct rect clip;
	struct redraw_context ctx = {
		.interactive = true,
		.background_images = true,
		.plot = &fb_plotters
	};
	nsfb_t *nsfb = fbtk_get_nsfb(widget);

	x = fbtk_get_absx(widget);
	y = fbtk_get_absy(widget);

	/* adjust clipping co-ordinates according to window location */
	bwidget->redraw_box.y0 += y;
	bwidget->redraw_box.y1 += y;
	bwidget->redraw_box.x0 += x;
	bwidget->redraw_box.x1 += x;

	nsfb_claim(nsfb, &bwidget->redraw_box);

	/* redraw bounding box is relative to window */
	clip.x0 = bwidget->redraw_box.x0;
	clip.y0 = bwidget->redraw_box.y0;
	clip.x1 = bwidget->redraw_box.x1;
	clip.y1 = bwidget->redraw_box.y1;

	if (nsk_log_hot_enabled) {
		int ew = 0, eh = 0;
		char b[80];
		browser_window_get_extents(bw, true, &ew, &eh);
		sprintf(b, "REDRAW begin extent=%dx%d clip=%d,%d,%d,%d\n",
			ew, eh, clip.x0, clip.y0, clip.x1, clip.y1);
		nsk_log_hot(b);
	}
	/* Unconditional bracket around the paint, in the ordinary log: a
	 * knockout session that outlives its redraw is only visible against
	 * these two lines, and the hot log is off in the runs that crash. */
	{ static int budget = 4000;
	  if (budget > 0) { budget--; char b[96];
		snprintf(b, sizeof(b),
			 "REDRAWFB begin clip=%d,%d,%d,%d (%dx%d)\n",
			 clip.x0, clip.y0, clip.x1, clip.y1,
			 clip.x1 - clip.x0, clip.y1 - clip.y0);
		nsk_log(b); } }
	{
		uint64_t t0 = nsk_prof_begin();
		uint64_t w0 = 0, w1 = 0;

		nsu_getmonotonic_ms(&w0);
		nsk_in_paint++;
		browser_window_redraw(bw,
				x - bwidget->scrollx,
				y - bwidget->scrolly,
				&clip, &ctx);
		nsk_in_paint--;
		/* This one went to the screen: from here on the window is
		 * showing that document, and a long JS callback running in
		 * it must not repaint it mid-flight (nsk_longrun_due). */
		browser_window_kos_note_painted(bw);
		nsk_prof_end(NSK_PROF_PAGE, t0);
		nsu_getmonotonic_ms(&w1);
		nsk_redraw_last_ms = (w1 > w0) ? (unsigned) (w1 - w0) : 0;
		/* Recorded, not painted: the status bar is a sibling widget
		 * and this is the middle of a paint. */
		nsk_activity("Rendering");
	}
	nsk_log_hot("REDRAW end\n");
	{ static int budget = 4000;
	  if (budget > 0) { budget--; char b[48];
		{ extern int nsk_imgdraw_drawn, nsk_imgdraw_nosize,
			     nsk_imgdraw_noobj;
		  if (nsk_imgdraw_drawn | nsk_imgdraw_nosize |
		      nsk_imgdraw_noobj) {
			char ib[80];
			snprintf(ib, sizeof(ib),
				 "IMGDRAW drawn=%d nosize=%d noobj=%d\n",
				 nsk_imgdraw_drawn, nsk_imgdraw_nosize,
				 nsk_imgdraw_noobj);
			nsk_log(ib);
			nsk_imgdraw_drawn = nsk_imgdraw_nosize =
				nsk_imgdraw_noobj = 0;
		  } }
		snprintf(b, sizeof(b), "REDRAWFB end ms=%u\n",
			 nsk_redraw_last_ms);
		nsk_log(b); } }
	nsk_barprobe_check(nsfb, &clip);

	if (fbtk_get_caret(widget, &caret_x, &caret_y, &caret_h)) {
		/* This widget has caret, so render it */
		nsfb_bbox_t line;
		nsfb_plot_pen_t pen;

		line.x0 = x - bwidget->scrollx + caret_x;
		line.y0 = y - bwidget->scrolly + caret_y;
		line.x1 = x - bwidget->scrollx + caret_x;
		line.y1 = y - bwidget->scrolly + caret_y + caret_h;

		pen.stroke_type = NFSB_PLOT_OPTYPE_SOLID;
		pen.stroke_width = 1;
		pen.stroke_colour = 0xFF0000FF;

		/* The one red thing the frontend paints over a page, and one of
		 * the few the off-screen re-render leaves out: worth naming in
		 * the log when a red mark on screen has no box behind it. */
		{ static int budget = 200;
		  if (budget > 0) { char b[96]; budget--;
			snprintf(b, sizeof(b),
				"CARETFB x=%d y=%d h=%d scroll=%d,%d\n",
				 (int) line.x0, (int) line.y0, caret_h,
				 bwidget->scrollx, bwidget->scrolly);
			nsk_log(b); } }

		nsfb_plot_line(nsfb, &line, &pen);
	}

	nsfb_update(fbtk_get_nsfb(widget), &bwidget->redraw_box);

	bwidget->redraw_box.y0 = bwidget->redraw_box.x0 = INT_MAX;
	bwidget->redraw_box.y1 = bwidget->redraw_box.x1 = INT_MIN;
	bwidget->redraw_required = false;
}

static int
fb_browser_window_redraw(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	struct gui_window *gw = cbi->context;
	struct browser_widget_s *bwidget;

	bwidget = fbtk_get_userpw(widget);
	if (bwidget == NULL) {
		NSLOG(netsurf, INFO,
		      "browser widget from widget %p was null", widget);
		return -1;
	}

	/* The first redraw of a newly loading document: it must come up at
	 * the top, not at wherever the OLD page was scrolled to. Everything
	 * before this paints the old page (paint_content still returns it),
	 * and the READY handler deliberately no longer scrolls -- by then
	 * the user may have scrolled the loading page themselves. */
	if (browser_window_kos_first_paint_pending(gw->bw) &&
	    (bwidget->scrollx != 0 || bwidget->scrolly != 0 ||
	     bwidget->panx != 0 || bwidget->pany != 0)) {
		{ static int budget = 400;
		  if (budget > 0) { char b[64]; budget--;
			snprintf(b, sizeof(b),
				 "FIRSTPAINT reset scroll=%d,%d pan=%d,%d\n",
				 bwidget->scrollx, bwidget->scrolly,
				 bwidget->panx, bwidget->pany);
			nsk_log(b); } }
		bwidget->scrollx = 0;
		bwidget->scrolly = 0;
		bwidget->panx = 0;
		bwidget->pany = 0;
		bwidget->pan_required = false;
		fbtk_set_scroll_position(gw->vscroll, 0);
		fbtk_set_scroll_position(gw->hscroll, 0);
		fb_queue_redraw(widget, 0, 0,
				fbtk_get_width(widget),
				fbtk_get_height(widget));
	}

	/* A full repaint (nothing queued) covers the second area. A pan
	 * moves the pixels it was queued against: fold it back in and let
	 * the pan path treat it as it always has. */
	if (bwidget->redraw2 && !bwidget->redraw_required) {
		bwidget->redraw2 = false;
	} else if (bwidget->redraw2 && bwidget->pan_required) {
		bwidget->redraw2 = false;
		fb_queue_redraw(widget, bwidget->redraw_box2.x0,
				bwidget->redraw_box2.y0,
				bwidget->redraw_box2.x1,
				bwidget->redraw_box2.y1);
	}

	if (bwidget->pan_required) {
		fb_pan(widget, bwidget, gw->bw);
		/* The blit moved the pixels under the menu too. */
		kolibri_ctxmenu_page_painted(gw, 0, 0,
					     fbtk_get_width(widget),
					     fbtk_get_height(widget));
	}

	if (!bwidget->redraw_required) {
		bwidget->redraw_box.x0 = 0;
		bwidget->redraw_box.y0 = 0;
		bwidget->redraw_box.x1 = fbtk_get_width(widget);
		bwidget->redraw_box.y1 = fbtk_get_height(widget);
	}
	kolibri_ctxmenu_page_painted(gw,
				     bwidget->redraw_box.x0,
				     bwidget->redraw_box.y0,
				     bwidget->redraw_box.x1,
				     bwidget->redraw_box.y1);
	fb_redraw(widget, bwidget, gw->bw);
	if (bwidget->redraw2) {
		bwidget->redraw2 = false;
		bwidget->redraw_box = bwidget->redraw_box2;
		bwidget->redraw_required = true;
		kolibri_ctxmenu_page_painted(gw,
					     bwidget->redraw_box.x0,
					     bwidget->redraw_box.y0,
					     bwidget->redraw_box.x1,
					     bwidget->redraw_box.y1);
		fb_redraw(widget, bwidget, gw->bw);
	}
	return 0;
}

static int fb_browser_window_destroy(fbtk_widget_t *widget,
		fbtk_callback_info *cbi)
{
	struct browser_widget_s *browser_widget;

	if (widget == NULL) {
		return 0;
	}

	/* Free private data */
	browser_widget = fbtk_get_userpw(widget);
	free(browser_widget);

	return 0;
}

static void
framebuffer_surface_iterator(void *ctx, const char *name, enum nsfb_type_e type)
{
	const char *arg0 = ctx;

	fprintf(stderr, "%s: %s\n", arg0, name);
}

static enum nsfb_type_e fetype = NSFB_SURFACE_COUNT;
static const char *fename;
static int febpp;
static int fewidth;
static int feheight;
static const char *feurl;

/* command-line parameter: URL or local page path (NULL if none) */
static const char *feparam = NULL;

/* ---- Autotest / screenshot mode --------------------------------------------
 * Launched as "netsurf S <shot.png> <url>": load the url, and once the page
 * settles (or a hard timeout elapses) render a full-page PNG to <shot.png> and
 * exit. The external web-stability harness relies on the PNG's presence after
 * the process ends as its pass/crash signal. */
static bool nsk_test_mode = false;
static const char *nsk_test_shot = NULL;    /* output PNG path */

/* Directory the exe was launched from (derived from argv[0]). Trailing slash
 * included. */
static char nsk_base_dir[256] = "/hd1/1/";
static bool nsk_is_dir(const char *path);

/* Everything this build writes for diagnosis -- nsdbg.txt, the F8 box dump and
 * the F10 full-page screenshots -- goes to <exe dir>/logs/ rather than sitting
 * among the browser's own files. One directory to clear between runs, and one
 * to pull off the disk image afterwards. Trailing slash included; resolved
 * lazily (and created) by nsk_logs_path(). */
static char nsk_logs_dir[256];
static const char *nsk_logs_path(void);

/* Per-user data (cookies, localStorage) lives in <exe dir>/profile/, not in
 * the exe directory itself: a new build can then be unpacked over the old one
 * without stepping on it, and the two files do not sit among the browser's own
 * resources. The configured ~/.netsurf paths are not an option -- '~' does not
 * resolve on ColibriOS, which is why cookies never persisted at all before.
 * Trailing slash included; resolved lazily by nsk_profile_path(). */
static char nsk_profile_dir[256];
static const char *nsk_profile_path(void);

/* Where downloaded files and "save link as" land. The settings.cfg key
 * download_path overwrites this in main(); no trailing slash. */
char nsk_download_dir[256] = KOLIBRI_DL_DIR_DEFAULT;
static struct browser_window *nsk_test_bw = NULL;
static bool nsk_test_loaded = false;        /* throbber stopped since nav */
static bool nsk_test_captured = false;
static unsigned int nsk_test_start_cs = 0;  /* fn26.9 cs at navigation */
static unsigned int nsk_test_loaded_cs = 0; /* fn26.9 cs at last throbber stop */
static unsigned int nsk_test_seen_mut = 0;  /* nsk_dom_mut_seq last observed */
static unsigned int nsk_test_mut_cs = 0;    /* cs at which it last changed */
static bool nsk_test_armed = false;         /* start_cs is stamped and valid */
static unsigned int nsk_test_busy_active = 0; /* in-flight objects, last look */
static bool nsk_test_busy_rebox = false;    /* a re-box was queued, last look */

/* Hard cap on a single page: capture whatever rendered and move on. */
#define NSK_TEST_TIMEOUT_CS 6000u   /* 60 s */
/* Quiet time the throbber must stay stopped before we capture. This is a
 * functional "page is truly idle" gate, NOT cosmetic: heavy pages stop the
 * throbber transiently while still fetching, and capturing (browser_window_
 * redraw) during active load wedged the render / event loop. Must be well
 * above a single sub-resource gap; 2 s is safe. */
#define NSK_TEST_SETTLE_CS  200u    /* 2 s */
/* ...and the document must have stopped rebuilding itself for this long.
 *
 * The throbber tracks the NETWORK, and a single-page app goes network-idle
 * long before it has anything on screen: web.telegram.org/k/ stops its
 * throbber at 3 s and paints its QR code at 27 s, so the sweep filed a
 * working page as a blank one. A page that is still mounting mutates the
 * DOM continuously (nsk_dom_mut_seq), a finished one does not.
 *
 * Bounded by NSK_TEST_MUTWAIT_CS so a page with a permanent ticker or
 * animation cannot hold the capture to the 60 s cap: past that point the
 * network-idle rule alone decides, as before.
 *
 * That bound is measured from the load completing, not from the start of
 * the run -- see the capture rule for what measuring it from the start
 * cost. Every page therefore gets the same patience regardless of how long
 * it took to get there, and NSK_TEST_TIMEOUT_CS is the only wall clock. */
#define NSK_TEST_QUIET_CS   200u    /* 2 s without a DOM mutation */
#define NSK_TEST_MUTWAIT_CS 3000u   /* ...for at most 30 s after the load */
/* Boxes the last paint visited, below which the page counts as blank.
 *
 * DOM quiet is not enough on its own: web.telegram.org/k/ goes quiet for
 * five seconds in the middle of its MTProto handshake -- crypto, no DOM --
 * with seven boxes on screen (html, body and the app's empty shell), then
 * mounts its login screen. Capturing during that window files a working
 * page as a blank one, which is what the 2026-09-06 sweep did. An empty
 * viewport plus a quiet document means "not finished yet", so wait; a real
 * page paints hundreds of boxes by the time its network goes idle.
 *
 * Costs time only on pages that really are blank at the end (bot walls,
 * error pages): those now wait out NSK_TEST_MUTWAIT_CS. */
#define NSK_TEST_BLANK_BOXES 12u

/* Centiseconds for the deadlines and heartbeats below.
 *
 * This read syscall 26/9 directly, which counts TIMER INTERRUPTS and loses
 * every one the host fails to deliver -- 29% of them on the 2026-09-04
 * sweep. The autotest's 60 s capture deadline was therefore ~85 s of real
 * time, uncomfortably close to the supervisor's 120 s patience, and the
 * "stuck load" reports below were spaced by the same stretched second.
 * nsk_clock_raw() is the disciplined clock (kolibri_time.c): monotonic,
 * never stepped backwards, and since the fine source moved to sysfn 26.10
 * it keeps real time whatever the interrupt rate. */
static unsigned int nsk_now_cs(void)
{
	struct timeval tv;

	nsk_clock_raw(&tv);
	return (unsigned int)((unsigned long)tv.tv_sec * 100u +
			      (unsigned long)(tv.tv_usec / 10000));
}

static void
framebuffer_pick_default_fename(void *ctx, const char *name, enum nsfb_type_e type)
{
	if (type < fetype) {
		fename = name;
	}
}

static bool
process_cmdline(int argc, char** argv)
{
	int opt;
	int option_index;
	static struct option long_options[] = {
		{0, 0, 0,  0 }
	}; /* no long options */

	NSLOG(netsurf, INFO, "argc %d, argv %p", argc, argv);

	nsfb_enumerate_surface_types(framebuffer_pick_default_fename, NULL);

	febpp = 32;

	fewidth = nsoption_int(window_width);
	if (fewidth <= 0) {
		fewidth = 800;
	}
	feheight = nsoption_int(window_height);
	if (feheight <= 0) {
		feheight = 600;
	}

	if ((nsoption_charp(homepage_url) != NULL) && 
	    (nsoption_charp(homepage_url)[0] != '\0')) {
		feurl = nsoption_charp(homepage_url);
	} else {
		feurl = NETSURF_HOMEPAGE;
	}

	while((opt = getopt_long(argc, argv, "f:b:w:h:",
				 long_options, &option_index)) != -1) {
		switch (opt) {
		case 'f':
			fename = optarg;
			break;

		case 'b':
			febpp = atoi(optarg);
			break;

		case 'w':
			fewidth = atoi(optarg);
			break;

		case 'h':
			feheight = atoi(optarg);
			break;

		default:
			fprintf(stderr,
				"Usage: %s [-f frontend] [-b bpp] [-w width] [-h height] <url>\n",
				argv[0]);
			return false;
		}
	}

	if (optind < argc) {
		feurl = argv[optind];
	}

	if (nsfb_type_from_name(fename) == NSFB_SURFACE_NONE) {
		if (strcmp(fename, "?") != 0) {
			fprintf(stderr,
				"%s: Unknown surface `%s`\n", argv[0], fename);
		}
		fprintf(stderr, "%s: Valid surface names are:\n", argv[0]);
		nsfb_enumerate_surface_types(framebuffer_surface_iterator, argv[0]);
		return false;
	}

	return true;
}

/**
 * Set option defaults for framebuffer frontend
 *
 * @param defaults The option table to update.
 * @return error status.
 */
static nserror set_defaults(struct nsoption_s *defaults)
{
	/* Set defaults for absent option strings.
	 *
	 * One file for both: cookie_file is what urldb_load_cookies() reads at
	 * startup, cookie_jar what urldb_save_cookies() writes from gui_quit().
	 * The stock ~/.netsurf/Cookies never resolved here, so nothing was ever
	 * loaded or saved -- cookies lived and died with the session. The
	 * profile directory (<exe dir>/profile/) is the writable spot. Note the
	 * save still only happens on a clean exit: a crash loses the session's
	 * cookies. */
	{
		char cpath[sizeof(nsk_profile_dir) + sizeof("cookies.dat")];

		snprintf(cpath, sizeof(cpath), "%scookies.dat",
			 nsk_profile_path());
		nsoption_setnull_charp(cookie_file, strdup(cpath));
		nsoption_setnull_charp(cookie_jar, strdup(cpath));
	}

	if (nsoption_charp(cookie_file) == NULL ||
	    nsoption_charp(cookie_jar) == NULL) {
		NSLOG(netsurf, INFO, "Failed initialising cookie options");
		return NSERROR_BAD_PARAMETER;
	}

	/* ColibriOS networking goes through http.obj. The stock defaults
	 * (max_fetchers 24, per-host 5) opened too many sockets at once and the
	 * image fetches failed, so this used to force strictly serial fetching
	 * (all limits = 1) -- which makes an image-heavy page (e.g. hotline.ua,
	 * ~44 images all on one host) crawl, and lets a single stalled fetch
	 * block every image behind it.  The poll-based fetcher
	 * (content/fetchers/http_kolibri.c) already multiplexes several fetches
	 * cooperatively (each its own http.obj handle/socket, non-blocking
	 * http_receive_asm, with a stall timeout), so allow real parallel
	 * download at the TCP level.  Raised 12/6 -> 24/12 to speed up
	 * image-heavy pages; note each active fetch costs one http.obj handle
	 * and one socket, so if fetches start failing on image-heavy sites
	 * this pair is the first thing to halve back.
	 *
	 * Raising the per-host cap past 12 was tried and did NOT pay off; the
	 * numbers are here so it is not re-tried blind.
	 *
	 * The theory was queueing: a fetch riding an existing h2 connection is
	 * a stream, not a socket (its f->sock is -1), so the socket-cost
	 * argument above only bounds h1 origins and the first dial per h2
	 * origin -- and habr pulls ~50 subresources from one CDN whose
	 * connection has 88 stream slots free. Measured with the AUTOSHOT
	 * wallclock line, habr.com/ru/articles, JS on, seconds to DONE:
	 *     12:  11.6 16.7 16.8 19.6              median 16.8  mean 16.2
	 *     16:  10.0 11.5 11.9 13.5 18.1 28.2    median 12.7  mean 15.5
	 *                                            + one 60 s timeout
	 * The means are the same to within noise and the ranges overlap almost
	 * completely: the run-to-run spread (WAN + slirp + habr's own servers)
	 * is several times any effect the cap has. 16 also had the fatter tail.
	 * So: no evidence of a win, keep the known-good 12. Settling this needs
	 * a harness without the internet in it -- fixtures served from the host
	 * -- not more runs against a live site.
	 *
	 * 36/30 is separately and definitely TOO HIGH: under QEMU's RTL8139
	 * the resulting burst floods the NIC ("RX buffer overflow!" storm on
	 * the board) and the instance dies before its window appears --
	 * reproducibly, on habr. The streams share a socket but not the wire;
	 * the aggregate download rate is what overflows. */
	nsoption_set_int(max_fetchers, 24);
	nsoption_set_int(max_fetchers_per_host, 12);
	nsoption_set_int(max_cached_fetch_handles, 24);

	/* JavaScript is on by default; the user can toggle it per-session with
	 * the JS button in the toolbar. */
	nsoption_set_bool(enable_js, true);

	/* Ignore target="_blank"/"_new" on a plain left click: follow the link
	 * in the current tab. The user opens a new tab deliberately with a
	 * middle click (button_2_tab), so auto-spawning tabs is unwanted. */
	nsoption_set_bool(target_blank, false);

	/* Use the [proxy] from /sys/settings/network.ini when it has one.
	 * The core default is off, which would have silently dropped the
	 * proxy for anyone whose settings.cfg predates the http_proxy key. */
	nsoption_set_bool(http_proxy, true);

	/* Enable the adblock UA sheet (resource:adblock.css). Beyond classic
	 * ad hiding it collapses fixed-height ad-slot placeholders that only
	 * javascript ad loaders would ever fill; without it those render as
	 * huge blank bands between sections (e.g. bbc.com's 278-293px
	 * reservations). The user-facing key is css_adblock; main() copies it
	 * into this option once settings.cfg has been read. */
	nsoption_set_bool(block_advertisements, true);

	/* Persistent disc cache. Prefer a cache/ subdir next to the exe (it
	 * survives reboots, unlike the RAM tmpdisk), but only when that spot
	 * is actually writable: launched from CD it never is, and even on
	 * hard disks a FAT quirk can refuse the mkdir. Probe by creating the
	 * directory right now; on any failure fall back to the RAM tmpdisk
	 * (/tmp0/1). The size is the settings.cfg key disc_cache_mb, applied
	 * in main() -- the stock 1 GiB default would try to fill the ~200 MiB
	 * RAM disk before evicting. */
	{
		char cache_dir[sizeof(nsk_base_dir) + 8];
		const char *cache_path = "/tmp0/1/netsurf/cache";

		if (nsk_test_mode)
			cache_path = NULL;   /* autotest: no disc cache at all */
		else if (strncasecmp(nsk_base_dir, "/cd", 3) != 0 &&
		    nsk_base_dir[0] == '/') {
			snprintf(cache_dir, sizeof(cache_dir), "%scache",
				 nsk_base_dir);
			if (!nsk_is_dir(cache_dir))
				_ksys_mkdir(cache_dir);
			if (nsk_is_dir(cache_dir))
				cache_path = cache_dir;
		}
		if (cache_path != NULL)
			nsoption_setnull_charp(disc_cache_path,
					       strdup(cache_path));
	}

	/* CSS pixels == device pixels on ColibriOS. The core default is 90 DPI
	 * (a RISC OS relic), which inflates the CSS viewport width by 96/90:
	 * a 912px window evaluated @media at 973 CSS px, skipping blocks like
	 * prosilver's `(min-width:701px) and (max-width:950px)` -- the one that
	 * carries the forum-list column margins on board.kolibrios.org, so the
	 * subforum badges ran under the topic counters. 96 DPI makes @media,
	 * pt-based fonts and physical units all use the real pixel width. */
	nscss_screen_dpi = INTTOFIX(96);

	/* Page text one point smaller than the core default (120 == 12.0pt);
	 * at 96 DPI 12pt reads noticeably larger than every other ColibriOS
	 * application. */
	nsoption_set_int(font_size, 110);

	/* Set system colours for the framebuffer ui. These feed the CSS
	 * system-colour keywords AND every core widget drawn inside the page
	 * layout (nscolour.c: in-page scrollbars, form buttons, text areas), so
	 * they deliberately do NOT follow the skin -- a dark skin would repaint
	 * page furniture and leave the site's own colours next to it. Only the
	 * browser chrome tracks the skin (see kolibri_syscolors.c). */
	nsoption_set_colour(sys_colour_ActiveBorder, 0x00000000);
	nsoption_set_colour(sys_colour_ActiveCaption, 0x00ddddcc);
	nsoption_set_colour(sys_colour_AppWorkspace, 0x00eeeeee);
	nsoption_set_colour(sys_colour_Background, 0x00aa0000);
	nsoption_set_colour(sys_colour_ButtonFace, 0x00dddddd);
	nsoption_set_colour(sys_colour_ButtonHighlight, 0x00cccccc);
	nsoption_set_colour(sys_colour_ButtonShadow, 0x00bbbbbb);
	nsoption_set_colour(sys_colour_ButtonText, 0x00000000);
	nsoption_set_colour(sys_colour_CaptionText, 0x00000000);
	nsoption_set_colour(sys_colour_GrayText, 0x00777777);
	nsoption_set_colour(sys_colour_Highlight, 0x00ee0000);
	nsoption_set_colour(sys_colour_HighlightText, 0x00000000);
	nsoption_set_colour(sys_colour_InactiveBorder, 0x00000000);
	nsoption_set_colour(sys_colour_InactiveCaption, 0x00ffffff);
	nsoption_set_colour(sys_colour_InactiveCaptionText, 0x00cccccc);
	nsoption_set_colour(sys_colour_InfoBackground, 0x00aaaaaa);
	nsoption_set_colour(sys_colour_InfoText, 0x00000000);
	nsoption_set_colour(sys_colour_Menu, 0x00aaaaaa);
	nsoption_set_colour(sys_colour_MenuText, 0x00000000);
	nsoption_set_colour(sys_colour_Scrollbar, 0x00aaaaaa);
	nsoption_set_colour(sys_colour_ThreeDDarkShadow, 0x00555555);
	nsoption_set_colour(sys_colour_ThreeDFace, 0x00dddddd);
	nsoption_set_colour(sys_colour_ThreeDHighlight, 0x00aaaaaa);
	nsoption_set_colour(sys_colour_ThreeDLightShadow, 0x00999999);
	nsoption_set_colour(sys_colour_ThreeDShadow, 0x00777777);
	nsoption_set_colour(sys_colour_Window, 0x00aaaaaa);
	nsoption_set_colour(sys_colour_WindowFrame, 0x00000000);
	nsoption_set_colour(sys_colour_WindowText, 0x00000000);

	return NSERROR_OK;
}


/**
 * Ensures output logging stream is correctly configured
 */
static bool nslog_stream_configure(FILE *fptr)
{
        /* set log stream to be non-buffering */
	setbuf(fptr, NULL);

	return true;
}

/**
 * Route core NSLOG output into nsdbg.txt.
 *
 * The core installs its own render callback which fprintf()s to `logfile`,
 * i.e. stderr, which goes nowhere on ColibriOS. Every NSLOG line — including
 * "Uncaught error in JS" from the jserrors category — was therefore silently
 * discarded, making JS failures undiagnosable from the port. Overriding the
 * callback after nslog_init() sends them to the on-disk log instead.
 */
static void nsk_render_log(void *_ctx,
			   nslog_entry_context_t *ctx,
			   const char *fmt,
			   va_list args)
{
	/* Static, and large: a JS stack frame carries the whole script URL,
	 * and a Google bundle URL alone runs past two kilobytes -- at 512
	 * bytes every frame was cut off before its :line:column, which is the
	 * only part that says where the error actually was. Static rather
	 * than automatic to keep it off the (small) ColibriOS stack; the
	 * callback is only ever entered from the single UI thread and does
	 * not log from within itself. */
	static char buf[4096];
	int n;

	(void)_ctx;

	n = snprintf(buf, sizeof(buf), "[%s %.*s] ",
		     nslog_short_level_name(ctx->level),
		     ctx->category->namelen, ctx->category->name);
	if (n < 0 || (size_t)n >= sizeof(buf))
		return;

	vsnprintf(buf + n, sizeof(buf) - n, fmt, args);
	buf[sizeof(buf) - 2] = '\0';
	strcat(buf, "\n");
	nsk_log(buf);
}

/**
 * Write the load breakdown next to the screenshot, for the autotest harness.
 *
 * This is the same one-line text the status bar ends a load with ("Done 4.2s.
 * Download 2.0s, HTML 0.6s, CSS 0.1s, JS 1.1s"), saved as <shot>.sts so the
 * supervisor can put it in its per-URL report instead of reading it out of
 * the PNG's pixels.
 */
static void nsk_test_write_status(void)
{
	char path[512];
	char sum[128];
	char line[192];
	size_t len;
	FILE *f;

	if (nsk_test_shot == NULL)
		return;

	len = strlen(nsk_test_shot);
	if (len + 5 > sizeof(path))
		return;
	/* "0000.png" -> "0000.sts"; anything else just gains the suffix. */
	if (len > 4 && strcmp(nsk_test_shot + len - 4, ".png") == 0)
		len -= 4;
	memcpy(path, nsk_test_shot, len);
	strcpy(path + len, ".sts");

	/* The supervisor may kill this process as soon as it sees the PNG, and
	 * the log is 32K-buffered: put it on disk here, while we still run. */
	nsk_log_flush();

	if (nsk_load_summary(sum, sizeof(sum))) {
		unsigned int ds = nsk_load_total_ds();

		snprintf(line, sizeof(line), "%s %u.%us. %s\n",
			 messages_get("Done"), ds / 10u, ds % 10u, sum);
	} else {
		/* A run that never reached DONE (timeout, or no TSC to give
		 * the phase proportions) has no breakdown to report. */
		snprintf(line, sizeof(line), "no load breakdown\n");
	}

	f = fopen(path, "wb");
	if (f != NULL) {
		fwrite(line, 1, strlen(line), f);
		fclose(f);
	}
}

/* Autotest driver: capture the screenshot when the page has settled (throbber
 * stopped + quiet period) or the hard timeout elapses, then end the run.
 *
 * Called both from the scheduled tick below and, every turn, straight out of
 * framebuffer_run(). The second caller is the one that matters: the deadline
 * must not depend on the scheduler reaching a particular node of its list.
 * schedule_run() gives its pass back after 50ms of callbacks and walks from
 * the head again next time, so a page whose front-of-list callbacks each
 * overrun that budget can hold a node at the back off indefinitely -- and
 * this driver's node is armed once at navigation and re-armed on a 300ms
 * period, which puts it exactly there. On cnn.com it did not fire for the
 * whole 200s of the load: the browser sailed past its own 60s cap, and the
 * autotest, whose patience is 120s, killed it and scored a HANG. */

/* Is the autotest capture overdue?
 *
 * Called from QuickJS's interrupt handler (nsq_interrupt_handler), which is
 * the only thing that runs while a single JS callback holds the thread --
 * and holding the thread is exactly how the deadline above gets missed.
 * The 2026-09-04 sweep had 34 runs with one scheduled callback of 20s or
 * more (expedia 139s, fidelity 120s, oracle 96s); the main loop never
 * turned, nsk_test_capture_if_due() was never reached, and 16 of them ran
 * past the supervisor's 120s patience and were KILLED. A killed process
 * does not get its sockets back -- the kernel's socket_process_end is a
 * bare `ret ; FIXME` -- so each one leaked its whole socket set from the
 * kernel heap. That is the 20 MB of kernel heap and 517 free blocks the
 * sweep's own F=/H=/B= columns lost over 152 runs.
 *
 * Answering true here makes the interrupt abort the script, the main loop
 * turn, and the run capture and exit cleanly -- with a screenshot and a
 * status line, which those 16 runs also never produced.
 *
 * Returns false outside autotest mode: the interactive watchdog is
 * deliberately generous and nothing here should shorten it. */
bool nsk_test_deadline_passed(void)
{
	if (!nsk_test_mode || !nsk_test_armed || nsk_test_captured)
		return false;

	return (nsk_now_cs() - nsk_test_start_cs) > NSK_TEST_TIMEOUT_CS;
}

static void nsk_test_capture_if_due(void)
{
	unsigned int now = nsk_now_cs();
	bool timed_out;
	bool settled;

	/* Not before the run is armed: start_cs is still 0 there, and
	 * nsk_now_cs() is an epoch-derived count, so the difference below
	 * would read as an instant timeout. */
	if (nsk_test_captured || !nsk_test_armed)
		return;

	/* Stamp the last DOM change. The counter is bumped by every re-box
	 * request (html_kos_schedule_reconvert_flavour); reading it here
	 * costs nothing, and `now` is already in hand. */
	{
		extern unsigned int nsk_dom_mut_seq;

		if (nsk_test_seen_mut != nsk_dom_mut_seq) {
			nsk_test_seen_mut = nsk_dom_mut_seq;
			nsk_test_mut_cs = now;
		}
	}

	timed_out = (now - nsk_test_start_cs) > NSK_TEST_TIMEOUT_CS;
	settled = nsk_test_loaded &&
		  ((now - nsk_test_loaded_cs) > NSK_TEST_SETTLE_CS);
	/* The patience window runs from the moment the load completed, NOT
	 * from the start of the run. Measured from the start it expired on
	 * the clock rather than on the page: a document that goes network
	 * idle at 37 s (bbc.com) was already past the window by the time it
	 * got there and was captured 2 s later with its images still being
	 * attached, and one that goes idle at 12 s (airbnb.com) had its wait
	 * truncated the moment the run hit 30 s. 31 of the 137 completed
	 * runs in the 2026-09-07 sweep were captured with mutq=0cs -- the
	 * DOM mutating in the same centisecond as the shot -- and the
	 * screenshots show it: bbc's article thumbnails, airbnb's listing
	 * photos and soundcloud's whole trending strip are missing from
	 * pages the browser does render, just later than it says Done.
	 * NSK_TEST_TIMEOUT_CS still bounds the whole run. */
	if (settled && (now - nsk_test_loaded_cs) < NSK_TEST_MUTWAIT_CS) {
		/* The high-water mark since the run was armed, not the last
		 * paint's count: a damage-rect repaint visits two boxes on a
		 * page that is entirely up (see redraw.c). */
		extern unsigned int nsk_paint_boxes_hwm;
		unsigned int active = 0;
		bool rebox = false;

		if (html_kos_still_working(
			    browser_window_kos_load_content(nsk_test_bw),
			    &active, &rebox)) {
			/* Work already committed to: a sub-resource in
			 * flight, or a re-box queued that will attach the
			 * images that have just arrived. The throbber sees
			 * neither -- it went off when the network did. */
			settled = false;
		} else if (nsk_test_mut_cs != 0 &&
		    (now - nsk_test_mut_cs) <= NSK_TEST_QUIET_CS) {
			/* Network quiet, document still building: wait. */
			settled = false;
		} else if (nsk_paint_boxes_hwm < NSK_TEST_BLANK_BOXES) {
			/* Quiet, and nothing on screen: also not finished. */
			settled = false;
		}
		nsk_test_busy_active = active;
		nsk_test_busy_rebox = rebox;
	}

	if (timed_out || settled) {
		nserror e;
		nsk_test_captured = true;
		{ char b[200]; extern unsigned int nsk_paint_boxes;
		  extern unsigned int nsk_paint_boxes_hwm;
		  sprintf(b,
		    "AUTOSHOT capture path=[%.80s] reason=%s mutq=%ucs "
		    "boxes=%u hwm=%u wait=%ucs active=%u rebox=%d\n",
		    nsk_test_shot ? nsk_test_shot : "?",
		    timed_out ? "timeout" : "loaded",
		    (nsk_test_mut_cs != 0) ? (now - nsk_test_mut_cs) : 0u,
		    nsk_paint_boxes, nsk_paint_boxes_hwm,
		    nsk_test_loaded ? (now - nsk_test_loaded_cs) : 0u,
		    nsk_test_busy_active, (int) nsk_test_busy_rebox);
		  nsk_log(b); debug_board_write_str(b); }
		/* Wall clock for the whole run, from the kernel tick counter
		 * (believable under QEMU, unlike the TSC): load = start to the
		 * DONE broadcast, total = start to this capture. total - load
		 * is the settle window and is constant, so read `load` when
		 * comparing runs. The PROF aggregates below are sums over
		 * overlapping fetches and grow with parallelism -- this line
		 * is the number that must actually go down. */
		{ char b[96];
		  /* The subtraction is unsigned, so a loaded_cs that does not
		   * lie inside this run prints as ~4.29e9 rather than as a
		   * negative number. Two ways in, and both were live:
		   *
		   *  - the page never reached DONE, so loaded_cs is still 0;
		   *  - loaded_cs is from BEFORE the run. start_cs used to be
		   *    stamped after browser_window_create() returned, and
		   *    that call runs the whole about:blank navigation --
		   *    including its gui_window_stop_throbber(). loaded_cs
		   *    was therefore 1..6 cs OLDER than start_cs, which is
		   *    exactly the load=4294967286 / 4294967236 (-10ms /
		   *    -60ms) seen on all 34 timed-out runs of the
		   *    2026-09-04 sweep. start_cs is stamped before the
		   *    create now, and this guard keeps the print honest if
		   *    anything ever re-orders that again.
		   *
		   * Either way there is no load time to compare, only the
		   * fact that the run did not finish: say "never". */
		  unsigned int load_cs = nsk_test_loaded_cs - nsk_test_start_cs;

		  if (nsk_test_loaded_cs != 0 &&
		      load_cs <= (now - nsk_test_start_cs)) {
			sprintf(b, "AUTOSHOT wallclock load=%ums total=%ums\n",
			    load_cs * 10u,
			    (now - nsk_test_start_cs) * 10u);
		  } else {
			sprintf(b, "AUTOSHOT wallclock load=never total=%ums\n",
			    (now - nsk_test_start_cs) * 10u);
		  }
		  nsk_log(b); }
		/* Before the capture, so the screenshot's own rasterisation
		 * does not land in the page-load figures. */
		nsk_prof_enabled = 0;
		{
			extern int nsq_prof_enabled;

			nsq_prof_enabled = 0;
		}
		nsk_prof_dump("page load");
		nsk_test_write_status();
		/* A run cut off by the deadline usually left the document
		 * LOADING with no box tree: the deferred scripts had not
		 * finished, so the conversion never began. Lay it out now so
		 * the shot shows what the reader would have seen, rather than
		 * a white page (36 of 138 shots on the 2026-09-04 sweep). */
		{
			hlcache_handle *lh =
				browser_window_kos_load_content(nsk_test_bw);
			bool laid = html_kos_ensure_layout(lh);
			char b[64];
			snprintf(b, sizeof(b), "AUTOSHOT layout laid=%d\n",
				 (int) laid);
			nsk_log(b);
		}
		e = nsk_screenshot_save(nsk_test_bw, nsk_test_shot);
		/* No box tree here: the autotest sweeps hundreds of URLs and a
		 * boxdump.txt per page is pure write cost (and is overwritten
		 * by the next URL anyway). Use F8 interactively instead. */
		{ char b[64]; sprintf(b, "AUTOSHOT result err=%d, exiting\n",
		    (int)e); nsk_log(b); debug_board_write_str(b); }
		/* The PNG is what the supervisor waits for: once it exists we
		 * can be killed at any moment, so the log's tail goes to disk
		 * before we return to the event loop to exit. */
		nsk_log_flush();
		fb_complete = true;   /* leave framebuffer_run -> clean exit */
	}
}

/* Paint the page from INSIDE a long run of script.
 *
 * Called from the QuickJS interrupt handler (nsq_interrupt_handler), which
 * is the only code that runs while one JS callback holds the main loop.
 * The 2026-09-04 sweep had 34 sites with a single callback of 20 s or
 * more (expedia 139 s, fidelity 120 s, worldometers 56 s, bbc 43 s), and
 * every one of them showed a white window for the whole of it: the
 * document was LOADING (deferred scripts run before the box conversion,
 * and the conversion is what makes it READY and current), so nothing
 * could be painted even after the DOM was complete.
 *
 * Once a run has gone NSK_LONGRUN_FIRST_CS, and then every
 * NSK_LONGRUN_EVERY_CS, this lays the loading document out provisionally
 * (html_kos_ensure_layout, the same pass a script measuring the page
 * mid-load gets) and paints the window -- browser_window_redraw() draws
 * the loading content once it has a layout. The autotest's capture at
 * the deadline then has boxes to render too.
 *
 * Guards: not re-entrantly (the paint and the layout both run script
 * hooks that poll this same interrupt), not while a paint or a reflow is
 * on the stack, and the layout pass refuses on its own when the parser
 * or a conversion is (html_kos_provisional_layout's bails). The clock is
 * the sampler's, read at most every 5 ms, so an idle tick costs nothing. */
#define NSK_LONGRUN_FIRST_CS 300u   /* 3 s into a run */
#define NSK_LONGRUN_EVERY_CS 500u   /* then every 5 s */

/* Not 0: a run that never went through the outermost thread entry (the
 * heap's own bootstrap) reports seq 0, and the very first tick must still
 * stamp first_ns rather than measure from the epoch. */
static unsigned int nsk_longrun_seen_seq = (unsigned int) -1;
static unsigned int nsk_longrun_shown_seq = (unsigned int) -1;
static uint64_t nsk_longrun_first_ns = 0, nsk_longrun_last_ns = 0;
static int nsk_longrun_busy = 0;

/* Two-process browser (kolibri_split.h): the window process scrolls the
 * page's pixels by itself while this loop is away and leaves the distance
 * for us. Apply it before painting, so the paint lands where the window
 * already shows the page. */
static void nsk_split_apply_scroll(void)
{
	int d;

	if (nsk_split_role != NSK_SPLIT_WORKER || active_gw == NULL ||
	    active_gw->browser == NULL)
		return;
	d = nsk_split_take_scroll();
	if (d != 0)
		widget_scroll_y(active_gw, d, false);
}

/* And after painting: where the page is on screen and how far it is
 * scrolled, which is what the window process scrolls from. */
static void nsk_split_publish_active_view(void)
{
	struct browser_widget_s *bwd;
	int cw = 0, chh = 0;

	if (nsk_split_role != NSK_SPLIT_WORKER || active_gw == NULL ||
	    active_gw->browser == NULL || active_gw->bw == NULL)
		return;
	bwd = fbtk_get_userpw(active_gw->browser);
	browser_window_get_extents(active_gw->bw, true, &cw, &chh);
	{
		struct html_pinned_rect pr[NSK_SPLIT_PINS_MAX];
		struct nsk_split_pin pins[NSK_SPLIT_PINS_MAX];
		struct hlcache_handle *hh =
			browser_window_get_content(active_gw->bw);
		int ax = fbtk_get_absx(active_gw->browser);
		int ay = fbtk_get_absy(active_gw->browser);
		int i, n = 0;

		if (hh != NULL)
			n = html_get_pinned_rects(hlcache_handle_get_content(hh),
						  pr, NSK_SPLIT_PINS_MAX);
		for (i = 0; i < n; i++) {
			pins[i].x0 = pr[i].x0 + ax;
			pins[i].y0 = pr[i].y0 + ay;
			pins[i].x1 = pr[i].x1 + ax;
			pins[i].y1 = pr[i].y1 + ay;
			pins[i].smin = pr[i].scroll_min;
			pins[i].smax = pr[i].scroll_max;
		}
		nsk_split_publish_pins(pins, n);
	}
	nsk_split_publish_view(fbtk_get_absx(active_gw->browser),
			       fbtk_get_absy(active_gw->browser),
			       fbtk_get_width(active_gw->browser),
			       fbtk_get_height(active_gw->browser),
			       bwd != NULL ? bwd->scrolly : 0, chh);
}

/* The gate: two compares on the idle path. True when nsk_longrun_act()
 * should run now; the caller (nsq_interrupt_handler) enters the thread
 * around the act, which is why the two halves are separate. */
int nsk_longrun_due(uint64_t now_ns)
{
	extern unsigned int nsk_js_run_seq;
	struct gui_window *gw = active_gw;

	if (nsk_longrun_busy || nsk_in_paint || fb_complete || gw == NULL ||
	    gw->bw == NULL || now_ns == 0)
		return 0;

	if (nsk_longrun_seen_seq != nsk_js_run_seq) {
		nsk_longrun_seen_seq = nsk_js_run_seq;
		nsk_longrun_first_ns = now_ns;
		nsk_longrun_last_ns = 0;
		return 0;
	}
	if (now_ns - nsk_longrun_first_ns <
	    (uint64_t) NSK_LONGRUN_FIRST_CS * 10000000ull)
		return 0;
	if (nsk_longrun_last_ns != 0 &&
	    now_ns - nsk_longrun_last_ns <
	    (uint64_t) NSK_LONGRUN_EVERY_CS * 10000000ull)
		return 0;

	/* Only when the window is not already showing the document the
	 * script belongs to. A page that is up must stay frozen for the
	 * length of the callback, the way every other browser freezes it:
	 * acid3's test 26 spends seconds inserting an <a> reading
	 * "iteration N at T", asserting on it and removing it again, and a
	 * paint landing between the two drew that line over the <h1>.
	 * Deliberately after the clock gates and without touching
	 * last_ns -- the answer can change mid-run (a navigation starts),
	 * and then the paint should happen at once. */
	if (!browser_window_kos_longrun_wanted(gw->bw)) {
		if (nsk_longrun_shown_seq != nsk_js_run_seq) {
			static int budget = 20;

			nsk_longrun_shown_seq = nsk_js_run_seq;
			if (budget > 0) {
				char b[96];

				budget--;
				snprintf(b, sizeof(b),
					 "LONGRUN skip seq=%u run_ms=%u page-is-up\n",
					 nsk_js_run_seq,
					 (unsigned) ((now_ns -
						      nsk_longrun_first_ns) /
						     1000000ull));
				nsk_log(b);
			}
		}
		return 0;
	}

	nsk_longrun_last_ns = now_ns;
	return 1;
}

void nsk_longrun_act(uint64_t now_ns)
{
	unsigned int seen_seq = nsk_longrun_seen_seq;
	uint64_t first_ns = nsk_longrun_first_ns;
	struct gui_window *gw = active_gw;
	hlcache_handle *h;
	bool laid;
	uint64_t t0 = 0, t1 = 0;

	if (nsk_longrun_busy || gw == NULL || gw->bw == NULL)
		return;
	nsk_longrun_busy = 1;

	h = browser_window_kos_load_content(gw->bw);
	laid = html_kos_ensure_layout(h);

	nsu_getmonotonic_ms(&t0);
	if (laid) {
		struct browser_widget_s *bwidget = fbtk_get_userpw(gw->browser);

		if (bwidget != NULL) {
			fb_queue_redraw(gw->browser, 0, 0,
					fbtk_get_width(gw->browser),
					fbtk_get_height(gw->browser));
		}
		/* The window process may have scrolled the page by itself
		 * meanwhile; paint from where it shows it. */
		nsk_split_apply_scroll();
		fbtk_redraw(fbtk);
		nsk_split_publish_active_view();
	}
	nsu_getmonotonic_ms(&t1);

	{
		char b[128];
		snprintf(b, sizeof(b),
			 "LONGRUN seq=%u run_ms=%u laid=%d paint_ms=%u\n",
			 seen_seq,
			 (unsigned) ((now_ns - first_ns) / 1000000ull),
			 (int) laid, (unsigned) (t1 - t0));
		nsk_log(b);
	}

	nsk_longrun_busy = 0;
}

/* ...and deliver the network from inside that same long run.
 *
 * The paint above is half the debt a long callback runs up; this is the
 * other half. nsk_net_drain_maybe(), called from the same interrupt every
 * ~30 ms, reads established sockets into their response buffers and dials
 * what has not connected yet -- and stops there deliberately, because
 * nothing it does may reach client code. So a response that arrived whole
 * three seconds into a 48 s callback is still not DELIVERED when the
 * callback ends: the fetch was never stepped to HS_EMIT, the llcache user
 * was never notified, and the stylesheet, image or script it carries does
 * not exist for the page yet.
 *
 * That is what the sweep records as body= seconds spent on nothing.
 * 2026-09-06: ign.com body=38.5 s for 1445 bytes, nba.com 37.8 s for 3116,
 * nytimes.com 52.1 s for 47 KB; 2588 s of the run's 6979 s of body= went
 * to 278 fetches that together carried 9.8 MB. The bytes were on the
 * socket in milliseconds. The seconds are the wait for a poll. Eleven of
 * the sixteen sites that used to be killed at the supervisor's 120 s now
 * survive to the autotest's 60 s cap and are screenshotted mid-load --
 * they stopped hanging, they did not start finishing.
 *
 * Delivering from inside client code is not a new liberty here: it is what
 * getComputedStyle() already does when a script edits a <style> and must
 * see the result. html_css_flush_pending_styles() calls fetch_sync_poll()
 * + llcache_sync_catch_up(), and both are built for the nesting --
 * fetch_sync_poll() runs the fetchers ONLY, so page timers cannot re-enter
 * the caller; the https fetcher's https_in_poll is a depth counter and its
 * dead lists are reaped at depth 0; llcache_sync_catch_up() refuses past
 * LLCACHE_MAX_CATCH_UP_DEPTH and defers the rest to the event loop. The
 * only new thing is the trigger: a wall clock rather than one API call.
 *
 * Two guards this call site adds on top of those, because unlike
 * getComputedStyle it does not NEED an answer and can always wait:
 *   - fetch_poll_active(): if a poll is already on the stack we are here
 *     because delivery ran a script, and that poll will finish the work
 *     anyway. Never deepen it.
 *   - the paint's nsk_longrun_busy, since a layout already pumps fetchers
 *     of its own.
 *
 * Its own gate, not the paint's:
 *   - no browser_window_kos_longrun_wanted() test. A page that is already
 *     up must not be repainted mid-callback (acid3's test 26 asserts on an
 *     element it inserts and removes inside one), but it still needs its
 *     network -- and "already up" is exactly the second visit to a page,
 *     where a fetch is the only thing outstanding.
 *   - a shorter PERIOD, but the same first fire. A poll costs a ring walk
 *     where a layout costs a reflow, and the debt it clears grows with
 *     every second unpolled -- so once this path is entered, run it often.
 *     Entering it at all still waits the paint's three seconds, though: a
 *     run that short is about to hand the loop back on its own, so pumping
 *     it buys nothing and only widens where delivery can be re-entered
 *     from. The runs this is for are 20-50 s and get forty pumps either
 *     way. (ibm.com's AbortSignal.timeout(8000) races are still covered.)
 */
#define NSK_LONGNET_FIRST_CS 300u   /* 3 s into a run, as for the paint */
#define NSK_LONGNET_EVERY_CS 100u   /* then every second */

static unsigned int nsk_longnet_seen_seq = (unsigned int) -1;
static uint64_t nsk_longnet_first_ns = 0, nsk_longnet_last_ns = 0;
static int nsk_longnet_busy = 0;
/* Times the clock said "pump" and a guard said "not from here". Reported on
 * the next line that does get through, because the guard that matters is
 * fetch_poll_active() and it is not obviously rare: a script delivered by a
 * poll executes with that poll still on the stack, and if that is where the
 * long runs live then this feature never fires and the log must say so
 * rather than leave an absence to be misread as "nothing to do". */
static unsigned int nsk_longnet_blocked = 0;

/* The gate: two compares on the idle path, same clock as the sampler. */
int nsk_longnet_due(uint64_t now_ns)
{
	extern unsigned int nsk_js_run_seq;

	if (nsk_longnet_busy || nsk_longrun_busy || nsk_in_paint ||
	    fb_complete || now_ns == 0)
		return 0;

	if (nsk_longnet_seen_seq != nsk_js_run_seq) {
		nsk_longnet_seen_seq = nsk_js_run_seq;
		nsk_longnet_first_ns = now_ns;
		nsk_longnet_last_ns = 0;
		return 0;
	}
	if (now_ns - nsk_longnet_first_ns <
	    (uint64_t) NSK_LONGNET_FIRST_CS * 10000000ull)
		return 0;
	if (nsk_longnet_last_ns != 0 &&
	    now_ns - nsk_longnet_last_ns <
	    (uint64_t) NSK_LONGNET_EVERY_CS * 10000000ull)
		return 0;

	/* After the clock gates and without touching last_ns, so a poll that
	 * is on the stack right now does not cost this run its next slot --
	 * the answer can change within the second. */
	if (fetch_poll_active()) {
		nsk_longnet_blocked++;
		return 0;
	}

	nsk_longnet_last_ns = now_ns;
	return 1;
}

void nsk_longnet_act(uint64_t now_ns)
{
	unsigned int seen_seq = nsk_longnet_seen_seq;
	uint64_t first_ns = nsk_longnet_first_ns;
	uint64_t t0 = 0, t1 = 0;

	if (nsk_longnet_busy || nsk_longrun_busy || fetch_poll_active())
		return;
	nsk_longnet_busy = 1;

	nsu_getmonotonic_ms(&t0);
	/* Order matters and is the same as the stall path in schedule.c: the
	 * fetchers first, so what arrived is delivered, then the catch-up
	 * that turns a delivered object into a converted content. */
	fetch_sync_poll();
	llcache_sync_catch_up();
	nsu_getmonotonic_ms(&t1);

	{
		char b[128];
		static int budget = 40;

		if (budget > 0) {
			budget--;
			snprintf(b, sizeof(b),
				 "LONGNET seq=%u run_ms=%u pump_ms=%u"
				 " blocked=%u\n",
				 seen_seq,
				 (unsigned) ((now_ns - first_ns) / 1000000ull),
				 (unsigned) (t1 - t0),
				 nsk_longnet_blocked);
			nsk_log(b);
		}
	}

	nsk_longnet_busy = 0;
}

/* The periodic half of the driver: the heartbeat, and the re-arm. The
 * deadline itself is checked by the main loop as well (see above), so this
 * firing late no longer costs the run. */
static void nsk_test_tick(void *p)
{
	(void)p;
	if (nsk_test_captured)
		return;

	/* Heartbeat: prove the scheduler/event loop is still alive during a
	 * hang. If HANG shows no TICK lines advancing, the loop is frozen
	 * (stuck in a fetch/socket syscall); if TICKs advance but no AUTOSHOT,
	 * the page never settles. Logged every ~3 s. */
	{
		static unsigned int hb = 0;
		if ((hb++ % 10) == 0) {
			char b[96];
			sprintf(b, "TICK t=%u loaded=%d\n",
			    (nsk_now_cs() - nsk_test_start_cs) / 100,
			    (int)nsk_test_loaded);
			nsk_log(b);
		}
	}

	nsk_test_capture_if_due();
	if (nsk_test_captured)
		return;

	framebuffer_schedule(300, nsk_test_tick, NULL);
}

/*
 * Hand memory back when the guest is close to running out.
 *
 * The caches size themselves once, at startup, from the free RAM then
 * (memory_cache defaults to 30% of it), and after that they only grow toward
 * that limit. On a 512 MB guest a page like tomshardware.com reaches ~365 MB
 * of reserved address space by its third load, and what happens next is not a
 * clean failure: the allocator does not even get to return NULL. The guest
 * either stops making progress (2026-09-06: 15.7 MB free, the load stuck at
 * "Reading style sheets: 23 files...", the CPU idle in the kernel's HLT loop)
 * or the process dies with no fault box at all -- the kernel's own text
 * drawing calls kernel_alloc without checking it and memsets 36 KB from
 * linear zero on failure, over the caller's own low memory.
 *
 * So do not wait for the failure. The allocator raises nsk_lowmem_pending as
 * the free RAM crosses down through its threshold (kolibri_alloc.c), and this
 * runs from the main loop -- the only place where dropping a cache cannot
 * re-enter an allocation that is still in progress.
 *
 * Everything dropped here is rebuildable: source objects re-fetch, bitmaps
 * re-decode, stylesheets re-compile, bundles re-serialise. The page on screen
 * is not touched.
 */
static void nsk_lowmem_relieve(void)
{
	extern volatile int nsk_lowmem_pending;
	extern void llcache_clean(bool purge);
	extern void image_cache_purge(void);
	extern void image_cache_shrink(void);
	extern void llcache_shrink(void);
	extern void nsk_heap_top_sites(const char *where);
	extern void html_css_sheet_cache_trim(void);
	extern void nsq_bcmem_drop(void);
	extern void nsk_log(const char *);
	extern int nsk_log_enabled;
	unsigned int before, after;
	char b[128];

	if (nsk_lowmem_pending == 0)
		return;
	nsk_lowmem_pending = 0;

	before = nsk_free_ram_kb();

	/* Before letting anything go: who is holding the heap. */
	nsk_heap_top_sites("lowmem");

	/* Cheapest first, in the order that gives the most back per unit of
	 * work lost: source objects nobody holds, then decoded bitmaps, then
	 * compiled sheets no document is selecting against, then the two
	 * serialised JS bundles. */
	llcache_clean(true);
	image_cache_purge();
	html_css_sheet_cache_trim();
	nsq_bcmem_drop();

	/* And halve what they are allowed to hold from here on. Freeing alone
	 * is not enough: this newlib has no malloc_trim, so a block handed
	 * back lands in the process heap and the guest's free RAM does not
	 * move -- the caches would simply fill the same space again on the
	 * next load. Shrinking the limits is what makes the relief last.
	 *
	 * The limits came from memory_cache (30% of the free RAM at startup,
	 * 147 MB on a 512 MB guest), which is a guess made before any page
	 * was seen. This is the correction: the machine keeps what it turns
	 * out to afford. */
	llcache_shrink();
	image_cache_shrink();

	after = nsk_free_ram_kb();

	if (nsk_log_enabled) {
		snprintf(b, sizeof(b),
			 "LOWMEM relief free=%uK -> %uK (+%dK) mem=%uK\n",
			 before, after, (int) after - (int) before,
			 nsk_used_ram_kb());
		nsk_log(b);
	}
}

static void nsk_split_worker_sync(void);
static void nsk_split_worker_publish(void);

static void tabbar_rebuild(void);
static void nsk_recolour_windows(void);

static void framebuffer_run(void)
{
	nsfb_event_t event;
	int timeout; /* timeout in miliseconds */

	while (fb_complete != true) {
		uint64_t t0;
		uint64_t turn_t0 = 0, turn_t1 = 0;
		unsigned int sched_spent_ms;

		/* Turns of this loop, against the fetcher polls counted in
		 * content/fetch.c. The two together say which half is slow:
		 * the fetcher poll is armed at SCHEDULE_TIME (10ms), so if
		 * turns are near 100/s and polls are not, the arming is
		 * losing; if both are low, the loop is sleeping too long and
		 * the fetcher never gets the chance. Reported by NETIDLE. */
		nsk_loop_turns++;
		nsk_split_worker_turn();

		/* Autotest: the capture deadline, checked where nothing can
		 * starve it. See nsk_test_capture_if_due(). */
		if (nsk_test_mode)
			nsk_test_capture_if_due();

		/* WebSocket progress, checked where nothing can starve it
		 * either. The sockets' own scheduled callback is appended to
		 * the same FIFO as the page's timers, and on a page whose
		 * timers each cost hundreds of guest milliseconds the queue
		 * does not reach it for seconds at a time -- speedtest.net's
		 * latency channel got two polls in ten seconds that way, its
		 * PONG sat unread, and the engine declared the server dead.
		 * A pump is one non-blocking recv per live socket: nothing
		 * when nothing is live. */
		nsk_ws_pump();

		/* Same for the HTTP fetchers' sockets: the drain that keeps them
		 * moving inside long scripts is rate-limited to ~30ms and never
		 * delivers into the core, so one call per turn is cheap, and a
		 * turn spent painting or re-selecting styles (200ms each on
		 * speedtest.net's upload stage) is exactly when the scheduled
		 * fetcher poll is not coming round. See nsk_net_drain_maybe(). */
		nsk_net_drain_maybe();

		/* run the scheduler and discover how long to wait for
		 * the next event.
		 */
		/* Wall-clock split of one turn, into the three things a turn
		 * can spend time on: running due callbacks, waiting for an
		 * event, and painting. With the spin fixed the loop turns
		 * only 9 times a second while asking for a 9ms wait, so a
		 * turn is costing ~110ms and none of the load phases account
		 * for it. These three say which part. Milliseconds, from the
		 * same monotonic clock the fetcher hop uses. */
		nsu_getmonotonic_ms(&turn_t0);

		t0 = nsk_prof_begin();
		timeout = schedule_run();
		nsk_prof_end(NSK_PROF_SCHEDULE, t0);

		nsu_getmonotonic_ms(&turn_t1);
		sched_spent_ms = (unsigned int)(turn_t1 - turn_t0);
		nsk_loop_sched_ms += sched_spent_ms;

		/* What the SCHEDULER asked for, sampled before the redraw
		 * override below can zero it. Measuring after the override
		 * conflates two different reasons for a zero wait, which is
		 * exactly the question here: a loop that spins because no
		 * timer is due reads the same as one that spins because a
		 * redraw is permanently pending. A negative timeout is "wait
		 * indefinitely" and is counted at its cap, not skipped. */
		nsk_loop_wait_ms += (timeout < 0) ? 100u : (unsigned int)timeout;

		/* if redraws are pending do not wait for event,
		 * return immediately
		 */
		if (fbtk_get_redraw_pending(fbtk)) {
			if (timeout != 0)
				nsk_loop_redraw_forced++;
			timeout = 0;
		}

		nsu_getmonotonic_ms(&turn_t0);

		t0 = nsk_prof_begin();
		if (fbtk_event(fbtk, &event, timeout)) {
			if ((event.type == NSFB_EVENT_CONTROL) &&
			    (event.value.controlcode ==  NSFB_CONTROL_QUIT))
				fb_complete = true;
		}
		nsk_prof_end(NSK_PROF_EVENT, t0);

		/* skin changed (read by the surface on a redraw event) */
		{
			extern int kolibri_syscolours_changed;

			if (kolibri_syscolours_changed) {
				kolibri_syscolours_changed = 0;
				nsk_recolour_windows();
			}
		}

		nsu_getmonotonic_ms(&turn_t1);
		nsk_loop_evt_ms += (unsigned int)(turn_t1 - turn_t0);

		/* A scheduled callback that ran long (a page's JS animation
		 * frame taking seconds) starves input: this loop consumes one
		 * event per turn, so with the timer permanently overdue, keys
		 * buffered in the kernel drain at one per FRAME and the rest
		 * overflow -- typing at plasma.html (7s per setInterval fire)
		 * delivered nothing. Drain everything already pending before
		 * the next callback gets to run. The surface leaves the event
		 * untouched on a timeout, so a type that stays NONE is the
		 * queue running dry; the cap only bounds the worst case. */
		if (sched_spent_ms > 200) {
			int drain = 64;

			while (drain-- > 0 && fb_complete != true) {
				event.type = NSFB_EVENT_NONE;
				if (fbtk_event(fbtk, &event, 0)) {
					if ((event.type == NSFB_EVENT_CONTROL) &&
					    (event.value.controlcode ==
					     NSFB_CONTROL_QUIT))
						fb_complete = true;
				}
				if (event.type == NSFB_EVENT_NONE)
					break;
			}
		}

		/* The window process: what its chrome asked for
		 * (kolibri_split.h). The tabs go back to it after the paint
		 * below, see nsk_split_worker_publish(). */
		nsk_split_worker_sync();

		/* Perform any tab switch/close/new requested by a strip click,
		 * now that we are safely outside fbtk's click dispatch. */
		if (tab_pending_action != TAB_ACT_NONE)
			tab_run_pending();

		/* Same deal for a context menu item: the action tears down the
		 * menu that dispatched the click. */
		if (kolibri_ctxmenu_pending())
			kolibri_ctxmenu_run_pending();

		nsu_getmonotonic_ms(&turn_t0);

		t0 = nsk_prof_begin();
		nsk_split_apply_scroll();
		{
			int ph = nsk_load_enter(NSK_LOAD_DRAW);
			fbtk_redraw(fbtk);
			nsk_load_leave(ph);
		}
		nsk_prof_end(NSK_PROF_REDRAW, t0);

		/* After the paint, so the slot the shell switches to on a new
		 * active tab already holds that tab's frame. */
		nsk_split_worker_publish();
		nsk_split_publish_active_view();

		nsu_getmonotonic_ms(&turn_t1);
		nsk_loop_draw_ms += (unsigned int)(turn_t1 - turn_t0);

		/* The frame above is the one that put a freshly built context
		 * menu on screen. */
		kolibri_ctxmenu_note_painted();

		/* Hand memory back if the allocator says the guest is close
		 * to the edge. Here, not where the flag is raised: that is
		 * inside malloc. */
		nsk_lowmem_relieve();

		/* Where the turns went, every five seconds, when the loop was
		 * busy: sched+draw of at least a second out of the five. The
		 * per-load NETSCHED line is written when a load ends; this one
		 * covers what comes after, such as a video playing (see
		 * nsk_sched_win_dump in schedule.c). evt includes the wait for
		 * input the scheduler asked for; other is the rest of the loop
		 * body (socket pumps, the input drain, tab actions). */
		{
			extern void nsk_sched_win_dump(int emit);
			static uint64_t win_t0;
			static unsigned int win_s0, win_e0, win_d0, win_turns;
			uint64_t win_now = 0;

			nsu_getmonotonic_ms(&win_now);
			if (win_t0 == 0) {
				win_t0 = win_now;
				win_s0 = nsk_loop_sched_ms;
				win_e0 = nsk_loop_evt_ms;
				win_d0 = nsk_loop_draw_ms;
			}
			win_turns++;
			if (win_now - win_t0 >= 5000) {
				unsigned int span = (unsigned int)(win_now - win_t0);
				unsigned int s = nsk_loop_sched_ms - win_s0;
				unsigned int e = nsk_loop_evt_ms - win_e0;
				unsigned int d = nsk_loop_draw_ms - win_d0;
				int busy = s + d >= 1000;

				if (busy) {
					char b[160];

					snprintf(b, sizeof b,
						 "LOOPWIN ms=%u turns=%u "
						 "sched=%u evt=%u draw=%u "
						 "other=%d\n", span, win_turns,
						 s, e, d,
						 (int) span - (int) (s + e + d));
					nsk_log(b);
				}
				nsk_sched_win_dump(busy);
				win_t0 = win_now;
				win_s0 = nsk_loop_sched_ms;
				win_e0 = nsk_loop_evt_ms;
				win_d0 = nsk_loop_draw_ms;
				win_turns = 0;
			}
		}

		/* Push buffered log lines out at most twice a second; the
		 * per-line flush this replaces was 8-12% of a page load. */
		nsk_log_maybe_flush();
	}
}

/* ------------------------------------------------------------------ */
/* Find-in-page bar                                                    */
/*                                                                     */
/* A slim bar along the bottom: [Find: ][____][<][>][x][status]. Ctrl+F */
/* toggles it; Enter finds next; </> step back/forward; x closes. The   */
/* core (browser_window_search) highlights matches and reports via the  */
/* gui_search_table callbacks below. Only maps/unmaps widgets (never    */
/* destroys), so it is safe to drive straight from click callbacks.     */
/* ------------------------------------------------------------------ */

static void gui_search_status(bool found, void *p)
{
	if (search_status != NULL)
		fbtk_set_text(search_status, found ? "" : "Not found");
}

static void gui_search_hourglass(bool active, void *p) { }
static void gui_search_add_recent(const char *string, void *p) { }
static void gui_search_forward_state(bool active, void *p) { }
static void gui_search_back_state(bool active, void *p) { }

static struct gui_search_table framebuffer_search_table = {
	.status = gui_search_status,
	.hourglass = gui_search_hourglass,
	.add_recent = gui_search_add_recent,
	.forward_state = gui_search_forward_state,
	.back_state = gui_search_back_state,
};

/* Run (or continue) the page search in the given direction. Re-using the
 * same string advances to the next/previous match; a changed string starts
 * a fresh search (see content_textsearch). */
static void
search_do(search_flags_t dir)
{
	const char *text;

	if (active_gw == NULL || search_input == NULL)
		return;

	text = fbtk_get_text(search_input);
	if (text == NULL || text[0] == '\0') {
		browser_window_search_clear(active_gw->bw);
		if (search_status != NULL)
			fbtk_set_text(search_status, "");
		return;
	}

	browser_window_search(active_gw->bw, active_gw,
			      dir | SEARCH_FLAG_SHOWALL, text);
}

static void resize_normal_browser_window(struct gui_window *gw,
					 int furniture_width);

/* Re-layout for the current search_shown state: browser windows reserve
 * NSK_SEARCH_H at the bottom when the bar is shown (so it sits UNDER the
 * status bar + scrollbar) and reclaim it when hidden; the bar itself is
 * positioned full-width across that freed strip and mapped to match. */
static void
search_relayout(void)
{
	struct gui_window *g;

	for (g = window_list; g != NULL; g = g->next) {
		resize_normal_browser_window(g, nsoption_int(fb_furniture_size));
		browser_window_schedule_reformat(g->bw);
	}

	if (search_bar != NULL) {
		fbtk_set_pos_and_size(search_bar, 0, feheight - NSK_SEARCH_H,
				      0 /* full width */, NSK_SEARCH_H);
		fbtk_set_mapping(search_bar, search_shown);
	}
	fbtk_request_redraw(fbtk);
}

static void
search_show(void)
{
	if (search_bar == NULL)
		return;
	search_shown = true;
	search_relayout();
	fbtk_set_focus(search_input);
	if (search_status != NULL)
		fbtk_set_text(search_status, "");
}

static void
search_hide(void)
{
	search_shown = false;
	if (search_input != NULL)
		fbtk_set_text(search_input, "");	/* clear the query */
	if (active_gw != NULL) {
		browser_window_search_clear(active_gw->bw);
		fbtk_set_focus(active_gw->browser);
	}
	search_relayout();
}

static void
search_toggle(void)
{
	if (search_shown)
		search_hide();
	else
		search_show();
}

static int
search_enter_cb(void *pw, char *text)
{
	search_do(SEARCH_FLAG_FORWARDS);
	return 0;
}

static int
search_escape_cb(void *pw, char *text)
{
	search_hide();
	return 0;
}

static int
search_findback_cb(void *pw, char *text)
{
	search_do(SEARCH_FLAG_BACKWARDS);	/* Shift+F3 */
	return 0;
}

static int
search_next_click(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	if (cbi->event->type != NSFB_EVENT_KEY_UP)
		return 0;
	search_do(SEARCH_FLAG_FORWARDS);
	return 1;
}

static int
search_prev_click(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	if (cbi->event->type != NSFB_EVENT_KEY_UP)
		return 0;
	search_do(SEARCH_FLAG_BACKWARDS);
	return 1;
}

static int
search_close_click(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	if (cbi->event->type != NSFB_EVENT_KEY_UP)
		return 0;
	search_hide();
	return 1;
}

static void
create_search_bar(void)
{
	fbtk_widget_t *w;

	/* full-width strip along the very bottom (width 0 = fill) */
	search_bar = fbtk_create_window(fbtk, 0, feheight - NSK_SEARCH_H,
					0, NSK_SEARCH_H,
					FB_FRAME_COLOUR);
	fbtk_set_mapping(search_bar, false);	/* hidden until Ctrl+F */

	w = fbtk_create_text(search_bar, 4, 5, 40, 16,
			     FB_FRAME_COLOUR, FB_FRAME_TEXT, false);
	fbtk_set_text(w, "Find:");

	search_input = fbtk_create_writable_text(search_bar, 46, 3, 250, 20,
			     FB_FIELD_COLOUR, FB_FIELD_TEXT, true,
			     search_enter_cb, NULL);
	fbtk_set_text_escape(search_input, search_escape_cb);	/* Esc closes */
	fbtk_set_text_find_back(search_input, search_findback_cb); /* Shift+F3 */

	w = fbtk_create_text_button(search_bar, 300, 3, 30, 20,
			     FB_BUTTON_COLOUR, FB_BUTTON_TEXT,
			     search_prev_click, NULL);
	fbtk_set_text(w, "<");

	w = fbtk_create_text_button(search_bar, 332, 3, 30, 20,
			     FB_BUTTON_COLOUR, FB_BUTTON_TEXT,
			     search_next_click, NULL);
	fbtk_set_text(w, ">");

	w = fbtk_create_text_button(search_bar, 364, 3, 28, 20,
			     FB_BUTTON_COLOUR, FB_BUTTON_TEXT,
			     search_close_click, NULL);
	fbtk_set_text_mono(w, true);		/* monospace = even glyph */
	fbtk_set_text(w, "x");

	search_status = fbtk_create_text(search_bar, 396, 5, 70, 16,
			     FB_FRAME_COLOUR, FB_OUTLINE_COLOUR, false);
	fbtk_set_text(search_status, "");
}

static void gui_quit(void)
{
	NSLOG(netsurf, INFO, "gui_quit");

	urldb_save_cookies(nsoption_charp(cookie_jar));

	framebuffer_finalise();
}

/* called back when click in browser window */
static int
fb_browser_window_click(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	struct gui_window *gw = cbi->context;

	/* a click in the page means the user is done with the address bar */
	gw->url_select_pending = false;
	struct browser_widget_s *bwidget = fbtk_get_userpw(widget);
	browser_mouse_state mouse;
	int x = cbi->x + bwidget->scrollx;
	int y = cbi->y + bwidget->scrolly;
	uint64_t time_now;
	static struct {
		enum { CLICK_SINGLE, CLICK_DOUBLE, CLICK_TRIPLE } type;
		uint64_t time;
	} last_click;

	if (cbi->event->type != NSFB_EVENT_KEY_DOWN &&
	    cbi->event->type != NSFB_EVENT_KEY_UP)
		return 0;

	NSLOG(netsurf, DEEPDEBUG, "browser window clicked at %d,%d",
			cbi->x, cbi->y);

	/* A button transition that sat unnoticed. The kernel wakes us for a
	 * press but not for the matching release, so a release is only as
	 * prompt as the poll in libnsfb's wait; if that ever stops covering a
	 * button, this says so instead of reading as "the browser is slow". */
	if (nsk_btn_lag_ms > 100) {
		char lb[64];

		sprintf(lb, "BTNLAG %s key=%d %ums\n",
			(cbi->event->type == NSFB_EVENT_KEY_DOWN) ?
				"down" : "up",
			cbi->event->value.keycode, nsk_btn_lag_ms);
		nsk_log(lb);
	}

	/* The release of a right press the page saw: its mouseup, even if
	 * the native menu opened (the page still got the mousedown). */
	if (cbi->event->value.keycode == NSFB_KEY_MOUSE_3 &&
	    cbi->event->type == NSFB_EVENT_KEY_UP && page_rpress) {
		page_rpress = false;
		browser_window_contextmenu(gw->bw, false, x, y);
		if (!kolibri_ctxmenu_visible())
			return 1;
	}

	/* A click in the page while the context menu is up only dismisses it
	 * -- the page must not also act on it, so the button-up that follows
	 * the dismissing press is swallowed as well. */
	if (kolibri_ctxmenu_visible()) {
		if (cbi->event->type == NSFB_EVENT_KEY_DOWN) {
			kolibri_ctxmenu_close();
			/* Buttons only: a wheel notch (MOUSE_4/5) is a
			 * KEY_DOWN with no KEY_UP to clear the swallow, and
			 * armed by one it ate every notch and the next click. */
			if (cbi->event->value.keycode <= NSFB_KEY_MOUSE_3)
				ctxmenu_swallow_up = true;
		}
		return 1;
	}
	if (ctxmenu_swallow_up) {
		if (cbi->event->type == NSFB_EVENT_KEY_UP)
			ctxmenu_swallow_up = false;
		return 1;
	}

	/* Right button opens the context menu, on the PRESS. Building it on
	 * the release instead made the menu appear only when the button came
	 * back up, so holding the button -- which is what anyone does when a
	 * menu does not appear -- read as seconds of lag (measured: 2.1s of
	 * hold for 0ms of work). The release that ends this press lands on
	 * whichever item is under the cursor; ctx_item_click ignores it,
	 * because items fire on the left button only. */
	if (cbi->event->value.keycode == NSFB_KEY_MOUSE_3) {
		if (cbi->event->type == NSFB_EVENT_KEY_DOWN) {
			/* The page first: mousedown + contextmenu. An editor
			 * (Monaco) cancels the latter and draws its own. */
			page_rpress = true;
			if (browser_window_contextmenu(gw->bw, true, x, y))
				return 1;
			kolibri_ctxmenu_mark_press();
			kolibri_ctxmenu_open(gw, cbi->x, cbi->y, x, y);
		}
		return 1;
	}

	switch (cbi->event->type) {
	case NSFB_EVENT_KEY_DOWN:
		/* A press can only ever start a new gesture, so a drag still on
		 * the books here is stale -- the button-up that should have
		 * ended it went missing. Tear it down before the core sees the
		 * press, otherwise the core keeps routing every click to
		 * whatever it was dragging (typically a scrollbar) instead of
		 * to the element under the pointer. */
		if (gui_drag.state != GUI_DRAG_NONE) {
			if (gui_drag.grabbed_pointer) {
				fbtk_tgrab_pointer(widget);
				gui_drag.grabbed_pointer = false;
			}
			gui_drag.state = GUI_DRAG_NONE;
			browser_window_mouse_track(gw->bw, 0, x, y);
		}

		switch (cbi->event->value.keycode) {
		case NSFB_KEY_MOUSE_1:
			browser_window_mouse_click(gw->bw,
					BROWSER_MOUSE_PRESS_1, x, y);
			gui_drag.state = GUI_DRAG_PRESSED;
			gui_drag.button = 1;
			gui_drag.x = x;
			gui_drag.y = y;
			break;

		case NSFB_KEY_MOUSE_2:	/* middle button -> open link in a tab */
			browser_window_mouse_click(gw->bw,
					BROWSER_MOUSE_PRESS_2, x, y);
			gui_drag.state = GUI_DRAG_PRESSED;
			gui_drag.button = 2;
			gui_drag.x = x;
			gui_drag.y = y;
			break;

		case NSFB_KEY_MOUSE_4:
			/* scroll up */
			if (browser_window_scroll_at_point(gw->bw,
							   x, y,
							   0, -100) == false)
				widget_scroll_y(gw, -100, false);
			break;

		case NSFB_KEY_MOUSE_5:
			/* scroll down */
			if (browser_window_scroll_at_point(gw->bw,
							   x, y,
							   0, 100) == false)
				widget_scroll_y(gw, 100, false);
			break;

		default:
			break;

		}

		break;
	case NSFB_EVENT_KEY_UP:

		mouse = 0;
		nsu_getmonotonic_ms(&time_now);

		switch (cbi->event->value.keycode) {
		case NSFB_KEY_MOUSE_1:
			if (gui_drag.state == GUI_DRAG_DRAG) {
				/* End of a drag, rather than click */

				if (gui_drag.grabbed_pointer) {
					/* need to ungrab pointer */
					fbtk_tgrab_pointer(widget);
					gui_drag.grabbed_pointer = false;
				}

				gui_drag.state = GUI_DRAG_NONE;

				/* Tell core */
				browser_window_mouse_track(gw->bw, 0, x, y);
				break;
			}
			/* This is a click;
			 * clear PRESSED state and pass to core */
			gui_drag.state = GUI_DRAG_NONE;
			mouse = BROWSER_MOUSE_CLICK_1;
			break;

		case NSFB_KEY_MOUSE_2:	/* middle button -> open link in a tab */
			if (gui_drag.state == GUI_DRAG_DRAG) {
				/* End of a drag, rather than click */
				gui_drag.state = GUI_DRAG_NONE;

				if (gui_drag.grabbed_pointer) {
					/* need to ungrab pointer */
					fbtk_tgrab_pointer(widget);
					gui_drag.grabbed_pointer = false;
				}

				/* Tell core */
				browser_window_mouse_track(gw->bw, 0, x, y);
				break;
			}
			/* This is a click;
			 * clear PRESSED state and pass to core */
			gui_drag.state = GUI_DRAG_NONE;
			mouse = BROWSER_MOUSE_CLICK_2;
			break;

		default:
			break;

		}

		/* The mouse sampler thread timestamps presses on the true
		 * input timeline (libnsfb kolibri surface): a press it flags
		 * as a double IS one, however long the page's handlers took
		 * between the two deliveries. The wall-clock detection below
		 * stays for the surfaces without a sampler and for triples. */
		{
			extern int kolibri_lmb_press_was_double;

			if (kolibri_lmb_press_was_double &&
			    (mouse & BROWSER_MOUSE_CLICK_1)) {
				kolibri_lmb_press_was_double = 0;
				mouse |= BROWSER_MOUSE_DOUBLE_CLICK;
				last_click.type = CLICK_DOUBLE;
			}
		}

		/* Determine if it's a double or triple click, allowing
		 * 0.5 seconds (500ms) between clicks
		 */
		if (!(mouse & BROWSER_MOUSE_DOUBLE_CLICK) &&
		    (time_now < (last_click.time + 500)) &&
		    (cbi->event->value.keycode != NSFB_KEY_MOUSE_4) &&
		    (cbi->event->value.keycode != NSFB_KEY_MOUSE_5)) {
			if (last_click.type == CLICK_SINGLE) {
				/* Set double click */
				mouse |= BROWSER_MOUSE_DOUBLE_CLICK;
				last_click.type = CLICK_DOUBLE;

			} else if (last_click.type == CLICK_DOUBLE) {
				/* Set triple click */
				mouse |= BROWSER_MOUSE_TRIPLE_CLICK;
				last_click.type = CLICK_TRIPLE;
			} else {
				/* Set normal click */
				last_click.type = CLICK_SINGLE;
			}
		} else {
			last_click.type = CLICK_SINGLE;
		}

		if (mouse) {
			browser_window_mouse_click(gw->bw, mouse, x, y);
		}

		/* Stamp the click's END, not its arrival. The 500ms window is
		 * compared against the NEXT release's arrival, and the click
		 * dispatch above runs the page's own handlers synchronously --
		 * on mspaintmeme.com a single click costs 120ms of pointerdown
		 * JS plus reflow and repaint, so with an arrival stamp the
		 * budget was mostly spent by our own processing and a human
		 * double-click could not fit in what remained. Measured
		 * end-to-arrival the window covers only the user's actual gap
		 * between clicks, whatever the page costs. */
		nsu_getmonotonic_ms(&last_click.time);

		break;
	default:
		break;

	}
	return 1;
}

/* called back when movement in browser window */
static int
fb_browser_window_move(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	browser_mouse_state mouse = 0;
	struct gui_window *gw = cbi->context;
	struct browser_widget_s *bwidget = fbtk_get_userpw(widget);
	int x = cbi->x + bwidget->scrollx;
	int y = cbi->y + bwidget->scrolly;

	if (gui_drag.state == GUI_DRAG_PRESSED &&
			(abs(x - gui_drag.x) > 5 ||
			 abs(y - gui_drag.y) > 5)) {
		/* Drag started */
		/* TEMPORARY (text selection never reaches the core): prove the
		 * gesture gets this far, and with which button. */
		{ extern void nsk_log(const char *); static int budget = 8;
		  if (budget > 0) { char b[80]; budget--;
			snprintf(b, sizeof(b), "DRAGSTART btn=%d from=%d,%d\n",
				 gui_drag.button, gui_drag.x, gui_drag.y);
			nsk_log(b); } }
		if (gui_drag.button == 1) {
			browser_window_mouse_click(gw->bw,
					BROWSER_MOUSE_DRAG_1,
					gui_drag.x, gui_drag.y);
		} else {
			browser_window_mouse_click(gw->bw,
					BROWSER_MOUSE_DRAG_2,
					gui_drag.x, gui_drag.y);
		}
		gui_drag.grabbed_pointer = fbtk_tgrab_pointer(widget);
		gui_drag.state = GUI_DRAG_DRAG;
	}

	if (gui_drag.state == GUI_DRAG_DRAG) {
		/* set up mouse state */
		mouse |= BROWSER_MOUSE_DRAG_ON;

		if (gui_drag.button == 1)
			mouse |= BROWSER_MOUSE_HOLDING_1;
		else
			mouse |= BROWSER_MOUSE_HOLDING_2;
	}

	browser_window_mouse_track(gw->bw, mouse, x, y);

	return 0;
}


/* F4: run res/probe.js against the loaded page.
 *
 * The other diagnostic keys dump what the browser thinks; this one asks the
 * page. A site whose bundle executes cleanly and then does nothing -- bbc.com
 * -- cannot be told apart from one whose bundle never ran without querying its
 * globals and its live DOM, and doing that through a rebuild costs one
 * question per build. Output goes to the log via console.* (JSLOG lines). */
static void
nsk_run_js_probe(struct gui_window *gw)
{
	extern void nsk_js_probe(struct hlcache_handle *h,
				 const char *src, size_t len);
	char path[512];
	char *src;
	long len;
	size_t got;
	FILE *f;

	if (respaths == NULL || respaths[0] == NULL) {
		nsk_notify(gw, "F4: no probe.js");
		return;
	}
	snprintf(path, sizeof(path), "%s/probe.js", respaths[0]);
	f = fopen(path, "rb");
	if (f == NULL) {
		char b[300];
		snprintf(b, sizeof(b), "PROBE cannot read %s\n", path);
		nsk_log(b);
		nsk_notify(gw, "F4: no probe.js");
		return;
	}

	fseek(f, 0, SEEK_END);
	len = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (len <= 0 || (src = malloc((size_t) len + 1)) == NULL) {
		fclose(f);
		nsk_log("PROBE probe.js empty or out of memory\n");
		nsk_notify(gw, "F4: probe.js unusable");
		return;
	}

	got = fread(src, 1, (size_t) len, f);
	fclose(f);
	src[got] = '\0';

	nsk_js_probe(browser_window_get_content(gw->bw), src, got);
	free(src);
	nsk_notify(gw, "F4: probe.js run - see logs/nsdbg.txt");
}


/* The document-start counterpart of F4's probe.js: res/prescript.js, when
 * that file exists, is evaluated in every new JS realm BEFORE any script the
 * page brings. F4 can only question a page that has already finished, which
 * is no use for an ordering question -- vimeo.com's consent library deletes
 * transcend.readyQueue at the start of its own async chain and puts the real
 * object back at the end of it, and whether the page's React effect lands in
 * that window is decided long before F4 could ask.
 *
 * Read once and cached, including the absence: js_newthread runs per
 * document, so an iframe-heavy page would otherwise re-read the file a dozen
 * times per load, and the normal case (no such file) costs one failed fopen
 * for the whole session. */
const char *nsk_prescript_get(size_t *len);
const char *nsk_prescript_get(size_t *len)
{
	static char *src;
	static size_t srclen;
	static int tried;

	if (!tried) {
		tried = 1;
		if (respaths != NULL && respaths[0] != NULL) {
			char path[512];
			FILE *f;

			snprintf(path, sizeof(path), "%s/prescript.js",
				 respaths[0]);
			f = fopen(path, "rb");
			if (f != NULL) {
				long n;

				fseek(f, 0, SEEK_END);
				n = ftell(f);
				fseek(f, 0, SEEK_SET);
				if (n > 0 &&
				    (src = malloc((size_t) n + 1)) != NULL) {
					srclen = fread(src, 1, (size_t) n, f);
					src[srclen] = '\0';
				}
				fclose(f);
			}
			if (src != NULL) {
				char b[300];

				snprintf(b, sizeof(b),
					 "PRESCRIPT %u bytes from %s\n",
					 (unsigned) srclen, path);
				nsk_log(b);
			}
		}
	}

	*len = srclen;
	return src;
}


/* F8: dump the laid-out box tree, with each box's computed style, to
 * logs/boxdump.txt. F9's dump is width-only and goes to the log; this is the
 * full listing needed to chase overlap and sizing bugs (which box actually got
 * which margin/position/font-size). */
static void
nsk_save_box_dump(struct gui_window *gw)
{
	char path[512];
	FILE *f;
	nserror e;

	if (gw == NULL || gw->bw == NULL)
		return;

	snprintf(path, sizeof(path), "%sboxdump.txt", nsk_logs_path());
	f = fopen(path, "wb");
	if (f == NULL) {
		char b[300];
		snprintf(b, sizeof(b), "F8 boxdump: cannot write %s\n", path);
		nsk_log(b);
		nsk_notify(gw, "F8: cannot write boxdump.txt");
		return;
	}

	e = browser_window_debug_dump(gw->bw, f, CONTENT_DEBUG_RENDER);
	fclose(f);

	/* ...and the page's inline <style> text beside it: for a page that
	 * inlines its CSS there is no other way to read the rules that
	 * produced the box tree. See nsk_dump_inline_styles(). */
	{
		extern void nsk_dump_inline_styles(struct hlcache_handle *h,
						   const char *path);
		char spath[512];

		snprintf(spath, sizeof(spath), "%sstyles.css",
			 nsk_logs_path());
		nsk_dump_inline_styles(browser_window_get_content(gw->bw),
				       spath);
	}

	{ char b[300]; snprintf(b, sizeof(b),
		"F8 boxdump -> %s (err=%d)\n", path, (int) e);
	  nsk_log(b); }

	if (e == NSERROR_OK) {
		nsk_notify(gw, "F8: box tree + inline CSS saved to logs/");
	} else {
		char b[64];
		snprintf(b, sizeof(b), "F8: box dump failed (err=%d)", (int) e);
		nsk_notify(gw, b);
	}
}

/* F10: render the whole laid-out page to an off-screen surface and save it as
 * a PNG in the diagnostics directory (nsk_logs_path()). The file name comes
 * from the URL rather than the page title -- a title is often generic ("Home")
 * or missing, whereas the URL says which page the shot is of -- with the path
 * separators turned into dashes and a numeric suffix to avoid clobbering an
 * existing shot. */
static void
nsk_save_page_screenshot(struct gui_window *gw)
{
	/* TEMPORARY: arm the stacking traces so the shot records its own
	 * collection and paint. Their own budgets are spent during the page
	 * load, which is never the render being asked about. */
	{
		extern void nsk_stacked_trace_arm(void);

		nsk_stacked_trace_arm();
	}
	nsurl *url;
	const char *addr = NULL;
	const char *dir;
	char name[100];
	char path[512];
	size_t ni = 0;
	int n;
	nserror e;

	if (gw == NULL || gw->bw == NULL)
		return;

	url = browser_window_access_url(gw->bw);
	if (url != NULL)
		addr = nsurl_access(url);

	if (addr != NULL) {
		const unsigned char *p = (const unsigned char *) addr;

		/* The scheme is the same on every shot and its "://" is not
		 * writable on FAT anyway, so it earns none of the width there
		 * is to spend on a file name. */
		if (strncmp(addr, "http://", 7) == 0)
			p += 7;
		else if (strncmp(addr, "https://", 8) == 0)
			p += 8;

		for (; *p != '\0' && ni < sizeof(name) - 1; p++) {
			unsigned char c = *p;

			if (c == '/' || c == '\\') {
				/* what was asked for: slashes become dashes */
				if (ni > 0 && name[ni - 1] != '-')
					name[ni++] = '-';
			} else if ((c >= '0' && c <= '9') ||
				   (c >= 'A' && c <= 'Z') ||
				   (c >= 'a' && c <= 'z') ||
				   c == '.' || c == '-' || c == '_') {
				name[ni++] = (char) c;
			} else if (ni > 0 && name[ni - 1] != '_') {
				/* ?, &, :, = and the rest of what a query
				 * string is made of are not file names */
				name[ni++] = '_';
			}
		}
		while (ni > 0 && (name[ni - 1] == '_' || name[ni - 1] == '-' ||
				  name[ni - 1] == '.'))
			ni--;
	}
	if (ni == 0) {
		strcpy(name, "page");
		ni = 4;
	}
	name[ni] = '\0';

	dir = nsk_logs_path();
	for (n = 1; n < 1000; n++) {
		FILE *f;
		if (n == 1)
			snprintf(path, sizeof(path), "%s%s.png",
				dir, name);
		else
			snprintf(path, sizeof(path), "%s%s-%d.png",
				dir, name, n);
		f = fopen(path, "rb");
		if (f == NULL)
			break;		/* free slot */
		fclose(f);
	}

	e = nsk_screenshot_save(gw->bw, path);
	{ char b[300]; snprintf(b, sizeof(b),
		"F10 screenshot -> %s (err=%d)\n", path, (int) e);
	  nsk_log(b); }

	/* The shot above is a fresh render of the document, so it cannot show
	 * anything that only exists on the screen: the caret and the chrome
	 * widgets are plotted after the page, and a repaint that misses its
	 * own area leaves pixels behind that no re-render reproduces. Dump
	 * the window canvas beside it; the difference between the two is
	 * exactly that class of artefact. */
	{
		char wpath[512];
		size_t plen = strlen(path);
		nserror we;

		if (plen > 4 && strcmp(path + plen - 4, ".png") == 0)
			snprintf(wpath, sizeof(wpath), "%.*s-win.png",
				 (int) (plen - 4), path);
		else
			snprintf(wpath, sizeof(wpath), "%s-win.png", path);

		we = nsk_window_dump(wpath);
		{ char b[300]; snprintf(b, sizeof(b),
			"F10 window -> %s (err=%d)\n", wpath, (int) we);
		  nsk_log(b); }
	}

	if (e == NSERROR_OK) {
		/* The file name is the whole point of the message: it is a slug
		 * of the page title with a numeric suffix, so it is not
		 * guessable from the outside. Report it relative to the exe
		 * directory ("logs/foo.png"), which keeps the "logs/" that says
		 * where to look without the mount point eating the width. A
		 * fallback directory (RAM disk) is not under the exe, so that
		 * one is named in full. */
		size_t blen = strlen(nsk_base_dir);
		const char *leaf = (strncmp(path, nsk_base_dir, blen) == 0) ?
				   path + blen : path;
		char b[128];

		snprintf(b, sizeof(b), "F10: saved %s", leaf);
		nsk_notify(gw, b);
	} else {
		char b[64];
		snprintf(b, sizeof(b), "F10: screenshot failed (err=%d)",
			 (int) e);
		nsk_notify(gw, b);
	}
}


/**
 * Move the caret round the Tab cycle: address bar -> the page's text fields,
 * in document order -> back to the address bar.
 *
 * Neither half of the cycle knows about the other. fbtk's focus covers the
 * chrome widgets and stops at the browser widget's edge; the core's own Tab
 * handling walks one form's control list and stops at its ends. Joining them
 * here is what makes Tab behave the way it does in every other browser --
 * type a URL, Tab, and you are in the page's search box.
 *
 * \param back  true for Shift+Tab (travel the cycle backwards)
 */
static void nsk_focus_cycle(struct gui_window *gw, bool back)
{
	struct hlcache_handle *h;
	fbtk_widget_t *prev;

	if (gw == NULL || gw->bw == NULL || gw->browser == NULL)
		return;

	h = browser_window_get_content(gw->bw);
	prev = fbtk_get_focus(gw->browser);

	if (prev != gw->browser) {
		/* In the address bar (or the find box): step into the page.
		 *
		 * Move the focus first and place the page caret second. The
		 * caret is a single window-wide resource, so doing it the other
		 * way round has the address bar's strip-focus handler clear the
		 * caret the page field has just been given. */
		fbtk_set_focus(gw->browser);

		if (!nsk_focus_text_input(h, back ? -1 : 1, true)) {
			/* No fields on the page: nothing to move to, so put
			 * the caret back where it was. */
			fbtk_writable_text_focus(prev);
		}
		return;
	}

	/* On the page: on to the next field, or out to the address bar once
	 * the fields run out (which is also what happens when the page has
	 * none, so Tab from a plain page reaches the URL). */
	if (!nsk_focus_text_input(h, back ? -1 : 1, false)) {
		fbtk_writable_text_focus(gw->url);
		nsk_split_focus_url();
	}
}


/* Ctrl/Shift are tracked in nsk_global_input() as well as in
 * fb_browser_window_input(): the window-wide shortcuts are dispatched before
 * focus is consulted, and the browser widget's own modifier state is no use
 * when the address bar is the focused widget.
 *
 * They are file scope because the DOM KeyboardEvent needs them too: the core
 * key path carries a single UCS4 value and no modifier channel, so
 * fire_dom_keyboard_event() reads the state back through
 * nsk_key_modifier_state() below. Every key from the hardware passes through
 * nsk_global_input(), which makes this the one place that sees the real
 * state whatever holds focus.
 */
static bool ctrl_down = false;
static bool shift_down = false;

/* The modifier keys held right now, for the DOM KeyboardEvent. Alt is not
 * tracked -- nothing delivers it -- and reads as not held. */
void nsk_key_modifier_state(bool *ctrl, bool *shift)
{
	*ctrl = ctrl_down;
	*shift = shift_down;
}

/* Record a Ctrl/Shift press or release.
 *
 * nsk_global_input() is registered on the browser widget, which only the page
 * process creates: in the shell process nothing ever set these, so the state
 * read back above was permanently "nothing held". The address bar lives in the
 * shell, and text.c scrubs its own modifier bits against that state on every
 * key -- so Ctrl+A arrived as a plain 'a' and Shift+arrow moved the caret
 * without selecting. The shell's event loop calls this for every key. */
void nsk_key_modifier_note(int keycode, bool down)
{
	if (keycode == NSFB_KEY_LCTRL || keycode == NSFB_KEY_RCTRL)
		ctrl_down = down;
	else if (keycode == NSFB_KEY_LSHIFT || keycode == NSFB_KEY_RSHIFT)
		shift_down = down;
}

/**
 * Window-wide keys, handled before the focused widget sees the event.
 *
 * These act on the browser as a whole rather than on whatever is focused, and
 * the address bar (a writable text widget) would otherwise swallow them: press
 * F6 to check a URL, then F10, and nothing happened. Registered with
 * fbtk_set_global_input(), so they work from anywhere in the window.
 *
 * \return true if the key was consumed.
 */
static bool nsk_global_input(void *context, nsfb_event_t *event)
{
	struct gui_window *gw = active_gw;

	(void) context;

	/* Every key from the hardware passes through here before focus is
	 * consulted, which makes it the one place that sees real input whatever
	 * the reader is typing into. Nothing a script synthesises reaches it. */
	{
		extern unsigned int nsk_user_input_seq;

		if (event->type == NSFB_EVENT_KEY_DOWN ||
		    event->type == NSFB_EVENT_KEY_UP) {
			nsk_user_input_seq++;
		}
	}

	if (event->value.keycode == NSFB_KEY_LCTRL ||
	    event->value.keycode == NSFB_KEY_RCTRL) {
		if (event->type == NSFB_EVENT_KEY_DOWN)
			ctrl_down = true;
		else if (event->type == NSFB_EVENT_KEY_UP)
			ctrl_down = false;
		return false;	/* the browser widget tracks it too */
	}

	if (event->value.keycode == NSFB_KEY_LSHIFT ||
	    event->value.keycode == NSFB_KEY_RSHIFT) {
		if (event->type == NSFB_EVENT_KEY_DOWN)
			shift_down = true;
		else if (event->type == NSFB_EVENT_KEY_UP)
			shift_down = false;
		return false;	/* the browser widget tracks it too */
	}

	if (event->type != NSFB_EVENT_KEY_DOWN)
		return false;

	if (ctrl_down) {
		switch (event->value.keycode) {
		case NSFB_KEY_MINUS:
		case NSFB_KEY_EQUALS: /* the unshifted '+' key */
			/* Zoom is a property of the page, not of whatever holds
			 * focus, so it has to work from the address bar too --
			 * previously the writable-text widget ate the keypress
			 * and Ctrl +/- did nothing until you clicked the page. */
			if (gw != NULL && gw->bw != NULL) {
				browser_window_set_scale(gw->bw,
					event->value.keycode == NSFB_KEY_MINUS ?
					-0.1 : 0.1, false);
			}
			return true;

		case NSFB_KEY_0:
			/* Ctrl+0 resets the page zoom */
			if (gw != NULL && gw->bw != NULL)
				browser_window_set_scale(gw->bw, 1.0, true);
			return true;

		case NSFB_KEY_t:
			/* Ctrl+T: open a new tab */
			tab_request(TAB_ACT_NEW, NULL);
			return true;

		case NSFB_KEY_w:
			/* Ctrl+W: close the current tab */
			tab_request(TAB_ACT_CLOSE, gw);
			return true;

		case NSFB_KEY_n:
			/* Ctrl+N: launch a fresh browser process */
			if (nsk_exe_path[0] != '\0')
				kolibri_run(nsk_exe_path, NULL);
			return true;

		case NSFB_KEY_f:
			/* Ctrl+F toggles the find-in-page bar */
			search_toggle();
			return true;

		case NSFB_KEY_TAB:
			/* Ctrl+Tab: switch to the next tab */
			tab_request(TAB_ACT_NEXT, gw);
			return true;

		default:
			break;
		}
	}

	switch (event->value.keycode) {
	case NSFB_KEY_TAB:
		/* Plain Tab walks the address bar <-> page-fields cycle. */
		nsk_focus_cycle(gw, shift_down);
		return true;

	case NSFB_KEY_F3:
		/* find next / (with Shift) previous match on the page */
		search_do(shift_down ? SEARCH_FLAG_BACKWARDS :
				       SEARCH_FLAG_FORWARDS);
		return true;

	case NSFB_KEY_F5:
		/* F5 reloads the page but keeps cached objects and
		 * stylesheets; Ctrl+F5 is a hard reload that drops them and
		 * refetches everything. */
		if (gw != NULL && gw->bw != NULL) {
			browser_window_reload(gw->bw, ctrl_down);
			fb_update_back_forward(gw);
		}
		return true;

	case NSFB_KEY_F6:
		/* focus the address bar and select its contents */
		if (gw != NULL && gw->url != NULL) {
			fbtk_writable_text_focus(gw->url);
			nsk_split_focus_url();
		}
		return true;

	case NSFB_KEY_F7:
		/* toggle the box debug outlines: blue content edge,
		 * red padding edge, green margin edge */
		if (gw != NULL && gw->bw != NULL) {
			browser_window_debug(gw->bw, CONTENT_DEBUG_RENDER);
			fbtk_request_redraw(gw->browser);
		}
		return true;

	case NSFB_KEY_F2:
		if (shift_down) {
			/* Shift+F2: flush-per-line. The log is normally buffered
			 * (32 KiB, flushed by the event loop every 500 ms), so
			 * when the browser spins in a loop that never returns to
			 * the event loop, the lines that would name the loop stay
			 * in the buffer and the file ends hundreds of lines
			 * early (gitea "Tea CLI" click, 2026-08-15). Per-line
			 * flushing is O(file size) per line on FAT16, so it is a
			 * mode to arm right before the reproducing click, not a
			 * default. */
			nsk_log_flush();
			nsk_log_unbuffered = !nsk_log_unbuffered;
			nsk_log(nsk_log_unbuffered ? "LOG unbuffered\n" :
						     "LOG buffered\n");
			nsk_notify_sticky(gw, nsk_log_unbuffered ?
				"Shift+F2: log flush per line ON (slow) - "
				"Shift+F2 again to buffer" : "");
			return true;
		}
		/* Master log switch. Every trace (including the nslog stream and
		 * JS console output) ends up in nsk_log(), and each line is a
		 * flushed FAT16 write that gets more expensive as nsdbg.txt
		 * grows -- so on a chatty page the log itself skews what you
		 * are timing. Turning it off leaves the browser otherwise
		 * unchanged. */
		nsk_log(nsk_log_enabled ? "LOG off\n" : "");
		nsk_log_set_enabled(!nsk_log_enabled);
		nsk_log(nsk_log_enabled ? "LOG on\n" : "");
		/* Sticky while off: it is a mode, and silently losing the trace
		 * you are about to need is exactly the trap to avoid. */
		nsk_notify_sticky(gw, nsk_log_enabled ?
				  "" : "F2: logging OFF - F2 again to resume");
		return true;

	case NSFB_KEY_F1:
		/* Toggle bilinear filtering of scaled images. Images are
		 * scaled during the plot, not cached at their displayed size,
		 * so a redraw is all it takes for the new setting to show. */
		nsfb_plot_smooth_scale = !nsfb_plot_smooth_scale;
		nsk_log(nsfb_plot_smooth_scale ?
			"SMOOTH scaling on\n" : "SMOOTH scaling off\n");
		if (gw != NULL) {
			fbtk_request_redraw(gw->browser);
			nsk_notify(gw, nsfb_plot_smooth_scale ?
				   "F1: smooth image scaling ON" :
				   "F1: smooth image scaling OFF");
		}
		return true;

	case NSFB_KEY_F4:
		/* run res/probe.js against the loaded page, so the live DOM
		 * and the page's globals can be questioned without a rebuild
		 * per question.  (F7 is taken:
		 * it toggles the box debug outlines.) */
		if (gw != NULL && gw->bw != NULL)
			nsk_run_js_probe(gw);
		return true;

	case NSFB_KEY_F8:
		/* full box tree + computed styles -> boxdump.txt */
		if (gw != NULL)
			nsk_save_box_dump(gw);
		return true;

	case NSFB_KEY_F9:
		/* dump declared-vs-used box widths to the log */
		if (gw != NULL && gw->bw != NULL) {
			extern void nsk_dump_box_widths(
				struct hlcache_handle *h);
			nsk_dump_box_widths(
				browser_window_get_content(gw->bw));
			nsk_notify(gw, "F9: box widths -> logs/nsdbg.txt");
		}
		return true;

	case NSFB_KEY_F11:
		/* Redraw/pan tracing. The REDRAW and PAN lines in fb_redraw()
		 * and fb_pan() are the only view we have of the paint path --
		 * nothing else in the log covers it, so a page that lays out
		 * correctly and then paints blank after a scroll is invisible
		 * without this. Off by default: it writes a line per redraw,
		 * and a mouse drag alone produces a great many. */
		nsk_log_hot_enabled = !nsk_log_hot_enabled;

		/* The dynamic-DOM trace rides the same switch: it is the same
		 * kind of thing (a line per mutation, armed by every click)
		 * and was the same kind of problem left on by default -- see
		 * nsk_dom_trace_arm. Turning tracing off also drops what a
		 * previous click already armed, so the log goes quiet at
		 * once rather than after another 3000 lines. */
		{
			extern int nsk_dom_trace;
			extern int nsk_dom_trace_ever;
			extern int nsk_dom_trace_arm;

			nsk_dom_trace_arm = nsk_log_hot_enabled;
			if (nsk_log_hot_enabled == false) {
				nsk_dom_trace = 0;
				nsk_dom_trace_ever = 0;
			}
		}

		/* TEMPORARY: the overflow-clip trace rides the same switch, so
		 * one key arms everything the paint path can say about a box
		 * that escapes its scrolling container. Budgeted per arming --
		 * F11 off, F11 on again to record a fresh repaint. */
		{
			extern void nsk_redraw_clip_trace_arm(int on);
			nsk_redraw_clip_trace_arm(nsk_log_hot_enabled ? 1 : 0);
		}

		/* The re-box scoping traces ride it too -- they test
		 * nsk_log_hot_enabled where they stand rather than being
		 * armed from here, so there is nothing to reset:
		 *
		 *   INCNOTE  a note that is not an element, which vetoes
		 *            the incremental path for the whole cycle
		 *   INCROOT  a note landing on <html>, which can only ever
		 *            resolve into a FULL re-box
		 *   INSNOTE  an insertion whose escalation target was too
		 *            high to be worth noting, and was dropped
		 *   HOVERTOP a hover/focus move with no other end, whose
		 *            chain would otherwise climb to the root
		 *
		 * The first two fire during the PARSE, so catching them
		 * means F11 first and THEN loading the page -- unlike the
		 * profiler, which is a window you open around one action.
		 * `REBOXFULL ms=`, `REFORMAT done ms=` and `REDRAWFB end
		 * ms=` are not gated: they sit on lines that were already
		 * there and cost one clock read each. */

		nsk_log(nsk_log_hot_enabled ? "HOTLOG on\n" : "HOTLOG off\n");
		/* Sticky, not transient: this is a mode, and the whole point
		 * is being able to see that the log is still recording while
		 * you reproduce whatever you are chasing. */
		nsk_notify_sticky(gw, nsk_log_hot_enabled ?
				  "F11: tracing ON (redraw + DOM) - F11 to stop" :
				  "");
		return true;

	case NSFB_KEY_F10:
		/* save the whole page as a PNG next to the exe */
		if (gw != NULL)
			nsk_save_page_screenshot(gw);
		return true;

	case NSFB_KEY_F12:
		/* First press starts the zone profiler, the next one dumps what
		 * it measured to the log and stops. So the usual sequence is:
		 * F12, do the slow thing, F12. */
		if (nsk_prof_enabled) {
			extern int nsq_prof_enabled;

			nsk_prof_enabled = 0;
			nsq_prof_enabled = 0;
			nsk_prof_dump("F12");
			nsk_log("PROF off\n");
			nsk_notify(gw, "F12: profile -> logs/nsdbg.txt");
		} else if (nsk_prof_have_tsc) {
			/* The JS binding bridge times itself with the same
			 * kernel clock and follows the same switch: see
			 * nsq_prof_enabled in quickjs/qjs_prof.c. */
			extern int nsq_prof_enabled;

			nsk_prof_dump("discard");
			nsk_prof_enabled = 1;
			nsq_prof_enabled = 1;
			nsk_log("PROF on\n");
			nsk_notify(gw, "F12: profiler on -- F12 again to save");
		} else {
			nsk_log("PROF unavailable (no TSC)\n");
			nsk_notify(gw, "F12: no RDTSC on this CPU");
		}
		return true;

	default:
		return false;
	}
}

static int
fb_browser_window_input(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	struct gui_window *gw = cbi->context;
	static fbtk_modifier_type modifier = FBTK_MOD_CLEAR;
	int ucs4 = -1;

	NSLOG(netsurf, INFO, "got value %d", cbi->event->value.keycode);

	/* This widget's own Ctrl/Shift record is cleared only by a KEY_UP that
	 * reaches it, and every shortcut that moves focus (Ctrl+F to the find
	 * box, Ctrl+T to the new tab's URL bar) sends the release elsewhere:
	 * Ctrl stayed latched and the next 'a' typed into a form was Select
	 * All. ctrl_down/shift_down see every hardware key whatever holds
	 * focus, so they say when the record is stale. */
	if (!ctrl_down)
		modifier &= ~(FBTK_MOD_LCTRL | FBTK_MOD_RCTRL);
	if (!shift_down)
		modifier &= ~(FBTK_MOD_LSHIFT | FBTK_MOD_RSHIFT);

	/* Any keystroke dismisses the context menu, and is consumed doing so
	 * -- a menu on screen owns the keyboard the way it owns the pointer. */
	if (cbi->event->type == NSFB_EVENT_KEY_DOWN &&
	    kolibri_ctxmenu_visible()) {
		kolibri_ctxmenu_close();
		return 1;
	}

	switch (cbi->event->type) {
	case NSFB_EVENT_KEY_DOWN:
		switch (cbi->event->value.keycode) {

		case NSFB_KEY_DELETE:
			browser_window_key_press(gw->bw, NS_KEY_DELETE_RIGHT);
			break;

		case NSFB_KEY_PAGEUP:
			if (browser_window_key_press(gw->bw,
					NS_KEY_PAGE_UP) == false)
				widget_scroll_y(gw, -fbtk_get_height(
						gw->browser), false);
			break;

		case NSFB_KEY_PAGEDOWN:
			if (browser_window_key_press(gw->bw,
					NS_KEY_PAGE_DOWN) == false)
				widget_scroll_y(gw, fbtk_get_height(
						gw->browser), false);
			break;

		/* Shift is the "extend the selection" modifier throughout: each
		 * Shift+movement sends the selecting form of the key the
		 * unshifted press would have sent. Shift+Left/Right used to be
		 * bound to word movement, which left no way at all to select
		 * text in a page field from the keyboard. */
		case NSFB_KEY_HOME:
			/* In a text field -> line start; on a page -> top. */
			if (browser_window_key_press(gw->bw,
					(modifier & (FBTK_MOD_RSHIFT |
						     FBTK_MOD_LSHIFT)) ?
					NS_KEY_SHIFT_LINE_START :
					NS_KEY_LINE_START) == false)
				widget_scroll_y(gw, 0, true);
			break;

		case NSFB_KEY_END:
			/* In a text field -> line end; on a page -> bottom. */
			if (browser_window_key_press(gw->bw,
					(modifier & (FBTK_MOD_RSHIFT |
						     FBTK_MOD_LSHIFT)) ?
					NS_KEY_SHIFT_LINE_END :
					NS_KEY_LINE_END) == false)
				widget_scroll_y(gw, INT_MAX, true);
			break;

		case NSFB_KEY_RIGHT:
		case NSFB_KEY_LEFT:
		{
			bool left = (cbi->event->value.keycode == NSFB_KEY_LEFT);
			bool ctrl = (modifier & (FBTK_MOD_RCTRL |
						 FBTK_MOD_LCTRL)) != 0;
			bool shift = (modifier & (FBTK_MOD_RSHIFT |
						  FBTK_MOD_LSHIFT)) != 0;
			int key;

			if (ctrl) {
				if (left)
					key = shift ? NS_KEY_SHIFT_LINE_START :
						      NS_KEY_LINE_START;
				else
					key = shift ? NS_KEY_SHIFT_LINE_END :
						      NS_KEY_LINE_END;
			} else {
				if (left)
					key = shift ? NS_KEY_SHIFT_LEFT :
						      NS_KEY_LEFT;
				else
					key = shift ? NS_KEY_SHIFT_RIGHT :
						      NS_KEY_RIGHT;
			}

			if (browser_window_key_press(gw->bw, key))
				break;

			/* Not in a field: scroll the page instead. Ctrl still
			 * means "all the way", Shift "a screenful". */
			if (ctrl)
				widget_scroll_x(gw, left ? 0 : INT_MAX, true);
			else if (shift)
				widget_scroll_x(gw, left ?
						-fbtk_get_width(gw->browser) :
						fbtk_get_width(gw->browser),
						false);
			else
				widget_scroll_x(gw, left ? -100 : 100, false);
			break;
		}

		case NSFB_KEY_UP:
			if (browser_window_key_press(gw->bw,
					NS_KEY_UP) == false)
				widget_scroll_y(gw, -100, false);
			break;

		case NSFB_KEY_DOWN:
			if (browser_window_key_press(gw->bw,
					NS_KEY_DOWN) == false)
				widget_scroll_y(gw, 100, false);
			break;

		/* The function keys, Tab, and every Ctrl shortcut (zoom, new
		 * tab, close tab, new window, find, next tab) live in
		 * nsk_global_input(), which sees each key before focus is
		 * consulted -- they all have to work while the address bar or
		 * the find box holds focus, not just while the page does. */

		case NSFB_KEY_RSHIFT:
			modifier |= FBTK_MOD_RSHIFT;
			break;

		case NSFB_KEY_LSHIFT:
			modifier |= FBTK_MOD_LSHIFT;
			break;

		case NSFB_KEY_RCTRL:
			modifier |= FBTK_MOD_RCTRL;
			break;

		case NSFB_KEY_LCTRL:
			modifier |= FBTK_MOD_LCTRL;
			break;

		case NSFB_KEY_y:
		case NSFB_KEY_z:
			if (cbi->event->value.keycode == NSFB_KEY_z &&
					(modifier & FBTK_MOD_RCTRL ||
					 modifier & FBTK_MOD_LCTRL) &&
					(modifier & FBTK_MOD_RSHIFT ||
					 modifier & FBTK_MOD_LSHIFT)) {
				/* Z pressed with CTRL and SHIFT held */
				browser_window_key_press(gw->bw, NS_KEY_REDO);
				break;

			} else if (cbi->event->value.keycode == NSFB_KEY_z &&
					(modifier & FBTK_MOD_RCTRL ||
					 modifier & FBTK_MOD_LCTRL)) {
				/* Z pressed with CTRL held */
				browser_window_key_press(gw->bw, NS_KEY_UNDO);
				break;

			} else if (cbi->event->value.keycode == NSFB_KEY_y &&
					(modifier & FBTK_MOD_RCTRL ||
					 modifier & FBTK_MOD_LCTRL)) {
				/* Y pressed with CTRL held */
				browser_window_key_press(gw->bw, NS_KEY_REDO);
				break;
			}
			/* Z or Y pressed but not undo or redo; */
			/* Fall through */

		default:
			ucs4 = fbtk_keycode_to_ucs4(cbi->event->value.keycode,
						    modifier);
			if (ucs4 != -1)
				browser_window_key_press(gw->bw, ucs4);
			break;
		}
		break;

	case NSFB_EVENT_KEY_UP:
		switch (cbi->event->value.keycode) {
		case NSFB_KEY_RSHIFT:
			modifier &= ~FBTK_MOD_RSHIFT;
			break;

		case NSFB_KEY_LSHIFT:
			modifier &= ~FBTK_MOD_LSHIFT;
			break;

		case NSFB_KEY_RCTRL:
			modifier &= ~FBTK_MOD_RCTRL;
			break;

		case NSFB_KEY_LCTRL:
			modifier &= ~FBTK_MOD_LCTRL;
			break;

		/* Releases reach the page as DOM keyup: games hold state as
		 * "keydown sets a flag, keyup clears it", so without these a
		 * pressed arrow was stuck down forever (or, with no keydown
		 * delivery at all, ignored). No scroll/editing action here --
		 * that all happened on the press. */
		case NSFB_KEY_LEFT:
			browser_window_key_release(gw->bw, NS_KEY_LEFT);
			break;

		case NSFB_KEY_RIGHT:
			browser_window_key_release(gw->bw, NS_KEY_RIGHT);
			break;

		case NSFB_KEY_UP:
			browser_window_key_release(gw->bw, NS_KEY_UP);
			break;

		case NSFB_KEY_DOWN:
			browser_window_key_release(gw->bw, NS_KEY_DOWN);
			break;

		default:
			ucs4 = fbtk_keycode_to_ucs4(cbi->event->value.keycode,
						    modifier);
			if (ucs4 != -1)
				browser_window_key_release(gw->bw, ucs4);
			break;
		}
		break;

	default:
		break;
	}

	return 0;
}

/* Is this window still loading?
 *
 * browser_window_stop_available() alone is NOT a usable answer here: it goes
 * false as soon as the HTML itself reaches CONTENT_STATUS_DONE, while the
 * page's sub-resources (images, CSS, scripts) are still being fetched and the
 * load is still running. The combined Stop/Reload button then still shows
 * Stop but took the reload branch -- pressing "Stop" restarted the page
 * instead of stopping it, which reads as the button doing nothing.
 *
 * gw->loading (set between gui_window_start_throbber() and
 * gui_window_stop_throbber()) covers exactly the whole load, sub-resources
 * included, so use it as the primary signal. */
static bool
nsk_window_loading(struct gui_window *gw)
{
	return gw->loading ||
			browser_window_stop_available(gw->bw);
}

static void
fb_update_back_forward(struct gui_window *gw)
{
	struct browser_window *bw = gw->bw;
	bool loading = nsk_window_loading(gw);

	fbtk_set_bitmap(gw->back,
			(browser_window_back_available(bw)) ?
			&left_arrow : &left_arrow_g);
	fbtk_set_bitmap(gw->forward,
			(browser_window_forward_available(bw)) ?
			&right_arrow : &right_arrow_g);

	/* Single combined stop/reload button: show Stop while a fetch is in
	 * progress, Reload otherwise -- the way mainstream browsers do it. */
	if (gw->reload != NULL)
		fbtk_set_bitmap(gw->reload, loading ? &stop_image : &reload);

	/* A separate stop button only exists if a custom layout requested one. */
	if (gw->stop != NULL)
		fbtk_set_bitmap(gw->stop, &stop_image);
}

/* left icon click routine */
static int
fb_leftarrow_click(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	struct gui_window *gw = cbi->context;
	struct browser_window *bw = gw->bw;

	if (cbi->event->type != NSFB_EVENT_KEY_UP)
		return 0;

	if (browser_window_back_available(bw))
		browser_window_history_back(bw, false);

	fb_update_back_forward(gw);

	return 1;
}

/* right arrow icon click routine */
static int
fb_rightarrow_click(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	struct gui_window *gw = cbi->context;
	struct browser_window *bw = gw->bw;

	if (cbi->event->type != NSFB_EVENT_KEY_UP)
		return 0;

	if (browser_window_forward_available(bw))
		browser_window_history_forward(bw, false);

	fb_update_back_forward(gw);
	return 1;

}

static void gui_window_stop_throbber(struct gui_window *gw);

/* combined stop/reload button: stop while loading, reload when idle.
 *
 * Takes the gui_window (not the bare browser_window) so the decision uses the
 * same "still loading?" test as the icon -- see nsk_window_loading(). */
static int
fb_reload_stop_click(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	struct gui_window *gw = cbi->context;

	if (cbi->event->type != NSFB_EVENT_KEY_UP)
		return 0;

	if (nsk_window_loading(gw)) {
		browser_window_stop(gw->bw);
		/* The core only stops the throbber when it was the core's own
		 * load that ended; a user stop during sub-resource fetching
		 * would leave it spinning (and the button stuck on Stop). */
		gui_window_stop_throbber(gw);
	} else {
		/* refetch the document only -- images and stylesheets come
		 * from the cache.  Ctrl+F5 does the full refetch. */
		browser_window_reload(gw->bw, false);
	}

	fb_update_back_forward(gw);
	return 1;
}

/* JavaScript enable/disable toggle: flips the enable_js option and
 * swaps the icon (js = on, js_g = off). Enabling reloads the page so scripts
 * run right away; disabling only reports in the status bar -- scripts that
 * already ran cannot be taken back, and a reload would throw away the page the
 * user is looking at.
 *
 * The new state is written straight back into res/settings.cfg. This is a
 * deliberate preference, not a scratch toggle like F1/F2: leaving it in the
 * option table only meant that turning JavaScript off and closing the browser
 * brought it back on next launch. Only the enable_js line is rewritten, so a
 * session's other runtime toggles are not committed as a side effect. */
static int
fb_js_toggle_click(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	struct gui_window *gw = cbi->context;
	bool enabled;
	char *options;

	if (cbi->event->type != NSFB_EVENT_KEY_UP)
		return 0;

	enabled = !nsoption_bool(enable_js);
	nsoption_set_bool(enable_js, enabled);

	options = filepath_find(respaths, "settings.cfg");
	if (options != NULL) {
		nsoption_update(options, nsoptions, nsoptions_default,
				"enable_js");
		free(options);
	}

	if (gw->js_toggle != NULL)
		fbtk_set_bitmap(gw->js_toggle, enabled ? &js : &js_g);

	if (enabled) {
		/* re-parse the current page with scripting on; the
		 * sub-resources are unaffected, so keep them cached */
		if (gw->bw != NULL)
			browser_window_reload(gw->bw, false);
	} else {
		nsk_notify(gw, "JavaScript disabled (applies to next page)");
	}

	return 1;
}


/* Copy the configured download directory into the buffer the download table
 * and the context menu join filenames onto. Any trailing slash is stripped so
 * those "%s/%s" joins stay well formed. Called at startup and again whenever
 * the setting changes, so a new path takes effect without a restart. */
void nsk_apply_download_path(void)
{
	if (nsoption_charp(download_path) != NULL &&
	    nsoption_charp(download_path)[0] != '\0') {
		size_t len;

		snprintf(nsk_download_dir, sizeof(nsk_download_dir), "%s",
			 nsoption_charp(download_path));
		len = strlen(nsk_download_dir);
		while (len > 1 && nsk_download_dir[len - 1] == '/')
			nsk_download_dir[--len] = '\0';
	} else {
		snprintf(nsk_download_dir, sizeof(nsk_download_dir), "%s",
			 KOLIBRI_DL_DIR_DEFAULT);
	}
}


/* Re-apply the settings the frontend copies out of the option table.
 *
 * main() reads several options once into places the fast paths can use
 * without a lookup -- the download directory, the plotter's smoothing flag,
 * the log switch, the ad blocker's enable. Editing those on about:settings
 * only moved the option, so the toolbar and the fetch path went on using the
 * startup copy: turning JavaScript off left the toolbar showing it on, and a
 * new download_path was ignored until the next launch. The settings page
 * calls this after a save so the copies catch up.
 *
 * Called from content/fetchers/about/settings.c, which is core code and has
 * no frontend header to include -- it declares this the same way core css.c
 * declares nsk_log(). Anything read only at startup (the caches, the fonts,
 * the ad-block stylesheet) still needs a restart; this is only the state the
 * port can move under a running window. */
/* The scale option the open tabs were last given (main() sets it from
 * settings.cfg): a save that leaves it alone must not undo a tab's Ctrl+/-. */
static int nsk_scale_applied = 100;

void nsk_settings_applied(void)
{
	struct gui_window *g;
	bool rescale = (nsoption_int(scale) != nsk_scale_applied);

	nsk_scale_applied = nsoption_int(scale);

	nsk_apply_download_path();

	/* Scaling happens during the plot, so a redraw is all it takes. */
	nsfb_plot_smooth_scale = nsoption_fast_off(img_smoothing);

	/* Test mode logs too, into <shot>.log -- see the log-open block in
	 * main(). This used to force it off here and in main(), which is why
	 * an autotest run's log stopped after the four startup lines written
	 * before the options were parsed. */
	nsk_log_set_enabled(nsoption_bool(enable_log));

	/* The blocklist is only read at startup when blocking was on then, so
	 * switching it on now may be the first time it is needed. init() is
	 * idempotent and cheap once loaded. */
	if (nsoption_bool(js_adblock)) {
		if (nsk_adblock_enabled() == false) {
			nsk_adblock_init();
		}
		nsk_adblock_set_enabled(true);
	} else {
		nsk_adblock_set_enabled(false);
	}

	/* Every window carries its own copy of the toolbar, and page zoom is a
	 * property of each browsing context rather than of the option -- so
	 * the option is pushed into the tabs only when it was the thing that
	 * changed, and a save of anything else keeps each tab's own zoom. */
	for (g = window_list; g != NULL; g = g->next) {
		if (g->js_toggle != NULL) {
			fbtk_set_bitmap(g->js_toggle,
					nsoption_bool(enable_js) ? &js : &js_g);
		}
		if (rescale && g->bw != NULL) {
			/* absolute, the way Ctrl+0 sets it */
			browser_window_set_scale(g->bw,
					(float)nsoption_int(scale) / 100.0,
					true);
		}
		if (g->browser != NULL) {
			fbtk_request_redraw(g->browser);
		}
	}
}


/* stop icon click routine */
static int
fb_stop_click(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	struct browser_window *bw = cbi->context;

	if (cbi->event->type != NSFB_EVENT_KEY_UP)
		return 0;

	browser_window_stop(bw);
	return 0;
}

static int
fb_osk_click(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{

	if (cbi->event->type != NSFB_EVENT_KEY_UP)
		return 0;

	map_osk();

	return 0;
}

/* close browser window icon click routine */
static int
fb_close_click(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	if (cbi->event->type != NSFB_EVENT_KEY_UP)
		return 0;

	fb_complete = true;

	return 0;
}

static int
fb_scroll_callback(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	struct gui_window *gw = cbi->context;

	switch (cbi->type) {
	case FBTK_CBT_SCROLLY:
		widget_scroll_y(gw, cbi->y, true);
		break;

	case FBTK_CBT_SCROLLX:
		widget_scroll_x(gw, cbi->x, true);
		break;

	default:
		break;
	}
	return 0;
}

/* Does the address-bar text carry an explicit URL scheme? "://" (http/https/
 * ftp/file) is case-insensitive by construction; the //-less schemes are
 * matched by prefix. A bare "host:port" has no "://" so is not misread. */
static bool
nsk_has_scheme(const char *t)
{
	if (strstr(t, "://") != NULL)
		return true;
	if (strncmp(t, "about:", 6) == 0)
		return true;
	if (strncmp(t, "data:", 5) == 0)
		return true;
	if (strncmp(t, "mailto:", 7) == 0)
		return true;
	if (strncmp(t, "resource:", 9) == 0)
		return true;
	return false;
}

/* Decide whether address-bar input is a URL to open or text to web-search.
 * Rules: explicit scheme or a leading '/' path -> URL. Any whitespace -> a
 * search. Otherwise it is a URL only if the host part (up to the first
 * /:?#) contains a dot not at either end (host.tld / an IP), or is
 * "localhost"; a bare word like "netsurf" is a search. */
static bool
nsk_is_url(const char *t)
{
	const char *c, *host_end, *dot;

	if (*t == '\0')
		return false;
	if (nsk_has_scheme(t))
		return true;
	if (t[0] == '/')
		return true;
	for (c = t; *c != '\0'; c++)
		if (*c == ' ' || *c == '\t')
			return false;
	if (strncmp(t, "localhost", 9) == 0 &&
	    (t[9] == '\0' || t[9] == ':' || t[9] == '/'))
		return true;

	host_end = t;
	while (*host_end != '\0' && *host_end != '/' && *host_end != ':' &&
	       *host_end != '?' && *host_end != '#')
		host_end++;
	dot = NULL;
	for (c = t; c < host_end; c++)
		if (*c == '.')
			dot = c;
	if (dot == NULL || dot == t || dot + 1 >= host_end)
		return false;
	return true;
}

/* Percent-encode a web-search query into out (spaces -> '+'). out must hold
 * up to 3*strlen(in)+1 bytes. */
static void
nsk_query_encode(const char *in, char *out)
{
	static const char hex[] = "0123456789ABCDEF";
	unsigned char c;

	while ((c = (unsigned char)*in++) != '\0') {
		if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') ||
		    (c >= 'a' && c <= 'z') ||
		    c == '-' || c == '_' || c == '.' || c == '~') {
			*out++ = (char)c;
		} else if (c == ' ') {
			*out++ = '+';
		} else {
			*out++ = '%';
			*out++ = hex[c >> 4];
			*out++ = hex[c & 0x0F];
		}
	}
	*out = '\0';
}

static int
fb_url_enter(void *pw, char *text)
{
	struct browser_window *bw = pw;
	nsurl *url = NULL;
	nserror error;
	char *built = NULL;

	while (*text == ' ' || *text == '\t')
		text++;
	if (*text == '\0')
		return 0;

	if (nsk_is_url(text)) {
		if (text[0] == '/') {
			/* ColibriOS local filesystem path */
			error = netsurf_path_to_nsurl(text, &url);
		} else if (nsk_has_scheme(text)) {
			error = nsurl_create(text, &url);
		} else {
			/* bare host like "kolibrios.org" -> default to http */
			built = malloc(strlen(text) + 8);
			if (built == NULL)
				return 0;
			sprintf(built, "http://%s", text);
			error = nsurl_create(built, &url);
		}
	} else {
		/* Web search. NetSurf has no JS, so use DuckDuckGo's "lite"
		 * endpoint: same results as /html/ but purpose-built for text
		 * browsers and far less likely to throw the bot/captcha wall
		 * that html.duckduckgo.com hits us with. */
		built = malloc(strlen(text) * 3 + 48);
		if (built == NULL)
			return 0;
		strcpy(built, "https://lite.duckduckgo.com/lite/?q=");
		nsk_query_encode(text, built + strlen(built));
		error = nsurl_create(built, &url);
	}

	free(built);

	if (error != NSERROR_OK || url == NULL) {
		fb_warn_user("Errorcode:", messages_get_errorcode(error));
	} else {
		browser_window_navigate(bw, url, NULL, BW_NAVIGATE_HISTORY,
				NULL, NULL, NULL);
		nsurl_unref(url);
	}

	return 0;
}

static int
fb_url_move(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	framebuffer_set_cursor(&caret_image);
	return 0;
}

static int
set_ptr_default_move(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	/* Reset the ColibriOS HARDWARE cursor to the arrow. The port draws the
	 * pointer with the native fn37 cursors (kolibri_gui_set_pointer), NOT
	 * the framebuffer software cursor -- so framebuffer_set_cursor() here was
	 * invisible and the link "hand" set over page content stuck when the
	 * pointer moved onto the UI chrome. */
	kolibri_gui_set_pointer(GUI_POINTER_DEFAULT);
	return 0;
}

static int
fb_localhistory_btn_clik(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	struct gui_window *gw = cbi->context;

	if (cbi->event->type != NSFB_EVENT_KEY_UP)
		return 0;

	fb_local_history_present(fbtk, gw->bw);

	return 0;
}


/* Downloads button: hands the download directory to the system file manager.
 * fn70.7 (kolibri_run) takes the path as the command line, exactly as CEdit
 * and the ktcc samples do. */
static int
fb_dl_click(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	struct gui_window *gw = cbi->context;

	if (cbi->event->type != NSFB_EVENT_KEY_UP)
		return 0;

	if (kolibri_run("/sys/File Managers/Eolite", nsk_download_dir) < 0)
		nsk_notify(gw, "Could not open the downloads folder");

	return 1;
}

/* The hamburger opens the settings page. Deferred through tab_request() for
 * the same reason a tab-strip click is: this runs inside fbtk's click dispatch,
 * and creating a browser window from here rebuilds the very widget tree fbtk is
 * about to touch again. */
static int
fb_hamburger_click(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	if (cbi->event->type != NSFB_EVENT_KEY_UP)
		return 0;

	tab_request(TAB_ACT_SETTINGS, NULL);

	return 1;
}


/* The status strip is split in two, side by side and with no gap: the load
 * progress bar's widget at the left-hand end, the text filling the rest.
 * Between them they cover the strip exactly, which matters because gw->window
 * has no background of its own -- anything neither widget paints keeps the
 * page's old pixels.
 *
 * While nothing is loading the bar draws nothing, and the text takes the whole
 * strip back: it still covers the bar's widget (it is the later sibling, so
 * fbtk paints it last), which is why the two must always be repainted together
 * when the split moves.
 *
 * On a window narrow enough that the two cannot both have their preferred size
 * the text keeps a readable minimum and the bar takes what is left, clipping
 * itself: an unreadable status line is worse than a shortened indicator. */
#define NSK_STATUS_TEXT_MIN 40

static int nsk_progress_width(int statusbar_width)
{
	int w = NSK_PROGRESS_RESERVE;

	if (w > statusbar_width - NSK_STATUS_TEXT_MIN)
		w = statusbar_width - NSK_STATUS_TEXT_MIN;
	/* fbtk reads a width of 0 as "fill to the parent's edge". */
	return (w > 0) ? w : 1;
}

/** Lay one window's status strip out for the bar's current visibility. */
static void nsk_status_layout(struct gui_window *gw)
{
	int furniture = nsoption_int(fb_furniture_size);
	int height, sbw, pw, y;

	if (gw == NULL || gw->window == NULL || gw->status == NULL)
		return;

	height = fbtk_get_height(gw->window);
	sbw = nsoption_int(toolbar_status_size) *
	      fbtk_get_width(gw->window) / 10000;
	y = height - furniture + 1;
	pw = nsk_progress_width(sbw);

	if (gw->progress != NULL)
		fbtk_set_pos_and_size(gw->progress, 0, y, pw, furniture - 1);

	if (nsk_progress_visible()) {
		fbtk_set_pos_and_size(gw->status, pw, y, sbw - pw,
				      furniture - 1);
	} else {
		fbtk_set_pos_and_size(gw->status, 0, y, sbw, furniture - 1);
	}

	/* fbtk_set_pos_and_size() only moves the widget, so ask for both to be
	 * painted -- the bar first (lower sibling), then the text over it. */
	if (gw->progress != NULL)
		fbtk_request_redraw(gw->progress);
	fbtk_request_redraw(gw->status);
}

/* Visibility the strips are currently laid out for. */
static bool nsk_status_layout_shown = false;

/** Re-lay every tab's status strip if the bar has appeared or gone. */
static void nsk_status_layout_sync(void)
{
	struct gui_window *g;

	if (nsk_progress_visible() == nsk_status_layout_shown)
		return;

	nsk_status_layout_shown = nsk_progress_visible();

	/* Every tab, not just the foreground one: a background tab brought
	 * forward later must already be laid out for the state it appears in,
	 * and a redraw request on an unmapped tab costs nothing. */
	for (g = window_list; g != NULL; g = g->next)
		nsk_status_layout(g);
}


/** Create a toolbar window and populate it with buttons.
 *
 * The toolbar layout uses a character to define buttons type and position:
 * b - back
 * l - local history
 * f - forward
 * s - stop 
 * r - refresh
 * u - url bar expands to fit remaining space
 * t - hamburger (was the throbber; see NSFB_TOOLBAR_DEFAULT_LAYOUT)
 * c - close the current window
 *
 * The default layout is "blfsrut" there should be no more than a
 * single url bar entry or behaviour will be undefined.
 *
 * @param gw Parent window 
 * @param toolbar_height The height in pixels of the toolbar
 * @param padding The padding in pixels round each element of the toolbar
 * @param frame_col Frame colour.
 * @param toolbar_layout A string defining which buttons and controls
 *                       should be added to the toolbar. May be empty
 *                       string to disable the bar..
 * 
 */
static fbtk_widget_t *
create_toolbar(struct gui_window *gw, 
	       int toolbar_height, 
	       int padding, 
	       colour frame_col,
	       const char *toolbar_layout)
{
	fbtk_widget_t *toolbar;
	fbtk_widget_t *widget;

	int xpos; /* The position of the next widget. */
	int xlhs = 0; /* extent of the left hand side widgets */
	int xdir = 1; /* the direction of movement + or - 1 */
	const char *itmtype; /* type of the next item */

	if (toolbar_layout == NULL) {
		toolbar_layout = NSFB_TOOLBAR_DEFAULT_LAYOUT;
	}

	NSLOG(netsurf, INFO, "Using toolbar layout %s", toolbar_layout);

	itmtype = toolbar_layout;

	/* check for the toolbar being disabled */
	if ((*itmtype == 0) || (*itmtype == 'q')) {
		return NULL;
	}

	toolbar = fbtk_create_window(gw->window, 0, 0, 0, 
				     toolbar_height, 
				     frame_col);

	if (toolbar == NULL) {
		return NULL;
	}

	fbtk_set_handler(toolbar, 
			 FBTK_CBT_POINTERENTER, 
			 set_ptr_default_move, 
			 NULL);

	/* 1px rules top and bottom, separating the bar from the tab strip
	 * above it and from the page below */
	gw->toolbar_line_top = fbtk_create_fill(toolbar, 0, 0, 0, 1,
						nsk_col.line);
	gw->toolbar_line = fbtk_create_fill(toolbar, 0, toolbar_height - 1,
					    0, 1, nsk_col.line);
	/* Under the active tab: no rule, a light row below. Placed by
	 * tabbar_rebuild(); 1px wide until then (0 would mean full width). */
	gw->toolbar_tab_gap = fbtk_create_fill(toolbar, 0, 0, 1, 1,
					       NSK_TAB_ACTIVE);
	gw->toolbar_tab_lit = fbtk_create_fill(toolbar, 0, 1, 1, 1,
					       nsk_col.light);


	xpos = padding;

	/* loop proceeds creating widget on the left hand side until
	 * it runs out of layout or encounters a url bar declaration
	 * wherupon it works backwards from the end of the layout
	 * untill the space left is for the url bar
	 */
	while ((itmtype >= toolbar_layout) && 
	       (*itmtype != 0) && 
	       (xdir !=0)) {

		NSLOG(netsurf, INFO, "toolbar adding %c", *itmtype);


		switch (*itmtype) {

		case 'b': /* back */
			widget = fbtk_create_button(toolbar, 
						    (xdir == 1) ? xpos : 
						     xpos - left_arrow.width, 
						    padding, 
						    left_arrow.width, 
						    -padding, 
						    frame_col, 
						    &left_arrow, 
						    fb_leftarrow_click, 
						    gw);
			gw->back = widget; /* keep reference */
			break;

		case 'l': /* local history */
			widget = fbtk_create_button(toolbar,
						    (xdir == 1) ? xpos : 
						     xpos - history_image.width,
						    padding,
						    history_image.width,
						    -padding,
						    frame_col,
						    &history_image,
						    fb_localhistory_btn_clik,
						    gw);
			gw->history = widget;
			break;

		case 'f': /* forward */
			widget = fbtk_create_button(toolbar,
						    (xdir == 1)?xpos : 
						     xpos - right_arrow.width,
						    padding,
						    right_arrow.width,
						    -padding,
						    frame_col,
						    &right_arrow,
						    fb_rightarrow_click,
						    gw);
			gw->forward = widget;
			break;

		case 'c': /* close the current window */
			widget = fbtk_create_button(toolbar,
						    (xdir == 1)?xpos : 
						     xpos - stop_image.width,
						    padding,
						    stop_image.width,
						    -padding,
						    frame_col,
						    &stop_image,
						    fb_close_click,
						    gw->bw);
			gw->close = widget;
			break;

		case 's': /* stop  */
			widget = fbtk_create_button(toolbar,
						    (xdir == 1)?xpos : 
						     xpos - stop_image.width,
						    padding,
						    stop_image.width,
						    -padding,
						    frame_col,
						    &stop_image,
						    fb_stop_click,
						    gw->bw);
			gw->stop = widget;
			break;

		case 'r': /* reload */
			widget = fbtk_create_button(toolbar,
						    (xdir == 1)?xpos : 
						     xpos - reload.width,
						    padding,
						    reload.width,
						    -padding,
						    frame_col,
						    &reload,
						    fb_reload_stop_click,
						    gw);
			gw->reload = widget;
			break;

		case 't': /* hamburger */
			widget = nsk_hamburger_create(toolbar,
						      (xdir == 1)?xpos :
						       xpos - NSK_HAMBURGER_W,
						      padding,
						      NSK_HAMBURGER_W,
						      -padding,
						      fb_hamburger_click,
						      gw);
			gw->hamburger = widget;
			break;

		case 'j': /* JavaScript enable/disable toggle */
			widget = fbtk_create_button(toolbar,
						    (xdir == 1)?xpos :
						     xpos - js.width,
						    padding,
						    js.width,
						    -padding,
						    frame_col,
						    nsoption_bool(enable_js) ?
						     &js : &js_g,
						    fb_js_toggle_click,
						    gw);
			gw->js_toggle = widget;
			break;

		case 'd': /* open the downloads folder */
			widget = fbtk_create_button(toolbar,
						    (xdir == 1)?xpos :
						     xpos - dl.width,
						    padding,
						    dl.width,
						    -padding,
						    frame_col,
						    &dl,
						    fb_dl_click,
						    gw);
			gw->dl_button = widget;
			break;


		case 'u': /* url bar*/
			if (xdir == -1) {
				/* met the u going backwards add url
				 * now we know available extent 
				 */ 

				widget = fbtk_create_writable_text(toolbar,
						   xlhs,
						   padding,
						   xpos - xlhs,
						   -padding,
						   FB_FIELD_COLOUR,
						   FB_FIELD_TEXT,
						   true,
						   fb_url_enter,
						   gw->bw);

				fbtk_set_text_font_pt_adjust(widget,
						 NSK_URL_FONT_SMALLER);

				fbtk_set_handler(widget,
						 FBTK_CBT_POINTERENTER,
						 fb_url_move, gw->bw);

				gw->url = widget; /* keep reference */

				/* toolbar is complete */
				xdir = 0;
				break;
			}
			/* met url going forwards, note position and
			 * reverse direction 
			 */
			itmtype = toolbar_layout + strlen(toolbar_layout);
			xdir = -1;
			xlhs = xpos;
			xpos = (2 * fbtk_get_width(toolbar));
			widget = toolbar;
			break;

		default:
			widget = NULL;
			xdir = 0;
			NSLOG(netsurf, INFO,
			      "Unknown element %c in toolbar layout",
			      *itmtype);
		        break;

		}

		if (widget != NULL) {
			xpos += (xdir * (fbtk_get_width(widget) +
					 nsk_toolbar_gap(*itmtype, xdir, padding)));
		}

		NSLOG(netsurf, INFO, "xpos is %d", xpos);

		itmtype += xdir;
	}

	fbtk_set_mapping(toolbar, true);


	return toolbar;
}


/** Resize a toolbar.
 *
 * @param gw Parent window
 * @param toolbar_height The height in pixels of the toolbar
 * @param padding The padding in pixels round each element of the toolbar
 * @param toolbar_layout A string defining which buttons and controls
 *                       should be added to the toolbar. May be empty
 *                       string to disable the bar.
 */
static void
resize_toolbar(struct gui_window *gw,
	       int toolbar_height,
	       int padding,
	       const char *toolbar_layout)
{
	fbtk_widget_t *widget;

	int xpos; /* The position of the next widget. */
	int xlhs = 0; /* extent of the left hand side widgets */
	int xdir = 1; /* the direction of movement + or - 1 */
	const char *itmtype; /* type of the next item */
	int x = 0, y = 0, w = 0, h = 0;

	if (gw->toolbar == NULL) {
		return;
	}

	if (toolbar_layout == NULL) {
		toolbar_layout = NSFB_TOOLBAR_DEFAULT_LAYOUT;
	}

	itmtype = toolbar_layout;

	if (*itmtype == 0) {
		return;
	}

	fbtk_set_pos_and_size(gw->toolbar, 0, 0, 0, toolbar_height);
	if (gw->toolbar_line_top != NULL)
		fbtk_set_pos_and_size(gw->toolbar_line_top, 0, 0, 0, 1);
	if (gw->toolbar_line != NULL) {
		fbtk_set_pos_and_size(gw->toolbar_line, 0, toolbar_height - 1,
				      0, 1);
	}

	xpos = padding;

	/* loop proceeds creating widget on the left hand side until
	 * it runs out of layout or encounters a url bar declaration
	 * wherupon it works backwards from the end of the layout
	 * untill the space left is for the url bar
	 */
	/* `*itmtype != 0` as in create_toolbar(): a layout with no 'u' (the
	 * only item that turns the walk around) ran past the string's end. */
	while (itmtype >= toolbar_layout && *itmtype != 0 && xdir != 0) {

		switch (*itmtype) {
		case 'b': /* back */
			widget = gw->back;
			x = (xdir == 1) ? xpos : xpos - left_arrow.width;
			y = padding;
			w = left_arrow.width;
			h = -padding;
			break;

		case 'l': /* local history */
			widget = gw->history;
			x = (xdir == 1) ? xpos : xpos - history_image.width;
			y = padding;
			w = history_image.width;
			h = -padding;
			break;

		case 'f': /* forward */
			widget = gw->forward;
			x = (xdir == 1) ? xpos : xpos - right_arrow.width;
			y = padding;
			w = right_arrow.width;
			h = -padding;
			break;

		case 'c': /* close the current window */
			widget = gw->close;
			x = (xdir == 1) ? xpos : xpos - stop_image.width;
			y = padding;
			w = stop_image.width;
			h = -padding;
			break;

		case 's': /* stop  */
			widget = gw->stop;
			x = (xdir == 1) ? xpos : xpos - stop_image.width;
			y = padding;
			w = stop_image.width;
			h = -padding;
			break;

		case 'r': /* reload */
			widget = gw->reload;
			x = (xdir == 1) ? xpos : xpos - reload.width;
			y = padding;
			w = reload.width;
			h = -padding;
			break;

		case 't': /* hamburger */
			widget = gw->hamburger;
			x = (xdir == 1) ? xpos : xpos - NSK_HAMBURGER_W;
			y = padding;
			w = NSK_HAMBURGER_W;
			h = -padding;
			break;

		case 'j': /* JavaScript enable/disable toggle */
			widget = gw->js_toggle;
			x = (xdir == 1) ? xpos : xpos - js.width;
			y = padding;
			w = js.width;
			h = -padding;
			break;

		case 'd': /* downloads folder */
			widget = gw->dl_button;
			x = (xdir == 1) ? xpos : xpos - dl.width;
			y = padding;
			w = dl.width;
			h = -padding;
			break;

		case 'u': /* url bar*/
			if (xdir == -1) {
				/* met the u going backwards add url
				 * now we know available extent
				 */
				widget = gw->url;
				x = xlhs;
				y = padding;
				w = xpos - xlhs;
				h = -padding;

				/* toolbar is complete */
				xdir = 0;
				break;
			}
			/* met url going forwards, note position and
			 * reverse direction
			 */
			itmtype = toolbar_layout + strlen(toolbar_layout);
			xdir = -1;
			xlhs = xpos;
			w = fbtk_get_width(gw->toolbar);
			xpos = 2 * w;
			widget = gw->toolbar;
			break;

		default:
			widget = NULL;
		        break;

		}

		if (widget != NULL) {
			if (widget != gw->toolbar)
				fbtk_set_pos_and_size(widget, x, y, w, h);
			xpos += xdir * (w + nsk_toolbar_gap(*itmtype, xdir, padding));
		}

		itmtype += xdir;
	}
}

/** Routine called when "stripped of focus" event occours for browser widget.
 *
 * @param widget The widget reciving "stripped of focus" event.
 * @param cbi The callback parameters.
 * @return The callback result.
 */
static int
fb_browser_window_strip_focus(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	fbtk_set_caret(widget, false, 0, 0, 0, NULL);

	return 0;
}

static void
create_browser_widget(struct gui_window *gw, int toolbar_height,
		      int right_width, int bottom_height)
{
	struct browser_widget_s *browser_widget;
	browser_widget = calloc(1, sizeof(struct browser_widget_s));

	/* One row short of the bottom furniture: that row carries the rule
	 * above the status bar (gw->status_line). */
	gw->browser = fbtk_create_user(gw->window,
				       0,
				       toolbar_height,
				       -right_width,
				       -bottom_height,
				       browser_widget);

	fbtk_set_handler(gw->browser, FBTK_CBT_REDRAW, fb_browser_window_redraw, gw);
	fbtk_set_handler(gw->browser, FBTK_CBT_DESTROY, fb_browser_window_destroy, gw);
	fbtk_set_handler(gw->browser, FBTK_CBT_INPUT, fb_browser_window_input, gw);

	/* Focus-independent keys. Idempotent, so re-registering per window is
	 * harmless; the handler works off active_gw, not this one. */
	fbtk_set_global_input(nsk_global_input, NULL);
	fbtk_set_handler(gw->browser, FBTK_CBT_CLICK, fb_browser_window_click, gw);
	fbtk_set_handler(gw->browser, FBTK_CBT_STRIP_FOCUS, fb_browser_window_strip_focus, gw);
	fbtk_set_handler(gw->browser, FBTK_CBT_POINTERMOVE, fb_browser_window_move, gw);
	/* When the pointer leaves the page content for any UI widget (toolbar
	 * button, tab strip, scrollbar...), reset the cursor to the arrow. The
	 * content sets a link "hand" over anchors and only updates while the
	 * pointer is over it, so without this the hand stuck on the chrome. A UI
	 * widget that wants its own cursor sets it in its POINTERENTER, which
	 * fires after this LEAVE. */
	fbtk_set_handler(gw->browser, FBTK_CBT_POINTERLEAVE, set_ptr_default_move, gw);
}

static void
resize_browser_widget(struct gui_window *gw, int x, int y,
		int width, int height)
{
	fbtk_set_pos_and_size(gw->browser, x, y, width, height);
	browser_window_schedule_reformat(gw->bw);
}

/**
 * Show or hide the horizontal scrollbar.
 *
 * The rule along the top of the background strip is the bar's own top border
 * when the bar is up; with the bar down that border would go with it and the
 * strip would run into the page unseparated, so the background draws the rule
 * itself instead. Exactly one of the two is painting that row at any time.
 */
static void
nsk_show_hscroll(struct gui_window *gw, bool show)
{
	fbtk_set_scroll_mapping(gw->hscroll, show);
	fbtk_set_fill_topline(gw->hscroll_bg, show ? 0 : nsk_col.line);
}

/**
 * Show or hide the vertical scrollbar.
 *
 * A frameset page never scrolls itself -- its frames do, each with its own
 * bar -- so the window bar sat empty and dead beside the frame's live one
 * (websdr.org: <frameset rows="100%,*">). Hidden, its column goes to the
 * page and the frame's bar lands at the window edge, as in other browsers.
 */
static void
nsk_show_vscroll(struct gui_window *gw, bool show)
{
	int furniture_width = nsoption_int(fb_furniture_size);
	int vfurniture = furniture_width - NSK_VSCROLL_NARROWER;
	int toolbar_height = (gw->toolbar != NULL) ?
			     fbtk_get_height(gw->toolbar) : 0;

	if (gw->vscroll_off == !show)
		return;
	gw->vscroll_off = !show;

	fbtk_set_scroll_mapping(gw->vscroll, show);
	resize_browser_widget(gw, 0, toolbar_height,
			fbtk_get_width(gw->window) -
				(show ? vfurniture : 0) - NSK_RIGHT_MARGIN,
			fbtk_get_height(gw->window) - furniture_width -
				toolbar_height);
	fbtk_request_redraw(gw->window);
}

static void
create_normal_browser_window(struct gui_window *gw, int furniture_width)
{
	fbtk_widget_t *widget;
	fbtk_widget_t *toolbar;
	int statusbar_width = 0;
	int toolbar_height = nsoption_int(fb_toolbar_size) + NSK_TOOLBAR_EXTRA;
	/* the vertical bar is narrower than the horizontal furniture */
	int vfurniture = furniture_width - NSK_VSCROLL_NARROWER;
	int hfurniture = furniture_width - NSK_HSCROLL_SHORTER;

	NSLOG(netsurf, INFO, "Normal window");

	/* Sit below the shared tab strip; when the find bar is open reserve
	 * NSK_SEARCH_H at the bottom for it (negative height subtracts from the
	 * parent edge), otherwise height 0 = fill to the bottom. */
	gw->window = fbtk_create_window(fbtk, 0, NSK_TABBAR_HEIGHT, 0,
					search_shown ? -NSK_SEARCH_H : 0, 0);

	statusbar_width = nsoption_int(toolbar_status_size) *
		fbtk_get_width(gw->window) / 10000;

	/* toolbar */
	toolbar = create_toolbar(gw, 
				 toolbar_height, 
				 NSK_TOOLBAR_PADDING, 
				 FB_FRAME_COLOUR, 
				 nsoption_charp(fb_toolbar_layout));
	gw->toolbar = toolbar;
	nsk_board("NS: toolbar ok\n");

	/* set the actually created toolbar height */
	if (toolbar != NULL) {
		toolbar_height = fbtk_get_height(toolbar);
	} else {
		toolbar_height = 0;
	}

	/* 1px rule closing the page off from the status strip; it occupies the
	 * row the status bar was shortened by, so nothing is left unpainted */
	gw->status_line = fbtk_create_fill(gw->window, 0,
					   fbtk_get_height(gw->window) -
						   furniture_width,
					   0, 1, nsk_col.line);

	/* Status strip: a pixel shorter than the rest of the bottom furniture,
	 * sitting on its lower edge. The load progress bar takes its left-hand
	 * end while a load runs; nsk_status_layout() below settles which of the
	 * two owns what. The bar is created FIRST so the text is the later
	 * sibling and is painted over it. */
	gw->progress = nsk_progress_create(gw->window,
					   0,
					   fbtk_get_height(gw->window) -
						furniture_width + 1,
					   nsk_progress_width(statusbar_width),
					   furniture_width - 1);

	gw->status = fbtk_create_text(gw->window,
				      0,
				      fbtk_get_height(gw->window) - furniture_width + 1,
				      statusbar_width,
				      furniture_width - 1,
				      FB_FRAME_COLOUR, FB_FRAME_TEXT,
				      false);
	fbtk_set_text_font_pt_adjust(gw->status, NSK_STATUS_FONT_SMALLER);
	fbtk_set_handler(gw->status, FBTK_CBT_POINTERENTER, set_ptr_default_move, NULL);

	nsk_status_layout(gw);

	NSLOG(netsurf, INFO, "status bar %p at %d,%d", gw->status,
	      fbtk_get_absx(gw->status), fbtk_get_absy(gw->status));

	/* Background fill behind the horizontal scrollbar, so hiding the
	 * scrollbar (when the page fits horizontally) reveals plain furniture
	 * colour instead of the scrollbar's stale pixels -- the window is a
	 * bare container and does not repaint that strip itself. */
	gw->hscroll_bg = fbtk_create_fill(gw->window,
					  statusbar_width,
					  fbtk_get_height(gw->window) - furniture_width,
					  fbtk_get_width(gw->window) - statusbar_width - vfurniture - NSK_RIGHT_MARGIN,
					  furniture_width,
					  FB_FRAME_COLOUR);
	fbtk_set_handler(gw->hscroll_bg, FBTK_CBT_POINTERENTER,
			 set_ptr_default_move, NULL);

	/* create horizontal scrollbar */
	gw->hscroll = fbtk_create_hscroll(gw->window,
					  statusbar_width,
					  fbtk_get_height(gw->window) - furniture_width,
					  fbtk_get_width(gw->window) - statusbar_width - vfurniture - NSK_RIGHT_MARGIN,
					  hfurniture,
					  FB_SCROLL_COLOUR,
					  FB_FRAME_COLOUR,
					  fb_scroll_callback,
					  gw);

	/* Start hidden. It used to be created mapped and unmapped again by the
	 * first gui_window_update_extent(), which flashed a full-width bar
	 * across the bottom of every window for a frame or two on startup. */
	nsk_show_hscroll(gw, false);

	/* Fill the bottom right corner. Unlike hscroll_bg this one starts a row
	 * lower, at height - hfurniture: the vertical bar shares that column and
	 * its last row IS its bottom border, so a full-height corner fill sat on
	 * top of it and the down button came out with no bottom edge at all. */

	if (nsoption_bool(fb_osk) == true) {
		widget = fbtk_create_text_button(gw->window,
						 fbtk_get_width(gw->window) - vfurniture - NSK_RIGHT_MARGIN,
						 fbtk_get_height(gw->window) - hfurniture,
						 vfurniture,
						 hfurniture,
						 FB_BUTTON_COLOUR, FB_BUTTON_TEXT,
						 fb_osk_click,
						 NULL);
		widget = fbtk_create_button(gw->window,
				fbtk_get_width(gw->window) - vfurniture - NSK_RIGHT_MARGIN,
				fbtk_get_height(gw->window) - hfurniture,
				vfurniture,
				hfurniture,
				FB_FRAME_COLOUR,
				&osk_image,
				fb_osk_click,
				NULL);
	} else {
		widget = fbtk_create_fill(gw->window,
					  fbtk_get_width(gw->window) - vfurniture - NSK_RIGHT_MARGIN,
					  fbtk_get_height(gw->window) - hfurniture,
					  vfurniture,
					  hfurniture,
					  FB_FRAME_COLOUR);

		fbtk_set_handler(widget, FBTK_CBT_POINTERENTER, set_ptr_default_move, NULL);
	}

	gw->bottom_right = widget;

	/* create vertical scrollbar */
	gw->vscroll = fbtk_create_vscroll(gw->window,
					  fbtk_get_width(gw->window) - vfurniture - NSK_RIGHT_MARGIN,
					  toolbar_height - 1,
					  vfurniture,
					  fbtk_get_height(gw->window) - toolbar_height - furniture_width + 2,
					  FB_SCROLL_COLOUR,
					  FB_FRAME_COLOUR,
					  fb_scroll_callback,
					  gw);

	/* browser widget */
	create_browser_widget(gw, toolbar_height, vfurniture + NSK_RIGHT_MARGIN,
			      furniture_width);

	/* Painted strip along the right edge; see NSK_RIGHT_MARGIN. Starts on
	 * row 1, not row 0: row 0 is the toolbar's top rule, which separates the
	 * bar from the tab strip. The strip is created last, so covering that
	 * row left the rule a pixel short of the full-width tab strip above. */
	gw->right_edge = NSK_RIGHT_MARGIN == 0 ? NULL :
		fbtk_create_fill(gw->window,
				 fbtk_get_width(gw->window) - NSK_RIGHT_MARGIN,
				 1, NSK_RIGHT_MARGIN, 0,
				 FB_FRAME_COLOUR);

	/* Give browser_window's user widget input focus */
	fbtk_set_focus(gw->browser);
}

/* Skin changed: re-read the palette and give each window's furniture the
 * colour of the role it was created with (create_normal_browser_window).
 * In the split only the status bar, the scrollbars and the corner of the
 * page process are on screen; the toolbar is the window process's. */
static void nsk_recolour_windows(void)
{
	struct nsk_syscolours old;
	struct gui_window *gw;

	if (!nsk_syscolours_refresh(&old))
		return;
	for (gw = window_list; gw != NULL; gw = gw->next) {
		fbtk_set_bg(gw->status_line, nsk_col.line);
		fbtk_set_bg(gw->status, FB_FRAME_COLOUR);
		fbtk_set_fg(gw->status, FB_FRAME_TEXT);
		fbtk_set_bg(gw->hscroll_bg, FB_FRAME_COLOUR);
		if (fbtk_get_fill_topline(gw->hscroll_bg) != 0) /* bar hidden */
			fbtk_set_fill_topline(gw->hscroll_bg, nsk_col.line);
		fbtk_set_scroll_colours(gw->hscroll, FB_SCROLL_COLOUR,
					FB_FRAME_COLOUR);
		fbtk_set_scroll_colours(gw->vscroll, FB_SCROLL_COLOUR,
					FB_FRAME_COLOUR);
		fbtk_set_bg(gw->bottom_right, FB_FRAME_COLOUR);
		fbtk_set_bg(gw->right_edge, FB_FRAME_COLOUR);
	}
	if (nsk_split_role != NSK_SPLIT_WORKER)
		tabbar_rebuild();
	fbtk_request_redraw(fbtk);
}

static void
resize_normal_browser_window(struct gui_window *gw, int furniture_width)
{
	bool resized;
	int width, height;
	int statusbar_width;
	/* NULL when the layout option disables the toolbar ("q"). */
	int toolbar_height = (gw->toolbar != NULL) ?
			     fbtk_get_height(gw->toolbar) : 0;
	int vfurniture = furniture_width - NSK_VSCROLL_NARROWER;
	int hfurniture = furniture_width - NSK_HSCROLL_SHORTER;

	/* Resize the main window widget (below the tab strip; reserve room at
	 * the bottom for the find bar when it is open). */
	resized = fbtk_set_pos_and_size(gw->window, 0, NSK_TABBAR_HEIGHT,
					0, search_shown ? -NSK_SEARCH_H : 0);
	if (!resized)
		return;

	width = fbtk_get_width(gw->window);
	height = fbtk_get_height(gw->window);
	statusbar_width = nsoption_int(toolbar_status_size) * width / 10000;

	resize_toolbar(gw, toolbar_height, NSK_TOOLBAR_PADDING,
			nsoption_charp(fb_toolbar_layout));
	nsk_status_layout(gw);
	fbtk_set_pos_and_size(gw->hscroll_bg,
			statusbar_width, height - furniture_width,
			width - statusbar_width - vfurniture - NSK_RIGHT_MARGIN,
			furniture_width);
	fbtk_reposition_hscroll(gw->hscroll,
			statusbar_width, height - furniture_width,
			width - statusbar_width - vfurniture - NSK_RIGHT_MARGIN,
			hfurniture);
	fbtk_set_pos_and_size(gw->bottom_right,
			width - vfurniture - NSK_RIGHT_MARGIN,
			height - hfurniture,
			vfurniture, hfurniture);
	fbtk_reposition_vscroll(gw->vscroll,
			width - vfurniture - NSK_RIGHT_MARGIN,
			toolbar_height - 1, vfurniture,
			height - toolbar_height - furniture_width + 2);
	if (gw->right_edge != NULL) {
		fbtk_set_pos_and_size(gw->right_edge,
				      width - NSK_RIGHT_MARGIN, 1,
				      NSK_RIGHT_MARGIN, height - 1);
	}
	if (gw->status_line != NULL) {
		fbtk_set_pos_and_size(gw->status_line, 0,
				      height - furniture_width, 0, 1);
	}

	resize_browser_widget(gw,
			0, toolbar_height,
			width - (gw->vscroll_off ? 0 : vfurniture) -
				NSK_RIGHT_MARGIN,
			height - furniture_width - toolbar_height);
}

/* ------------------------------------------------------------------ */
/* WebView-style tab strip                                             */
/*                                                                     */
/* Every core browser_window is one tab. All tabs share the single     */
/* ColibriOS OS window: only the active tab's widget tree is mapped,    */
/* the rest are hidden (fbtk_set_mapping false). A horizontal strip     */
/* across the top lists the tabs -- design and behaviour modelled on    */
/* the ColibriOS WebView browser, colours mapped to the NetSurf palette:*/
/*   left-click a tab   -> switch to it                                 */
/*   middle-click a tab -> close it                                     */
/*   [x] on a tab       -> close it                                     */
/*   [+]                -> new tab (home page)                          */
/* and middle-clicking a page link opens it in a background tab.        */
/* ------------------------------------------------------------------ */

static void tabbar_rebuild(void);
static void tab_switch_to(struct gui_window *gw);
static void tab_open_home(void);
static int tab_body_click(fbtk_widget_t *widget, fbtk_callback_info *cbi);
static int tab_close_click(fbtk_widget_t *widget, fbtk_callback_info *cbi);
static int tab_newtab_click(fbtk_widget_t *widget, fbtk_callback_info *cbi);

static int
tab_count(void)
{
	struct gui_window *g;
	int n = 0;
	for (g = window_list; g != NULL; g = g->next)
		n++;
	return n;
}

/* The tab to activate when gw goes away: prefer the left neighbour. */
static struct gui_window *
tab_neighbor(struct gui_window *gw)
{
	if (gw->prev != NULL)
		return gw->prev;
	return gw->next;
}

/* ---- background tabs ---------------------------------------------------
 *
 * All tabs share one scheduler. Nothing ever asked whether the window a timer
 * belongs to is the one on screen, so a backgrounded page kept its full timer
 * rate for as long as it stayed open -- and since requestAnimationFrame is a
 * 16ms setTimeout chain in polyfill.js, one hidden tab running an rAF loop
 * (a carousel, a scroll-spy, an analytics poller) burned ~60 callbacks a
 * second forever. The tab in front then shared what was left: schedule_run()
 * fires the whole due list before framebuffer_run() reads the keyboard, so
 * the cost lands on the foreground tab's input latency, on a tab that may
 * have nothing on it at all.
 *
 * Two halves, below and in Window.bnd / polyfill.js:
 *
 *  - a hard floor on background timer intervals, which does not need the page
 *    to cooperate (NSK_BG_TIMER_FLOOR_MS);
 *  - a truthful document.hidden plus a real visibilitychange, so a page that
 *    knows how to stop does stop.
 */
#define NSK_BG_TIMER_FLOOR_MS 1000

/* Find the tab a core browser_window belongs to; NULL if it is not in a tab
 * (an iframe of a window already torn down). Iframes resolve to their tab. */
static struct gui_window *
gw_from_bw(struct browser_window *bw)
{
	struct browser_window *root;
	struct gui_window *g;

	if (bw == NULL)
		return NULL;

	for (root = bw; browser_window_get_parent(root) != NULL;
	     root = browser_window_get_parent(root))
		;

	for (g = window_list; g != NULL; g = g->next) {
		if (g->bw == root)
			return g;
	}
	return NULL;
}

/* Exported to the JS glue (Window.bnd): is this window off screen? */
bool nsk_bw_is_background(struct browser_window *bw);
bool nsk_bw_is_background(struct browser_window *bw)
{
	struct gui_window *g = gw_from_bw(bw);

	return (g != NULL) && (g != active_gw);
}

/* Exported to the JS glue (Window.bnd): the shortest timer interval this
 * window may have right now, in ms. 0 means "no floor".
 *
 * A background tab that is still LOADING is exempt: the user opened it with a
 * middle click precisely so it would be ready when they get to it, and the
 * load's own machinery (llcache catch-up, object settle, script execution)
 * runs on these same timers. Throttling starts when the load finishes. */
int nsk_bw_timer_floor_ms(struct browser_window *bw);
int nsk_bw_timer_floor_ms(struct browser_window *bw)
{
	struct gui_window *g = gw_from_bw(bw);

	if (g == NULL || g == active_gw || g->loading)
		return 0;

	return NSK_BG_TIMER_FLOOR_MS;
}

/* Tell a tab's page that it went off screen or came back.
 *
 * Only the top-level content: each iframe has its own JS thread and its own
 * document, and the polyfill's getter reads the live state through
 * __nsPageHidden() anyway -- what an iframe misses is the transition event,
 * which no page here has been seen to listen for from inside a frame. */
static void
kolibri_fire_visibility_event(struct gui_window *gw, bool hidden)
{
	struct hlcache_handle *h;
	struct content *c;

	if (gw == NULL || gw->bw == NULL)
		return;

	/* While a navigation is in flight, current_content is the OUTGOING
	 * document -- it stays alive (and scripted) until the new one is
	 * ready, which here can be minutes, not the seconds a commit-bounded
	 * browser allows it. Telling that doomed document it became visible
	 * re-runs whatever its visibilitychange listeners do -- and cnn.com's
	 * auto-refresh module answers by re-navigating to ?refresh=1, so
	 * every tab switch back during the load restarted the load: an
	 * endless "Connecting...". The incoming document doesn't need the
	 * transition either way; it reads the live state via
	 * __nsPageHidden(). */
	if (gw->loading)
		return;

	h = browser_window_get_content(gw->bw);
	if (h == NULL)
		return;

	c = hlcache_handle_get_content(h);
	if (c == NULL)
		return;

	/* html_set_page_visibility() vets the content itself -- see the
	 * content_get_type() note in kolibri_fire_scroll_event(). */
	html_set_page_visibility(c, hidden);
}

static void
tab_switch_to(struct gui_window *gw)
{
	if (gw == NULL)
		return;
	if (gw != active_gw) {
		struct gui_window *prev = active_gw;

		if (active_gw != NULL)
			fbtk_set_mapping(active_gw->window, false);
		active_gw = gw;
		fbtk_set_mapping(gw->window, true);
		fbtk_set_focus(gw->browser);
		/* Two-process browser: this tab has its own frame; paint
		 * all of it there, the window shows that slot now. */
		if (nsk_split_role == NSK_SPLIT_WORKER) {
			nsk_split_select_slot(gw->split_slot);
			fbtk_request_redraw(fbtk);
		}
		/* Every tab has a progress bar in its own status strip, but
		 * the load state behind them is one thing; point it at the
		 * strip that is actually on screen. */
		nsk_progress_attach(gw->progress);

		/* After active_gw has moved, so both pages see the state the
		 * getters will report. */
		if (prev != NULL)
			kolibri_fire_visibility_event(prev, true);
		kolibri_fire_visibility_event(gw, false);
	}
	tabbar_rebuild();
}

/* Is gw still a live tab? (pointer compare only -- safe even if gw was freed
 * since it was requested.) */
static bool
gw_in_list(struct gui_window *gw)
{
	struct gui_window *g;
	for (g = window_list; g != NULL; g = g->next)
		if (g == gw)
			return true;
	return false;
}

/* The live tab the window process calls \a id, or NULL (closed since). */
static struct gui_window *
gw_from_split_id(int id)
{
	struct gui_window *g;

	if (id == 0)
		return NULL;
	for (g = window_list; g != NULL; g = g->next)
		if (g->split_id == id)
			return g;
	return NULL;
}

/* How long a nsk_notify() message holds the status bar before whatever was
 * there before comes back. Long enough to read a filename. */
#define NSK_NOTIFY_MS 4000

/* What the status bar said before the message replaced it (e.g. the core's
 * "Done (0.3s)"), so it can be put back rather than blanked. */
static char *nsk_notify_saved;
/* Whose bar the message is on. The saved text is that tab's, and only that
 * tab's status updates are diverted into it: with one global and no owner, a
 * background tab finishing during the four seconds put ITS "Done" into the
 * foreground tab's bar at restore time, and a second message on another tab
 * left the first tab's timer alive to free the text from under it. */
static struct gui_window *nsk_notify_gw;

static void nsk_status_set(struct gui_window *gw, const char *text);

/**
 * Restore the status bar after a nsk_notify() message.
 *
 * Scheduled by nsk_notify(); also how a message is cleared early when another
 * one replaces it.
 */
static void nsk_notify_restore(void *p)
{
	struct gui_window *gw = p;

	if (gw != nsk_notify_gw)
		return;		/* an earlier message's timer; not ours */

	/* The tab may have been closed while the message was up. */
	if (gw_in_list(gw) && gw->status != NULL)
		nsk_status_set(gw,
			       nsk_notify_saved != NULL ? nsk_notify_saved : "");

	free(nsk_notify_saved);
	nsk_notify_saved = NULL;
	nsk_notify_gw = NULL;
}

/**
 * Show a transient message in the status bar.
 *
 * The diagnostic keys (F8/F9/F10/F12) write files and toggle state with no
 * visible effect whatsoever, which makes them impossible to use with any
 * confidence -- there is no way to tell a saved screenshot from a key that
 * never arrived.
 */
static void nsk_notify(struct gui_window *gw, const char *msg)
{
	const char *prev;

	if (gw == NULL || gw->status == NULL || msg == NULL)
		return;

	/* A message still up on ANOTHER tab: put that bar back now, so its
	 * saved text is not mistaken for this tab's. */
	if (nsk_notify_gw != NULL && nsk_notify_gw != gw) {
		framebuffer_schedule(-1, nsk_notify_restore, nsk_notify_gw);
		nsk_notify_restore(nsk_notify_gw);
	}

	/* Only the first message of a run saves the status text; a second one
	 * arriving while the first is up must not save the first as the thing
	 * to restore. */
	if (nsk_notify_saved == NULL) {
		prev = fbtk_get_text(gw->status);
		if (prev != NULL)
			nsk_notify_saved = strdup(prev);
	}
	nsk_notify_gw = gw;

	fbtk_set_text(gw->status, msg);

	/* Re-arm rather than stack, so two messages in a row do not leave the
	 * first one's timer to cut the second one short. */
	framebuffer_schedule(-1, nsk_notify_restore, gw);
	framebuffer_schedule(NSK_NOTIFY_MS, nsk_notify_restore, gw);
}


/**
 * Show a message in the status bar that does NOT time out.
 *
 * For the diagnostic keys that toggle a MODE rather than perform an action:
 * a message that disappears after a couple of seconds leaves no way to tell
 * whether the thing is still recording. Pass "" to clear.
 */
static void nsk_notify_sticky(struct gui_window *gw, const char *msg)
{
	if (gw == NULL || gw->status == NULL || msg == NULL)
		return;

	/* Drop any pending restore, or it would wipe this a moment later.
	 * A message pending on ANOTHER tab is put back rather than merely
	 * cancelled: dropping its saved text without restoring left that
	 * tab's bar showing a transient message for ever. */
	if (nsk_notify_gw != NULL) {
		struct gui_window *owner = nsk_notify_gw;

		framebuffer_schedule(-1, nsk_notify_restore, owner);
		if (owner != gw)
			nsk_notify_restore(owner);
	}
	free(nsk_notify_saved);
	nsk_notify_saved = NULL;
	nsk_notify_gw = NULL;

	fbtk_set_text(gw->status, msg);
}

/* ------------------------------------------------------------------ *
 * Status bar detail
 *
 * While a page loads the core only says "Fetching, Loading", so the bar is
 * composed here instead: the phase last reported through nsk_activity() (the
 * markers dropped by the parser, layout, CSS, image decode and the script
 * engine) plus how many files are still in flight. That turns ten silent
 * seconds into "Running scripts: 3 files...".
 * ------------------------------------------------------------------ */

/* How long a phase marker stands for before it is treated as stale. Long
 * enough that a phase which does not repeat still gets read, short enough
 * that the bar does not lie about what is happening now. */
#define NSK_ACT_STALE_CS 100		/* 1 s */
#define NSK_STATUS_TICK_MS 250

/* The wedged-load report in nsk_status_tick() is kept per tab, in
 * gw->throb_report_cs / gw->throb_reports. Re-armed at the start of every
 * load, so an ordinary page never pays for it: the first report lands 15s
 * in, and three of them (35s) with the page itself already done means no
 * frame under it is going to finish. */

/* The core builds its end-of-load status as messages_get("Done") + " (1.2s)";
 * this is how that text is recognised so it can be replaced by the breakdown.
 * messages_get() returns storage owned by the message table, so it keeps. */
#define nsk_done_word (messages_get("Done"))

static const char *nsk_act_what;	/* immortal string, see kolibri_status.h */
static unsigned int nsk_act_cs;		/* when it was set */

/* The load breakdown (nsk_load_begin/end, kolibri_prof.c) is one measurement
 * for the whole browser, so it belongs to one tab at a time: the one it was
 * opened for, and afterwards the one whose load it describes. Any tab used to
 * begin and end it -- a link opened in a background tab reset the phases of
 * the load on screen, and whichever tab finished first closed the measurement
 * with its own figures, which the other then showed as its "Done ...". */
static struct gui_window *nsk_load_gw;		/* measurement running for */
static struct gui_window *nsk_load_done_gw;	/* nsk_load_summary() is its */

/* exported interface documented in kolibrios/kolibri_status.h */
void nsk_activity(const char *what)
{
	nsk_act_what = what;
	nsk_act_cs = nsk_now_cs();
}

/**
 * Set the status bar, keeping the profiler-is-recording marker visible.
 *
 * The F12 notification times out after a couple of seconds and the painter
 * below then owns the bar, so across a navigation there was nothing left
 * saying the profiler was still running -- it reads as "F12 switched itself
 * off", and the next F12 (which dumps and stops) looks like the one that
 * started it. The mode is prefixed onto every status text instead.
 */
static void nsk_status_set(struct gui_window *gw, const char *text)
{
	char buf[192];
	char done[192];

	/* The marker is a decoration this function adds, so any text coming back
	 * in already wearing one is stripped first -- otherwise the copy that
	 * nsk_notify() saved while the profiler was recording restores a "[PROF]"
	 * that the F12 which stopped it can never remove, and repeated toggling
	 * would stack the prefixes up. */
	while (strncmp(text, "[PROF] ", 7) == 0)
		text += 7;

	/* Several paths can still deliver the core's raw "Done (1.2s)" here --
	 * a notify-message restore, or a set_status that raced the throbber
	 * stopping. Whatever the route, the old format must never reach the
	 * widget, so the rewrite lives at this single choke point. */
	{
		size_t dl = strlen(nsk_done_word);

		if (strncmp(text, nsk_done_word, dl) == 0 &&
		    text[dl] == ' ' && text[dl + 1] == '(') {
			char sum[128];
			/* Another tab's measurement says nothing about this
			 * one: fall through to the core's own time. */
			bool mine = (gw == nsk_load_done_gw);
			unsigned int ds = mine ? nsk_load_total_ds() : 0;

			if (mine && nsk_load_summary(sum, sizeof(sum))) {
				snprintf(done, sizeof(done), "%s %u.%us. %s",
					 nsk_done_word, ds / 10u, ds % 10u,
					 sum);
				text = done;
			} else if (ds > 0) {
				/* A load too fast for any phase to reach
				 * 0.1s has no breakdown, but still gets the
				 * new spelling of the total. */
				snprintf(done, sizeof(done), "%s %u.%us.",
					 nsk_done_word, ds / 10u, ds % 10u);
				text = done;
			} else {
				/* No TSC, so no measurement at all (or not
				 * this tab's): reuse the core's own time,
				 * minus the brackets. */
				size_t n = strlen(text + dl + 2);

				if (n > 0 && text[dl + 1 + n] == ')')
					n--;
				snprintf(done, sizeof(done), "%s %.*s.",
					 nsk_done_word, (int)n,
					 text + dl + 2);
				text = done;
			}
		}
	}

	if (nsk_prof_enabled) {
		snprintf(buf, sizeof(buf), "[PROF] %s", text);
		fbtk_set_text(gw->status, buf);
	} else {
		fbtk_set_text(gw->status, text);
	}
}

/**
 * Rewrite one tab's status bar from what we know about the load.
 */
static void nsk_status_paint(struct gui_window *gw)
{
	char buf[160];
	int active = 0, queued = 0, files;
	const char *act;

	if (gw == NULL || gw->status == NULL)
		return;

	/* An F8/F10/F12 message is holding THIS bar; it restores the core's
	 * text itself when it times out. */
	if (nsk_notify_saved != NULL && nsk_notify_gw == gw)
		return;

	/* A download owns the bar: its byte counter is more useful than the
	 * generic load state, and the fetch behind it keeps the load flag set
	 * for as long as it runs. */
	if (nsk_dl_running && nsk_dl_line[0] != '\0') {
		nsk_status_set(gw, nsk_dl_line);
		return;
	}

	if (!gw->loading) {
		/* Nothing loading. The core's own text is either a link target
		 * under the pointer -- which is the whole story -- or its
		 * "Done (1.2s)", which is not: four seconds spent on TLS and
		 * four spent in a script want different things done about
		 * them. Replace the latter with the phase breakdown. */
		char sum[128];

		if (gw == nsk_load_done_gw &&
		    strncmp(gw->status_text, nsk_done_word,
			    strlen(nsk_done_word)) == 0 &&
		    nsk_load_summary(sum, sizeof(sum))) {
			unsigned int ds = nsk_load_total_ds();

			snprintf(buf, sizeof(buf), "%s %u.%us. %s",
				 nsk_done_word, ds / 10u, ds % 10u, sum);
			nsk_status_set(gw, buf);
			nsk_log(buf);
			nsk_log("\n");
			return;
		}

		nsk_status_set(gw, gw->status_text);
		return;
	}

	fetch_get_counts(&active, &queued);
	files = active + queued;

	/* The markers are global rather than per-tab, as are the fetch counts;
	 * with one window that is exactly right, and background tabs are not
	 * on screen to be misled by it. */
	act = (nsk_act_what != NULL &&
	       nsk_now_cs() - nsk_act_cs < NSK_ACT_STALE_CS) ?
		nsk_act_what : NULL;

	if (act == NULL)
		act = (files > 0) ? "Loading files" : "Connecting";

	if (files > 0)
		snprintf(buf, sizeof(buf), "%s: %d file%s...",
			 act, files, files == 1 ? "" : "s");
	else
		snprintf(buf, sizeof(buf), "%s...", act);

	nsk_status_set(gw, buf);
}

/**
 * Keep the status bar current for as long as the load runs.
 *
 * A timer rather than a call from each marker: several of the markers are
 * dropped from inside a paint, where touching a widget would recurse, and a
 * bar that changed on every parse chunk would be unreadable anyway.
 */
static void nsk_status_tick(void *p)
{
	struct gui_window *gw = p;

	if (!gw_in_list(gw))
		return;		/* tab closed under us */

	nsk_status_paint(gw);

	/* An endless "Connecting..." says a frame under this window never
	 * finished, and the bar cannot say which -- the throbber only clears
	 * from a completion, so a load that never completes never reaches the
	 * report in browser_window_stop_throbber(). Ask from here instead,
	 * once the load is long past slow. soundcloud.com's sign-in iframe
	 * (2026-08-28) is what this is for. */
	/* Difference, not a plain >=: nsk_now_cs() is an epoch-derived
	 * centisecond count truncated to 32 bits, so it wraps, and a bare
	 * comparison across the wrap would either fire every call or never
	 * fire again. Subtracting first is correct on both sides of it. */
	if (gw->loading &&
	    (int)(nsk_now_cs() - gw->throb_report_cs) >= 0) {
		extern void browser_window_log_throbbers(struct browser_window *);
		extern bool browser_window_give_up_throbber(struct browser_window *);

		gw->throb_report_cs = nsk_now_cs() + 1000;	/* then every 10s */
		gw->throb_reports++;
		browser_window_log_throbbers(gw->bw);

		/* ...and after the third report -- 35s in, with the top-level
		 * document long since done -- stop waiting on it. A frame
		 * that never completes holds the throbber, and with it the
		 * status bar, open for the life of the page: tomshardware.com
		 * ends with one hidden about:blank CMP iframe stuck in READY
		 * and the window saying "Connecting..." over a fully drawn
		 * page for ever (2026-09-05); soundcloud.com's sign-in frame
		 * is the same shape. Only the indicator is settled -- see
		 * browser_window_give_up_throbber(), which refuses while the
		 * top-level document itself is still loading. */
		if (gw->throb_reports >= 3) {
			browser_window_give_up_throbber(gw->bw);
		}
	}

	if (gw->loading)
		framebuffer_schedule(NSK_STATUS_TICK_MS, nsk_status_tick, gw);
}

static void
tab_request(enum tab_action act, struct gui_window *gw)
{
	tab_pending_action = act;
	tab_pending_gw = gw;
}

/* Open \a addr in a new foreground tab. \a type_next asks for the address bar
 * to be handed over focused and selected, which is what a blank new tab wants
 * and what a tab opened on a specific page does not. */
static void
tab_open_url(const char *addr, bool type_next)
{
	nsurl *url;

	if (nsurl_create(addr, &url) != NSERROR_OK)
		return;

	browser_window_create(BW_CREATE_HISTORY |
			      BW_CREATE_FOREGROUND |
			      BW_CREATE_TAB,
			      url, NULL,
			      (active_gw != NULL) ? active_gw->bw : NULL,
			      NULL);
	nsurl_unref(url);

	if (type_next && active_gw != NULL && active_gw->url != NULL) {
		active_gw->url_select_pending = true;
		fbtk_writable_text_focus(active_gw->url);
		nsk_split_focus_url();
	}
}

static void
tab_open_home(void)
{
	const char *home;

	home = nsoption_charp(homepage_url);
	if (home == NULL || home[0] == '\0')
		home = "about:welcome";

	/* Opening a tab is nearly always the first half of "go somewhere", so
	 * hand it over ready to type. */
	tab_open_url(home, true);
}

/* Perform the action a strip click recorded. Runs from framebuffer_run(),
 * i.e. outside fbtk's click dispatch, so rebuilding the strip / destroying a
 * browser window here is safe. */
static void
tab_run_pending(void)
{
	enum tab_action act = tab_pending_action;
	struct gui_window *gw = tab_pending_gw;

	tab_pending_action = TAB_ACT_NONE;
	tab_pending_gw = NULL;

	switch (act) {
	case TAB_ACT_SWITCH:
		if (gw_in_list(gw))
			tab_switch_to(gw);
		break;
	case TAB_ACT_CLOSE:
		/* keep at least one tab open (matches WebView); core destroys
		 * the browser_window -> gui_window_destroy() unlinks the tab
		 * and activates a neighbour */
		if (gw_in_list(gw) && tab_count() > 1)
			browser_window_destroy(gw->bw);
		break;
	case TAB_ACT_NEW:
		tab_open_home();
		break;
	case TAB_ACT_SETTINGS:
		tab_open_url("about:settings", false);
		break;
	case TAB_ACT_NEXT:
		/* Ctrl+Tab: activate the next tab, wrapping to the first. */
		if (active_gw != NULL) {
			struct gui_window *nx = active_gw->next;
			if (nx == NULL)
				nx = window_list;	/* wrap around */
			if (nx != NULL)
				tab_switch_to(nx);
		}
		break;
	default:
		break;
	}
}

static int
tab_body_click(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	struct gui_window *gw = cbi->context;

	if (cbi->event->type != NSFB_EVENT_KEY_UP)
		return 0;

	/* record only; framebuffer_run() acts on it outside this dispatch */
	if (cbi->event->value.keycode == NSFB_KEY_MOUSE_2)
		tab_request(TAB_ACT_CLOSE, gw);		/* middle-click closes */
	else if (cbi->event->value.keycode == NSFB_KEY_MOUSE_1)
		tab_request(TAB_ACT_SWITCH, gw);	/* left-click activates */
	return 1;
}

static int
tab_close_click(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	struct gui_window *gw = cbi->context;

	if (cbi->event->type != NSFB_EVENT_KEY_UP)
		return 0;
	if (cbi->event->value.keycode == NSFB_KEY_MOUSE_1 ||
	    cbi->event->value.keycode == NSFB_KEY_MOUSE_2)
		tab_request(TAB_ACT_CLOSE, gw);
	return 1;
}

static int
tab_newtab_click(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	if (cbi->event->type != NSFB_EVENT_KEY_UP)
		return 0;
	if (cbi->event->value.keycode != NSFB_KEY_MOUSE_1)
		return 0;

	tab_request(TAB_ACT_NEW, NULL);
	return 1;
}

static void
tabbar_rebuild(void)
{
	struct gui_window *g;
	int i, n, tab_w, avail, xx, width;

	if (tabbar == NULL)
		return;

	/* Nothing visible changed -> keep the strip as it is.
	 *
	 * This is called on every gui_window_set_title(), and the core reports
	 * the title repeatedly during a load (and again for every subresource
	 * that completes). Each call destroyed and recreated every tab widget,
	 * re-measured every label with FreeType and forced a full repaint plus
	 * blit of the strip. The signature covers everything the strip draws:
	 * its width, the tab count, which tab is active and each label. */
	{
		static uint32_t tabbar_sig;
		static bool tabbar_sig_valid;
		uint32_t sig = 2166136261u;	/* FNV-1a */

		#define SIG_BYTE(b) do { \
			sig ^= (uint32_t)(unsigned char)(b); \
			sig *= 16777619u; \
		} while (0)

		i = fbtk_get_width(tabbar);
		SIG_BYTE(i); SIG_BYTE(i >> 8);

		for (g = window_list; g != NULL; g = g->next) {
			const char *t = (g->title != NULL) ? g->title : "";

			SIG_BYTE(g == active_gw ? 1 : 2);
			for (; *t != '\0'; t++)
				SIG_BYTE(*t);
			SIG_BYTE(0);
		}
		#undef SIG_BYTE

		if (tabbar_sig_valid && sig == tabbar_sig)
			return;

		tabbar_sig = sig;
		tabbar_sig_valid = true;
	}

	/* tear down the previous strip contents */
	for (i = 0; i < tab_nwidgets; i++) {
		if (tab_widgets[i] != NULL)
			fbtk_destroy_widget(tab_widgets[i]);
	}
	tab_nwidgets = 0;

	n = tab_count();
	width = fbtk_get_width(tabbar);
	if (n < 1) {
		fbtk_request_redraw(tabbar);
		return;
	}

	/* tab width shrinks with the count, leaving room for the [+] button */
	avail = width - NSK_NEWTAB_W;
	if (avail < n)
		avail = n;
	tab_w = avail / n;
	if (tab_w > NSK_TAB_MAXW)
		tab_w = NSK_TAB_MAXW;
	if (tab_w < NSK_TAB_MINW)
		tab_w = NSK_TAB_MINW;

	i = 0;
	for (g = window_list;
	     g != NULL && tab_nwidgets <= TAB_WIDGETS_MAX - 7;
	     g = g->next, i++) {
		colour bg = (g == active_gw) ? NSK_TAB_ACTIVE : NSK_TAB_INACTIVE;
		const char *label;
		fbtk_widget_t *sep, *body, *closeb;
		int cbx, cby;

		label = (g->title != NULL && g->title[0] != '\0') ?
			g->title : "New tab";
		xx = i * tab_w;

		/* open the toolbar's top rule under the active tab */
		if (g == active_gw && g->toolbar_tab_gap != NULL) {
			fbtk_set_pos_and_size(g->toolbar_tab_gap,
					      xx + 1, 0, tab_w - (g->next == NULL ? 2 : 1), 1);
			fbtk_set_pos_and_size(g->toolbar_tab_lit,
					      xx + 1, 1, tab_w - (g->next == NULL ? 2 : 1), 1);
			fbtk_request_redraw(g->toolbar);
		}

		/* 1px separator on the tab's left edge */
		sep = fbtk_create_fill(tabbar, xx, 0, 1,
				       NSK_TABBAR_HEIGHT, NSK_TAB_SEP);
		tab_widgets[tab_nwidgets++] = sep;

		/* tab body carrying the (clickable) label */
		body = fbtk_create_text(tabbar, xx + 1, 0,
					tab_w - 1 - NSK_TAB_CLOSE_W,
					NSK_TABBAR_HEIGHT,
					bg, FB_FRAME_TEXT, false);
		fbtk_set_text_font_pt_adjust(body, NSK_TAB_FONT_SMALLER);
		fbtk_set_text_center(body, true);	/* centred in the tab */
		fbtk_set_text(body, label);
		fbtk_set_handler(body, FBTK_CBT_CLICK, tab_body_click, g);
		fbtk_set_handler(body, FBTK_CBT_POINTERENTER,
				 set_ptr_default_move, NULL);
		tab_widgets[tab_nwidgets++] = body;

		/* Fill the rest of the close cell with the tab's own colour:
		 * the button below is smaller than the cell, and without this
		 * the strip background would show through as a notch. */
		tab_widgets[tab_nwidgets++] =
			fbtk_create_fill(tabbar,
					 xx + tab_w - NSK_TAB_CLOSE_W, 0,
					 NSK_TAB_CLOSE_W, NSK_TABBAR_HEIGHT,
					 bg);

		/* Close button as in C--: a hidden button (no frame, no face)
		 * with the doubled 6x9 system 'x' (font 0x81) on the tab. */
		cbx = xx + tab_w - NSK_TAB_CLOSE_BOX - NSK_TAB_CLOSE_GAP;
		cby = (NSK_TABBAR_HEIGHT - NSK_TAB_CLOSE_BOX) / 2;
		closeb = fbtk_create_fill(tabbar, cbx, cby,
					  NSK_TAB_CLOSE_BOX, NSK_TAB_CLOSE_BOX,
					  bg);
		fbtk_set_fill_glyph(closeb, NSK_KOSTEXT_FONT_SMALL_X2,
				    NSK_TAB_CLOSE_FG, 0, "x");
		fbtk_set_fill_glyph_ink(closeb, true);
		fbtk_set_fill_glyph_offset(closeb, -1, 0);
		fbtk_set_handler(closeb, FBTK_CBT_CLICK, tab_close_click, g);
		fbtk_set_handler(closeb, FBTK_CBT_POINTERENTER,
				 set_ptr_default_move, NULL);
		tab_widgets[tab_nwidgets++] = closeb;

		/* Lit top edge. The inactive tabs take the skin's light tone,
		 * so they read as sitting behind the selected one; the active
		 * tab takes the brighter tone still, which is what marks it
		 * out. Created late: later siblings are drawn on top, and the
		 * tab body would otherwise paint over this row. */
		tab_widgets[tab_nwidgets++] =
			fbtk_create_fill(tabbar, xx + 1, 0, tab_w - 1, 1,
					 (g == active_gw) ? nsk_col.light :
							    nsk_col.light);

		/* The last tab closes itself off on the right -- active or not,
		 * there is no neighbour to supply the line. Every other tab
		 * takes it from the neighbour's left separator; drawing it here
		 * as well would put two dark columns side by side. Created
		 * after the lit top edge so the corner pixel stays border
		 * coloured on an inactive tab too. */
		if (g->next == NULL) {
			tab_widgets[tab_nwidgets++] =
				fbtk_create_fill(tabbar, xx + tab_w - 1, 0, 1,
						 NSK_TABBAR_HEIGHT,
						 NSK_TAB_SEP);
		}
	}

	/* [+] new-tab button after the last tab */
	xx = n * tab_w;
	if (xx + NSK_NEWTAB_W <= width && tab_nwidgets < TAB_WIDGETS_MAX) {
		fbtk_widget_t *plus;
		plus = fbtk_create_fill(tabbar, xx + 3, 2,
					NSK_NEWTAB_W - 5,
					NSK_TABBAR_HEIGHT - 4,
					FB_BUTTON_COLOUR);
		fbtk_set_fill_glyph(plus, NSK_KOSTEXT_FONT_LARGE,
				    FB_BUTTON_TEXT, 0, "+");
		fbtk_set_fill_glyph_offset(plus, -1, 0);
		fbtk_set_handler(plus, FBTK_CBT_CLICK, tab_newtab_click, NULL);
		fbtk_set_handler(plus, FBTK_CBT_POINTERENTER,
				 set_ptr_default_move, NULL);
		tab_widgets[tab_nwidgets++] = plus;
	}

	fbtk_request_redraw(tabbar);
}

/* Two-process browser (kolibri_split.h), once per main-loop turn, after the
 * paint: publish the tabs for the window process's strip.
 *
 * It used to run at the top of nsk_split_worker_sync(), i.e. BEFORE the
 * commands it carries out, so a tab closed from the strip reached the shell
 * one whole turn late: after the next schedule_run() -- the surviving tab's
 * timers, which had just been throttled in the background -- and after the
 * next wait for input, up to a second on an idle page. The shell keeps
 * showing the closed tab's slot until then and drops the survivor's damage,
 * so closing a tab looked like it took a second or more (2026-09-26). */
static void nsk_split_worker_publish(void)
{
	static struct nsk_split_tab tabs[NSK_SPLIT_TABS_MAX];
	struct gui_window *g;
	int n = 0, chrome_h = 0;

	if (nsk_split_role != NSK_SPLIT_WORKER)
		return;

	memset(tabs, 0, sizeof(tabs));
	for (g = window_list; g != NULL && n < NSK_SPLIT_TABS_MAX;
	     g = g->next, n++) {
		struct nsk_split_tab *t = &tabs[n];
		nsurl *u = (g->bw != NULL) ?
			browser_window_access_url(g->bw) : NULL;

		t->id = g->split_id;
		t->slot = (g->split_slot < 0) ? NSK_SPLIT_SLOTS - 1 :
						g->split_slot;
		t->loading = (g->bw != NULL) && nsk_window_loading(g);
		t->back_ok = (g->bw != NULL) &&
			     browser_window_back_available(g->bw);
		t->fwd_ok = (g->bw != NULL) &&
			    browser_window_forward_available(g->bw);
		if (g->title != NULL)
			strncpy(t->title, g->title, sizeof(t->title) - 1);

		/* What the address bar says, not what the content's URL is.
		 *
		 * This process owns no visible chrome -- the shell paints the
		 * bar from t->url -- but it still keeps its own g->url widget,
		 * and that widget is the one thing here that has been through
		 * every rule about what the bar should read: set_url() during
		 * the load, the pushState/redirect final say in
		 * gui_window_stop_throbber(), and its refusal to overwrite the
		 * bar with an internal query page. The content's URL has been
		 * through none of them, so an error page put literally
		 * "about:query/fetcherror" on screen in place of the address
		 * that failed -- which is the one the user wants to re-read,
		 * retype, and which "Try Again" retries (2026-09-21). */
		if (g->url != NULL && fbtk_get_text(g->url) != NULL &&
		    fbtk_get_text(g->url)[0] != '\0')
			strncpy(t->url, fbtk_get_text(g->url),
				sizeof(t->url) - 1);
		else if (u != NULL)
			strncpy(t->url, nsurl_access(u), sizeof(t->url) - 1);
	}
	if (active_gw != NULL && active_gw->toolbar != NULL)
		chrome_h = fbtk_get_absy(active_gw->toolbar) +
			   fbtk_get_height(active_gw->toolbar);
	nsk_split_publish_tabs(n, tabs,
			       active_gw != NULL ? active_gw->split_id : 0,
			       active_gw != NULL ?
				       ((active_gw->split_slot < 0) ?
						NSK_SPLIT_SLOTS - 1 :
						active_gw->split_slot) : -1,
			       chrome_h);
}

/* Two-process browser, once per main-loop turn: carry out what the window
 * process's chrome asked for. The toolbar handlers are reused with a
 * synthetic click. */
static void nsk_split_worker_sync(void)
{
	int type, a;
	char url[NSK_SPLIT_URL_MAX];

	if (nsk_split_role != NSK_SPLIT_WORKER)
		return;

	/* A Ctrl+W or strip click of our own from this turn's input goes
	 * first; a command below would overwrite it. */
	if (tab_pending_action != TAB_ACT_NONE)
		tab_run_pending();

	while (nsk_split_pop_cmd(&type, &a, url)) {
		struct gui_window *gw = active_gw;
		struct gui_window *tg = gw_from_split_id(a);
		nsfb_event_t ev;
		fbtk_callback_info cbi;

		ev.type = NSFB_EVENT_KEY_UP;
		ev.value.keycode = NSFB_KEY_MOUSE_1;
		memset(&cbi, 0, sizeof(cbi));
		cbi.type = FBTK_CBT_CLICK;
		cbi.event = &ev;
		cbi.context = gw;

		switch (type) {
		case NSK_SPLIT_CMD_TAB_SWITCH:
			if (tg != NULL)
				tab_request(TAB_ACT_SWITCH, tg);
			break;
		case NSK_SPLIT_CMD_TAB_CLOSE:
			if (tg != NULL)
				tab_request(TAB_ACT_CLOSE, tg);
			break;
		case NSK_SPLIT_CMD_TAB_NEW:
			tab_request(TAB_ACT_NEW, NULL);
			break;
		case NSK_SPLIT_CMD_BACK:
			if (gw != NULL)
				fb_leftarrow_click(NULL, &cbi);
			break;
		case NSK_SPLIT_CMD_FORWARD:
			if (gw != NULL)
				fb_rightarrow_click(NULL, &cbi);
			break;
		case NSK_SPLIT_CMD_RELOAD_STOP:
			if (gw != NULL)
				fb_reload_stop_click(NULL, &cbi);
			break;
		case NSK_SPLIT_CMD_NAVIGATE:
			if (gw != NULL && gw->bw != NULL)
				fb_url_enter(gw->bw, url);
			break;
		case NSK_SPLIT_CMD_HAMBURGER:
			tab_request(TAB_ACT_SETTINGS, NULL);
			break;
		case NSK_SPLIT_CMD_DOWNLOADS:
			if (gw != NULL)
				fb_dl_click(NULL, &cbi);
			break;
		case NSK_SPLIT_CMD_JS_TOGGLE:
			if (gw != NULL)
				fb_js_toggle_click(NULL, &cbi);
			break;
		case NSK_SPLIT_CMD_FOCUS_PAGE:
			if (gw != NULL && gw->browser != NULL)
				fbtk_set_focus(gw->browser);
			break;
		case NSK_SPLIT_CMD_SYSCOLORS:
			nsk_recolour_windows();
			break;
		default:
			break;
		}

		/* One command at a time: tab_request() has a single slot, so
		 * two tab commands read in the same turn (a close, and the
		 * switch the shell sends after it; two quick closes) left
		 * only the last one standing. We are outside any fbtk
		 * dispatch here, which is all tab_run_pending() asks. */
		if (tab_pending_action != TAB_ACT_NONE)
			tab_run_pending();
	}
}

/* Append so the list reads left-to-right in creation order (new tab at the
 * right, matching WebView); prev = left neighbour, next = right neighbour. */
static void gui_window_add_to_window_list(struct gui_window *gw)
{
	struct gui_window *tail;

	gw->next = NULL;
	gw->prev = NULL;

	if (window_list == NULL) {
		window_list = gw;
		return;
	}
	for (tail = window_list; tail->next != NULL; tail = tail->next)
		;
	tail->next = gw;
	gw->prev = tail;
}

static void gui_window_remove_from_window_list(struct gui_window *gw)
{
	struct gui_window *list;

	for (list = window_list; list != NULL; list = list->next) {
		if (list != gw)
			continue;

		if (list == window_list) {
			window_list = list->next;
			if (window_list != NULL)
				window_list->prev = NULL;
		} else {
			list->prev->next = list->next;
			if (list->next != NULL) {
				list->next->prev = list->prev;
			}
		}
		break;
	}
}


static struct gui_window *
gui_window_create(struct browser_window *bw,
		struct gui_window *existing,
		gui_window_create_flags flags)
{
	struct gui_window *gw;

	nsk_board("NS: gwc enter\n");
	gw = calloc(1, sizeof(struct gui_window));

	if (gw == NULL)
		return NULL;

	/* associate the gui window with the underlying browser window
	 */
	gw->bw = bw;
	gw->split_slot = nsk_split_alloc_slot();
	/* From 1: the window process reads 0 as "no tab". */
	{
		static int32_t split_id_seq;

		gw->split_id = ++split_id_seq;
	}

	create_normal_browser_window(gw, nsoption_int(fb_furniture_size));

	/* Add it to the tab list (appended at the right). */
	gui_window_add_to_window_list(gw);

	/* A new browser window becomes a tab. Foreground it if the core asked
	 * (or if it is the very first tab); otherwise it opens hidden in the
	 * background -- e.g. middle-click "open link in new tab". */
	if (active_gw == NULL || (flags & GW_CREATE_FOREGROUND)) {
		tab_switch_to(gw);
	} else {
		fbtk_set_mapping(gw->window, false);
		/* keep input focus on the still-visible tab */
		if (active_gw != NULL)
			fbtk_set_focus(active_gw->browser);
		tabbar_rebuild();
	}

	return gw;
}

static void
gui_window_destroy(struct gui_window *gw)
{
	bool was_active = (gw == active_gw);
	struct gui_window *nb = NULL;

	/* The context menu is parented to this window's widget tree. */
	kolibri_ctxmenu_close_for(gw);

	if (was_active)
		nb = tab_neighbor(gw);	/* pick a survivor before unlinking */

	/* This tab's progress bar is about to be freed with its widget tree.
	 * If it is the one the load state paints into, drop the reference --
	 * closing the last tab leaves no survivor to hand it on to. */
	nsk_progress_detach(gw->progress);

	/* The load indicator's animation timer used to be the throbber's, armed
	 * per window: closing a tab mid-load left the callback pointed at the
	 * freed gui_window, which a frame later handed the freed widget to
	 * fbtk_set_bitmap() -> fbtk_request_redraw() and page-faulted walking
	 * the dangling parent chain. It now runs with a NULL context and paints
	 * through whichever bar is attached, so there is nothing here to cancel.
	 *
	 * The same hazard is real for the rest: a notify message still up when
	 * the tab closes would fire its restore against freed memory. Drop the
	 * saved text with it, so a message on another tab does not restore this
	 * one's status. */
	framebuffer_schedule(-1, nsk_notify_restore, gw);
	if (nsk_notify_gw == gw) {
		free(nsk_notify_saved);
		nsk_notify_saved = NULL;
		nsk_notify_gw = NULL;
	}

	/* The core destroys the frontend window BEFORE it aborts the load
	 * (browser_window_destroy_internal), so a tab closed mid-load never
	 * gets its stop_throbber: the load timer and the phase ticker stayed
	 * open, and the shared progress bar kept animating on the survivor
	 * for ever. Close them here the way the stop would have. */
	if (gw->loading) {
		gw->loading = false;
		if (gw == nsk_load_gw)
			nsk_load_end();
		framebuffer_schedule(-1, nsk_status_tick, gw);
		nsk_act_what = NULL;
	}
	/* Nor may the measurement keep naming a freed tab: a new one could be
	 * allocated at the same address and inherit it. */
	if (nsk_load_gw == gw)
		nsk_load_gw = NULL;
	if (nsk_load_done_gw == gw)
		nsk_load_done_gw = NULL;

	/* The history popup draws through the browser_window it was opened
	 * on; it is parented to the root, so it survives this window and
	 * would paint through freed memory on the next repaint. */
	fb_local_history_hide();

	gui_window_remove_from_window_list(gw);

	{
		struct gui_window *g;

		for (g = window_list; g != NULL; g = g->next)
			if (g->loading)
				break;
		if (g == NULL)
			nsk_progress_stop();
	}

	fbtk_destroy_widget(gw->window);

	if (gw->title != NULL)
		free(gw->title);

	nsk_split_free_slot(gw->split_slot);
	free(gw);

	if (was_active) {
		active_gw = NULL;
		tab_switch_to(nb);	/* NULL -> no-op (last tab on quit) */
	}
	tabbar_rebuild();
}


static nserror
fb_window_invalidate_area(struct gui_window *g, const struct rect *rect);

/**
 * Queue a full repaint of every window.
 *
 * For an asset that arrives with no owner to tell: an SVG's external
 * <image> raster (image/svg_raster.c) is fetched into a cache shared by
 * every diagram, and the diagram that asked may already be gone.
 */
void nsk_gui_invalidate_all(void)
{
	struct gui_window *g;

	for (g = window_list; g != NULL; g = g->next)
		fb_window_invalidate_area(g, NULL);
}

/**
 * Invalidates an area of a framebuffer browser window
 *
 * \param g The netsurf window being invalidated.
 * \param rect area to redraw or NULL for the entire window area
 * \return NSERROR_OK on success or appropriate error code
 */
static nserror
fb_window_invalidate_area(struct gui_window *g, const struct rect *rect)
{
	struct browser_widget_s *bwidget = fbtk_get_userpw(g->browser);

	/* Hot path: a canvas page invalidates once per drawing op (thousands
	 * of times per frame), so this trace must stay off by default -- each
	 * nsk_log() line is a flushed FAT16 write. */
	if (nsk_log_hot_enabled) {
		char b[80];
		sprintf(b, "INVAL %s\n", rect ? "rect" : "all");
		nsk_log_hot(b);
	}

	if (rect != NULL) {
		fb_queue_redraw(g->browser,
				rect->x0 - bwidget->scrollx,
				rect->y0 - bwidget->scrolly,
				rect->x1 - bwidget->scrollx,
				rect->y1 - bwidget->scrolly);
	} else {
		fb_queue_redraw(g->browser,
				0,
				0,
				fbtk_get_width(g->browser),
				fbtk_get_height(g->browser));
	}
	return NSERROR_OK;
}

static bool
gui_window_get_scroll(struct gui_window *g, int *sx, int *sy)
{
	struct browser_widget_s *bwidget = fbtk_get_userpw(g->browser);

	/* Two-process browser: while this loop was busy (a page loading for
	 * seconds), the WINDOW process scrolled the page's pixels itself and
	 * left the distance for us -- it is not in scroll or pan yet. Fold it
	 * in first: content_done's "has the user scrolled?" probe comes
	 * through here, and reading 0 while the window sits at y=3000 made
	 * DONE restore the history offsets and yank the page to the top. */
	if (g == active_gw)
		nsk_split_apply_scroll();

	/* Include the pending pan. A scroll -- from a key, a scrollbar or
	 * window.scrollTo() -- only sets pan*; fb_pan() folds it into scroll*
	 * at the next redraw. Reporting scroll* alone therefore answers with
	 * the position the viewport is leaving, so a script that scrolls and
	 * then measures (scrollTo() then scrollY, or scrollIntoView() then
	 * getBoundingClientRect()) reads the page as it was one repaint ago.
	 * widget_scroll_x/y clamp pan* to the document, so this sum is always
	 * a position the viewport will actually reach. */
	*sx = bwidget->scrollx + bwidget->panx;
	*sy = bwidget->scrolly + bwidget->pany;

	return true;
}

/**
 * Set the scroll position of a framebuffer browser window.
 *
 * Scrolls the viewport to ensure the specified rectangle of the
 *   content is shown. The framebuffer implementation scrolls the contents so
 *   the specified point in the content is at the top of the viewport.
 *
 * \param gw gui_window to scroll
 * \param rect The rectangle to ensure is shown.
 * \return NSERROR_OK on success or apropriate error code.
 */
static nserror
gui_window_set_scroll(struct gui_window *gw, const struct rect *rect)
{
	struct browser_widget_s *bwidget = fbtk_get_userpw(gw->browser);

	assert(bwidget);

	widget_scroll_x(gw, rect->x0, true);
	widget_scroll_y(gw, rect->y0, true);

	return NSERROR_OK;
}


/**
 * Find the current dimensions of a framebuffer browser window content area.
 *
 * \param gw The gui window to measure content area of.
 * \param width receives width of window
 * \param height receives height of window
 * \return NSERROR_OK on sucess and width and height updated.
 */
static nserror
gui_window_get_dimensions(struct gui_window *gw, int *width, int *height)
{
	*width = fbtk_get_width(gw->browser);
	*height = fbtk_get_height(gw->browser);

	/* The browser widget is created with a fill-to-parent (negative) size.
	 * fbtk_widget_new() resolves that against the parent at CREATION, so the
	 * numbers above are normally the real content area even this early --
	 * and they had better be: the page is converted (and its CSS media
	 * queries evaluated -- media.width is captured once, here) before the
	 * first redraw. Should the widget ever read back 0/tiny the core would
	 * fall back to an 800px viewport and freeze desktop media queries in a
	 * maximised window (BBC's footer keeps `columns:5` and its white link
	 * colour behind @media(min-width:63rem)), so substitute the window size
	 * rather than let that happen. */
	if (*width < 100)
		*width = fewidth;
	if (*height < 100)
		*height = feheight;

	return NSERROR_OK;
}

/**
 * Pull the scroll offsets back inside the document.
 *
 * The extents change under a scrolled window whenever the page reflows --
 * Ctrl+- and Ctrl+0 are the obvious ones: zooming out at the foot of a long
 * page leaves scrolly past the (now much shorter) content and the widget
 * paints nothing but background. The core never adjusts the offsets for us,
 * so clamp them here, where the new extents arrive.
 */
static void
nsk_clamp_scroll(struct gui_window *gw, int content_w, int content_h)
{
	struct browser_widget_s *bwidget = fbtk_get_userpw(gw->browser);
	int width = fbtk_get_width(gw->browser);
	int height = fbtk_get_height(gw->browser);
	int max_y = content_h > height ? content_h - height : 0;
	int max_x = content_w > width ? content_w - width : 0;

	if (bwidget->scrolly + bwidget->pany > max_y)
		widget_scroll_y(gw, max_y, true);

	if (bwidget->scrollx + bwidget->panx > max_x)
		widget_scroll_x(gw, max_x, true);
}

static void
gui_window_update_extent(struct gui_window *gw)
{
	int w, h;
	browser_window_get_extents(gw->bw, true, &w, &h);

	fbtk_set_scroll_parameters(gw->hscroll, 0, w,
			fbtk_get_width(gw->browser), 100);

	fbtk_set_scroll_parameters(gw->vscroll, 0, h,
			fbtk_get_height(gw->browser), 100);

	/* Hide the horizontal scrollbar when the page fits the viewport
	 * width -- a full-width thumb over nothing to scroll is just noise.
	 * (Vertical is left alone; pages almost always scroll vertically.) */
	nsk_show_hscroll(gw, w > fbtk_get_width(gw->browser));
	nsk_show_vscroll(gw, !browser_window_is_frameset(gw->bw));

	nsk_clamp_scroll(gw, w, h);
}

static void
gui_window_set_status(struct gui_window *g, const char *text)
{
	/* A nsk_notify() message is holding the bar. Let the core's status go
	 * to what will be restored afterwards instead of stamping over the
	 * message -- otherwise the message vanishes and, worse, the restore
	 * later puts back a status that is by then out of date. */
	snprintf(g->status_text, sizeof(g->status_text), "%s",
		 text != NULL ? text : "");

	if (nsk_notify_saved != NULL && nsk_notify_gw == g) {
		free(nsk_notify_saved);
		nsk_notify_saved = strdup(g->status_text);
		return;
	}

	/* While a load runs the bar belongs to nsk_status_paint(), which says
	 * rather more than "Fetching, Loading" does. */
	nsk_status_paint(g);
}

static void
gui_window_set_pointer(struct gui_window *g, gui_pointer_shape shape)
{
	/* ColibriOS: use the native hardware cursor (loaded from res/cursors/
	 * via syscall 37) instead of the framebuffer software pointer. */
	kolibri_gui_set_pointer((int)shape);
}

static nserror
gui_window_set_url(struct gui_window *g, nsurl *url)
{
	fbtk_set_text(g->url, nsurl_access(url));
	if (nsk_bw_is_background(g->bw) == false)
		nsk_split_note_url(nsurl_access(url));

	/* A tab opened with [+] hands over ready to type, but the home page it
	 * is loading reports its URL a moment later and fbtk_set_text() drops
	 * the selection with it. Re-select until the user takes over. */
	if (g->url_select_pending) {
		fbtk_writable_text_focus(g->url);
		nsk_split_focus_url();
	}

	return NSERROR_OK;
}

static void
gui_window_set_title(struct gui_window *g, const char *title)
{
	if (g->title != NULL) {
		free(g->title);
		g->title = NULL;
	}
	if (title != NULL)
		g->title = strdup(title);
	/* refresh the tab label */
	tabbar_rebuild();
}

/* One animation frame of the tab strip's progress bar. Fast enough that the
 * wave reads as moving water rather than as a stutter, slow enough that a
 * 92x13 repaint every frame is free next to the load it is reporting on. */
#define NSK_PROGRESS_TICK_MS 80

/* Whether the animation timer is running. The bar belongs to the shared tab
 * strip, so the timer takes no gui_window as context -- which also means a tab
 * closing mid-load cannot leave a callback pointed at freed memory, the way
 * the per-window throbber timer could. */
static bool nsk_progress_running = false;

static void
nsk_progress_advance(void *pw)
{
	/* Keeps running for the few frames the bar spends sitting at 100%
	 * after the load ends, then stops rearming itself. */
	if (nsk_progress_tick()) {
		framebuffer_schedule(NSK_PROGRESS_TICK_MS,
				     nsk_progress_advance, NULL);
	} else {
		nsk_progress_running = false;
	}

	/* That last tick is where the bar goes away; the status text takes its
	 * space back. */
	nsk_status_layout_sync();
}

static void
gui_window_start_throbber(struct gui_window *g)
{
	nsk_log("THROB start\n");
	/* Time the load for the "Done 4.1s. Download 2.0s, ..." breakdown.
	 * Sub-resources start the throbber again mid-load, so only the first
	 * start of a run opens the measurement.
	 *
	 * And only a navigation of the ROOT opens one. The core starts the
	 * throbber on the root window for any frame in the tree, so an
	 * iframe the page's script adds after Done (recaptcha's anchor,
	 * an about:blank ad slot) came through here with g->loading already
	 * false, wiped the page's phases and timed the iframe instead: the
	 * 2026-09-10 sweep had reddit's .sts say "Done 0.8s" for a page the
	 * log had at 34.5s, ibm 1.2s for 50.6s, nba 1.0s for 47.7s -- ten
	 * of 152. The root's own navigation is the one with loading_content
	 * set on the root itself; a frame's load sets it on the frame.
	 * Keyed on the handle rather than g->loading alone so a top-level
	 * navigation that begins while a frame is still throbbing (loading
	 * stays true across the two) still opens its own measurement. */
	{
		static struct hlcache_handle *opened_for;
		struct hlcache_handle *nav = browser_window_kos_navigating(g->bw);

		/* ...and only for the tab on screen, or when no other tab's
		 * load is being measured: see nsk_load_gw. */
		if (nav != NULL && (!g->loading || nav != opened_for) &&
		    (nsk_load_gw == NULL || nsk_load_gw == g ||
		     g == active_gw)) {
			opened_for = nav;
			nsk_load_gw = g;
			nsk_load_begin();
		}
	}
	if (!g->loading) {
		g->throb_report_cs = nsk_now_cs() + 1500;	/* first at 15s */
		g->throb_reports = 0;
	}
	g->loading = true;
	/* Start describing what the load is doing. Re-armed rather than
	 * stacked: sub-resources start the throbber again mid-load. */
	nsk_activity("Connecting");
	framebuffer_schedule(-1, nsk_status_tick, g);
	framebuffer_schedule(NSK_STATUS_TICK_MS, nsk_status_tick, g);
	/* autotest: a (sub)resource began loading -> not settled yet */
	if (nsk_test_mode)
		nsk_test_loaded = false;
	/* loading began: refresh Stop/Reload (and back/forward) enabled state */
	fb_update_back_forward(g);
	/* Open the shared progress bar. Both calls are guarded rather than
	 * re-armed: this runs again for every sub-resource that starts, and
	 * cancelling and re-scheduling the animation frame each time would stop
	 * the wave dead on a page that discovers resources faster than the
	 * frame interval. */
	nsk_progress_start();
	nsk_status_layout_sync();	/* the text makes room for the bar */
	if (!nsk_progress_running) {
		nsk_progress_running = true;
		framebuffer_schedule(NSK_PROGRESS_TICK_MS,
				     nsk_progress_advance, NULL);
	}
}

static void
gui_window_stop_throbber(struct gui_window *gw)
{
	struct gui_window *g;

	nsk_log("THROB stop\n");
	gw->loading = false;
	if (gw == nsk_load_gw) {
		nsk_load_end();
		nsk_load_gw = NULL;
		nsk_load_done_gw = gw;
	}

	/* Load over: drop the phase running commentary and put the core's own
	 * text ("Done (1.2s)") back. */
	framebuffer_schedule(-1, nsk_status_tick, gw);
	nsk_act_what = NULL;
	nsk_status_paint(gw);
	/* the tab has finished opening: stop re-selecting its address bar */
	gw->url_select_pending = false;

	/* The progress bar is one strip for the whole browser, so it may only
	 * be filled in and retired once no tab at all is still loading -- a
	 * background tab finishing must not take down the bar the foreground
	 * one is still driving. */
	for (g = window_list; g != NULL; g = g->next) {
		if (g->loading)
			break;
	}
	if (g == NULL)
		nsk_progress_stop();

	/* autotest: mark the page settled; the driver captures after a quiet
	 * period measured from this moment. */
	if (nsk_test_mode && nsk_test_armed) {
		nsk_test_loaded = true;
		nsk_test_loaded_cs = nsk_now_cs();
	}

	fb_update_back_forward(gw);

	/* Final say on the address bar.
	 *
	 * The core refreshes it repeatedly during a load, and while the
	 * throbber runs those refreshes deliberately show
	 * loading_parameters.url -- the URL the user typed. Redirects handled
	 * inside llcache (our http->https upgrade, then twitter.com -> x.com)
	 * never touch loading_parameters, so the last refresh of the load can
	 * leave the typed URL on screen even though a different document is
	 * displayed. This runs from browser_window_stop_throbber() AFTER the
	 * core's own final refresh, so whatever it decided, the URL of the
	 * document actually being shown wins.
	 *
	 * The exception is the internal query pages (about:query/fetcherror
	 * and friends): there the document on display is an error form, and
	 * the address the user typed -- which the core's refresh just put in
	 * the bar -- is the one worth keeping and retyping. */
	/* The DOCUMENT's address, not the fetched content's: history.pushState()
	 * moves the one without refetching the other, and this line is the last
	 * word on what the bar says. A page that pushes a URL and then loads
	 * anything at all -- codemirror.net/try pushes `#example=...` and
	 * immediately reloads its output iframe -- had the push wiped from the
	 * bar by the very next throbber stop (2026-09-04). Same answer as
	 * before for everything else: after a load with no push, the current
	 * history entry holds exactly the content's URL, redirects included. */
	if (gw->url != NULL && gw->bw != NULL) {
		nsurl *shown = browser_window_access_document_url(gw->bw);

		if (shown != NULL &&
		    strncmp(nsurl_access(shown), "about:query/", 12) != 0) {
			nsk_log("URLBAR "); nsk_log(nsurl_access(shown));
			nsk_log("\n");
			fbtk_set_text(gw->url, nsurl_access(shown));
		}
	}
}

static void
gui_window_remove_caret_cb(fbtk_widget_t *widget)
{
	struct browser_widget_s *bwidget = fbtk_get_userpw(widget);
	int c_x, c_y, c_h;

	if (fbtk_get_caret(widget, &c_x, &c_y, &c_h)) {
		/* browser window already had caret:
		 * redraw its area to remove it first */
		fb_queue_redraw(widget,
				c_x - bwidget->scrollx,
				c_y - bwidget->scrolly,
				c_x + 1 - bwidget->scrollx,
				c_y + c_h - bwidget->scrolly);
	}
}

static void
gui_window_place_caret(struct gui_window *g, int x, int y, int height,
		const struct rect *clip)
{
	struct browser_widget_s *bwidget = fbtk_get_userpw(g->browser);

	/* set new pos */
	fbtk_set_caret(g->browser, true, x, y, height,
			gui_window_remove_caret_cb);

	/* redraw new caret pos */
	fb_queue_redraw(g->browser,
			x - bwidget->scrollx,
			y - bwidget->scrolly,
			x + 1 - bwidget->scrollx,
			y + height - bwidget->scrolly);
}

static void
gui_window_remove_caret(struct gui_window *g)
{
	int c_x, c_y, c_h;

	if (fbtk_get_caret(g->browser, &c_x, &c_y, &c_h)) {
		/* browser window owns the caret, so can remove it */
		fbtk_set_caret(g->browser, false, 0, 0, 0, NULL);
	}
}

/**
 * process miscellaneous window events
 *
 * \param gw The window receiving the event.
 * \param event The event code.
 * \return NSERROR_OK when processed ok
 */
static nserror
gui_window_event(struct gui_window *gw, enum gui_window_event event)
{
	switch (event) {
	case GW_EVENT_UPDATE_EXTENT:
		gui_window_update_extent(gw);
		break;

	case GW_EVENT_REMOVE_CARET:
		gui_window_remove_caret(gw);
		break;

	case GW_EVENT_START_THROBBER:
		gui_window_start_throbber(gw);
		break;

	case GW_EVENT_STOP_THROBBER:
		gui_window_stop_throbber(gw);
		break;

	default:
		break;
	}
	return NSERROR_OK;
}

/* <input type=file>: the core sends CONTENT_MSG_GADGETCLICK for GADGET_FILE
 * and expects the frontend to run a picker.  Use the system OpenDialog
 * (proc_lib.obj -> /sys/File managers/opendial); it blocks until the dialog
 * closes, then the chosen path is pushed back into the form gadget. */
static void
gui_window_file_gadget_open(struct gui_window *gw,
			    struct hlcache_handle *hl,
			    struct form_control *gadget)
{
	const char *path;

	(void)hl;

	path = kolibri_open_dialog(KOLIBRI_OD_OPEN);
	if (path != NULL)
		browser_window_set_gadget_filename(gw->bw, gadget, path);
}

/* Console output goes to the debug log alongside the NSDBG traces. Without
 * this a page has no way to say anything: the port ships only WARNING and
 * above through NSLOG, so console.log() from a test fixture -- or from a site
 * complaining about something -- was simply dropped. */
static void
gui_window_console_log(struct gui_window *gw,
		       browser_window_console_source src,
		       const char *msg,
		       size_t msglen,
		       browser_window_console_flags flags)
{
	extern void nsk_log(const char *);
	char b[512];

	(void)gw;
	(void)flags;

	snprintf(b, sizeof(b), "JSLOG%s %.*s\n",
		 (src == BW_CS_SCRIPT_ERROR) ? "!" : "",
		 (int)msglen, msg);
	nsk_log(b);
}

static struct gui_window_table framebuffer_window_table = {
	.create = gui_window_create,
	.destroy = gui_window_destroy,
	.invalidate = fb_window_invalidate_area,
	.get_scroll = gui_window_get_scroll,
	.set_scroll = gui_window_set_scroll,
	.get_dimensions = gui_window_get_dimensions,
	.event = gui_window_event,

	.set_title = gui_window_set_title,
	.set_url = gui_window_set_url,
	.set_status = gui_window_set_status,
	.set_pointer = gui_window_set_pointer,
	.place_caret = gui_window_place_caret,
	.file_gadget_open = gui_window_file_gadget_open,
	.console_log = gui_window_console_log,
};


static struct gui_misc_table framebuffer_misc_table = {
	.schedule = framebuffer_schedule,

	.quit = gui_quit,
};

/* ------------------------------------------------------------------ */
/* File table: directory creation                                      */
/*                                                                     */
/* utils/file.c's posix_mkdir_all() builds the path with mkdir(), which */
/* this newlib port does not provide at all (no libc/sys/mkdir.c, and   */
/* no `mkdir` symbol in the link map) -- so every directory creation    */
/* silently failed. That killed the disc cache: fs_backing_store could  */
/* not create /tmp0/1/netsurf/cache, write_control() returned an error  */
/* and initialise() gave up with InitFailed, i.e. every resource was    */
/* re-fetched on each visit. Do it natively with fn 70.9 instead.       */
/* ------------------------------------------------------------------ */

/* Does this path exist and is it a directory? */
static bool
nsk_is_dir(const char *path)
{
	struct stat sb;

	return (stat(path, &sb) == 0) && S_ISDIR(sb.st_mode);
}

/* Drop control bytes and repeated slashes from a path, in place.
 *
 * What the launcher hands us in argv[0] is "/\x03/hd0/1/netsurf": a bare 0x03
 * where a path component should be. The kernel resolves that fine -- res/ and
 * the profile were being read and written through it all along -- so this is
 * not a correctness fix for file access. It is a fix for everything else: the
 * byte reaches the log (where it reads as a phantom double slash), the
 * cookie_file/cookie_jar option strings, and file: URLs, which escape it as
 * "%03" and hand the user an unopenable path. Collapsing the slashes the
 * removal leaves behind is what turns "/\x03/hd0/1/" into "/hd0/1/".
 *
 * Only the leading run matters in practice, but the whole string is swept:
 * there is no legitimate control byte anywhere in a ColibriOS path. */
static void
nsk_path_sanitise(char *path)
{
	char *r = path, *w = path;

	while (*r != '\0') {
		if ((unsigned char) *r < 0x20) {
			r++;
			continue;
		}
		if (*r == '/' && w > path && w[-1] == '/') {
			r++;
			continue;
		}
		*w++ = *r++;
	}
	*w = '\0';
}

/* Directory for persistent user data -- see nsk_profile_dir above. Creates it
 * on first call; the answer is cached, so callers may use it freely.
 *
 * Writability is probed the same way the disc cache probes it (mkdir, then ask
 * whether the directory is now there), because being launched from CD is not
 * the only way to end up somewhere read-only. When the probe fails the profile
 * goes to the RAM disk: the data is then lost at reboot, but every caller gets
 * a usable path and none of them has to handle a NULL. */
static const char *
nsk_profile_path(void)
{
	char dir[sizeof(nsk_base_dir) + 8];

	if (nsk_profile_dir[0] != '\0')
		return nsk_profile_dir;

	if (nsk_base_dir[0] == '/' &&
	    strncasecmp(nsk_base_dir, "/cd", 3) != 0 &&
	    strlen(nsk_base_dir) + sizeof("profile/") <= sizeof(nsk_profile_dir)) {
		snprintf(dir, sizeof(dir), "%sprofile", nsk_base_dir);
		if (!nsk_is_dir(dir))
			_ksys_mkdir(dir);
		if (nsk_is_dir(dir)) {
			snprintf(nsk_profile_dir, sizeof(nsk_profile_dir),
				 "%s/", dir);
			return nsk_profile_dir;
		}
	}

	_ksys_mkdir("/tmp0/1/netsurf");
	strcpy(nsk_profile_dir, "/tmp0/1/netsurf/");

	return nsk_profile_dir;
}

/* Directory for diagnostic output -- see nsk_logs_dir above. Same shape and
 * same fallback as nsk_profile_path(): create it, prove it is there, and drop
 * to the RAM disk when the exe's own disk will not take it (CD, read-only),
 * so no caller has to handle a failure. Called before the heap is enlarged
 * (the log is opened first of all), which is why it allocates nothing. */
static const char *
nsk_logs_path(void)
{
	char dir[sizeof(nsk_base_dir) + 8];

	if (nsk_logs_dir[0] != '\0')
		return nsk_logs_dir;

	if (nsk_base_dir[0] == '/' &&
	    strncasecmp(nsk_base_dir, "/cd", 3) != 0 &&
	    strlen(nsk_base_dir) + sizeof("logs/") <= sizeof(nsk_logs_dir)) {
		snprintf(dir, sizeof(dir), "%slogs", nsk_base_dir);
		if (!nsk_is_dir(dir))
			_ksys_mkdir(dir);
		if (nsk_is_dir(dir)) {
			snprintf(nsk_logs_dir, sizeof(nsk_logs_dir),
				 "%s/", dir);
			return nsk_logs_dir;
		}
	}

	_ksys_mkdir("/tmp0/1/netsurf");
	strcpy(nsk_logs_dir, "/tmp0/1/netsurf/");

	return nsk_logs_dir;
}

/* nsk_logs_path() for code outside the frontend (the XHR body dump). */
const char *
nsk_logs_dir_path(void)
{
	return nsk_logs_path();
}

/* TEMPORARY (parse-time cascade survey, 2026-08-26): a sink that survives
 * what nsk_log() cannot. The ordinary log is truncated by every run and is
 * switched off entirely in autoshot mode ("S <shot> <url>"), so a sweep of
 * many sites in one boot would leave nothing behind. This appends instead,
 * honours the master switch (logging off = no parsecss.txt either), and costs
 * one open/write/close per DOCUMENT -- a handful of lines per page, not a
 * trace. Delete with the survey. */
void nsk_survey_log(const char *str)
{
	extern int nsk_log_enabled;
	const char *dir;
	char path[260];
	FILE *fp;

	if (!nsk_log_enabled)
		return;

	dir = nsk_logs_path();
	if (dir == NULL)
		return;

	snprintf(path, sizeof(path), "%sparsecss.txt", dir);

	fp = fopen(path, "a");
	if (fp == NULL)
		return;

	fputs(str, fp);
	fclose(fp);
}

/* The file table above covers everything that goes through utils/file.c, but
 * utils/filename.c (the fs backing store's filename allocator) calls
 * nsmkdir() -> mkdir() directly, so it needs the symbol to exist at all. The
 * link only ever succeeded while utils_filename.o happened to be stale; as
 * soon as make rebuilt it the whole binary failed with "undefined reference
 * to `mkdir'". Provide it natively, same fn 70.9 as nsk_mkdir_all().
 * Newer SDK sys/stat.h makes mkdir a macro over _ksys_mkdir. */
#undef mkdir
int mkdir(const char *path, mode_t mode)
{
	(void) mode;

	return (_ksys_mkdir(path) == 0) ? 0 : -1;
}

/* Same story for utils/file.c's rmdir(): declared by the SDK, not in it. */
#undef rmdir
int rmdir(const char *path)
{
	return (_ksys_file_delete(path) == 0) ? 0 : -1;
}

static nserror
nsk_mkdir_all(const char *fname)
{
	char *dname;
	char *sep;
	nserror ret = NSERROR_OK;

	dname = strdup(fname);
	if (dname == NULL)
		return NSERROR_NOMEM;

	/* strip the leading filename element: only its directory matters */
	sep = strrchr(dname, '/');
	if (sep == NULL) {
		free(dname);
		return NSERROR_OK;	/* bare filename, nothing to create */
	}
	*sep = '\0';

	if (nsk_is_dir(dname)) {
		free(dname);
		return NSERROR_OK;
	}

	/* Walk the path creating each element in turn. ColibriOS paths start
	 * /<device>/<partition>/... and neither of those two leading elements
	 * is creatable -- they are mount points, not directories -- so skip
	 * straight past them and only require that the pair already resolves. */
	sep = dname;
	{
		int lead = 0;

		while (*sep == '/')
			sep++;
		for (lead = 0; lead < 2; lead++) {
			sep = strchr(sep, '/');
			if (sep == NULL)
				break;		/* path is just /dev/part */
			sep++;
		}
	}

	if (sep == NULL) {
		/* Nothing below the mount point to create; it must exist. */
		ret = nsk_is_dir(dname) ? NSERROR_OK : NSERROR_NOT_FOUND;
		free(dname);
		return ret;
	}

	while ((sep = strchr(sep, '/')) != NULL) {
		*sep = '\0';
		if (!nsk_is_dir(dname)) {
			/* Ignore the status: a racing creator or an existing
			 * entry both show up in the nsk_is_dir() recheck, and
			 * that is the answer that actually matters. */
			_ksys_mkdir(dname);
			if (!nsk_is_dir(dname)) {
				free(dname);
				return NSERROR_NOT_FOUND;
			}
		}
		*sep = '/';
		while (*sep == '/')
			sep++;
	}

	/* the final element carries no trailing '/' */
	if (!nsk_is_dir(dname)) {
		_ksys_mkdir(dname);
		if (!nsk_is_dir(dname))
			ret = NSERROR_NOT_FOUND;
	}

	free(dname);
	return ret;
}

/* Everything except mkdir_all is fine in the POSIX defaults; patched over
 * them at startup (see main()) rather than duplicated here. */
static struct gui_file_table kolibri_file_table;

/* /colibrios is a kernel alias for the system folder on whatever partition
 * searchap found it on (it may be the CD). An argv[0] that starts with the
 * alias hides where we really run from, so nothing derived from it (base
 * dir writability, the /cd read-only test for the disc cache) can be
 * trusted. The kernel itself resolves the alias: fn 30.1 (set current
 * folder) accepts the alias, and fn 30.2 (get current folder) hands back
 * the real /<device>/<partition>/... path. Rewrite the exe path in place;
 * returns true when the rewrite happened. */
static bool
nsk_resolve_kolibrios_alias(char *path, size_t pathsz)
{
	char dir[512], real[512];
	const char *base;
	char *slash;
	size_t need;

	if (strncasecmp(path, "/colibrios/", 11) != 0)
		return false;

	/* fn 30 works on directories: split off the exe name. */
	if (strlen(path) >= sizeof(dir))
		return false;
	strcpy(dir, path);
	slash = strrchr(dir, '/');
	if (slash == NULL)
		return false;
	*slash = '\0';
	base = path + (slash - dir) + 1;

	__asm__ __volatile__("int $0x40" : : "a"(30), "b"(1), "c"(dir)
			     : "memory");
	real[0] = '\0';
	__asm__ __volatile__("int $0x40" : : "a"(30), "b"(2), "c"(real),
			     "d"(sizeof(real)) : "memory");

	/* Kernel too old to resolve, or something went sideways. */
	if (strncasecmp(real, "/colibrios", 10) == 0 || real[0] != '/')
		return false;

	need = strlen(real) + 1 + strlen(base) + 1;
	if (need > pathsz)
		return false;
	/* `base` points INTO `path`; formatting straight into `path` overwrote
	 * the exe name before it was copied whenever the real directory was
	 * longer than the alias. Its copy in `dir` (after the cut) is intact. */
	sprintf(path, "%s/%s", real, slash + 1);
	/* fn 30.2 may or may not hand back a trailing slash. */
	nsk_path_sanitise(path);
	return true;
}

/**
 * Entry point from OS.
 *
 * /param argc The number of arguments in the string vector.
 * /param argv The argument string vector.
 * /return The return code to the OS
 */
/* DEBUG: print straight to the kernel debug board (fn63) — visible in the
 * BOARD app even when the on-disk log cannot be opened. */
static void nsk_board(const char *str)
{
	while (*str != '\0') {
		__asm__ __volatile__("int $0x40"
				     :
				     : "a"(63), "b"(1), "c"((uint32_t)*str)
				     : "memory");
		str++;
	}
}

/* Launch a ColibriOS program (fn70.7). Returns PID or negative error.
 *
 * Hard-won discipline (verified with a minimal test app): the kernel's fn70
 * path-parsing code CLOBBERS esi/edi/ecx/edx and reads EBP, and gcc-generated
 * code around a naive "int $0x40" relied on those surviving -- the calling
 * process died inside the syscall. Save ebx/ebp manually, declare the rest
 * clobbered, and pass the path inline in the structure (as SHELL does). */
static int kolibri_run(const char *path, const char *params)
{
	static struct {
		uint32_t sf;
		uint32_t flags;
		const char *params;
		uint32_t res1, res2;
		char path_inline[256];	/* ASCIIZ path starts at offset +20 */
	} __attribute__((packed)) fi;
	size_t plen = strlen(path);
	int r;

	if (plen >= sizeof(fi.path_inline))
		return -1;

	fi.sf = 7;
	fi.flags = 0;
	fi.params = params;
	fi.res1 = fi.res2 = 0;
	memcpy(fi.path_inline, path, plen + 1);

	__asm__ __volatile__("push %%ebp\n\t"
			     "push %%ebx\n\t"
			     "mov %1, %%ebx\n\t"
			     "xor %%ebp, %%ebp\n\t"
			     "int $0x40\n\t"
			     "pop %%ebx\n\t"
			     "pop %%ebp"
			     : "=a"(r)
			     : "r"(&fi), "a"(70)
			     : "ecx", "edx", "esi", "edi", "memory", "cc");
	return r;
}

/* exported function documented in kolibrios/gui.h */
int kolibri_launch(const char *path, const char *params)
{
	return kolibri_run(path, params);
}

/* Backend for every @notify we raise (window.alert(), "download finished").
 * Our strings are UTF-8; @notify wants CP866. The command line is limited
 * (~255 bytes) so long messages are truncated. Escaping rules for @notify:
 *   - the text is wrapped in '...'; a literal ' inside would end it early, so
 *     swap ' for a backtick;
 *   - @notify's own newline is the two-character sequence backslash-n, NOT a
 *     raw byte 10 (a raw 10 truncated the text at the first line -- that was
 *     the "part of the text is missing" bug);
 *   - a literal backslash must be doubled or @notify eats the next char. */
/* Decode one UTF-8 code point from *pp (advancing it); returns the code point
 * (0xFFFD on a malformed sequence). */
static uint32_t nsk_utf8_next(const unsigned char **pp)
{
	const unsigned char *p = *pp;
	uint32_t c = *p++;
	int extra;
	if (c < 0x80) { *pp = p; return c; }
	else if ((c & 0xE0) == 0xC0) { c &= 0x1F; extra = 1; }
	else if ((c & 0xF0) == 0xE0) { c &= 0x0F; extra = 2; }
	else if ((c & 0xF8) == 0xF0) { c &= 0x07; extra = 3; }
	else { *pp = p; return 0xFFFD; }
	while (extra-- > 0) {
		if ((*p & 0xC0) != 0x80) { *pp = p; return 0xFFFD; }
		c = (c << 6) | (*p++ & 0x3F);
	}
	*pp = p;
	return c;
}

/* Map a Unicode code point to CP866 (DOS Cyrillic). Non-representable code
 * points become '?'. iconv on ColibriOS lacks a CP866 table, so we do it. */
static unsigned char nsk_ucs_to_cp866(uint32_t u)
{
	if (u < 0x80)
		return (unsigned char)u;
	if (u >= 0x0410 && u <= 0x042F)		/* А..Я */
		return (unsigned char)(0x80 + (u - 0x0410));
	if (u >= 0x0430 && u <= 0x043F)		/* а..п */
		return (unsigned char)(0xA0 + (u - 0x0430));
	if (u >= 0x0440 && u <= 0x044F)		/* р..я */
		return (unsigned char)(0xE0 + (u - 0x0440));
	if (u == 0x0401) return 0xF0;		/* Ё */
	if (u == 0x0451) return 0xF1;		/* ё */
	if (u == 0x2116) return 0xFC;		/* № */
	if (u == 0x0404) return 0xF2;		/* Є */
	if (u == 0x0454) return 0xF3;		/* є */
	if (u == 0x0407) return 0xF4;		/* Ї */
	if (u == 0x0457) return 0xF5;		/* ї */
	if (u == 0x040E) return 0xF6;		/* Ў */
	if (u == 0x045E) return 0xF7;		/* ў */
	if (u == 0x00B0) return 0xF8;		/* ° */
	if (u == 0x0406) return 'I';		/* І: not in CP866 */
	if (u == 0x0456) return 'i';		/* і */
	if (u == 0x2014 || u == 0x2013) return '-';
	if (u == 0x00AB || u == 0x00BB) return '"';	/* « » */
	if (u == 0x201C || u == 0x201D) return '"';
	if (u == 0x2018 || u == 0x2019) return '`';
	if (u == 0x2026) return '.';		/* … */
	if (u == 0x00A0) return ' ';
	return '?';
}

/* exported function documented in kolibrios/gui.h */
void nsk_notify_show(const char *text, const char *keys)
{
	char params[300];
	const unsigned char *src = (const unsigned char *)(text ? text : "");
	size_t n = 0;
	/* keep the visible message short enough to fit on-screen */
	const size_t VISLIMIT = 200;

	params[n++] = '\'';

	while (*src != '\0' && n < 1 + VISLIMIT) {
		uint32_t u;
		unsigned char c;

		/* pass the caller's backslash-n line break through untouched --
		 * that two-character sequence is what @notify wants. */
		if (src[0] == '\\' && src[1] == 'n') {
			params[n++] = '\\';
			params[n++] = 'n';
			src += 2;
			continue;
		}

		u = nsk_utf8_next(&src);
		c = nsk_ucs_to_cp866(u);
		if (c == '\n' || c == '\r' || c == '\t')
			c = ' ';
		else if (c == '\'')
			c = '`';		/* would end the quoted arg */
		else if (c == '\\')
			continue;		/* would escape the next char */
		else if (c < 0x20)
			continue;
		if (c == ' ' && n > 1 && params[n - 1] == ' ')
			continue;		/* collapse spaces */
		params[n++] = (char)c;
	}
	if (*src != '\0') {			/* truncated: mark it */
		params[n++] = '.';
		params[n++] = '.';
		params[n++] = '.';
	}
	params[n++] = '\'';
	if (keys != NULL && keys[0] != '\0') {
		params[n++] = ' ';
		params[n++] = '-';
		while (*keys != '\0' && n < sizeof(params) - 1)
			params[n++] = *keys++;
	}
	params[n] = '\0';

	kolibri_run("/sys/@notify", params);
}

/* window.alert() backend: show a one-line @notify. @notify does not wrap text
 * and its multi-line escape is unreliable across builds, so we flatten to one
 * line and cap the length (long text would run off-screen). */
void nsk_js_alert(const char *msg)
{
	char text[512];

	snprintf(text, sizeof(text), "JavaScript: %s", msg ? msg : "");
	nsk_notify_show(text, "I");
}

/* f70.13 (volume info, ColibriOS PR 172) is our marker of a kernel new
 * enough to run us; an older one answers ERROR_UNSUPPORTED_FS (2). Ask on
 * a file under /sys, which is always mounted: on the bare partition root
 * an older kernel says ERROR_ACCESS_DENIED (10) before it even looks at the
 * subfunction. The new one takes only the partition from the path. Same
 * register care as kolibri_run().
 * Returns eax; the 32-byte answer is left in nsk_volinfo. */
static uint8_t nsk_volinfo[32];

static int nsk_kernel_volinfo(void)
{
	static struct {
		uint32_t sf;
		uint32_t res0, res1, res2;
		void *buf;
		char path[16];
	} __attribute__((packed)) fi;
	uint8_t *info = nsk_volinfo;
	int r;

	fi.sf = 13;
	fi.buf = info;
	strcpy(fi.path, "/sys/@notify");

	__asm__ __volatile__("push %%ebp\n\t"
			     "push %%ebx\n\t"
			     "mov %1, %%ebx\n\t"
			     "int $0x40\n\t"
			     "pop %%ebx\n\t"
			     "pop %%ebp"
			     : "=a"(r)
			     : "r"(&fi), "a"(70)
			     : "ecx", "edx", "esi", "edi", "memory", "cc");
	return r;
}

/* Default for the memory_cache option when settings.cfg says nothing. */
#define NSK_MEM_CACHE_DEFAULT "30%"

/* Sanity bounds for the resolved memory cache, MiB. The lower one keeps a
 * silly setting from making the cache useless; the upper one stops "30%" of a
 * large machine turning into a cache NetSurf will never fill anyway. */
#define NSK_MEM_CACHE_MIN_MB 4
#define NSK_MEM_CACHE_MAX_MB 256

/**
 * Resolve the memory_cache setting into a byte count.
 *
 * @param spec "48" (MiB), "30%" (per cent of the free RAM right now), or NULL
 *             for the built-in default.
 * @return Size in bytes, clamped to [NSK_MEM_CACHE_MIN_MB, NSK_MEM_CACHE_MAX_MB].
 */
static int nsk_memory_cache_bytes(const char *spec)
{
	const char *end;
	long value;
	long mb;

	if (spec == NULL || spec[0] == '\0')
		spec = NSK_MEM_CACHE_DEFAULT;

	value = strtol(spec, (char **)&end, 10);
	if (end == spec || value <= 0) {
		NSLOG(netsurf, WARNING,
		      "memory_cache: cannot parse '%s', using %s",
		      spec, NSK_MEM_CACHE_DEFAULT);
		spec = NSK_MEM_CACHE_DEFAULT;
		value = strtol(spec, (char **)&end, 10);
	}

	while (*end == ' ')
		end++;

	if (*end == '%') {
		/* fn 18.16 reports the free RAM in KiB. */
		unsigned long free_kb = (unsigned long)_ksys_get_ram_size();

		mb = (long)((free_kb / 1024) * (unsigned long)value / 100);
		NSLOG(netsurf, INFO,
		      "memory_cache: %ld%% of %lu KiB free -> %ld MiB",
		      value, free_kb, mb);
	} else {
		mb = value;
	}

	if (mb < NSK_MEM_CACHE_MIN_MB)
		mb = NSK_MEM_CACHE_MIN_MB;
	if (mb > NSK_MEM_CACHE_MAX_MB)
		mb = NSK_MEM_CACHE_MAX_MB;

	return (int)(mb * 1024 * 1024);
}

/* Read the enable_log setting before the option machinery exists.
 *
 * The log is opened from argv[0] as the very first thing main() does, so that
 * a fault during startup still leaves a trace -- long before nsoption_init()
 * and nsoption_read() have run. A setting that only took effect at option-read
 * time would therefore still create nsdbg.txt and write the startup lines into
 * it, which is precisely what "turn the log off" is meant to avoid. So scan
 * <exe dir>/res/settings.cfg (and the command line, which wins) by hand here.
 * The value is applied to the option table again after nsoption_read(), so the
 * two paths cannot disagree.
 *
 * exedir must end in a path separator.
 */
static bool nsk_scan_cfg_flag(const char *exedir, int argc, char **argv,
		const char *key, bool dflt)
{
	char path[256];
	char line[256];
	char opt[64];
	size_t klen = strlen(key);
	size_t olen;
	bool value = dflt;
	FILE *f;
	int i;

	if (klen + sizeof("--=") > sizeof(opt))
		return dflt;

	if (strlen(exedir) + sizeof("res/settings.cfg") <= sizeof(path)) {
		strcpy(path, exedir);
		strcat(path, "res/settings.cfg");
		f = fopen(path, "r");
		if (f != NULL) {
			while (fgets(line, sizeof(line), f) != NULL) {
				if (strncmp(line, key, klen) != 0 ||
						line[klen] != ':')
					continue;
				value = line[klen + 1] != '0';
			}
			fclose(f);
		}
	}

	/* --<key>=0, the spelling nsoption_commandline() accepts. */
	snprintf(opt, sizeof(opt), "--%s=", key);
	olen = strlen(opt);
	for (i = 1; i < argc; i++) {
		if (strncmp(argv[i], opt, olen) == 0)
			value = argv[i][olen] != '0';
	}

	return value;
}

static bool nsk_scan_enable_log(const char *exedir, int argc, char **argv)
{
	return nsk_scan_cfg_flag(exedir, argc, argv, "enable_log", true);
}

/* Is this the autotest launch form, "S <shot.png> <url>"? The full parse
 * happens much later (it needs the option table), but the answer is needed
 * before the log file is opened and before the disc cache is configured: a
 * hundreds-of-URLs sweep must not write a log or leave a warm cache that
 * makes the next run's timing meaningless. */
static bool nsk_scan_test_mode(int argc, char **argv)
{
	const char *a1;

	if (argc < 4)
		return false;
	a1 = argv[1];
	while (*a1 != '\0' && (unsigned char)*a1 <= ' ')
		a1++;
	return strcmp(a1, "S") == 0;
}

/* libcss's hunting hook (see css__style_hazard in libcss select/computed.h):
 * a ref or destroy is touching a computed style whose refcount reads as the
 * heap guard's poison, i.e. a style that was already freed. Log who, flush so
 * the line survives the crash, and trap: the kernel's register dump then
 * describes the touch itself, not the allocator abort minutes downstream. */
extern void (*css__style_hazard)(const void *style, uint32_t count,
		const char *what, void *caller);

static void nsk_style_hazard_report(const void *style, uint32_t count,
		const char *what, void *caller)
{
	extern const char *nsk_style_ctx;
	extern unsigned int nsk_style_ctx_gen;
	char b[160];

	snprintf(b, sizeof(b),
		 "STYLEHAZARD %s style=%p count=%08x caller=%p ctx=%s gen=%u\n",
		 what, style, (unsigned) count, caller,
		 nsk_style_ctx, nsk_style_ctx_gen);
	/* Board first, and forced: the hazard fires when the heap is already
	 * corrupt, so the file path (fopen/fwrite) may crash and eat the line
	 * -- and the gated write is silenced in test mode (vimeo, 2026-08-27:
	 * the int3 register dump arrived with no STYLEHAZARD line at all). */
	debug_board_force_str(b);
	nsk_log(b);
	nsk_log_flush();

	/* An arena-remove miss is the one hazard libcss RECOVERS from: the
	 * style is deliberately leaked instead of freed, precisely so the
	 * arena chain stays sound (see css_computed_style_destroy). Trapping
	 * on it turned a logged anomaly into a browser exit -- bbc.com died
	 * mid-load on `arena-remove-miss count=1 ctx=cache.root_style`, a
	 * page the recovery would have carried without a visible glitch. The
	 * trap stays for the unrecoverable shapes (poisoned/impossible
	 * refcounts: a genuine use-after-free in progress). */
	if (strcmp(what, "arena-remove-miss") == 0)
		return;

	__asm__ __volatile__ ("int3");
}

/* Open maximised: fill the screen work area (fn 48.5 excludes the
 * taskbar; fn 48.4 = title-bar height). The client (nsfb) is the work
 * area minus the window chrome the surface adds (9px borders + title),
 * and win_x/win_y position the window at the work-area origin. On a
 * screen too small to matter, or a kernel that answers nonsense, the
 * defaults stand. Shared by the single-process browser and the window
 * process of the split. */
static void nsk_pick_window_geometry(int *win_x, int *win_y,
				     int *width, int *height)
{
	{
		int kolibri_win_x = *win_x, kolibri_win_y = *win_y;
		int fewidth = *width, feheight = *height;
		/* fn 48.5 -> eax=(left<<16)|right, ebx=(top<<16)|bottom (kernel
		 * gui/window.inc:.getScreenWorkingArea). fn 48.4 -> title height.
		 * The second syscall MUST list ebx as clobbered or GCC may keep the
		 * work-area value cached in ebx and read garbage back. */
		extern void kolibri_window_furniture(int *w, int *h);
		unsigned int wa_x = 0, wa_y = 0, skin_h = 0, b_io = 4;
		int left, right, top, bottom, ww, wh;
		int furn_w = 9, furn_h = 0;
		__asm__ __volatile__("int $0x40" : "=a"(wa_x), "=b"(wa_y)
				     : "a"(48), "b"(5) : "memory");
		/* "+b": ebx is read (4) and written by the syscall, so GCC won't
		 * cache a stale work-area value in it across this call. */
		__asm__ __volatile__("int $0x40" : "=a"(skin_h), "+b"(b_io)
				     : "a"(48) : "memory");
		left   = (int)(wa_x >> 16);
		right  = (int)(wa_x & 0xffff);
		top    = (int)(wa_y >> 16);
		bottom = (int)(wa_y & 0xffff);
		ww = right - left + 1;
		wh = bottom - top + 1;
		/* Ask the surface for the real chrome size: the OUTER window is
		 * client + furniture, and the furniture is more than the title
		 * bar (side borders and, crucially, the bottom border). Taking
		 * off only skin_h here made the outer window taller than the
		 * work area, i.e. the window came out bigger than its own
		 * client area could ever be. */
		kolibri_window_furniture(&furn_w, &furn_h);
		if (ww >= 640 && wh >= 480 && skin_h > 0 && skin_h < 100) {
			kolibri_win_x = left;
			kolibri_win_y = top;
			/* fn 0 sizes are width-1: outer = client + furn + 1 */
			fewidth  = ww - 1 - furn_w;
			feheight = wh - 1 - furn_h;
		}
		{ char b[160]; sprintf(b,
		    "WINMAX workarea=%dx%d skin=%d furn=%d/%d -> client %dx%d at %d,%d\n",
		    ww, wh, (int)skin_h, furn_w, furn_h, fewidth, feheight,
		    kolibri_win_x, kolibri_win_y); nsk_log(b); }
		*win_x = kolibri_win_x;
		*win_y = kolibri_win_y;
		*width = fewidth;
		*height = feheight;
	}
}

int
main(int argc, char** argv)
{
	struct browser_window *bw;
	char *options;
	char *messages;
	nsurl *url;
	nserror ret;
	nsfb_t *nsfb;

	nsk_board("NS: main entered\n");

	/* Re-entry tripwire (reddit, 2026-09-11). The log showed a complete
	 * second start-up -- CPU, BUILD, WEBSTOR, HEAP_INIT -- appended to a
	 * run that had ended without a CRASH, and netsurf_register() then
	 * died on its "already initialised" check. The log file had stayed
	 * open across it (nsk_log_open() truncates, and both runs were there)
	 * and the big heap did not grow again, so this was one process whose
	 * entry point had been executed twice. Whoever jumps to _start --
	 * a call through a NULL function pointer runs the MENUET02 header as
	 * code, and the kernel can bounce a ring-0 fault into our handler --
	 * left their frames on the stack; scan them now, while they are
	 * still there, and stop instead of dying later in the registration
	 * check with a stack that says nothing. */
	{
		static int nsk_main_entered;

		if (nsk_main_entered) {
			nsk_board("NS REENTRY: main() entered twice in one "
				  "process\n");
			nsk_log("REENTRY main() entered twice -- entry point "
				"re-executed (NULL call? ring-0 bounce?)\n");
			nsk_log_stack("REENTRY", 1);
			nsk_log_flush();
			__asm__ __volatile__ ("int $0x40" : : "a"(-1));
		}
		nsk_main_entered = 1;
	}

	/* "--worker <shm>" at argv[1]: this process is the page half of the
	 * two-process browser (kolibri_split.h). Attaches to the area and
	 * strips the two arguments; everything below then sees the launch
	 * parameter the shell was given. */
	nsk_split_parse_args(&argc, argv);

	/* The worker was started by a shell that already passed this. */
	if (nsk_split_role != NSK_SPLIT_WORKER && nsk_kernel_volinfo() == 2) {
		nsk_notify_show("NetSurf\\nThis system is not supported.\\n"
				"Please use the latest version of ColibriOS.\\n"
				"https://colibrios.org/", "tdE");
		exit(0);
	}

	/* HUNTING (2026-08-13, the bing style over-release): report a ref or
	 * destroy of a computed style whose refcount is the heap guard's
	 * poison, at the moment of the touch and with the toucher's address --
	 * the allocator's own abort comes minutes later and names the victim.
	 * The int3 hands the kernel the registers right here, so the register
	 * dump and the STYLEHAZARD line describe the same instant. */
	css__style_hazard = nsk_style_hazard_report;
	struct netsurf_table framebuffer_table = {
		.misc = &framebuffer_misc_table,
		.window = &framebuffer_window_table,
		.clipboard = framebuffer_clipboard_table,
		.download = &kolibri_download_table,
		.fetch = framebuffer_fetch_table,
		.utf8 = framebuffer_utf8_table,
		.bitmap = framebuffer_bitmap_table,
		.layout = framebuffer_layout_table,
		.search = &framebuffer_search_table,
		/* Persistent on-disk cache for fetched resources (images, CSS,
		 * scripts). Without this the frontend gets the null backing
		 * store and re-downloads everything each visit. Path/size are
		 * set as options in set_defaults(). */
		.llcache = filesystem_llcache_table,
		/* POSIX defaults with a working mkdir_all (fn 70.9); filled
		 * in just below, since default_file_table is not a constant
		 * expression. */
		.file = &kolibri_file_table,
	};

	kolibri_file_table = *default_file_table;
	kolibri_file_table.mkdir_all = nsk_mkdir_all;

	/* Open the persistent on-disk log in <exe dir>/logs/ (the exe directory
	 * is derived from argv[0]), before anything else so early diagnostics
	 * are captured. */
	{
		const char *a0 = argv[0];
		char *lp;
		int i, slash = -1;
		while (*a0 != '\0' && *a0 != '/' && *a0 != '\\')
			a0++;
		/* Remember the full exe path so Ctrl+N can relaunch us. */
		if (a0[0] != '\0' && strlen(a0) < sizeof(nsk_exe_path)) {
			strcpy(nsk_exe_path, a0);
			nsk_path_sanitise(nsk_exe_path);
		}
		/* Launched through the /colibrios alias? Swap in the real
		 * mount so everything derived below (log, base dir, web
		 * storage, cache placement) sees the true location. */
		if (nsk_exe_path[0] != '\0' &&
		    nsk_resolve_kolibrios_alias(nsk_exe_path,
						sizeof(nsk_exe_path)))
			a0 = nsk_exe_path;
		lp = malloc(strlen(a0) + 16);
		strcpy(lp, a0);
		for (i = 0; lp[i] != '\0'; i++)
			if (lp[i] == '/' || lp[i] == '\\')
				slash = i;
		if (slash >= 0)
			lp[slash + 1] = '\0';
		else
			strcpy(lp, "/hd1/1/");
		/* Before anything derives a path from it: some launchers hand
		 * us a doubled slash. */
		nsk_path_sanitise(lp);
		/* Remember the exe directory: res/, the profile and the logs
		 * directory are all derived from it. */
		if (strlen(lp) < sizeof(nsk_base_dir))
			strcpy(nsk_base_dir, lp);
		/* settings.cfg enable_log:0 -- no file is created and nothing
		 * is written, but the path is still remembered so F2 can turn
		 * the log on mid-session. */
		if (nsk_scan_test_mode(argc, argv))
			nsk_test_mode = true;
		nsk_log_set_enabled(nsk_scan_enable_log(lp, argc, argv));
		/* Two processes unless told otherwise (settings.cfg
		 * single_process:1, or --single_process=1). The autotest
		 * harness measures the engine and waits for one process to
		 * exit, so it stays single. The window process writes no
		 * log: nsdbg.txt belongs to the page process, which is the
		 * browser proper. */
		if (nsk_split_role == NSK_SPLIT_SINGLE && !nsk_test_mode &&
		    !nsk_scan_cfg_flag(lp, argc, argv, "single_process",
				       false))
			nsk_split_role = NSK_SPLIT_SHELL;
		if (nsk_split_role == NSK_SPLIT_SHELL)
			nsk_log_set_enabled(0);
		/* Flush per line instead of every 500 ms. Costs 8-12% of a
		 * load, and is the difference between a log that ends where
		 * the crash happened and one that ends at the last flush --
		 * so it is a settings.cfg key rather than a rebuild. Must be
		 * decided before nsk_log_open() below picks the buffering. */
		nsk_log_unbuffered = nsk_scan_cfg_flag(lp, argc, argv,
						       "log_unbuffered", false);
		free(lp);
		/* Autotest ("S <shot> <url>") writes its log NEXT TO ITS OWN
		 * SCREENSHOT -- "00002_bbc.com.png" gets "00002_bbc.com.log",
		 * the same base name the .sts uses -- so a sweep ends with one
		 * log per URL instead of a single nsdbg.txt that each launch
		 * truncated. (It used to log nothing at all for exactly that
		 * reason: one file, overwritten 150 times, was not worth the
		 * write time it cost.)  Everything else logs to
		 * <exe dir>/logs/nsdbg.txt: not next to the exe, alongside the
		 * F8 dump and the F10 screenshots. nsk_logs_path() creates the
		 * directory (and falls back to the RAM disk if it cannot), so
		 * the fopen below has somewhere to land. */
		{
			const char *ld;
			size_t need;
			char *lognam;

			if (nsk_test_mode) {
				const char *shot = argv[2];
				size_t slen = strlen(shot);

				/* "<dir>/00002_bbc.com.png" -> ".log" */
				if (slen > 4 &&
				    strcmp(shot + slen - 4, ".png") == 0)
					slen -= 4;
				need = slen + sizeof(".log");
				lognam = malloc(need);
				if (lognam != NULL) {
					memcpy(lognam, shot, slen);
					strcpy(lognam + slen, ".log");
				}
			} else {
				ld = nsk_logs_path();
				need = strlen(ld) + sizeof("nsdbg.txt");
				lognam = malloc(need);
				if (lognam != NULL)
					snprintf(lognam, need, "%snsdbg.txt",
						 ld);
			}

			if (lognam != NULL) {
				nsk_log_open(lognam);
				free(lognam);	/* nsk_log_open() keeps a copy */
			}
		}
		nsk_board("NS: log open done\n");
	}

	/* Now that there is somewhere to write: take CPU exceptions long
	 * enough to record where we died. Costs nothing until one happens. */
	nsk_install_crash_handler();

	/* Refcount-corruption tripwire (x.com doctype vtable, 2026-08-26):
	 * catches a dom_string_unref()/dom_node_unref() aimed at something
	 * that is not one, logging the caller instead of corrupting it. */
	nsk_install_refcnt_tripwire();

	/* Which SIMD the hot pixel loops may use. Must run before anything
	 * draws; the flag is read per span fill. */
	{
		char b[40];
		nsk_cpu_detect();
		nsk_prof_init();	/* needs CPUID to have been probed */
		sprintf(b, "CPU sse2=%d hz=%u\n", nsk_cpu_has_sse2,
				nsk_cpu_hz);
		nsk_log(b);
	}

	/* Which BUILD wrote this log.
	 *
	 * A crash log is only as good as the .elf it is symbolized against,
	 * and every rebuild overwrites both nskolibrios.elf and the archived
	 * netsurf311.elf. Reading the 2026-09-07 sweep, no elf in the tree
	 * matched the binary that had faulted -- tools/sym.py answered
	 * confidently and named the wrong functions -- and nothing in the log
	 * said so. `iend` is the MENUET02 header's image size (offset 16) --
	 * the image base is 0, so reading it out of our own memory IS reading
	 * the header -- but SIZE ALONE IS NOT AN IDENTITY: the link pads, and
	 * three consecutive builds of this tree came out byte-for-byte the
	 * same length while their .text had moved by 0x2a. Two link-time
	 * addresses from different objects go with it, because anything that
	 * moves code moves at least one of them. (A checksum of the image was
	 * the first attempt and is wrong: by the time this runs, .data has
	 * been written to, so the guest and the file disagree.)
	 *
	 * tools/sym.py prints the same three numbers for whatever .elf it was
	 * given. If they disagree, every symbol it prints is a confident lie. */
	{
		/* Same read kolibri_debug.c's stack scanner already makes. */
		unsigned int iend = *(volatile unsigned int *) 16;
		char b[120];

		sprintf(b, "BUILD iend=%08x log=%08x main=%08x %s %s\n",
			iend, (unsigned) (uintptr_t) &nsk_log,
			(unsigned) (uintptr_t) &main, __DATE__, __TIME__);
		nsk_log(b);
		sprintf(b, "KERNEL f70.13 eax=%d type=%u fs=%.8s\n",
			nsk_kernel_volinfo(), *(uint32_t *) nsk_volinfo,
			(const char *) nsk_volinfo + 24);
		nsk_log(b);
	}

	/* localStorage persists in the profile directory, alongside the cookie
	 * jar -- see nsk_profile_path(). The store itself is frontend-agnostic;
	 * only the writable location is a platform matter. (This used to be
	 * nsk_base_dir, so an upgrade leaves a stale webstorage.dat next to the
	 * exe; it is simply ignored, and can be deleted.) */
	webstorage_set_path(nsk_profile_path());

	/* Enable the dynamic process heap (syscall 68.11). Without it ColibriOS
	 * fn 68.12 (used by malloc for large blocks) fails, so big allocations —
	 * image bitmaps and large CSS/HTML buffers — return NULL and the browser
	 * either drops the content or crashes on a complex page. */
	{
		unsigned int heapsize;
		char b[48];
		__asm__ __volatile__ ("int $0x40" : "=a"(heapsize)
				      : "a"(68), "b"(11));
		sprintf(b, "HEAP_INIT ret=%u\n", heapsize);
		nsk_log(b);
	}

        ret = netsurf_register(&framebuffer_table);
        if (ret != NSERROR_OK) {
		die("NetSurf operation table failed registration");
        }

	/* ColibriOS: resources live in <dir-of-exe>/res. Build a malloc'd,
	 * NULL-terminated respaths vector from argv[0]. filepath_find() iterates
	 * respaths until NULL, so the terminator is mandatory (a non-terminated
	 * vector crashed the 3.4 port). */
	{
		/* Use the alias-resolved exe path when we have one. */
		const char *a0 = nsk_exe_path[0] != '\0' ? nsk_exe_path
							 : argv[0];
		char *dir;
		int i, slash = -1;
		/* ColibriOS argv[0] can carry a stray leading control byte before
		 * the real path; start at the first '/'. */
		while (*a0 != '\0' && *a0 != '/' && *a0 != '\\')
			a0++;
		/* Room for the "/rd/1/" fallback plus "res": with argv[0] a
		 * bare name, a0 is empty and +8 was two bytes short. */
		dir = malloc(strlen(a0) + 16);
		if (dir == NULL)
			return 1;
		strcpy(dir, a0);
		for (i = 0; dir[i] != '\0'; i++) {
			if (dir[i] == '/' || dir[i] == '\\')
				slash = i;
		}
		if (slash >= 0) {
			dir[slash + 1] = '\0';
		} else {
			strcpy(dir, "/rd/1/");
		}
		/* The scan above steps over a leading control byte but not one
		 * sitting between slashes, which is exactly what the launcher
		 * sends ("/\x03/hd0/1/netsurf"). Left in, every resource became
		 * a file:///%03/... URL. */
		nsk_path_sanitise(dir);
		strcat(dir, "res");
		respaths = malloc(2 * sizeof(char *));
		respaths[0] = dir;
		respaths[1] = NULL;
	}

	/* Load the native ColibriOS hardware cursors from res/cursors/ now that
	 * respaths points at <exe dir>/res. */
	kolibri_load_cursors();

	/* initialise logging. Not fatal if it fails but not much we
	 * can do about it either.
	 */
	nslog_init(nslog_stream_configure, &argc, argv);

	/* Take the render callback back off the core (which aims it at the
	 * dead stderr) and point it at nsdbg.txt. Filter: everything at
	 * WARNING and above, plus the whole jserrors category, so script
	 * exceptions show up without drowning the log in DEBUG chatter. */
	nslog_set_filter("(level:WARNING || cat:jserrors)");
	nslog_set_render_callback(nsk_render_log, NULL);
	nslog_uncork();

	/* Chrome colours come from the skin; read them before any widget is
	 * built. Page furniture is untouched -- see set_defaults(). */
	nsk_syscolours_init();

	/* user options setup */
	nsk_board("NS: before nsoption_init\n");
	ret = nsoption_init(set_defaults, &nsoptions, &nsoptions_default);
	if (ret != NSERROR_OK) {
		die("Options failed to initialise");
	}
	options = filepath_find(respaths, "settings.cfg");
	nsoption_read(options, nsoptions);
	free(options);
	nsoption_commandline(&argc, argv, nsoptions);

	/* The log switch was already applied from a hand-scan of settings.cfg
	 * before the log was opened; re-apply it from the parsed options so a
	 * settings.cfg found somewhere else on respaths still counts. Test
	 * mode included: its log is the per-URL <shot>.log. */
	if (nsk_split_role != NSK_SPLIT_SHELL)
		nsk_log_set_enabled(nsoption_bool(enable_log));

	/* Starting state of the bilinear image filter; F1 toggles it after. */
	nsfb_plot_smooth_scale = nsoption_fast_off(img_smoothing);

	/* What every new tab starts at; see nsk_settings_applied(). */
	nsk_scale_applied = nsoption_int(scale);

	/* The window process stops here: it needs the cursors and the
	 * resource path, and nothing of the core. nsk_split_shell_main()
	 * spawns the page process, runs the window and exits; it returns
	 * only when the split could not be set up, in which case this
	 * process carries on as the whole browser. */
	if (nsk_split_role == NSK_SPLIT_SHELL) {
		int wx = 0, wy = 0, cw = 800, ch = 600;
		char *tail = NULL;

		if (argc > 1) {
			size_t plen = 0;
			int i;

			for (i = 1; i < argc; i++)
				plen += strlen(argv[i]) + 1;
			tail = malloc(plen + 1);
			if (tail != NULL) {
				tail[0] = '\0';
				for (i = 1; i < argc; i++) {
					if (i > 1)
						strcat(tail, " ");
					strcat(tail, argv[i]);
				}
			}
		}
		extern int kolibri_borderless;

		/* the shell draws its own caption: see kolibri_split.c */
		kolibri_borderless = 1;
		nsk_pick_window_geometry(&wx, &wy, &cw, &ch);
		if (nsk_split_shell_main(nsk_exe_path, tail, wx, wy, cw, ch)
		    < 0) {
			kolibri_borderless = 0;
			nsk_board("NS SPLIT: single process instead\n");
			nsk_split_role = NSK_SPLIT_SINGLE;
		}
		free(tail);
	}


	/* Ad/tracker blocklist. Loaded once from res/adblock.dat; absent file
	 * just means no blocking. Must follow the options read so
	 * js_adblock=0 in settings.cfg (or --js_adblock=0) switches it off. */
	if (nsoption_bool(js_adblock)) {
		nsk_adblock_init();
	} else {
		nsk_adblock_set_enabled(false);
	}

	/* The cosmetic half of the blocker is the core's UA sheet option; the
	 * settings.cfg key for it is css_adblock, so copy it across here rather
	 * than in set_defaults() (which runs before the file is read). */
	nsoption_set_bool(block_advertisements, nsoption_bool(css_adblock));

	/* Cache sizes are configured in megabytes (memory_cache also accepts a
	 * per cent of free RAM); the core wants bytes. Both are read by
	 * netsurf_init() below, so converting here is in time. */
	{
		int disc_mb = nsoption_int(disc_cache_mb);

		if (disc_mb < 0)
			disc_mb = 0;
		/* Autotest: no persistent cache. Every URL must be fetched the
		 * same way, and a run must not be scored on what an earlier
		 * run left on disc. Size 0 stops the backing store writing. */
		if (nsk_test_mode)
			disc_mb = 0;
		nsoption_set_int(memory_cache_size,
				 nsk_memory_cache_bytes(
					 nsoption_charp(memory_cache)));
		nsoption_set_uint(disc_cache_size,
				  (unsigned int)disc_mb * 1024 * 1024);
	}

	nsk_apply_download_path();

	/* On the RAM disk the directory is gone after every boot, and the
	 * toolbar's downloads button would then hand a non-existent path to the
	 * file manager. Create it up front. Only for /tmp*: on a real disk the
	 * folder survives, and making one unbidden on the user's partition is
	 * not ours to do -- the download paths create it on demand anyway. */
	if (strncasecmp(nsk_download_dir, "/tmp", 4) == 0) {
		char probe[sizeof(nsk_download_dir) + 2];

		/* nsk_mkdir_all() takes a file name and creates its directory,
		 * so hang a dummy leaf off the path. */
		snprintf(probe, sizeof(probe), "%s/x", nsk_download_dir);
		nsk_mkdir_all(probe);
	}

	/* message init */
	messages = filepath_find(respaths, "Messages");
	nsk_board("NS: before messages\n");
        ret = messages_add_from_file(messages);
	free(messages);
	if (ret != NSERROR_OK) {
		fprintf(stderr, "Message translations failed to load\n");
	}

	/* common initialisation */
	nsk_board("NS: before netsurf_init\n");
	ret = netsurf_init(NULL);
	if (ret != NSERROR_OK) {
		die("NetSurf failed to initialise");
	}

	nsk_board("NS: core init done\n");

	/* Override, since we have no support for non-core SELECT menu */
	nsoption_set_bool(core_select_menu, true);

	/* Networking needs no init here. http.obj and network.obj are both
	 * gone: the two schemes run on raw fn-75 sockets in
	 * content/fetchers/https_kolibri.c, and names resolve through its own
	 * UDP resolver (nsk_dns.c). */

	/* Register the RAM and ColibriOS framebuffer surfaces explicitly: under
	 * the static kos32 link the libnsfb __attribute__((constructor))
	 * self-registration never runs, and referencing the *_rtns symbols also
	 * forces ram.o/kolibri.o to be pulled from libnsfb.a. Without the RAM
	 * surface every decoded image bitmap fails to allocate. */
	{
		struct nsfb_surface_rtns_s;
		extern void _nsfb_register_surface(int type,
				const struct nsfb_surface_rtns_s *rtns,
				const char *name);
		extern const struct nsfb_surface_rtns_s ram_rtns;
		extern const struct nsfb_surface_rtns_s kolibri_rtns;
		_nsfb_register_surface(NSFB_SURFACE_RAM, &ram_rtns, "ram");
		_nsfb_register_surface(NSFB_SURFACE_KOLIBRI, &kolibri_rtns, "kolibri");
	}

	/* No command-line surface selection on ColibriOS: hardcode the window. */
	fename = "kolibri";
	febpp = 32;
	fewidth = 800;
	feheight = 600;
	/* Honour the configured start page (settings.cfg: homepage_url:...); the
	 * launch parameter (feparam) still overrides this below. Falls back
	 * to the bundled welcome page. */
	if ((nsoption_charp(homepage_url) != NULL) &&
	    (nsoption_charp(homepage_url)[0] != '\0'))
		feurl = nsoption_charp(homepage_url);
	else
		feurl = "about:welcome";

	if (nsk_split_role == NSK_SPLIT_WORKER) {
		/* The page process: no window. The surface is the shared
		 * frame, sized to the client area the window process
		 * reported. */
		fename = "extmem";
		fewidth = nsk_split->client_w;
		feheight = nsk_split->client_h;
		nsk_split_worker_register_surface();
		{ char b[96]; sprintf(b, "SPLIT worker frame %dx%d of %dx%d\n",
		    fewidth, feheight, nsk_split->max_w, nsk_split->max_h);
		  nsk_log(b); }
	} else {
		extern int kolibri_win_x, kolibri_win_y;

		nsk_pick_window_geometry(&kolibri_win_x, &kolibri_win_y,
					 &fewidth, &feheight);
	}

	/* Command-line parameter: a URL to go to, or a local web page to
	 * display (file managers pass a bare filesystem path such as
	 * /hd0/1/page.htm). The kos32 crt splits the command line on spaces,
	 * so rejoin the tail in case the path contains them. */
	if (argc > 1) {
		size_t plen = 0;
		int i;
		char *param;

		/* Autotest mode: "S <shot.png> <url>" (harness-issued, no spaces
		 * in the tokens). Detect it before the generic rejoin below. */
		{
			const char *a1 = argv[1];
			while (*a1 != '\0' && (unsigned char)*a1 <= ' ')
				a1++;
			if (argc >= 4 && strcmp(a1, "S") == 0) {
				nsk_test_mode = true;
				nsk_test_shot = strdup(argv[2]);
				feparam = argv[3];
				{ char b[220]; sprintf(b,
				    "AUTOTEST mode shot=[%.80s] url=[%.100s]\n",
				    nsk_test_shot, feparam);
				  nsk_log(b); debug_board_write_str(b); }
			}
		}

		if (nsk_test_mode) {
			/* feparam already set to the url */
		} else {

		for (i = 1; i < argc; i++)
			plen += strlen(argv[i]) + 1;
		param = malloc(plen + 1);
		if (param != NULL) {
			param[0] = '\0';
			for (i = 1; i < argc; i++) {
				if (i > 1)
					strcat(param, " ");
				strcat(param, argv[i]);
			}
			/* strip leading control bytes/spaces and trailing
			 * spaces some launchers add around the parameter */
			{
				char *s = param, *e;
				while (*s != '\0' && (unsigned char)*s <= ' ')
					s++;
				e = s + strlen(s);
				while (e > s && (unsigned char)e[-1] <= ' ')
					*--e = '\0';
				if (*s != '\0')
					feparam = s;
			}
			{ char b[160]; sprintf(b, "PARAM [%.120s]\n",
			    feparam ? feparam : "(empty)"); nsk_log(b); }
		}
		} /* end else (non-autotest rejoin) */
	}

	nsk_board("NS: before fb init\n");

	nsfb = framebuffer_initialise(fename, fewidth, feheight, febpp);
	if (nsfb == NULL)
		die("Unable to initialise framebuffer");

	framebuffer_set_cursor(&pointer_image);

	nsk_board("NS: cursor set\n");
	if (fb_font_init() == false)
		die("Unable to initialise the font system");
	nsk_board("NS: font ok\n");

	fbtk = fbtk_init(nsfb);

	/* Shared tab strip across the top; every browser window (tab) is
	 * created below it (see create_normal_browser_window). Must exist
	 * before the first browser_window_create() call below. */
	tabbar = fbtk_create_window(fbtk, 0, 0, 0, NSK_TABBAR_HEIGHT,
				    NSK_TABBAR_BG);
	fbtk_set_mapping(tabbar, true);
	nsk_board("NS: tabbar ok\n");

	fbtk_enable_oskb(fbtk);
	nsk_board("NS: oskb ok\n");

	urldb_load_cookies(nsoption_charp(cookie_file));
	nsk_board("NS: cookies ok\n");

	/* create an initial browser window */

	NSLOG(netsurf, INFO, "calling browser_window_create");

	/* Resolve what to open: the command-line parameter if one was given,
	 * otherwise the home page. A parameter starting with '/' is a
	 * ColibriOS filesystem path (a local web page) and goes through
	 * netsurf_path_to_nsurl (file: URL with proper escaping); anything
	 * with a scheme (':' before any '/') is used as-is; a bare host like
	 * "kolibrios.org" gets "http://" prepended. */
	url = NULL;
	if (feparam != NULL) {
		if (feparam[0] == '/') {
			ret = netsurf_path_to_nsurl(feparam, &url);
		} else {
			bool has_scheme = false;
			const char *c;
			for (c = feparam; *c != '\0' && *c != '/'; c++) {
				if (*c == ':') {
					has_scheme = true;
					break;
				}
			}
			if (has_scheme) {
				ret = nsurl_create(feparam, &url);
			} else {
				char *tmp = malloc(strlen(feparam) + 8);
				if (tmp != NULL) {
					sprintf(tmp, "http://%s", feparam);
					ret = nsurl_create(tmp, &url);
					free(tmp);
				} else {
					ret = NSERROR_NOMEM;
				}
			}
		}
		if (ret != NSERROR_OK) {
			char b[160];
			sprintf(b, "PARAM unusable (err=%d), homepage\n",
				(int)ret);
			nsk_log(b);
			url = NULL;
		}
	}
	if (url == NULL) {
		ret = nsurl_create(feurl, &url);
	}
	if (ret == NSERROR_OK) {
		nsk_board("NS: url ok, bwc call\n");
		/* Autotest: open the measurement BEFORE the navigation, not
		 * after it returns. browser_window_create() runs the initial
		 * about:blank navigation to completion, throbber stop
		 * included, so stamping start_cs afterwards left loaded_cs
		 * pointing at a moment before the run began -- and the load
		 * time it feeds is unsigned. See the wallclock print. */
		if (nsk_test_mode) {
			extern unsigned int nsk_paint_boxes_hwm;

			nsk_test_start_cs = nsk_now_cs();
			nsk_test_loaded = false;
			nsk_test_loaded_cs = 0;
			nsk_test_seen_mut = 0;
			nsk_test_mut_cs = 0;
			nsk_paint_boxes_hwm = 0;
			nsk_test_armed = true;
		}
		ret = browser_window_create(BW_CREATE_HISTORY,
					      url,
					      NULL,
					      NULL,
					      &bw);
		nsk_board("NS: bwc returned\n");
		nsurl_unref(url);
	}
	if (ret != NSERROR_OK) {
		fb_warn_user("Errorcode:", messages_get_errorcode(ret));
	} else {
		/* Autotest: arm the capture-and-exit driver now that the page
		 * navigation has been kicked off by browser_window_create(). */
		if (nsk_test_mode) {
			nsk_test_bw = bw;
			/* start_cs was stamped before the create above. */
			/* No zone profiler here. Its only output is
			 * nsk_prof_dump() into nsdbg.txt, and the log is off
			 * in this mode -- so it would cost an RDTSC pair per
			 * zone for nothing, and nsk_status_set() would stamp
			 * "[PROF] " across the status bar of every captured
			 * screenshot. F12 profiles interactively instead. */
			nsk_prof_enabled = 0;
			framebuffer_schedule(300, nsk_test_tick, NULL);
		}

		/* Build the (hidden) find-in-page bar. Created after the first
		 * browser window so it sits on top of it. */
		create_search_bar();

		framebuffer_run();
		nsk_split_worker_exiting();

		/* Not `bw`: the first tab may have been closed while another
		 * was open, and its browser_window freed with it. Whatever is
		 * still in the tab list is what there is to destroy. */
		while (window_list != NULL)
			browser_window_destroy(window_list->bw);
	}

	/* Flush localStorage before the heap goes; nothing writes it after. */
	webstorage_finalise();

	netsurf_exit();

	if (fb_font_finalise() == false)
		NSLOG(netsurf, INFO, "Font finalisation failed.");

	/* finalise options */
	nsoption_finalise(nsoptions, nsoptions_default);

	/* finalise logging */
	nslog_finalise();

	return 0;
}

void gui_resize(fbtk_widget_t *root, int width, int height)
{
	struct gui_window *gw;
	nsfb_t *nsfb = fbtk_get_nsfb(root);

	/* Enforce a minimum */
	if (width < 300)
		width = 300;
	if (height < 200)
		height = 200;

	if (framebuffer_resize(nsfb, width, height, febpp) == false) {
		return;
	}

	fbtk_set_pos_and_size(root, 0, 0, width, height);

	fewidth = width;
	feheight = height;

	/* keep the tab strip full-width across the top */
	if (tabbar != NULL)
		fbtk_set_pos_and_size(tabbar, 0, 0, 0, NSK_TABBAR_HEIGHT);

	/* keep the find bar full-width along the bottom */
	if (search_bar != NULL)
		fbtk_set_pos_and_size(search_bar, 0, height - NSK_SEARCH_H,
				      0, NSK_SEARCH_H);

	for (gw = window_list; gw != NULL; gw = gw->next) {
		resize_normal_browser_window(gw,
				nsoption_int(fb_furniture_size));
		kolibri_fire_resize_event(gw);
	}

	/* tab widths depend on the new window width */
	tabbar_rebuild();

	fbtk_request_redraw(root);
}


/*
 * Local Variables:
 * c-basic-offset:8
 * End:
 */
