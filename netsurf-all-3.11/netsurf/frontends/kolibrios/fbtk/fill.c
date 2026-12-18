/*
 * Copyright 2010 Vincent Sanders <vince@simtec.co.uk>
 *
 * Framebuffer windowing toolkit filled area widget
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
#include <string.h>

#include <libnsfb.h>
#include <libnsfb_plot.h>

#include "netsurf/browser_window.h"

#include "kolibrios/gui.h"
#include "kolibrios/fbtk.h"

#include "widget.h"

#include "kolibrios/kolibri_kostext.h"

static int
fb_redraw_fill(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	nsfb_bbox_t bbox;
	nsfb_t *nsfb;

	nsfb = fbtk_get_nsfb(widget);

	fbtk_get_bbox(widget, &bbox);

	nsfb_claim(nsfb, &bbox);

	/* clear background */
	if ((widget->bg & 0xFF000000) != 0) {
		/* transparent polygon filling isnt working so fake it */
		nsfb_plot_rectangle_fill(nsfb, &bbox, widget->bg);
	}

	/* Optional 1px rule along the top edge. The horizontal scrollbar's
	 * background uses it: with the bar hidden the strip would otherwise run
	 * into the page with no separation at all, and the bar's own top border
	 * is what the eye expects to still be there. */
	if (widget->u.fill.topline != 0) {
		nsfb_bbox_t rule = {
			bbox.x0, bbox.y0, bbox.x1, bbox.y0 + 1
		};

		nsfb_plot_rectangle_fill(nsfb, &rule, widget->u.fill.topline);
	}

	/* optional kernel-font glyph, centred */
	if (widget->u.fill.glyph[0] != 0) {
		uint8_t *buf = NULL;
		int linelen = 0, fbw = 0, fbh = 0, gw, gh;

		/* both return 0 on success: test the values, not the codes */
		nsfb_get_buffer(nsfb, &buf, &linelen);
		nsfb_get_geometry(nsfb, &fbw, &fbh, NULL);

		if (buf != NULL && fbw > 0 && fbh > 0) {
			int gx, gy;

			int ix = 0, iy = 0;

			if (widget->u.fill.ink)
				nsk_kostext_ink(widget->u.fill.font,
						widget->u.fill.glyph,
						&ix, &iy, &gw, &gh);
			else
				nsk_kostext_size(widget->u.fill.font,
						 widget->u.fill.glyph, &gw, &gh);
			/* +1 before the halving: with an odd amount of
			 * slack the glyph would otherwise sit a pixel left
			 * of centre */
			gx = bbox.x0 + ((bbox.x1 - bbox.x0) - gw + 1) / 2
				- ix + widget->u.fill.gdx;
			gy = bbox.y0 + ((bbox.y1 - bbox.y0) - gh) / 2
				- iy + widget->u.fill.gdy;

			/* optional embossing: shadow copy 1px right first */
			if (widget->u.fill.shadow != 0) {
				nsk_kostext_draw(buf, linelen, fbw, fbh,
						 gx + 1, gy,
						 widget->u.fill.font,
						 widget->u.fill.shadow,
						 widget->u.fill.glyph);
			}
			nsk_kostext_draw(buf, linelen, fbw, fbh, gx, gy,
					 widget->u.fill.font,
					 widget->u.fill.fg,
					 widget->u.fill.glyph);
		}
	}

	nsfb_update(nsfb, &bbox);

	return 0;
}

/* exported function documented in fbtk.h */
void
fbtk_set_fill_glyph(fbtk_widget_t *widget, unsigned int font, colour fg,
		    colour shadow, const char *text)
{
	if ((widget == NULL) || (widget->type != FB_WIDGET_TYPE_FILL))
		return;

	widget->u.fill.font = font;
	widget->u.fill.fg = fg;
	widget->u.fill.shadow = shadow;
	if (text == NULL) {
		widget->u.fill.glyph[0] = 0;
	} else {
		strncpy(widget->u.fill.glyph, text,
			sizeof(widget->u.fill.glyph) - 1);
		widget->u.fill.glyph[sizeof(widget->u.fill.glyph) - 1] = 0;
	}

	fbtk_request_redraw(widget);
}

/* exported function documented in fbtk.h */
void
fbtk_set_fill_glyph_ink(fbtk_widget_t *widget, bool ink)
{
	if ((widget == NULL) || (widget->type != FB_WIDGET_TYPE_FILL))
		return;

	widget->u.fill.ink = ink;
	fbtk_request_redraw(widget);
}

/* exported function documented in fbtk.h */
void
fbtk_set_fill_glyph_offset(fbtk_widget_t *widget, int dx, int dy)
{
	if ((widget == NULL) || (widget->type != FB_WIDGET_TYPE_FILL))
		return;

	widget->u.fill.gdx = dx;
	widget->u.fill.gdy = dy;

	fbtk_request_redraw(widget);
}

/* exported function documented in fbtk.h */
void
fbtk_set_fill_colour(fbtk_widget_t *widget, colour c)
{
	if ((widget == NULL) || (widget->type != FB_WIDGET_TYPE_FILL))
		return;

	if (widget->bg == c)
		return;

	widget->bg = c;

	fbtk_request_redraw(widget);
}

/* exported function documented in fbtk.h */
colour
fbtk_get_fill_topline(fbtk_widget_t *widget)
{
	if ((widget == NULL) || (widget->type != FB_WIDGET_TYPE_FILL))
		return 0;
	return widget->u.fill.topline;
}

/* exported function documented in fbtk.h */
void
fbtk_set_fill_topline(fbtk_widget_t *widget, colour c)
{
	if ((widget == NULL) || (widget->type != FB_WIDGET_TYPE_FILL))
		return;

	if (widget->u.fill.topline == c)
		return;

	widget->u.fill.topline = c;

	fbtk_request_redraw(widget);
}

/* exported function documented in fbtk.h */
fbtk_widget_t *
fbtk_create_fill(fbtk_widget_t *parent,
		 int x,
		 int y,
		 int width,
		 int height,
		 colour c)
{
	fbtk_widget_t *neww;

	neww = fbtk_widget_new(parent, FB_WIDGET_TYPE_FILL, x, y, width, height);
	neww->bg = c;
	neww->mapped = true;

	fbtk_set_handler(neww, FBTK_CBT_REDRAW, fb_redraw_fill, NULL);

	return neww;
}

/*
 * Local Variables:
 * c-basic-offset:8
 * End:
 */
