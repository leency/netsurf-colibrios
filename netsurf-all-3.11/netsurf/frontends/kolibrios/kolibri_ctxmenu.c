/*
 * Right-click context menu for the ColibriOS frontend.
 *
 * The menu is a plain fbtk window holding one text widget per item, created as
 * a child of the browser window's container so it is drawn (and hit-tested)
 * above the page. It lives only while it is on screen.
 *
 * Nothing happens inside the click callback beyond recording which item was
 * hit: the actions destroy the menu and may navigate or spawn a tab, so they
 * are run from the main event loop instead (see kolibri_ctxmenu_run_pending),
 * the same deferral the tab strip uses.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <sys/ksys.h>		/* _ksys_mkdir */

#include <libnsfb.h>
#include <libnsfb_event.h>

#include "utils/log.h"
#include "utils/nsurl.h"
#include "utils/utils.h"
#include "utils/file.h"
#include "netsurf/browser_window.h"
#include "netsurf/content.h"
#include "netsurf/keypress.h"
#include "netsurf/plotters.h"
#include "desktop/browser_history.h"

#include "kolibrios/gui.h"
#include "kolibrios/fbtk.h"
#include "kolibrios/font.h"
#include "kolibrios/kolibri_ctxmenu.h"
#include "kolibrios/kolibri_debug.h"	/* nsk_log */

#include <nsutils/time.h>

/* Scratch copy of the page markup, and the editor shown it. Overwritten each
 * time rather than accumulating files on the ram disk. */
#define CTX_SOURCE_PATH "/tmp0/1/page.htm"
#define CTX_EDITOR_PATH "/sys/develop/cedit"

/* Implemented in gui.c: writes to the window's status bar. */
extern void kolibri_download_status(struct gui_window *gw, const char *text);
/* Implemented in clipboard.c. */
extern void kolibri_clipboard_set_text(const char *buffer, size_t length);
/* Implemented in libnsfb's ColibriOS surface: how long the last button
 * transition sat between being sampled and being delivered. */
extern unsigned nsk_btn_lag_ms;

#define CTX_ITEM_H	22	/* height of one item              */
#define CTX_SEP_H	5	/* separator strip: 2px rule, padded */
#define CTX_PAD_X	13	/* label inset from the menu face  */
#define CTX_FONT_ADJUST	3	/* points off the default label size */
/* Frame: 1px dark then 1px light on the top and left, a single line-colour
 * edge on the bottom and right. */
#define CTX_FRAME_TL	2
#define CTX_FRAME_BR	1
#define CTX_MIN_W	120
#define CTX_MAX_W	280
#define CTX_MAX_ITEMS	12

enum ctx_action {
	CTX_ACT_NONE = 0,
	CTX_ACT_SEPARATOR,	/* not an action: a rule between groups */
	CTX_ACT_COPY,
	CTX_ACT_OPEN_LINK_TAB,
	CTX_ACT_SAVE_LINK,
	CTX_ACT_COPY_LINK_URL,
	CTX_ACT_SAVE_IMAGE,
	CTX_ACT_COPY_IMAGE_URL,
	CTX_ACT_BACK,
	CTX_ACT_VIEW_SOURCE,
	CTX_ACT_COPY_PAGE_URL,
};

static struct {
	fbtk_widget_t *window;		/* the popup, NULL when closed  */
	struct gui_window *gw;		/* window it belongs to         */

	/* position/size relative to the browser widget, kept so the page can
	 * be repaired when the menu goes away */
	int x, y, w, h;

	nsurl *link;			/* held ref, or NULL            */
	nsurl *image;			/* held ref, or NULL            */
	/* The image content itself, so "Save Image" can write the bytes the
	 * core already holds instead of fetching them again. Borrowed, not
	 * referenced: the page displaying it keeps it alive, and the menu only
	 * outlives the click by one turn of the event loop. */
	struct hlcache_handle *image_obj;

	enum ctx_action pending;
} ctx;


/* Where the time between the press and the menu on screen actually goes.
 * Three separate suspects -- the press waiting its turn in the event loop,
 * the build itself, and the frame that paints it -- and only a breakdown
 * tells them apart. Costs one log line per right-click. */
static uint64_t ctx_press_ms;		/* RMB press dispatched          */
static uint64_t ctx_built_ms;		/* open() returned; 0 = reported */


/* exported function documented in kolibri_ctxmenu.h */
void kolibri_ctxmenu_mark_press(void)
{
	nsu_getmonotonic_ms(&ctx_press_ms);
}


/* exported function documented in kolibri_ctxmenu.h */
void kolibri_ctxmenu_note_painted(void)
{
	uint64_t now;
	char b[128];

	if (ctx_built_ms == 0)
		return;

	nsu_getmonotonic_ms(&now);
	sprintf(b, "CTXMENU paint %ums, press->onscreen %ums\n",
		(unsigned)(now - ctx_built_ms),
		(unsigned)(now - ctx_press_ms));
	nsk_log(b);
	ctx_built_ms = 0;
}


static int ctx_item_click(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	/* The menu opens on the right-button PRESS, so the release ending that
	 * press lands on whichever item sits under the cursor. Items answer to
	 * the left button only: the stray right-button release is swallowed
	 * here without firing anything. */
	if (cbi->event->type != NSFB_EVENT_KEY_UP ||
	    cbi->event->value.keycode != NSFB_KEY_MOUSE_1)
		return 1;	/* swallow the press too */

	ctx.pending = (enum ctx_action)(intptr_t)cbi->context;
	return 1;
}


/* exported function documented in kolibri_ctxmenu.h */
bool kolibri_ctxmenu_visible(void)
{
	return ctx.window != NULL;
}


/* exported function documented in kolibri_ctxmenu.h */
void kolibri_ctxmenu_close(void)
{
	struct gui_window *gw = ctx.gw;
	int x = ctx.x, y = ctx.y, w = ctx.w, h = ctx.h;

	if (ctx.window == NULL)
		return;

	fbtk_destroy_widget(ctx.window);
	ctx.window = NULL;
	ctx.gw = NULL;
	ctx.pending = CTX_ACT_NONE;
	ctx.image_obj = NULL;

	if (ctx.link != NULL) {
		nsurl_unref(ctx.link);
		ctx.link = NULL;
	}
	if (ctx.image != NULL) {
		nsurl_unref(ctx.image);
		ctx.image = NULL;
	}

	/* Repaint just the strip of page the menu covered. */
	if (gw != NULL)
		kolibri_browser_queue_redraw(gw, x, y, x + w, y + h);
}


/* exported function documented in kolibri_ctxmenu.h */
void kolibri_ctxmenu_page_painted(struct gui_window *gw,
				  int x0, int y0, int x1, int y1)
{
	/* The page is a sibling painted on its own: a hover repaint of a link
	 * under the menu went straight over it. The menu is walked after the
	 * page, so this lands in the same frame. */
	if (ctx.window == NULL || ctx.gw != gw)
		return;
	if (x1 <= ctx.x || x0 >= ctx.x + ctx.w ||
	    y1 <= ctx.y || y0 >= ctx.y + ctx.h)
		return;
	fbtk_request_redraw(ctx.window);
}


/* exported function documented in kolibri_ctxmenu.h */
void kolibri_ctxmenu_close_for(struct gui_window *gw)
{
	if (ctx.window != NULL && ctx.gw == gw) {
		/* The popup is a child of the window being torn down, so fbtk
		 * destroys it for us; drop our references without touching it
		 * and without asking for a repaint of a dying window. */
		ctx.window = NULL;
		ctx.gw = NULL;
		ctx.pending = CTX_ACT_NONE;
		ctx.image_obj = NULL;
		if (ctx.link != NULL) {
			nsurl_unref(ctx.link);
			ctx.link = NULL;
		}
		if (ctx.image != NULL) {
			nsurl_unref(ctx.image);
			ctx.image = NULL;
		}
	}
}


/* exported function documented in kolibri_ctxmenu.h */
void kolibri_ctxmenu_open(struct gui_window *gw, int wx, int wy,
			  int docx, int docy)
{
	struct browser_window_features feat;
	struct {
		const char *label;
		enum ctx_action act;
	} items[CTX_MAX_ITEMS];
	int nitems = 0;
	int i;
	int widest = 0;
	int bx, by, bw, bh;
	int x, y, w, h;
	int iy;
	uint64_t t0, t_feat, t_meas, t_end;
	char tb[160];

	if (gw == NULL || gw->bw == NULL || gw->window == NULL ||
	    gw->browser == NULL)
		return;

	nsu_getmonotonic_ms(&t0);

	kolibri_ctxmenu_close();

	memset(&feat, 0, sizeof(feat));
	if (browser_window_get_features(gw->bw, docx, docy, &feat) !=
	    NSERROR_OK)
		return;

	nsu_getmonotonic_ms(&t_feat);

	if (feat.link != NULL) {
		ctx.link = nsurl_ref(feat.link);
		items[nitems].label = "Open Link in New Tab";
		items[nitems++].act = CTX_ACT_OPEN_LINK_TAB;
		items[nitems].label = "Save Link Contents";
		items[nitems++].act = CTX_ACT_SAVE_LINK;
		items[nitems].label = "Copy Link Address";
		items[nitems++].act = CTX_ACT_COPY_LINK_URL;
	}

	if (feat.object != NULL &&
	    content_get_type(feat.object) == CONTENT_IMAGE) {
		nsurl *iurl = hlcache_handle_get_url(feat.object);

		if (iurl != NULL) {
			ctx.image = nsurl_ref(iurl);
			ctx.image_obj = feat.object;
			if (nitems > 0)
				items[nitems++].act = CTX_ACT_SEPARATOR;
			items[nitems].label = "Save Image";
			items[nitems++].act = CTX_ACT_SAVE_IMAGE;
			items[nitems].label = "Copy Image Address";
			items[nitems++].act = CTX_ACT_COPY_IMAGE_URL;
		}
	}

	if ((browser_window_get_editor_flags(gw->bw) & BW_EDITOR_CAN_COPY) !=
	    0) {
		if (nitems > 0)
			items[nitems++].act = CTX_ACT_SEPARATOR;
		items[nitems].label = "Copy";
		items[nitems++].act = CTX_ACT_COPY;
	}

	/* Page-wide entries. Left out over a link: there the menu is about the
	 * link, and burying its three entries under the page's would make the
	 * common case the long one. */
	if (feat.link == NULL) {
		if (nitems > 0)
			items[nitems++].act = CTX_ACT_SEPARATOR;
		if (browser_window_history_back_available(gw->bw)) {
			items[nitems].label = "Back";
			items[nitems++].act = CTX_ACT_BACK;
		}
		items[nitems].label = "View page contents";
		items[nitems++].act = CTX_ACT_VIEW_SOURCE;
		items[nitems].label = "Copy Page Address";
		items[nitems++].act = CTX_ACT_COPY_PAGE_URL;
	}

	/* Size: widest label plus insets, height is the sum of the rows. */
	h = CTX_FRAME_TL + CTX_FRAME_BR;
	for (i = 0; i < nitems; i++) {
		if (items[i].act == CTX_ACT_SEPARATOR) {
			h += CTX_SEP_H;
		} else {
			int lw = fbtk_text_width_for_height(CTX_ITEM_H,
							false,
							CTX_FONT_ADJUST,
							items[i].label);
			if (lw > widest)
				widest = lw;
			h += CTX_ITEM_H;
		}
	}

	nsu_getmonotonic_ms(&t_meas);

	/* CTX_PAD_X is now the exact distance from the face to the label, so
	 * the same value on both sides really does look the same. */
	w = CTX_FRAME_TL + CTX_PAD_X + widest + CTX_PAD_X + CTX_FRAME_BR;
	if (w < CTX_MIN_W)
		w = CTX_MIN_W;
	if (w > CTX_MAX_W)
		w = CTX_MAX_W;

	/* Position, in co-ordinates of the window the popup is parented to,
	 * clamped so the whole menu stays inside the page area (which is what
	 * kolibri_ctxmenu_close() knows how to repaint). */
	bx = fbtk_get_absx(gw->browser) - fbtk_get_absx(gw->window);
	by = fbtk_get_absy(gw->browser) - fbtk_get_absy(gw->window);
	bw = fbtk_get_width(gw->browser);
	bh = fbtk_get_height(gw->browser);

	if (w > bw)
		w = bw;
	if (h > bh)
		h = bh;

	x = bx + wx;
	y = by + wy;
	if (x + w > bx + bw)
		x = bx + bw - w;
	if (y + h > by + bh)
		y = by + bh - h;
	if (x < bx)
		x = bx;
	if (y < by)
		y = by;

	/* The window's own background shows through as the top and left edges
	 * of the frame; the other two are painted over it below, so the menu
	 * catches the light the way ColibriOS furniture does.
	 * fbtk_create_window() leaves the widget unmapped, which would make it
	 * both invisible and invisible to hit-testing. */
	ctx.window = fbtk_create_window(gw->window, x, y, w, h,
					FB_DARK_COLOUR);
	if (ctx.window == NULL) {
		if (ctx.link != NULL) {
			nsurl_unref(ctx.link);
			ctx.link = NULL;
		}
		if (ctx.image != NULL) {
			nsurl_unref(ctx.image);
			ctx.image = NULL;
		}
		return;
	}
	fbtk_set_mapping(ctx.window, true);

	/* Menu face, inset by the 1px frame, then the bottom and right edges of
	 * that frame in the separator colour. Created before the items:
	 * siblings are painted in creation order, so everything added later
	 * lands on top. */
	fbtk_create_fill(ctx.window, 1, 1, w - 1, h - 1, FB_LIGHT_COLOUR);
	fbtk_create_fill(ctx.window, CTX_FRAME_TL, CTX_FRAME_TL,
			 w - CTX_FRAME_TL - CTX_FRAME_BR,
			 h - CTX_FRAME_TL - CTX_FRAME_BR, FB_FRAME_COLOUR);
	fbtk_create_fill(ctx.window, w - 1, 0, 1, h, FB_OUTLINE_COLOUR);
	fbtk_create_fill(ctx.window, 0, h - 1, w, 1, FB_OUTLINE_COLOUR);

	iy = CTX_FRAME_TL;
	for (i = 0; i < nitems; i++) {
		fbtk_widget_t *item;

		if (items[i].act == CTX_ACT_SEPARATOR) {
			/* 2px rule, dark over light: an engraved groove. */
			int sy = iy + (CTX_SEP_H - 2) / 2;

			fbtk_create_fill(ctx.window, CTX_FRAME_TL, sy,
					 w - CTX_FRAME_TL - CTX_FRAME_BR, 1,
					 FB_DARK_COLOUR);
			fbtk_create_fill(ctx.window, CTX_FRAME_TL, sy + 1,
					 w - CTX_FRAME_TL - CTX_FRAME_BR, 1,
					 FB_LIGHT_COLOUR);
			iy += CTX_SEP_H;
			continue;
		}

		item = fbtk_create_text(ctx.window, CTX_FRAME_TL, iy,
					w - CTX_FRAME_TL - CTX_FRAME_BR,
					CTX_ITEM_H,
					FB_FRAME_COLOUR, FB_FRAME_TEXT,
					false);
		if (item != NULL) {
			fbtk_set_text_font_pt_adjust(item, CTX_FONT_ADJUST);
			fbtk_set_text(item, items[i].label);
			fbtk_set_text_hover(item, FB_BUTTON_COLOUR,
					    FB_BUTTON_TEXT);
			fbtk_set_text_indent(item, CTX_PAD_X);
			fbtk_set_handler(item, FBTK_CBT_CLICK, ctx_item_click,
					 (void *)(intptr_t)items[i].act);
		}
		iy += CTX_ITEM_H;
	}

	ctx.gw = gw;
	ctx.pending = CTX_ACT_NONE;
	/* Kept relative to the browser widget for the repaint on close. */
	ctx.x = x - bx;
	ctx.y = y - by;
	ctx.w = w;
	ctx.h = h;

	/* Now that every child exists, mark the whole subtree for painting.
	 * fbtk_create_fill() never asks for a redraw of its own -- only the
	 * items did, via fbtk_set_text() -- so the frame and the separators
	 * would otherwise stay unpainted. */
	fbtk_request_redraw(ctx.window);

	NSLOG(netsurf, INFO, "context menu at %d,%d (%d items)", x, y, nitems);

	nsu_getmonotonic_ms(&t_end);
	ctx_built_ms = t_end;
	sprintf(tb, "CTXMENU build items=%d feat=%ums measure=%ums "
		"widgets=%ums total=%ums, press->built %ums, press lag %ums\n",
		nitems,
		(unsigned)(t_feat - t0),
		(unsigned)(t_meas - t_feat),
		(unsigned)(t_end - t_meas),
		(unsigned)(t_end - t0),
		(unsigned)(t_end - ctx_press_ms),
		nsk_btn_lag_ms);
	nsk_log(tb);
}


/**
 * Derive a file name for a download from its URL.
 *
 * The last path segment, with the query and fragment dropped and anything a
 * FAT name cannot hold replaced. Empty or all-punctuation names fall back to
 * "download".
 */
static void ctx_leafname(nsurl *url, char *buf, size_t buflen)
{
	const char *access = nsurl_access(url);
	const char *start;
	const char *end;
	size_t len;
	size_t i;

	strncpy(buf, "download", buflen - 1);
	buf[buflen - 1] = '\0';

	if (access == NULL)
		return;

	end = access + strlen(access);
	for (start = access; start < end; start++) {
		if (*start == '?' || *start == '#') {
			end = start;
			break;
		}
	}

	start = end;
	while (start > access && start[-1] != '/')
		start--;

	len = end - start;
	if (len == 0)
		return;
	if (len > buflen - 1)
		len = buflen - 1;

	memcpy(buf, start, len);
	buf[len] = '\0';

	for (i = 0; i < len; i++) {
		unsigned char c = (unsigned char)buf[i];
		if (c < 0x20 || c > 0x7e || strchr("\\/:*?\"<>|", c) != NULL)
			buf[i] = '_';
	}
}


/**
 * Write a block of bytes to the downloads directory.
 *
 * Used for images, whose data the core already holds -- fetching them a second
 * time through the download machinery would be a wasted request.
 */
static void ctx_save_bytes(struct gui_window *gw, nsurl *url,
			   const uint8_t *data, size_t size)
{
	char leaf[64];
	char path[320];
	char msg[400];
	FILE *fp;

	ctx_leafname(url, leaf, sizeof(leaf));

	_ksys_mkdir(nsk_download_dir);
	snprintf(path, sizeof(path), "%s/%s", nsk_download_dir, leaf);

	fp = fopen(path, "wb");
	if (fp == NULL) {
		kolibri_download_status(gw, "Save failed");
		return;
	}

	if (fwrite(data, 1, size, fp) != size) {
		fclose(fp);
		kolibri_download_status(gw, "Save failed");
		return;
	}
	fclose(fp);

	snprintf(msg, sizeof(msg), "Saved %s (%lu KB) to %s", leaf,
		 (unsigned long)(size / 1024), nsk_download_dir);
	kolibri_download_status(gw, msg);
}


/**
 * Write the page's own markup to a scratch file and open it in the editor.
 *
 * The source is whatever the fetcher delivered, so this shows the document as
 * received rather than a serialisation of the parsed tree.
 */
static void ctx_view_source(struct gui_window *gw, struct browser_window *bw)
{
	struct hlcache_handle *content = browser_window_get_content(bw);
	const uint8_t *data = NULL;
	size_t size = 0;
	char *path;
	FILE *fp;

	/* A file: page is already on disk: open the document itself instead of
	 * a scratch copy, so the editor shows (and edits) the real file. The
	 * conversion fails for any other scheme, which is the test. */
	if (netsurf_nsurl_to_path(browser_window_access_url(bw),
				  &path) == NSERROR_OK) {
		if (kolibri_launch(CTX_EDITOR_PATH, path) < 0) {
			kolibri_download_status(gw,
					"Cannot start " CTX_EDITOR_PATH);
		} else {
			char msg[400];
			snprintf(msg, sizeof(msg), "Page source in %s", path);
			kolibri_download_status(gw, msg);
		}
		free(path);
		return;
	}

	if (content != NULL)
		data = content_get_source_data(content, &size);

	if (data == NULL || size == 0) {
		kolibri_download_status(gw, "No page source to show");
		return;
	}

	fp = fopen(CTX_SOURCE_PATH, "wb");
	if (fp == NULL) {
		kolibri_download_status(gw, "Cannot write " CTX_SOURCE_PATH);
		return;
	}
	if (fwrite(data, 1, size, fp) != size) {
		fclose(fp);
		kolibri_download_status(gw, "Cannot write " CTX_SOURCE_PATH);
		return;
	}
	fclose(fp);

	if (kolibri_launch(CTX_EDITOR_PATH, CTX_SOURCE_PATH) < 0)
		kolibri_download_status(gw, "Cannot start " CTX_EDITOR_PATH);
	else
		kolibri_download_status(gw, "Page source in " CTX_SOURCE_PATH);
}


static void ctx_copy_url(nsurl *url)
{
	const char *text;

	if (url == NULL)
		return;

	text = nsurl_access(url);
	if (text != NULL)
		kolibri_clipboard_set_text(text, strlen(text));
}


/* exported function documented in kolibri_ctxmenu.h */
bool kolibri_ctxmenu_pending(void)
{
	return ctx.pending != CTX_ACT_NONE;
}


/* exported function documented in kolibri_ctxmenu.h */
void kolibri_ctxmenu_run_pending(void)
{
	enum ctx_action act = ctx.pending;
	struct gui_window *gw = ctx.gw;
	nsurl *link = NULL;
	nsurl *image = NULL;
	struct hlcache_handle *image_obj = ctx.image_obj;
	struct browser_window *bw;

	if (act == CTX_ACT_NONE || gw == NULL)
		return;

	bw = gw->bw;

	/* Take the URLs off the menu before closing it, so the actions below
	 * still have something to work with. */
	if (ctx.link != NULL)
		link = nsurl_ref(ctx.link);
	if (ctx.image != NULL)
		image = nsurl_ref(ctx.image);

	kolibri_ctxmenu_close();

	switch (act) {
	case CTX_ACT_COPY:
		browser_window_key_press(bw, NS_KEY_COPY_SELECTION);
		break;

	case CTX_ACT_OPEN_LINK_TAB:
		if (link != NULL) {
			/* Background tab, matching what a middle click on the
			 * same link does. */
			browser_window_create(BW_CREATE_TAB |
					      BW_CREATE_HISTORY,
					      link, NULL, bw, NULL);
		}
		break;

	case CTX_ACT_SAVE_LINK:
		if (link != NULL) {
			browser_window_navigate(bw, link,
						browser_window_access_url(bw),
						BW_NAVIGATE_DOWNLOAD,
						NULL, NULL, NULL);
		}
		break;

	case CTX_ACT_COPY_LINK_URL:
		ctx_copy_url(link);
		break;

	case CTX_ACT_SAVE_IMAGE:
		if (image != NULL) {
			const uint8_t *data = NULL;
			size_t size = 0;

			if (image_obj != NULL)
				data = content_get_source_data(image_obj,
							       &size);

			if (data != NULL && size > 0) {
				ctx_save_bytes(gw, image, data, size);
			} else {
				/* Source gone (evicted, or an image the core
				 * synthesised): fetch it as a download. */
				browser_window_navigate(bw, image,
						browser_window_access_url(bw),
						BW_NAVIGATE_DOWNLOAD,
						NULL, NULL, NULL);
			}
		}
		break;

	case CTX_ACT_COPY_IMAGE_URL:
		ctx_copy_url(image);
		break;

	case CTX_ACT_BACK:
		browser_window_history_back(bw, false);
		break;

	case CTX_ACT_VIEW_SOURCE:
		ctx_view_source(gw, bw);
		break;

	case CTX_ACT_COPY_PAGE_URL:
		ctx_copy_url(browser_window_access_url(bw));
		break;

	default:
		break;
	}

	if (link != NULL)
		nsurl_unref(link);
	if (image != NULL)
		nsurl_unref(image);
}
