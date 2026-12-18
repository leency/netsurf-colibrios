/*
 * Copyright 2010 Vincent Sanders <vince@simtec.co.uk>
 *
 * Framebuffer windowing toolkit scrollbar widgets.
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
#include <libnsfb_plot_util.h>
#include <libnsfb_event.h>

#include "utils/log.h"
#include "netsurf/browser_window.h"
#include "netsurf/plotters.h"

#include "kolibrios/gui.h"
#include "kolibrios/fbtk.h"
#include "kolibrios/font.h"
#include "kolibrios/framebuffer.h"
#include "kolibrios/image_data.h"

#include "widget.h"

/* gui.c: the Ctrl/Shift state as seen by the window-wide key hook. */
void nsk_key_modifier_state(bool *ctrl, bool *shift);

//#define TEXT_WIDGET_BORDER 3 /**< The pixel border round a text widget. */

/* ------------------------------------------------------------------------
 * Text selection + system clipboard (ColibriOS fn 54) for writable widgets.
 * Selection spans [min(sel_anchor, idx), max(sel_anchor, idx)] when
 * sel_anchor >= 0 and differs from idx.
 * ---------------------------------------------------------------------- */

/* Enforce the widget's editing invariant (0 <= idx <= len, anchor <= len,
 * len == strlen(text)). A violation crashed in memmove (negative size) on
 * Backspace; clamp instead and leave a TEXTBAD marker naming the state so
 * the corrupting path can be identified from the log. */
static void text_sanitize(fbtk_widget_t *w)
{
	extern void nsk_log(const char *);
	int real;

	if (w->u.text.text == NULL) {
		w->u.text.len = 0;
		w->u.text.idx = 0;
		w->u.text.sel_anchor = -1;
		return;
	}
	real = (int)strlen(w->u.text.text);
	if (w->u.text.len != real || w->u.text.idx < 0 ||
	    w->u.text.idx > real || w->u.text.sel_anchor > real) {
		char b[96];
		sprintf(b, "TEXTBAD len=%d real=%d idx=%d anchor=%d\n",
			w->u.text.len, real, w->u.text.idx,
			w->u.text.sel_anchor);
		nsk_log(b);
		w->u.text.len = real;
		if (w->u.text.idx < 0 || w->u.text.idx > real)
			w->u.text.idx = real;
		if (w->u.text.sel_anchor > real)
			w->u.text.sel_anchor = -1;
	}
}

/* The widget buffer is UTF-8 (fb_font_width and the text plotter both decode
 * it), but every index in here is a BYTE offset. Caret motion and deletion
 * therefore have to step whole characters, or a Cyrillic letter -- two bytes --
 * gets cut in half and the rest of the string renders as garbage. Latin text is
 * one byte per character, so these are no-ops for it. */
static int u8_prev(const char *s, int idx)
{
	if (idx <= 0)
		return 0;
	idx--;
	while (idx > 0 && ((unsigned char)s[idx] & 0xC0) == 0x80)
		idx--;
	return idx;
}

static int u8_next(const char *s, int len, int idx)
{
	if (idx >= len)
		return len;
	idx++;
	while (idx < len && ((unsigned char)s[idx] & 0xC0) == 0x80)
		idx++;
	return idx;
}

/* UTF-8 encode \a ucs4 into \a out (up to 4 bytes); returns the byte count. */
static int u8_encode(uint32_t ucs4, char *out)
{
	if (ucs4 < 0x80) {
		out[0] = (char)ucs4;
		return 1;
	}
	if (ucs4 < 0x800) {
		out[0] = (char)(0xC0 | (ucs4 >> 6));
		out[1] = (char)(0x80 | (ucs4 & 0x3F));
		return 2;
	}
	if (ucs4 < 0x10000) {
		out[0] = (char)(0xE0 | (ucs4 >> 12));
		out[1] = (char)(0x80 | ((ucs4 >> 6) & 0x3F));
		out[2] = (char)(0x80 | (ucs4 & 0x3F));
		return 3;
	}
	out[0] = (char)(0xF0 | (ucs4 >> 18));
	out[1] = (char)(0x80 | ((ucs4 >> 12) & 0x3F));
	out[2] = (char)(0x80 | ((ucs4 >> 6) & 0x3F));
	out[3] = (char)(0x80 | (ucs4 & 0x3F));
	return 4;
}

static bool text_has_sel(fbtk_widget_t *w)
{
	return w->u.text.sel_anchor >= 0 &&
	       w->u.text.sel_anchor != w->u.text.idx;
}

static void text_sel_range(fbtk_widget_t *w, int *s, int *e)
{
	int a = w->u.text.sel_anchor < 0 ? w->u.text.idx : w->u.text.sel_anchor;
	int b = w->u.text.idx;
	*s = a < b ? a : b;
	*e = a < b ? b : a;
}

/* Delete the current selection, collapsing the caret to its start. Returns
 * true if text changed; caller recomputes caret + requests redraw. */
static bool text_del_sel(fbtk_widget_t *w, plot_font_style_t *fs)
{
	int s, e;
	text_sanitize(w);
	if (!text_has_sel(w))
		return false;
	text_sel_range(w, &s, &e);
	memmove(w->u.text.text + s, w->u.text.text + e, w->u.text.len - e);
	w->u.text.len -= (e - s);
	w->u.text.text[w->u.text.len] = 0;
	w->u.text.idx = s;
	w->u.text.sel_anchor = -1;
	fb_font_width(fs, w->u.text.text, w->u.text.len, &w->u.text.width);
	return true;
}

/* Shared with core textareas/page selections; implemented in clipboard.c
 * against the ColibriOS system clipboard (fn 54). The get()-returned buffer
 * is NOT NUL-terminated — always use the returned length. */
extern void kolibri_clipboard_set_text(const char *buffer, size_t length);
extern char *kolibri_clipboard_get_text(size_t *length);

/* Copy the selection to the system clipboard. */
static void text_clip_copy(fbtk_widget_t *w)
{
	int s, e;
	if (!text_has_sel(w))
		return;
	text_sel_range(w, &s, &e);
	kolibri_clipboard_set_text(w->u.text.text + s, e - s);
}

/* Lighten a colour by taking seven eights of each channel's intensity
 * and adding a full eighth
 */
#define brighten_colour(c1)					\
	(((((7 * ((c1 >> 16) & 0xff)) >> 3) + 32) << 16) |	\
	 ((((7 * ((c1 >> 8) & 0xff)) >> 3) + 32) << 8) |	\
	 ((((7 * (c1 & 0xff)) >> 3) + 32) << 0))

/* Convert pixels to points, assuming a DPI of 90 */
#define px_to_pt(x) (((x) * 72) / FBTK_DPI)

/* Get a font style for a text input */
static inline void
fb_text_font_style(fbtk_widget_t *widget, int *font_height, int *padding,
		plot_font_style_t *font_style)
{
	if (widget->u.text.outline)
		*padding = 1;
	else
		*padding = 0;

	*padding += widget->height / 6;
	*font_height = widget->height - *padding - *padding;

	/* Every caller declares its style as a bare stack variable and relies
	 * on this function to fill it, so anything NOT assigned below is
	 * whatever was on the stack. That is how `unscaled_size` -- added to
	 * plot_font_style_t for scaled page redraws -- came through as
	 * garbage: fb_font_plot() takes it as the size the run was measured
	 * at whenever it is positive, so every tab label, URL and status line
	 * was measured at a stack address (26118672pt in one run) and
	 * FreeType died growing a glyph array to match. Clear the whole
	 * struct first; a field added to it later then arrives as zero, which
	 * every consumer already treats as "not set".
	 *
	 * UI text is never drawn scaled, so zero is also the right value. */
	memset(font_style, 0, sizeof(*font_style));

	font_style->family = widget->u.text.font_mono ?
		PLOT_FONT_FAMILY_MONOSPACE : PLOT_FONT_FAMILY_SANS_SERIF;
	font_style->size = px_to_pt(*font_height * PLOT_STYLE_SCALE);
	/* Widgets are never drawn at a page scale, so there is no separate
	 * size layout measured with. The struct is a stack local at every call
	 * site, so this has to be assigned rather than left alone: the plotter
	 * reads it. */
	font_style->unscaled_size = 0;
	/* optional per-widget shrink (e.g. tab labels a point smaller) */
	font_style->size -= widget->u.text.font_pt_adjust * PLOT_STYLE_SCALE;
	font_style->weight = 400;
	font_style->flags = FONTF_NONE;
	font_style->background = widget->bg;
	/* Widget colours are ARGB with 0xFF meaning opaque (FB_COLOUR_BLACK);
	 * a plot_font_style_t's foreground is the core's (1 - A), where 0
	 * means opaque. The glyph plotter reads that top byte as the text's
	 * transparency now, so handing it a widget colour unconverted would
	 * paint every label in the chrome at zero opacity. UI text is always
	 * solid, so the conversion is a mask. */
	font_style->foreground = widget->fg & 0x00FFFFFF;
}

/** Text redraw callback.
 *
 * Called when a text widget requires redrawing.
 *
 * @param widget The widget to be redrawn.
 * @param cbi The callback parameters.
 * @return The callback result.
 */
static int
fb_redraw_text(fbtk_widget_t *widget, fbtk_callback_info *cbi )
{
	nsfb_bbox_t bbox;
	nsfb_bbox_t rect;
	fbtk_widget_t *root;
	plot_font_style_t font_style;
	int caret_x, caret_y, caret_h;
	int fh;
	int padding;
	int scroll = 0;
	bool caret = false;
	struct redraw_context ctx = {
		.interactive = true,
		.background_images = true,
		.plot = &fb_plotters
	};

	fb_text_font_style(widget, &fh, &padding, &font_style);

	/* A highlighted menu item is drawn as a filled bar, so its label needs
	 * the contrasting colour to stay readable against it. */
	if (widget->u.text.hovered && widget->u.text.hover_fg != 0)
		font_style.foreground = widget->u.text.hover_fg & 0x00FFFFFF;

	if (fbtk_get_caret(widget, &caret_x, &caret_y, &caret_h)) {
		caret = true;
	}

	root = fbtk_get_root_widget(widget);

	fbtk_get_bbox(widget, &bbox);

	rect = bbox;

	nsfb_claim(root->u.root.fb, &bbox);

	/* clear background */
	if (widget->u.text.hovered && widget->u.text.hover_bg != 0) {
		nsfb_bbox_t edge;

		nsfb_plot_rectangle_fill(root->u.root.fb, &bbox,
					 widget->u.text.hover_bg);

		/* Rule above and below the bar, dark over light, so the
		 * highlighted row reads as raised the way ColibriOS furniture
		 * does. */
		edge = bbox;
		edge.y1 = edge.y0 + 1;
		nsfb_plot_rectangle_fill(root->u.root.fb, &edge,
					 FB_OUTLINE_COLOUR);
		edge = bbox;
		edge.y0 = edge.y1 - 1;
		nsfb_plot_rectangle_fill(root->u.root.fb, &edge,
					 FB_LIGHT_COLOUR);
	} else if ((widget->bg & 0xFF000000) != 0) {
		/* transparent polygon filling isnt working so fake it */
		nsfb_plot_rectangle_fill(root->u.root.fb, &bbox, widget->bg);
	}

	/* Widget can have a single pixel outline border, in the skin's graph
	 * colour. Drawn as four explicit edges: nsfb_plot_rectangle() treats
	 * x1/y1 as exclusive on one pass and inclusive on another, which left
	 * the bottom-right corner pixel unpainted -- it showed up as a stray
	 * dot of field colour in the corner of the address bar. */
	if (widget->u.text.outline) {
		nsfb_bbox_t line;
		nsfb_plot_pen_t pen;

		pen.stroke_type = NFSB_PLOT_OPTYPE_SOLID;
		pen.stroke_width = 1;
		pen.stroke_colour = FB_OUTLINE_COLOUR;

		rect.x1--;
		rect.y1--;

		line.x0 = rect.x0; line.y0 = rect.y0;	/* top */
		line.x1 = rect.x1; line.y1 = rect.y0;
		nsfb_plot_line(root->u.root.fb, &line, &pen);
		line.x0 = rect.x0; line.y0 = rect.y1;	/* bottom */
		line.x1 = rect.x1; line.y1 = rect.y1;
		nsfb_plot_line(root->u.root.fb, &line, &pen);
		line.x0 = rect.x0; line.y0 = rect.y0;	/* left */
		line.x1 = rect.x0; line.y1 = rect.y1;
		nsfb_plot_line(root->u.root.fb, &line, &pen);
		line.x0 = rect.x1; line.y0 = rect.y0;	/* right */
		line.x1 = rect.x1; line.y1 = rect.y1;
		nsfb_plot_line(root->u.root.fb, &line, &pen);
		/* close the corners the line ends leave out */
		nsfb_plot_point(root->u.root.fb, rect.x1, rect.y1,
				pen.stroke_colour);
		nsfb_plot_point(root->u.root.fb, rect.x1, rect.y0,
				pen.stroke_colour);
		nsfb_plot_point(root->u.root.fb, rect.x0, rect.y1,
				pen.stroke_colour);

		/* ColibriOS furniture darkens the corner of a sunken field:
		 * the corner pixel itself and the one diagonally inside it,
		 * which reads as the frame turning a corner rather than two
		 * grey lines crossing. */
		nsfb_plot_point(root->u.root.fb, rect.x0, rect.y0,
				FB_DARK_COLOUR);
		nsfb_plot_point(root->u.root.fb, rect.x1, rect.y0,
				FB_DARK_COLOUR);
		nsfb_plot_point(root->u.root.fb, rect.x0, rect.y1,
				FB_DARK_COLOUR);
		nsfb_plot_point(root->u.root.fb, rect.x1, rect.y1,
				FB_DARK_COLOUR);
		nsfb_plot_point(root->u.root.fb, rect.x0 + 1, rect.y0 + 1,
				FB_DARK_COLOUR);
		nsfb_plot_point(root->u.root.fb, rect.x1 - 1, rect.y0 + 1,
				FB_DARK_COLOUR);
		nsfb_plot_point(root->u.root.fb, rect.x0 + 1, rect.y1 - 1,
				FB_DARK_COLOUR);
		nsfb_plot_point(root->u.root.fb, rect.x1 - 1, rect.y1 - 1,
				FB_DARK_COLOUR);
	}

	if (widget->u.text.text != NULL) {
		/* An explicit indent replaces the derived padding rather than
		 * adding to it, so a caller that sets one knows exactly where
		 * its label starts. */
		int x = bbox.x0 + (widget->u.text.indent > 0 ?
				   widget->u.text.indent : padding);
		int y = bbox.y0 + ((fh * 3 + 2) / 4) + padding;

		if (widget->u.text.font_center &&
		    widget->u.text.width < (bbox.x1 - bbox.x0)) {
			x = bbox.x0 +
			    ((bbox.x1 - bbox.x0) - widget->u.text.width) / 2;
			/* centre vertically too: a centred single glyph lives
			 * in a small square (the tab close box), where the
			 * fixed 3/4-of-font baseline sits too low */
			y = bbox.y0 + ((bbox.y1 - bbox.y0) - fh) / 2 +
			    ((fh * 3 + 2) / 4);
		}

		/* Freetype renders text higher */
		y += 1 + widget->u.text.text_dy;

		if (caret && widget->width - padding - padding < caret_x) {
			scroll = (widget->width - padding - padding) - caret_x;
			x +=  scroll;
		}

		/* Inverse selection highlight: a filled bar behind the
		 * selected run, then that run re-drawn in white.
		 *
		 * The bar goes grey while the widget is unfocused (no caret).
		 * The selection is kept on purpose -- clicking back into the
		 * address bar should find it still there -- but painting it in
		 * the active blue made an inert widget look like the one that
		 * would receive your next keystroke. */
		if (text_has_sel(widget)) {
			int s, e, ws = 0, we = 0;
			nsfb_bbox_t hl;
			text_sel_range(widget, &s, &e);
			fb_font_width(&font_style, widget->u.text.text, s, &ws);
			fb_font_width(&font_style, widget->u.text.text, e, &we);
			hl.x0 = x + ws;
			hl.x1 = x + we;
			hl.y0 = bbox.y0 + padding;
			hl.y1 = bbox.y1 - padding;
			nsfb_plot_rectangle_fill(root->u.root.fb, &hl,
					caret ?
					FB_SELECT_COLOUR :
					0xFFCCCCCC /* inactive grey */);
		}

		/* Selected run in white over the active blue, the rest in the
		 * text colour. The selected run is drawn once only: a dark pass
		 * under the white one leaves its subpixel fringes showing.
		 * Inactive grey keeps the text colour throughout. */
		if (caret && text_has_sel(widget)) {
			int s, e, ws = 0, we = 0;
			plot_font_style_t sel_style = font_style;
			text_sel_range(widget, &s, &e);
			fb_font_width(&font_style, widget->u.text.text, s, &ws);
			fb_font_width(&font_style, widget->u.text.text, e, &we);
			sel_style.foreground = FB_SELECT_TEXT & 0x00FFFFFF;
			if (s > 0)
				ctx.plot->text(&ctx, &font_style, x, y,
					       widget->u.text.text, s);
			ctx.plot->text(&ctx, &sel_style, x + ws, y,
				       widget->u.text.text + s, e - s);
			if (e < widget->u.text.len)
				ctx.plot->text(&ctx, &font_style, x + we, y,
					       widget->u.text.text + e,
					       widget->u.text.len - e);
		} else {
			/* baseline is 3/4 down the font */
			ctx.plot->text(&ctx,
				       &font_style,
				       x, y,
				       widget->u.text.text,
				       widget->u.text.len);
		}
	}

	if (caret) {
		/* This widget has caret, so render it */
		nsfb_t *nsfb = fbtk_get_nsfb(widget);
		nsfb_bbox_t line;
		nsfb_plot_pen_t pen;

		line.x0 = bbox.x0 + caret_x + scroll;
		line.y0 = bbox.y0 + caret_y;
		line.x1 = bbox.x0 + caret_x + scroll;
		line.y1 = bbox.y0 + caret_y + caret_h;

		pen.stroke_type = NFSB_PLOT_OPTYPE_SOLID;
		pen.stroke_width = 1;
		pen.stroke_colour = widget->fg;	/* caret follows the skin */

		nsfb_plot_line(nsfb, &line, &pen);
	}

	nsfb_update(root->u.root.fb, &bbox);

	return 0;
}

/** Text destroy callback.
 *
 * Called when a text widget is destroyed.
 *
 * @param widget The widget being destroyed.
 * @param cbi The callback parameters.
 * @return The callback result.
 */
/* True while a mouse button is held after pressing inside a writable widget
 * (i.e. a selection drag is in progress). Only one URL bar exists, so a single
 * flag suffices -- but it outlives the widget it describes, so the widget's
 * destructor clears it: Ctrl+W mid-drag otherwise left it set, and the release
 * landing on the new tab's URL bar inverted that bar's pointer grab. */
static bool text_dragging = false;

static int fb_destroy_text(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	if ((widget == NULL) || (widget->type != FB_WIDGET_TYPE_TEXT)) {
		return 0;
	}

	if (widget->u.text.text != NULL) {
		free(widget->u.text.text);
	}
	/* Only when the widget going away is the one holding the drag. Cleared
	 * unconditionally, a tab-label text widget destroyed by tabbar_rebuild
	 * (every title report of a loading page) dropped the flag mid-drag in
	 * the URL bar, and the release then never let the pointer grab go. */
	if (fbtk_get_root_widget(widget)->u.root.grabbed == widget) {
		text_dragging = false;
	}

	return 0;
}

/** Text button redraw callback.
 *
 * Called when a text widget requires redrawing.
 *
 * @param widget The widget to be redrawn.
 * @param cbi The callback parameters.
 * @return The callback result.
 */
static int
fb_redraw_text_button(fbtk_widget_t *widget, fbtk_callback_info *cbi )
{
	nsfb_bbox_t bbox;
	nsfb_bbox_t rect;
	nsfb_bbox_t line;
	nsfb_plot_pen_t pen;
	plot_font_style_t font_style;
	int fh;
	int border;
	fbtk_widget_t *root = fbtk_get_root_widget(widget);
	struct redraw_context ctx = {
		.interactive = true,
		.background_images = true,
		.plot = &fb_plotters
	};

	fb_text_font_style(widget, &fh, &border, &font_style);

	pen.stroke_type = NFSB_PLOT_OPTYPE_SOLID;
	pen.stroke_width = 1;
	pen.stroke_colour = brighten_colour(widget->bg);

	fbtk_get_bbox(widget, &bbox);

	rect = bbox;
	rect.x1--;
	rect.y1--;

	nsfb_claim(root->u.root.fb, &bbox);

	/* clear background */
	if ((widget->bg & 0xFF000000) != 0) {
		/* transparent polygon filling isnt working so fake it */
		nsfb_plot_rectangle_fill(root->u.root.fb, &rect, widget->bg);
	}

	if (widget->u.text.outline) {
		line.x0 = rect.x0;
		line.y0 = rect.y0;
		line.x1 = rect.x0;
		line.y1 = rect.y1;
		nsfb_plot_line(root->u.root.fb, &line, &pen);
		line.x0 = rect.x0;
		line.y0 = rect.y0;
		line.x1 = rect.x1;
		line.y1 = rect.y0;
		nsfb_plot_line(root->u.root.fb, &line, &pen);
		pen.stroke_colour = darken_colour(widget->bg);
		line.x0 = rect.x0;
		line.y0 = rect.y1;
		line.x1 = rect.x1;
		line.y1 = rect.y1;
		nsfb_plot_line(root->u.root.fb, &line, &pen);
		line.x0 = rect.x1;
		line.y0 = rect.y0;
		line.x1 = rect.x1;
		line.y1 = rect.y1;
		nsfb_plot_line(root->u.root.fb, &line, &pen);
	}

	if (widget->u.text.text != NULL) {
		int tx = bbox.x0 + border;
		int ty = bbox.y0 + ((fh * 3) / 4) + border;

		/* Centre the label the way plain text widgets do, so a square
		 * button (the tab close box) puts its glyph in the middle
		 * instead of hard against the left bevel. */
		if (widget->u.text.font_center &&
		    widget->u.text.width < (bbox.x1 - bbox.x0)) {
			tx = bbox.x0 +
			     ((bbox.x1 - bbox.x0) - widget->u.text.width) / 2;
			ty = bbox.y0 +
			     ((bbox.y1 - bbox.y0) - fh) / 2 + ((fh * 3) / 4);
		}

		/* Call the fb text plotting, baseline is 3/4 down the font */
		ctx.plot->text(&ctx,
			       &font_style,
			       tx,
			       ty,
			       widget->u.text.text,
			       widget->u.text.len);
	}

	nsfb_update(root->u.root.fb, &bbox);

	return 0;
}

static void
fb_text_input_remove_caret_cb(fbtk_widget_t *widget)
{
	int c_x, c_y, c_h;

	if (fbtk_get_caret(widget, &c_x, &c_y, &c_h)) {
		fbtk_request_redraw(widget);
	}
}

/* Give a writable-text widget the input focus, select all of its current
 * contents and show the caret. Used for F6 / "focus the address bar": the
 * whole URL is selected so the next keypress replaces it. */
void
fbtk_writable_text_focus(fbtk_widget_t *widget)
{
	plot_font_style_t font_style;
	int fh, border;

	if (widget == NULL)
		return;

	fbtk_set_focus(widget);

	if (widget->u.text.text == NULL)
		widget->u.text.text = calloc(1, 1);

	text_sanitize(widget);

	if (widget->u.text.len > 0) {
		widget->u.text.sel_anchor = 0;              /* select all */
		widget->u.text.idx = widget->u.text.len;
	} else {
		widget->u.text.sel_anchor = -1;
		widget->u.text.idx = 0;
	}

	fb_text_font_style(widget, &fh, &border, &font_style);
	fb_font_width(&font_style, widget->u.text.text,
			widget->u.text.idx, &widget->u.text.idx_offset);
	fbtk_set_caret(widget, true,
			widget->u.text.idx_offset + border,
			border,
			widget->height - border - border,
			fb_text_input_remove_caret_cb);

	fbtk_request_redraw(widget);
}

/** Routine called when text events occour in writeable widget.
 *
 * @param widget The widget reciving input events.
 * @param cbi The callback parameters.
 * @return The callback result.
 */
static int
text_input(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	int value;
	static fbtk_modifier_type modifier = FBTK_MOD_CLEAR;
	char *temp;
	plot_font_style_t font_style;
	int fh;
	int border;
	bool caret_moved = false;

	fb_text_font_style(widget, &fh, &border, &font_style);

	if (cbi->event == NULL) {
		/* gain focus */
		if (widget->u.text.text == NULL)
			widget->u.text.text = calloc(1,1);

		return 0;
	}

	text_sanitize(widget);

	/* Focused by a plain fbtk_set_focus() (the find bar's input), which
	 * posts nothing to the new holder, so the "gain focus" allocation
	 * above never ran: Ctrl+U then wrote its terminator through NULL. */
	if (widget->u.text.text == NULL) {
		widget->u.text.text = calloc(1, 1);
		if (widget->u.text.text == NULL)
			return 0;
	}

	/* The Ctrl/Shift record below is cleared only by a KEY_UP that
	 * reaches a focused text widget. Ctrl+T/Ctrl+W/Ctrl+Tab from the URL
	 * bar move focus to the page, the release goes there, and Ctrl stayed
	 * latched: the next letters typed into the bar were shortcuts ('u'
	 * emptied it) and the bar looked dead. The frontend tracks the real
	 * state from every hardware key; take the stale bits from it. */
	{
		bool c, s;

		nsk_key_modifier_state(&c, &s);
		if (!c)
			modifier &= ~(FBTK_MOD_LCTRL | FBTK_MOD_RCTRL);
		if (!s)
			modifier &= ~(FBTK_MOD_LSHIFT | FBTK_MOD_RSHIFT);
	}

	value = cbi->event->value.keycode;

	if (cbi->event->type != NSFB_EVENT_KEY_DOWN) {
		switch (value) {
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

		default:
			break;
		}
		return 0;
	}

	switch (value) {
	case NSFB_KEY_BACKSPACE:
		if (text_del_sel(widget, &font_style)) {
			caret_moved = true;
			break;
		}
		if (widget->u.text.idx <= 0)
			break;
		{
			int p = u8_prev(widget->u.text.text, widget->u.text.idx);
			int n = widget->u.text.idx - p;
			memmove(widget->u.text.text + p,
					widget->u.text.text + widget->u.text.idx,
					widget->u.text.len - widget->u.text.idx);
			widget->u.text.idx = p;
			widget->u.text.len -= n;
		}
		widget->u.text.text[widget->u.text.len] = 0;

		fb_font_width(&font_style, widget->u.text.text,
				widget->u.text.len, &widget->u.text.width);

		caret_moved = true;
		break;

	case NSFB_KEY_DELETE:
		/* forward delete: remove the character at the cursor. Without
		   this case Delete falls through to default and is inserted as
		   a garbage character (ColibriOS port; ported from the 3.4 fb). */
		if (text_del_sel(widget, &font_style)) {
			caret_moved = true;
			break;
		}
		if (widget->u.text.idx >= widget->u.text.len)
			break;
		{
			int n = u8_next(widget->u.text.text, widget->u.text.len,
					widget->u.text.idx);
			memmove(widget->u.text.text + widget->u.text.idx,
					widget->u.text.text + n,
					widget->u.text.len - n);
			widget->u.text.len -= (n - widget->u.text.idx);
		}
		widget->u.text.text[widget->u.text.len] = 0;

		fb_font_width(&font_style, widget->u.text.text,
				widget->u.text.len, &widget->u.text.width);

		caret_moved = true;
		break;

	case NSFB_KEY_RETURN:
		widget->u.text.enter(widget->u.text.pw, widget->u.text.text);
		break;

	case NSFB_KEY_F6:
		/* already focused: just re-select the whole contents */
		fbtk_writable_text_focus(widget);
		break;

	case NSFB_KEY_ESCAPE:
		if (widget->u.text.escape != NULL)
			widget->u.text.escape(widget->u.text.pw,
					      widget->u.text.text);
		break;

	case NSFB_KEY_F3:
		/* only for search-capable widgets (find_back set) */
		if (widget->u.text.find_back != NULL) {
			bool sh = (modifier &
				(FBTK_MOD_LSHIFT | FBTK_MOD_RSHIFT)) != 0;
			if (sh)
				widget->u.text.find_back(widget->u.text.pw,
							 widget->u.text.text);
			else if (widget->u.text.enter != NULL)
				widget->u.text.enter(widget->u.text.pw,
						     widget->u.text.text);
		}
		break;

	case NSFB_KEY_RIGHT:
	{
		bool shift = (modifier & (FBTK_MOD_LSHIFT | FBTK_MOD_RSHIFT)) != 0;
		if (shift) {
			if (widget->u.text.sel_anchor < 0)
				widget->u.text.sel_anchor = widget->u.text.idx;
			widget->u.text.idx = u8_next(widget->u.text.text,
					widget->u.text.len, widget->u.text.idx);
			caret_moved = true;
		} else if (text_has_sel(widget)) {
			int s, e; text_sel_range(widget, &s, &e);
			widget->u.text.idx = e;        /* collapse to right end */
			widget->u.text.sel_anchor = -1;
			caret_moved = true;
		} else if (widget->u.text.idx < widget->u.text.len) {
			widget->u.text.idx = u8_next(widget->u.text.text,
					widget->u.text.len, widget->u.text.idx);
			caret_moved = true;
		}
		break;
	}

	case NSFB_KEY_LEFT:
	{
		bool shift = (modifier & (FBTK_MOD_LSHIFT | FBTK_MOD_RSHIFT)) != 0;
		if (shift) {
			if (widget->u.text.sel_anchor < 0)
				widget->u.text.sel_anchor = widget->u.text.idx;
			widget->u.text.idx = u8_prev(widget->u.text.text,
					widget->u.text.idx);
			caret_moved = true;
		} else if (text_has_sel(widget)) {
			int s, e; text_sel_range(widget, &s, &e);
			widget->u.text.idx = s;        /* collapse to left end */
			widget->u.text.sel_anchor = -1;
			caret_moved = true;
		} else if (widget->u.text.idx > 0) {
			widget->u.text.idx = u8_prev(widget->u.text.text,
					widget->u.text.idx);
			caret_moved = true;
		}
		break;
	}

	case NSFB_KEY_HOME:
		if (modifier & (FBTK_MOD_LSHIFT | FBTK_MOD_RSHIFT)) {
			if (widget->u.text.sel_anchor < 0)
				widget->u.text.sel_anchor = widget->u.text.idx;
		} else {
			widget->u.text.sel_anchor = -1;
		}
		if (widget->u.text.idx > 0) {
			widget->u.text.idx = 0;

			caret_moved = true;
		}
		break;

	case NSFB_KEY_END:
		if (modifier & (FBTK_MOD_LSHIFT | FBTK_MOD_RSHIFT)) {
			if (widget->u.text.sel_anchor < 0)
				widget->u.text.sel_anchor = widget->u.text.idx;
		} else {
			widget->u.text.sel_anchor = -1;
		}
		if (widget->u.text.idx < widget->u.text.len) {
			widget->u.text.idx = widget->u.text.len;

			caret_moved = true;
		}
		break;

	case NSFB_KEY_PAGEUP:
	case NSFB_KEY_PAGEDOWN:
	case NSFB_KEY_UP:
	case NSFB_KEY_DOWN:
		/* Not handling any of these correctly yet, but avoid putting
		 * charcters in the text widget when they're pressed. */
		break;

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

	case NSFB_KEY_LALT:
	case NSFB_KEY_RALT:
	case NSFB_KEY_TAB:
		/* Consume Alt/Tab so they are never turned into a garbage
		 * character (no meaningful keycode->ucs4 mapping in a URL). */
		break;

	default:
		if (modifier & FBTK_MOD_LCTRL || modifier & FBTK_MOD_RCTRL) {
			/* CTRL pressed: shortcut, don't enter any text */
			switch (value) {
			case NSFB_KEY_u:
				/* CTRL+U: clear writable */
				widget->u.text.idx = 0;
				widget->u.text.len = 0;
				widget->u.text.sel_anchor = -1;
				widget->u.text.text[widget->u.text.len] = '\0';
				widget->u.text.width = 0;
				caret_moved = true;
				break;

			case NSFB_KEY_a:
				/* CTRL+A: select all */
				if (widget->u.text.len > 0) {
					widget->u.text.sel_anchor = 0;
					widget->u.text.idx = widget->u.text.len;
					caret_moved = true;
				}
				break;

			case NSFB_KEY_c:
				/* CTRL+C: copy selection to clipboard */
				text_clip_copy(widget);
				break;

			case NSFB_KEY_x:
				/* CTRL+X: cut selection */
				text_clip_copy(widget);
				if (text_del_sel(widget, &font_style))
					caret_moved = true;
				break;

			case NSFB_KEY_v: {
				/* CTRL+V: paste system clipboard over selection.
				 * The clipboard buffer is not NUL-terminated;
				 * use clen. Strip control chars/newlines since
				 * this is a single-line field. */
				size_t clen = 0;
				char *clip = kolibri_clipboard_get_text(&clen);
				if (clip != NULL) {
					size_t i, j = 0;
					int cl, idx;
					for (i = 0; i < clen; i++) {
						unsigned char ch =
							(unsigned char)clip[i];
						if (ch >= 0x20 && ch != 0x7f)
							clip[j++] = ch;
					}
					cl = (int)j;
					text_del_sel(widget, &font_style);
					idx = widget->u.text.idx;
					temp = (cl > 0) ?
						realloc(widget->u.text.text,
						  widget->u.text.len + cl + 1) :
						NULL;
					if (temp != NULL) {
						widget->u.text.text = temp;
						memmove(temp + idx + cl, temp + idx,
							widget->u.text.len - idx);
						memcpy(temp + idx, clip, cl);
						widget->u.text.idx += cl;
						widget->u.text.len += cl;
						temp[widget->u.text.len] = '\0';
						fb_font_width(&font_style,
							widget->u.text.text,
							widget->u.text.len,
							&widget->u.text.width);
						caret_moved = true;
					}
					free(clip);
				}
				break; }

			default:
				break;
			}
			break;
		}

		/* Only insert real printable characters. Unmapped keycodes
		 * (ColibriOS E0-prefixed keys and similar) come back as 0 --
		 * inserting that put an embedded NUL in the string, making
		 * len disagree with strlen() and corrupting later editing.
		 * Anything above ASCII (a national keyboard layout) is encoded
		 * as UTF-8, which is what the buffer holds. */
		{
			uint32_t ucs4 = fbtk_keycode_to_ucs4(value, modifier);
			char enc[4];
			int enclen;

			if (ucs4 < 0x20 || ucs4 == 0x7f || ucs4 > 0x10FFFF)
				break;
			enclen = u8_encode(ucs4, enc);

		/* A printable character replaces the selection (if any). */
		if (text_del_sel(widget, &font_style))
			caret_moved = true;

		/* allow for new character and null */
		temp = realloc(widget->u.text.text, widget->u.text.len + enclen + 1);
		if (temp == NULL) {
			break;
		}

		widget->u.text.text = temp;
		memmove(widget->u.text.text + widget->u.text.idx + enclen,
				widget->u.text.text + widget->u.text.idx,
				widget->u.text.len - widget->u.text.idx);
		memcpy(widget->u.text.text + widget->u.text.idx, enc, enclen);
		widget->u.text.idx += enclen;
		widget->u.text.len += enclen;
		widget->u.text.sel_anchor = -1;   /* typing never leaves a selection */
		}
		widget->u.text.text[widget->u.text.len] = '\0';

		fb_font_width(&font_style, widget->u.text.text,
				widget->u.text.len, &widget->u.text.width);
		caret_moved = true;
		break;
	}

	if (caret_moved) {
		fb_font_width(&font_style, widget->u.text.text,
				widget->u.text.idx, &widget->u.text.idx_offset);
		fbtk_set_caret(widget, true,
				widget->u.text.idx_offset + border,
				border,
				widget->height - border - border,
				fb_text_input_remove_caret_cb);
	}

	fbtk_request_redraw(widget);

	return 0;
}

/** Routine called when click events occour in writeable widget.
 *
 * @param widget The widget reciving click events.
 * @param cbi The callback parameters.
 * @return The callback result.
 */
static int
text_input_click(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	plot_font_style_t font_style;
	int fh;
	int border;
	size_t idx;
	int old_idx = widget->u.text.idx;
	uint32_t ctrlkeys = 0;
	fbtk_widget_t *root = fbtk_get_root_widget(widget);

	/* Left button only. A wheel notch arrives as a KEY_DOWN of MOUSE_4/5
	 * with no KEY_UP ever, and treated as a press it started a drag and
	 * grabbed the pointer for good: the cursor could not leave the bar. */
	if (cbi->event != NULL &&
	    cbi->event->value.keycode != NSFB_KEY_MOUSE_1)
		return 0;

	text_sanitize(widget);

	fb_text_font_style(widget, &fh, &border, &font_style);

	/* Button released: finish the drag-selection. */
	if (cbi->event != NULL && cbi->event->type == NSFB_EVENT_KEY_UP) {
		if (text_dragging) {
			text_dragging = false;
			/* fbtk_tgrab_pointer() toggles: only release a grab
			 * that is ours, or this would TAKE one. */
			if (root->u.root.grabbed == widget)
				fbtk_tgrab_pointer(widget);
		}
		return 0;
	}

	/* Button pressed: place the caret, anchor a selection, and grab the
	 * pointer so the drag's move events are routed here (even outside the
	 * widget). */
	fb_font_position(&font_style, widget->u.text.text,
			widget->u.text.len, cbi->x - border,
			&idx,
			&widget->u.text.idx_offset);

	__asm__ __volatile__("int $0x40" : "=a"(ctrlkeys) : "a"(66), "b"(3));
	if (ctrlkeys & 3 /* L/R shift */) {
		/* shift+click: extend the existing selection to the click */
		if (widget->u.text.sel_anchor < 0)
			widget->u.text.sel_anchor = old_idx;
	} else {
		/* Plain press: no selection at all. It used to anchor here on
		 * the grounds that anchor==idx reads as empty, but the anchor
		 * outlived the click -- typing one character moved idx past a
		 * stale anchor and the character came out selected. A drag
		 * plants the anchor itself, on its first move event. */
		widget->u.text.sel_anchor = -1;
	}

	widget->u.text.idx = idx;
	fbtk_set_caret(widget, true,
			widget->u.text.idx_offset + border,
			border,
			widget->height - border - border,
			fb_text_input_remove_caret_cb);

	if (!text_dragging) {
		text_dragging = true;
		if (root->u.root.grabbed == NULL)
			fbtk_tgrab_pointer(widget);   /* grab for the drag */
	}

	fbtk_request_redraw(widget);

	return 0;
}

/** Pointer moved while a button is held after pressing in the widget: extend
 * the selection to the pointer (mouse drag-select).
 */
static int
text_input_move(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	plot_font_style_t font_style;
	int fh;
	int border;
	size_t idx;

	if (!text_dragging)
		return 0;   /* plain hover, not a drag */

	text_sanitize(widget);

	fb_text_font_style(widget, &fh, &border, &font_style);

	fb_font_position(&font_style, widget->u.text.text,
			widget->u.text.len, cbi->x - border,
			&idx,
			&widget->u.text.idx_offset);

	if ((int)idx != widget->u.text.idx) {
		/* First move of the drag: the press left no anchor, so plant it
		 * where the press put the caret. After that it stays fixed and
		 * the selection grows/shrinks with the pointer. */
		if (widget->u.text.sel_anchor < 0)
			widget->u.text.sel_anchor = widget->u.text.idx;
		widget->u.text.idx = idx;
		fbtk_set_caret(widget, true,
				widget->u.text.idx_offset + border,
				border,
				widget->height - border - border,
				fb_text_input_remove_caret_cb);
		fbtk_request_redraw(widget);
	}

	return 0;
}

/** Routine called when "stripped of focus" event occours for writeable widget.
 *
 * @param widget The widget reciving "stripped of focus" event.
 * @param cbi The callback parameters.
 * @return The callback result.
 */
static int
text_input_strip_focus(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	fbtk_set_caret(widget, false, 0, 0, 0, NULL);

	return 0;
}

/* exported function documented in fbtk.h */
void
fbtk_set_text(fbtk_widget_t *widget, const char *text)
{
	plot_font_style_t font_style;
	int c_x, c_y, c_h;
	int fh;
	int border;

	if ((widget == NULL) || (widget->type != FB_WIDGET_TYPE_TEXT))
		return;
	if (widget->u.text.text != NULL) {
		if (strcmp(widget->u.text.text, text) == 0) {
			/* Same text: keep the caret where it is, but repair
			 * the fields -- if a bad edit left len out of sync
			 * with strlen() (e.g. an embedded NUL), this early
			 * return used to preserve the corruption forever. */
			text_sanitize(widget);
			return;
		}
		free(widget->u.text.text);
	}
	widget->u.text.text = strdup(text);
	widget->u.text.len = strlen(text);
	widget->u.text.idx = widget->u.text.len;
	widget->u.text.sel_anchor = -1;


	fb_text_font_style(widget, &fh, &border, &font_style);
	fb_font_width(&font_style, widget->u.text.text,
			widget->u.text.len, &widget->u.text.width);
	fb_font_width(&font_style, widget->u.text.text,
			widget->u.text.idx, &widget->u.text.idx_offset);

	if (fbtk_get_caret(widget, &c_x, &c_y, &c_h)) {
		/* Widget has caret; move it to end of new string */
		fbtk_set_caret(widget, true,
				widget->u.text.idx_offset + border,
				border,
				widget->height - border - border,
				fb_text_input_remove_caret_cb);
	}

	fbtk_request_redraw(widget);
}

/* exported function documented in fbtk.h */
void
fbtk_set_text_escape(fbtk_widget_t *widget, fbtk_enter_t escape)
{
	if ((widget == NULL) || (widget->type != FB_WIDGET_TYPE_TEXT))
		return;
	widget->u.text.escape = escape;
}

/* exported function documented in fbtk.h */
void
fbtk_set_text_find_back(fbtk_widget_t *widget, fbtk_enter_t find_back)
{
	if ((widget == NULL) || (widget->type != FB_WIDGET_TYPE_TEXT))
		return;
	widget->u.text.find_back = find_back;
}

/* exported function documented in fbtk.h */
int
fbtk_text_width_for_height(int height, bool mono, int pt_adjust,
			   const char *text)
{
	fbtk_widget_t probe;
	plot_font_style_t font_style;
	int font_height;
	int padding;
	int width = 0;

	if (text == NULL)
		return 0;

	/* fb_text_font_style() reads only the geometry and font fields, so a
	 * stack widget is enough to derive exactly the style the real item
	 * will be drawn with -- no second copy of the px/pt arithmetic. */
	memset(&probe, 0, sizeof(probe));
	probe.type = FB_WIDGET_TYPE_TEXT;
	probe.height = height;
	probe.u.text.font_mono = mono;
	probe.u.text.font_pt_adjust = pt_adjust;

	fb_text_font_style(&probe, &font_height, &padding, &font_style);

	if (fb_font_width(&font_style, text, strlen(text), &width) !=
	    NSERROR_OK)
		return 0;

	return width;
}


/* exported function documented in fbtk.h */
void
fbtk_set_text_indent(fbtk_widget_t *widget, int px)
{
	if ((widget == NULL) || (widget->type != FB_WIDGET_TYPE_TEXT))
		return;

	widget->u.text.indent = px;
	fbtk_request_redraw(widget);
}


/** Pointer entered a hover-tracking text widget. */
static int
text_hover_enter(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	widget->u.text.hovered = true;
	fbtk_request_redraw(widget);
	return 0;
}

/** Pointer left a hover-tracking text widget. */
static int
text_hover_leave(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	widget->u.text.hovered = false;
	fbtk_request_redraw(widget);
	return 0;
}

/* exported function documented in fbtk.h */
void
fbtk_set_text_hover(fbtk_widget_t *widget, colour hover_bg, colour hover_fg)
{
	if ((widget == NULL) || (widget->type != FB_WIDGET_TYPE_TEXT))
		return;

	widget->u.text.hover_bg = hover_bg;
	widget->u.text.hover_fg = hover_fg;
	widget->u.text.hovered = false;

	fbtk_set_handler(widget, FBTK_CBT_POINTERENTER, text_hover_enter, NULL);
	fbtk_set_handler(widget, FBTK_CBT_POINTERLEAVE, text_hover_leave, NULL);
}

/* exported function documented in fbtk.h */
void
fbtk_set_text_mono(fbtk_widget_t *widget, bool mono)
{
	if ((widget == NULL) || (widget->type != FB_WIDGET_TYPE_TEXT))
		return;
	widget->u.text.font_mono = mono;
	widget->u.text.font_center = mono;	/* centred glyph */
	fbtk_request_redraw(widget);
}

/* exported function documented in fbtk.h */
void
fbtk_set_text_center(fbtk_widget_t *widget, bool center)
{
	if ((widget == NULL) || (widget->type != FB_WIDGET_TYPE_TEXT))
		return;
	widget->u.text.font_center = center;
	fbtk_request_redraw(widget);
}

/* exported function documented in fbtk.h */
const char *
fbtk_get_text(fbtk_widget_t *widget)
{
	if ((widget == NULL) || (widget->type != FB_WIDGET_TYPE_TEXT))
		return NULL;
	return widget->u.text.text;
}

/* exported function documented in fbtk.h */
void
fbtk_set_text_font_pt_adjust(fbtk_widget_t *widget, int pt)
{
	if ((widget == NULL) || (widget->type != FB_WIDGET_TYPE_TEXT))
		return;
	widget->u.text.font_pt_adjust = pt;
	fbtk_request_redraw(widget);
}

/* exported function documented in fbtk.h */
void
fbtk_set_text_offset_y(fbtk_widget_t *widget, int dy)
{
	if ((widget == NULL) || (widget->type != FB_WIDGET_TYPE_TEXT))
		return;
	widget->u.text.text_dy = dy;
	fbtk_request_redraw(widget);
}

/* exported function documented in fbtk.h */
fbtk_widget_t *
fbtk_create_text(fbtk_widget_t *parent,
		 int x,
		 int y,
		 int width,
		 int height,
		 colour bg,
		 colour fg,
		 bool outline)
{
	fbtk_widget_t *neww;

	neww = fbtk_widget_new(parent, FB_WIDGET_TYPE_TEXT, x, y, width, height);
	neww->fg = fg;
	neww->bg = bg;
	neww->mapped = true;
	neww->u.text.outline = outline;

	fbtk_set_handler(neww, FBTK_CBT_REDRAW, fb_redraw_text, NULL);
	fbtk_set_handler(neww, FBTK_CBT_DESTROY, fb_destroy_text, NULL);

	return neww;
}

/* exported function documented in fbtk.h */
fbtk_widget_t *
fbtk_create_writable_text(fbtk_widget_t *parent,
			  int x,
			  int y,
			  int width,
			  int height,
			  colour bg,
			  colour fg,
			  bool outline,
			  fbtk_enter_t enter,
			  void *pw)
{
	fbtk_widget_t *neww;

	neww = fbtk_widget_new(parent, FB_WIDGET_TYPE_TEXT, x, y, width, height);
	neww->fg = fg;
	neww->bg = bg;
	neww->mapped = true;

	neww->u.text.outline = outline;
	neww->u.text.enter = enter;
	neww->u.text.pw = pw;
	neww->u.text.sel_anchor = -1;

	fbtk_set_handler(neww, FBTK_CBT_REDRAW, fb_redraw_text, NULL);
	fbtk_set_handler(neww, FBTK_CBT_DESTROY, fb_destroy_text, NULL);
	fbtk_set_handler(neww, FBTK_CBT_CLICK, text_input_click, pw);
	fbtk_set_handler(neww, FBTK_CBT_POINTERMOVE, text_input_move, neww);
	fbtk_set_handler(neww, FBTK_CBT_STRIP_FOCUS, text_input_strip_focus, NULL);
	fbtk_set_handler(neww, FBTK_CBT_INPUT, text_input, neww);

	return neww;
}

/* exported function documented in fbtk.h */
fbtk_widget_t *
fbtk_create_text_button(fbtk_widget_t *parent,
			int x,
			int y,
			int width,
			int height,
			colour bg,
			colour fg,
			fbtk_callback click,
			void *pw)
{
	fbtk_widget_t *neww;

	neww = fbtk_widget_new(parent, FB_WIDGET_TYPE_TEXT, x, y, width, height);
	neww->fg = fg;
	neww->bg = bg;
	neww->mapped = true;

	neww->u.text.outline = true;

	fbtk_set_handler(neww, FBTK_CBT_REDRAW, fb_redraw_text_button, NULL);
	fbtk_set_handler(neww, FBTK_CBT_DESTROY, fb_destroy_text, NULL);
	fbtk_set_handler(neww, FBTK_CBT_CLICK, click, pw);
	fbtk_set_handler(neww, FBTK_CBT_POINTERENTER, fbtk_set_ptr, &hand_image);

	return neww;
}

/*
 * Local Variables:
 * c-basic-offset:8
 * End:
 */
