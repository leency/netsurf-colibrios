/*
 * Copyright 2010 Vincent Sanders <vince@simtec.co.uk>
 *
 * Framebuffer windowing toolkit bitmaped image widget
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
#include <stdlib.h>

#include <libnsfb.h>
#include <libnsfb_plot.h>
#include <libnsfb_event.h>

#include "netsurf/browser_window.h"

#include "kolibrios/gui.h"
#include "kolibrios/fbtk.h"
#include "kolibrios/image_data.h"

#include "widget.h"

static int
fb_redraw_bitmap(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	nsfb_bbox_t bbox;
	nsfb_bbox_t rect;
	nsfb_t *nsfb;
	colour plate;

	nsfb = fbtk_get_nsfb(widget);
	plate = widget->bg;

	fbtk_get_bbox(widget, &bbox);

	rect = bbox;

	/* Draw the bitmap at its native size, centred inside the widget,
	 * rather than stretching it to the widget box. Toolbar buttons are
	 * sized to a fixed toolbar height, so scaling the icon to the box
	 * distorted its aspect ratio (icons looked squashed). Centring keeps
	 * every icon at exactly the dimensions of its source image. */
	{
		int bw = widget->u.bitmap.bitmap->width;
		int bh = widget->u.bitmap.bitmap->height;
		int availw = bbox.x1 - bbox.x0;
		int availh = bbox.y1 - bbox.y0;

		if (bw > 0 && bw < availw) {
			rect.x0 = bbox.x0 + (availw - bw) / 2;
			rect.x1 = rect.x0 + bw;
		}
		if (bh > 0 && bh < availh) {
			rect.y0 = bbox.y0 + (availh - bh) / 2;
			rect.y1 = rect.y0 + bh;
		}
	}

	/* Button feedback: a plate of the skin's light tone under the pointer,
	 * and the icon a pixel lower while the button is held -- the two states
	 * ColibriOS toolbars use (cmm/lib/patterns/toolbar_button.h). */
	if (widget->u.bitmap.hover_bg != 0 &&
	    (widget->u.bitmap.hover || widget->u.bitmap.pressed)) {
		plate = widget->u.bitmap.hover_bg;
		if (widget->u.bitmap.pressed) {
			rect.y0++;
			rect.y1++;
		}
	}

	nsfb_claim(nsfb, &bbox);

	/* clear background */
	if ((plate & 0xFF000000) != 0) {
		/* transparent polygon filling isnt working so fake it */
		nsfb_plot_rectangle_fill(nsfb, &bbox, plate);
	}

	/* plot the image */
	nsfb_plot_bitmap(nsfb,
			 &rect,
			 (nsfb_colour_t *)widget->u.bitmap.bitmap->pixdata,
			 widget->u.bitmap.bitmap->width,
			 widget->u.bitmap.bitmap->height,
			 widget->u.bitmap.bitmap->width,
			 !widget->u.bitmap.bitmap->opaque);

	nsfb_update(nsfb, &bbox);

	return 0;
}

/* Pointer entered a button: raise the plate, and still set the hand cursor
 * (one handler per callback type, so the two have to share). */
static int
fb_button_pointerenter(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	if (widget->u.bitmap.hover == false) {
		widget->u.bitmap.hover = true;
		fbtk_request_redraw(widget);
	}

	cbi->context = &hand_image;
	return fbtk_set_ptr(widget, cbi);
}

static int
fb_button_pointerleave(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	if (widget->u.bitmap.hover || widget->u.bitmap.pressed) {
		widget->u.bitmap.hover = false;
		widget->u.bitmap.pressed = false;
		fbtk_request_redraw(widget);
	}

	return 0;
}

/* Track the held state, then hand the event to the owner's callback with the
 * context it registered. */
static int
fb_button_click(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	bool down = (cbi->event != NULL) &&
		    (cbi->event->type == NSFB_EVENT_KEY_DOWN);

	/* Draw the state change NOW rather than marking the widget dirty: the
	 * deferred redraw only runs when the main loop next comes round, and
	 * Stop is pressed precisely while the loop is busy fetching -- the
	 * button appeared not to react at all. */
	if (widget->u.bitmap.pressed != down) {
		widget->u.bitmap.pressed = down;
		fbtk_post_callback(widget, FBTK_CBT_REDRAW);
	}

	if (widget->u.bitmap.click == NULL)
		return 0;

	cbi->context = widget->u.bitmap.click_pw;
	return widget->u.bitmap.click(widget, cbi);
}

/* exported function documented in fbtk.h */
void
fbtk_set_bitmap(fbtk_widget_t *widget, struct fbtk_bitmap *image)
{
	if ((widget == NULL) || (widget->type != FB_WIDGET_TYPE_BITMAP))
		return;

	/* Same image: nothing on screen would change, and a redraw here is not
	 * free -- it repaints the widget and blits it to the window. The
	 * toolbar sets all four of its icons (back, forward, stop/reload) on
	 * every throbber start/stop and every navigation, and in the common
	 * case none of them actually differ. */
	if (widget->u.bitmap.bitmap == image)
		return;

	widget->u.bitmap.bitmap = image;

	fbtk_request_redraw(widget);
}

/* exported function documented in fbtk.h */
fbtk_widget_t *
fbtk_create_button(fbtk_widget_t *parent,
		   int x,
		   int y,
		   int width,
		   int height,
		   colour c,
		   struct fbtk_bitmap *image,
		   fbtk_callback click,
		   void *pw)
{
	fbtk_widget_t *neww;

	neww = fbtk_widget_new(parent, FB_WIDGET_TYPE_BITMAP, x, y, width, height);

	neww->bg = c;
	neww->mapped = true;
	neww->u.bitmap.bitmap = image;

	neww->u.bitmap.hover_bg = FB_HOVER_COLOUR;
	neww->u.bitmap.click = click;
	neww->u.bitmap.click_pw = pw;

	fbtk_set_handler(neww, FBTK_CBT_REDRAW, fb_redraw_bitmap, NULL);
	fbtk_set_handler(neww, FBTK_CBT_CLICK, fb_button_click, NULL);
	fbtk_set_handler(neww, FBTK_CBT_POINTERENTER, fb_button_pointerenter, NULL);
	fbtk_set_handler(neww, FBTK_CBT_POINTERLEAVE, fb_button_pointerleave, NULL);

	return neww;
}

/*
 * Local Variables:
 * c-basic-offset:8
 * End:
 */
