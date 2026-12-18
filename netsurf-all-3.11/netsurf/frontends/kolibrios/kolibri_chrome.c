/*
 * Custom-drawn chrome widgets for the ColibriOS frontend: the toolbar
 * hamburger and the load progress bar. See kolibri_chrome.h for why.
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

#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>

#include <libnsfb.h>
#include <libnsfb_plot.h>
#include <libnsfb_event.h>

#include "content/fetch.h"

#include "kolibrios/gui.h"
#include "kolibrios/fbtk.h"
#include "kolibrios/kolibri_syscolors.h"
#include "kolibrios/kolibri_chrome.h"
#include "kolibrios/kolibri_time.h"


static void plot_rect(nsfb_t *nsfb, int x, int y, int w, int h, colour c)
{
	nsfb_bbox_t r;

	if (w <= 0 || h <= 0)
		return;

	r.x0 = x;
	r.y0 = y;
	r.x1 = x + w;
	r.y1 = y + h;

	nsfb_plot_rectangle_fill(nsfb, &r, c);
}


/* ------------------------------------------------------------------ */
/* Hamburger                                                          */
/* ------------------------------------------------------------------ */

#define NSK_HB_BAR_W     20	/* length of one bar */
#define NSK_HB_BAR_H      3	/* its thickness */
#define NSK_HB_PITCH      6	/* bar top to bar top */
#define NSK_HB_BARS       3
/* The block the three bars occupy, counting the shadow row under the last:
 * used to centre them in the widget. */
#define NSK_HB_BLOCK_H   ((NSK_HB_BARS - 1) * NSK_HB_PITCH + NSK_HB_BAR_H + 1)

/* Per-widget state. fbtk's own button feedback lives in the bitmap widget's
 * union member, which a user widget has no access to, so the hamburger keeps
 * its own -- and there is one per tab, so it cannot be a static. */
struct nsk_hamburger {
	bool hover;		/* pointer is over the button */
	bool pressed;		/* and holding it down */
	fbtk_callback click;	/* the owner's handler */
	void *click_pw;		/* the context it registered */
};

static int nsk_hamburger_redraw(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	struct nsk_hamburger *hb = fbtk_get_userpw(widget);
	nsfb_bbox_t bbox;
	nsfb_t *nsfb;
	colour plate = FB_FRAME_COLOUR;
	int x, y, i;

	nsfb = fbtk_get_nsfb(widget);
	fbtk_get_bbox(widget, &bbox);

	nsfb_claim(nsfb, &bbox);

	x = bbox.x0 + ((bbox.x1 - bbox.x0) - NSK_HB_BAR_W) / 2;
	y = bbox.y0 + ((bbox.y1 - bbox.y0) - NSK_HB_BLOCK_H) / 2;

	/* The same two states the bitmap buttons beside it use (fbtk/bitmap.c,
	 * after cmm/lib/patterns/toolbar_button.h): a plate of the skin's light
	 * tone under the pointer, and the glyph a pixel lower while held. */
	if (hb != NULL && (hb->hover || hb->pressed)) {
		plate = FB_HOVER_COLOUR;
		if (hb->pressed)
			y++;
	}

	nsfb_plot_rectangle_fill(nsfb, &bbox, plate);

	for (i = 0; i < NSK_HB_BARS; i++) {
		int by = y + i * NSK_HB_PITCH;

		/* The bar itself in the skin's border tone, with a single row
		 * of the darker tone under it. The toolbar face is light, so
		 * without that row the bars read as flat stickers rather than
		 * as something cut into the bar. */
		plot_rect(nsfb, x, by, NSK_HB_BAR_W, NSK_HB_BAR_H, nsk_col.line);
		plot_rect(nsfb, x, by + NSK_HB_BAR_H, NSK_HB_BAR_W, 1,
			  nsk_col.dark);
	}

	nsfb_update(nsfb, &bbox);

	return 0;
}

static int nsk_hamburger_enter(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	struct nsk_hamburger *hb = fbtk_get_userpw(widget);

	if (hb != NULL && !hb->hover) {
		hb->hover = true;
		fbtk_request_redraw(widget);
	}

	return 0;
}

static int nsk_hamburger_leave(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	struct nsk_hamburger *hb = fbtk_get_userpw(widget);

	if (hb != NULL && (hb->hover || hb->pressed)) {
		hb->hover = false;
		hb->pressed = false;
		fbtk_request_redraw(widget);
	}

	return 0;
}

static int nsk_hamburger_click(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	struct nsk_hamburger *hb = fbtk_get_userpw(widget);
	bool down = (cbi->event != NULL) &&
		    (cbi->event->type == NSFB_EVENT_KEY_DOWN);

	if (hb == NULL)
		return 0;

	/* Paint the state change NOW rather than marking the widget dirty: the
	 * deferred redraw only runs when the main loop next comes round, and
	 * this button is pressed precisely while the loop may be busy -- the
	 * press would otherwise look like it did not register. */
	if (hb->pressed != down) {
		hb->pressed = down;
		fbtk_post_callback(widget, FBTK_CBT_REDRAW);
	}

	if (hb->click == NULL)
		return 0;

	cbi->context = hb->click_pw;
	return hb->click(widget, cbi);
}

static int nsk_hamburger_destroy(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	free(fbtk_get_userpw(widget));
	return 0;
}

/* exported function documented in kolibri_chrome.h */
fbtk_widget_t *nsk_hamburger_create(fbtk_widget_t *parent,
				    int x, int y, int width, int height,
				    fbtk_callback click, void *pw)
{
	struct nsk_hamburger *hb;
	fbtk_widget_t *w;

	hb = calloc(1, sizeof(*hb));
	if (hb == NULL)
		return NULL;

	hb->click = click;
	hb->click_pw = pw;

	w = fbtk_create_user(parent, x, y, width, height, hb);
	if (w == NULL) {
		free(hb);
		return NULL;
	}

	fbtk_set_handler(w, FBTK_CBT_REDRAW, nsk_hamburger_redraw, NULL);
	fbtk_set_handler(w, FBTK_CBT_CLICK, nsk_hamburger_click, NULL);
	fbtk_set_handler(w, FBTK_CBT_POINTERENTER, nsk_hamburger_enter, NULL);
	fbtk_set_handler(w, FBTK_CBT_POINTERLEAVE, nsk_hamburger_leave, NULL);
	fbtk_set_handler(w, FBTK_CBT_DESTROY, nsk_hamburger_destroy, NULL);

	return w;
}


/* ------------------------------------------------------------------ */
/* Load progress bar                                                  */
/* ------------------------------------------------------------------ */

/* The one colour here that does not come from the skin. A progress bar has to
 * read as "in flight" against any work-area tone the skin picks, and every
 * system palette entry is a neutral by construction. 0xAABBGGRR, so the body
 * is #86AAFF, the sheen above the wave crest #B9CEFF and the crest itself
 * #E8EFFF. */
#define NSK_PROG_BODY  0xFFFFAA86
#define NSK_PROG_SHEEN 0xFFFFCEB9
#define NSK_PROG_CREST 0xFFFFEFE8

/* sin(2 * pi * i / 64) * 1000 */
static const short nsk_sin64[64] = {
	    0,   98,  195,  290,  383,  471,  556,  634,
	  707,  773,  831,  881,  924,  957,  981,  995,
	 1000,  995,  981,  957,  924,  881,  831,  773,
	  707,  634,  556,  471,  383,  290,  195,   98,
	    0,  -98, -195, -290, -383, -471, -556, -634,
	 -707, -773, -831, -881, -924, -957, -981, -995,
	-1000, -995, -981, -957, -924, -881, -831, -773,
	 -707, -634, -556, -471, -383, -290, -195,  -98
};

/* Frames the bar lingers at 100% after the load ends, so a fast page still
 * shows the bar filling rather than a flicker. */
#define NSK_PROG_HOLD_FRAMES 6

static fbtk_widget_t *nsk_progress = NULL;

static bool prog_loading = false;	/**< a load is running */
static bool prog_shown = false;		/**< the bar is on screen */
static int prog_pct = 0;		/**< 0..100, never decreases in a run */
static int prog_peak = 0;		/**< most files outstanding this run */
static unsigned int prog_start_cs = 0;	/**< when the run began */
static int prog_hold = 0;		/**< frames left at 100% */
static unsigned int prog_phase = 0;	/**< wave animation step */

static int nsk_progress_redraw(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	nsfb_bbox_t bbox, bar;
	nsfb_t *nsfb;
	int iw, ih, fw, c;

	nsfb = fbtk_get_nsfb(widget);
	fbtk_get_bbox(widget, &bbox);

	nsfb_claim(nsfb, &bbox);

	/* The widget owns the whole left-hand end of the status strip, so it
	 * paints the strip's face first whether or not there is a bar to draw
	 * on top -- the parent window has no background of its own. */
	nsfb_plot_rectangle_fill(nsfb, &bbox, FB_FRAME_COLOUR);

	if (!prog_shown) {
		nsfb_update(nsfb, &bbox);
		return 0;
	}

	/* The bar itself: left-aligned in the widget, vertically centred, and
	 * clipped to the widget if the status area is too narrow to hold it. */
	bar = bbox;
	bar.x0 = bbox.x0 + NSK_PROGRESS_LEFT;
	bar.x1 = bar.x0 + NSK_PROGRESS_W;
	if (bar.x1 > bbox.x1)
		bar.x1 = bbox.x1;
	bar.y0 = bbox.y0 + ((bbox.y1 - bbox.y0) - NSK_PROGRESS_H) / 2;
	bar.y1 = bar.y0 + NSK_PROGRESS_H;
	if (bar.y0 < bbox.y0) {
		bar.y0 = bbox.y0;
		bar.y1 = bbox.y1;
	}

	iw = (bar.x1 - bar.x0) - 2;
	ih = (bar.y1 - bar.y0) - 2;
	if (iw <= 0 || ih <= 0) {
		nsfb_update(nsfb, &bbox);
		return 0;
	}

	/* 1px border, then the trough */
	nsfb_plot_rectangle_fill(nsfb, &bar, nsk_col.line);
	plot_rect(nsfb, bar.x0 + 1, bar.y0 + 1, iw, ih, nsk_col.light);

	fw = iw * prog_pct / 100;
	if (fw <= 0) {
		nsfb_update(nsfb, &bbox);
		return 0;
	}

	if (ih < 4 || fw < 6 || !prog_loading) {
		/* No room for a wave, or the load is over and the bar is
		 * simply sitting full: a flat fill is what that should look
		 * like. */
		plot_rect(nsfb, bar.x0 + 1, bar.y0 + 1, fw, ih,
			  NSK_PROG_BODY);
		nsfb_update(nsfb, &bbox);
		return 0;
	}

	/* Water sloshing in the bar: two sine trains of different wavelength
	 * running in opposite directions, summed, give a swell that never
	 * quite repeats to the eye. The surface line separates a light sheen
	 * above from the body colour below, with a bright pixel on the crest
	 * itself.
	 *
	 * Column by column rather than as a polygon: libnsfb's transparent
	 * polygon fill is the same one fbtk's fill widget works around, and at
	 * ninety-odd columns of eleven pixels this costs nothing. */
	for (c = 0; c < fw; c++) {
		int s, crest;

		s = (nsk_sin64[(unsigned)(c * 4 - prog_phase * 6) & 63] * 3 +
		     nsk_sin64[(unsigned)(c * 9 + prog_phase * 4) & 63] * 2) / 5;

		/* Rest level halfway up, +-3px of swell: enough that the wave
		 * reads at a glance in a bar eleven pixels deep, not so much
		 * that a crest reaches the border and the fill looks flat
		 * light instead of blue. */
		crest = (ih - 1) / 2 + (s * 3) / 1000;
		if (crest < 0)
			crest = 0;
		if (crest > ih - 1)
			crest = ih - 1;

		plot_rect(nsfb, bar.x0 + 1 + c, bar.y0 + 1,
			  1, crest, NSK_PROG_SHEEN);
		plot_rect(nsfb, bar.x0 + 1 + c, bar.y0 + 1 + crest,
			  1, 1, NSK_PROG_CREST);
		plot_rect(nsfb, bar.x0 + 1 + c, bar.y0 + 2 + crest,
			  1, ih - crest - 1, NSK_PROG_BODY);
	}

	/* Meniscus at the leading edge, so the front of the fill reads as the
	 * water's own edge rather than as a cut. */
	plot_rect(nsfb, bar.x0 + fw, bar.y0 + 1, 1, ih, NSK_PROG_CREST);

	nsfb_update(nsfb, &bbox);

	return 0;
}

/* exported function documented in kolibri_chrome.h */
fbtk_widget_t *nsk_progress_create(fbtk_widget_t *parent,
				   int x, int y, int width, int height)
{
	fbtk_widget_t *w;

	w = fbtk_create_user(parent, x, y, width, height, NULL);
	if (w == NULL)
		return NULL;

	fbtk_set_handler(w, FBTK_CBT_REDRAW, nsk_progress_redraw, NULL);

	return w;
}

/* exported function documented in kolibri_chrome.h */
void nsk_progress_attach(fbtk_widget_t *w)
{
	/* No redraw asked for here. The caller is bringing a tab forward, which
	 * maps its window and so marks the whole strip dirty anyway -- and
	 * marking the bar alone would repaint it after the status text has
	 * already been drawn over its area, which is exactly what must not
	 * happen while the bar is hidden. */
	nsk_progress = w;
}

/* exported function documented in kolibri_chrome.h */
void nsk_progress_detach(fbtk_widget_t *w)
{
	if (nsk_progress == w)
		nsk_progress = NULL;
}

/* exported function documented in kolibri_chrome.h */
bool nsk_progress_visible(void)
{
	return prog_shown;
}

/* exported function documented in kolibri_chrome.h */
void nsk_progress_start(void)
{
	if (prog_loading)
		return;			/* already running; a sub-resource */

	prog_loading = true;
	prog_shown = true;
	prog_peak = 0;
	prog_hold = 0;
	prog_start_cs = nsk_ticks_cs();
	/* Start with something visible: a bar that spends its first second at
	 * zero looks broken rather than early. */
	prog_pct = 4;

	if (nsk_progress != NULL)
		fbtk_request_redraw(nsk_progress);
}

/* exported function documented in kolibri_chrome.h */
void nsk_progress_stop(void)
{
	if (!prog_loading)
		return;

	prog_loading = false;
	prog_pct = 100;
	prog_hold = NSK_PROG_HOLD_FRAMES;

	if (nsk_progress != NULL)
		fbtk_request_redraw(nsk_progress);
}

/* exported function documented in kolibri_chrome.h */
bool nsk_progress_tick(void)
{
	if (!prog_shown)
		return false;

	if (prog_loading) {
		int active = 0, queued = 0, files, target, el;

		/* What is left to fetch, against the most that was ever
		 * outstanding in this run. Sub-resources are discovered as the
		 * document parses, so the peak climbs and the bar slows down
		 * -- which is honest: there really is more to do. */
		fetch_get_counts(&active, &queued);
		files = active + queued;
		if (files > prog_peak)
			prog_peak = files;

		target = (prog_peak > 0) ?
			(prog_peak - files) * 90 / prog_peak : 0;

		/* Parsing, layout and scripts are not fetches, and on a page
		 * whose network side finished early the count-based figure
		 * would sit still for seconds. An asymptote on elapsed time
		 * underneath it keeps the bar honestly creeping: half way at
		 * 2.5s, and never reaching the end on its own. */
		el = (int)(nsk_ticks_cs() - prog_start_cs);
		if (el < 0)
			el = 0;
		if (el > 0) {
			int tt = 75 * el / (el + 250);

			if (tt > target)
				target = tt;
		}

		/* Monotonic: the peak can only grow, so the count-based figure
		 * can fall, and a progress bar that walks backwards is worse
		 * than one that stalls. */
		if (target > prog_pct)
			prog_pct = target;
		if (prog_pct > 95)
			prog_pct = 95;

		prog_phase++;
	} else if (prog_hold > 0) {
		prog_hold--;
	} else {
		prog_shown = false;
		prog_pct = 0;
	}

	if (nsk_progress != NULL)
		fbtk_request_redraw(nsk_progress);

	return prog_shown;
}
