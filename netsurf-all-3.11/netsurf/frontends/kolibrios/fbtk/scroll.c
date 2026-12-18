/*
 * Copyright 2010 Vincent Sanders <vince@simtec.co.uk>
 *
 * Framebuffer windowing toolkit scrollbar widgets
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

#include <assert.h>

#include <stdbool.h>

#include <libnsfb.h>
#include <libnsfb_plot.h>
#include <libnsfb_event.h>
#include <libnsfb_cursor.h>

#include "utils/log.h"
#include "netsurf/browser_window.h"

#include "kolibrios/gui.h"
#include "kolibrios/fbtk.h"
#include "kolibrios/image_data.h"
#include "kolibrios/schedule.h"

#include "widget.h"

/*
 * The four arrow buttons are drawn here rather than blitted from the
 * scrollu/scrolld/scrolll/scrollr PNGs: those carry fixed greys, so under any
 * other skin they were the one part of the chrome still painted in NetSurf's
 * own colours. The widgets are still ordinary bitmap buttons -- the bitmap
 * only says which way the arrow points -- so the hover plate and the pressed
 * offset from fbtk/bitmap.c keep working.
 *
 * They are drawn in the thumb's style: same face colour, a border in the line
 * colour, and a light line inside the top and left edges for the raised look.
 */

/*
 * Since nothing blits them any more, the four bitmaps carry no pixels: they are
 * only a direction token (compared by address below) and the size the button
 * wants. They stay struct fbtk_bitmap so the widgets are still ordinary bitmap
 * buttons; the pixdata is never read, because scroll_arrow_redraw replaces the
 * default bitmap redraw for both buttons of every bar.
 */
struct fbtk_bitmap scrollu = { .width = 18, .height = 18, .pixdata = NULL };
struct fbtk_bitmap scrolld = { .width = 18, .height = 18, .pixdata = NULL };
struct fbtk_bitmap scrolll = { .width = 18, .height = 18, .pixdata = NULL };
struct fbtk_bitmap scrollr = { .width = 18, .height = 18, .pixdata = NULL };

/*
 * Arrow glyphs, 1 bit per pixel, most significant bit leftmost, one byte per
 * row. Hand-drawn rather than generated: at this size a filled triangle either
 * has ragged edges or loses its stem, and the shapes below are what the rest of
 * the ColibriOS chrome uses. 30 bytes for the lot, so they live in .rodata next
 * to the code that paints them instead of in a PNG that would have to be
 * decoded and recoloured.
 *
 * The vertical pair is 7x8 (bit 0 of each byte unused), the horizontal pair
 * 8x7 -- an arrow along its own axis needs the extra row/column for the stem.
 *
 * The source artwork is arrows.png, next to this file: 8x30, one glyph under
 * the next in the order up, down, left, right.
 */
static const uint8_t arrow_up_bits[8] = {
	0x10, 0x38, 0x7C, 0xFE, 0x38, 0x38, 0x38, 0x38
};
static const uint8_t arrow_down_bits[8] = {
	0x38, 0x38, 0x38, 0x38, 0xFE, 0x7C, 0x38, 0x10
};
static const uint8_t arrow_left_bits[7] = {
	0x10, 0x30, 0x7F, 0xFF, 0x7F, 0x30, 0x10
};
static const uint8_t arrow_right_bits[7] = {
	0x08, 0x0C, 0xFE, 0xFF, 0xFE, 0x0C, 0x08
};

/* The up/down buttons are this much shorter than the scrollu/scrolld bitmaps
 * ask for. The well takes the freed rows, so the bar as a whole keeps the
 * length its caller gave it. Vertical only -- the horizontal pair is already
 * the width the artwork wants. */
#define VSCROLL_BTN_SHORTER 1
#define VSCROLL_BTNU_H (scrollu.height - VSCROLL_BTN_SHORTER)
#define VSCROLL_BTND_H (scrolld.height - VSCROLL_BTN_SHORTER)

struct arrow_glyph {
	uint8_t width;
	uint8_t height;
	const uint8_t *rows;
};

/** Blit a 1bpp glyph with its top-left at (x, y), set bits only. */
static void
arrow_glyph_plot(nsfb_t *nsfb, const struct arrow_glyph *g,
		 int x, int y, colour c)
{
	int row, col;

	for (row = 0; row < g->height; row++) {
		uint8_t bits = g->rows[row];

		for (col = 0; col < g->width; col++) {
			if (bits & (0x80 >> col))
				nsfb_plot_point(nsfb, x + col, y + row, c);
		}
	}
}

static int
scroll_arrow_redraw(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	static const struct arrow_glyph glyph_up    = { 7, 8, arrow_up_bits };
	static const struct arrow_glyph glyph_down  = { 7, 8, arrow_down_bits };
	static const struct arrow_glyph glyph_left  = { 8, 7, arrow_left_bits };
	static const struct arrow_glyph glyph_right = { 8, 7, arrow_right_bits };
	const struct arrow_glyph *glyph;
	nsfb_bbox_t bbox;
	fbtk_widget_t *root = fbtk_get_root_widget(widget);
	nsfb_t *nsfb = root->u.root.fb;
	struct fbtk_bitmap *which = widget->u.bitmap.bitmap;
	colour face = (widget->u.bitmap.hover || widget->u.bitmap.pressed) ?
			FB_HOVER_COLOUR : FB_FRAME_COLOUR;
	nsfb_plot_pen_t pen = {
		.stroke_type = NFSB_PLOT_OPTYPE_SOLID,
		.stroke_width = 1,
		.stroke_colour = FB_OUTLINE_COLOUR,
	};
	nsfb_bbox_t line;
	int cx, cy, off;

	fbtk_get_bbox(widget, &bbox);

	nsfb_claim(nsfb, &bbox);

	nsfb_plot_rectangle_fill(nsfb, &bbox, face);

	/* Border. The edge facing the well is left out: the well draws its own
	 * border on the very next row/column, and two adjacent lines read as a
	 * 2px rule. The two borders collapse into one shared line instead. */
	{
		int x0 = bbox.x0, y0 = bbox.y0, x1 = bbox.x1 - 1, y1 = bbox.y1 - 1;

		if (which != &scrolld) {		/* top */
			line.x0 = x0; line.y0 = y0; line.x1 = x1; line.y1 = y0;
			nsfb_plot_line(nsfb, &line, &pen);
		}
		if (which != &scrollu) {		/* bottom */
			line.x0 = x0; line.y0 = y1; line.x1 = x1; line.y1 = y1;
			nsfb_plot_line(nsfb, &line, &pen);
		}
		if (which != &scrollr) {		/* left */
			line.x0 = x0; line.y0 = y0; line.x1 = x0; line.y1 = y1;
			nsfb_plot_line(nsfb, &line, &pen);
		}
		if (which != &scrolll) {		/* right */
			line.x0 = x1; line.y0 = y0; line.x1 = x1; line.y1 = y1;
			nsfb_plot_line(nsfb, &line, &pen);
		}
		/* nsfb_plot_line leaves its far endpoint unpainted, which shows
		 * up as a hole in every corner and as a gap where a side
		 * border should run into the well's. Close all four. */
		nsfb_plot_point(nsfb, x0, y0, pen.stroke_colour);
		nsfb_plot_point(nsfb, x1, y0, pen.stroke_colour);
		nsfb_plot_point(nsfb, x0, y1, pen.stroke_colour);
		nsfb_plot_point(nsfb, x1, y1, pen.stroke_colour);
	}

	/* The light line runs just inside the border -- but the right button has
	 * no left border of its own, and the down button no top border (both are
	 * shared with the well), so there is nothing to sit inside and the
	 * highlight belongs on the edge row/column itself. */
	{
		int lx = bbox.x0 + ((which == &scrollr) ? 0 : 1);
		int ly = bbox.y0 + ((which == &scrolld) ? 0 : 1);

		pen.stroke_colour = FB_HOVER_COLOUR;
		line.x0 = lx;
		line.y0 = ly;
		line.x1 = bbox.x1 - 2;
		line.y1 = ly;
		nsfb_plot_line(nsfb, &line, &pen);
		line.x1 = lx;
		/* one past the last row wanted: nsfb_plot_line leaves its far
		 * endpoint unpainted, so y1 - 2 would stop a pixel short of the
		 * border and leave a gap in the corner */
		line.y1 = bbox.y1 - 1;
		nsfb_plot_line(nsfb, &line, &pen);
	}

	/* The glyphs are a fixed size, so they are centred in the button rather
	 * than scaled to it. Rounding is deliberately down-and-left: the button
	 * is an even number of pixels wide and the glyph an odd number, and
	 * centring up-and-right instead puts the arrow's tip one column off the
	 * button's own centre line, which is visible when all four are on screen
	 * at once. Pressed buttons shift by one, as the border and highlight do.
	 */
	if (which == &scrollu)
		glyph = &glyph_up;
	else if (which == &scrolld)
		glyph = &glyph_down;
	else if (which == &scrolll)
		glyph = &glyph_left;
	else
		glyph = &glyph_right;

	off = widget->u.bitmap.pressed ? 1 : 0;
	cx = bbox.x0 + ((bbox.x1 - bbox.x0) - glyph->width) / 2 + off;
	cy = bbox.y0 + ((bbox.y1 - bbox.y0) - glyph->height) / 2 + off;

	/* The up button lost its row to VSCROLL_BTN_SHORTER at the bottom, so
	 * the centred glyph ends up a pixel high in a box whose visual centre
	 * did not move. Put it back. */
	if (glyph == &glyph_up)
		cy++;

	arrow_glyph_plot(nsfb, glyph, cx, cy, FB_FRAME_TEXT);

	nsfb_update(nsfb, &bbox);

	return 0;
}

/*
 * Thumb geometry.
 *
 * The old code scaled position and length by the same factor, which left the
 * thumb short of both ends of the well: at the very bottom of a document its
 * far edge stopped two pixels above the well border. Position is now measured
 * against the TRAVEL (track minus thumb), so position == maximum - thumb puts
 * the thumb's end row exactly on the well's end row.
 *
 * \param track  usable length of the well, in pixels
 * \param len    out: thumb length
 * \param pos    out: thumb offset from the start of the well
 */
#define SCROLL_MIN_THUMB 12

/* The well the thumb runs in, as offsets from the widget's own origin (see the
 * "scroll well" rectangles in the two redraw callbacks). The thumb spans it
 * end to end, so its first and last rows land ON the well border. */
#define VSCROLL_WELL0  0
#define VSCROLL_TRACK(w) ((w)->height - VSCROLL_WELL0)
#define HSCROLL_WELL0  0
#define HSCROLL_TRACK(w) ((w)->width - HSCROLL_WELL0)

static void
scroll_metrics(int track, fbtk_widget_t *w, int *len, int *pos)
{
	int range = w->u.scroll.maximum - w->u.scroll.minimum;
	int travel;

	if (range <= 0 || w->u.scroll.thumb >= range) {
		*len = track;
		*pos = 0;
		return;
	}

	*len = (track * w->u.scroll.thumb) / range;
	if (*len < SCROLL_MIN_THUMB)
		*len = SCROLL_MIN_THUMB;
	if (*len > track)
		*len = track;

	travel = track - *len;
	*pos = (travel * (w->u.scroll.position - w->u.scroll.minimum)) /
		(range - w->u.scroll.thumb);
	if (*pos < 0)
		*pos = 0;
	if (*pos > travel)
		*pos = travel;
}

/* Pixels back to a scroll position; the inverse of scroll_metrics(). */
static int
scroll_pos_from_px(int track, fbtk_widget_t *w, int px)
{
	int range = w->u.scroll.maximum - w->u.scroll.minimum;
	int len, pos, travel;

	scroll_metrics(track, w, &len, &pos);
	travel = track - len;

	if (travel <= 0 || range <= w->u.scroll.thumb)
		return w->u.scroll.minimum;

	return w->u.scroll.minimum +
		(px * (range - w->u.scroll.thumb)) / travel;
}

/*
 * Auto-repeat for the four arrow buttons. A held button used to scroll one
 * step on the press and then sit there: the click handler only ever saw the
 * one KEY_DOWN. The press now also arms a timer that keeps stepping while the
 * button's own pressed flag is up -- bitmap.c drops that flag on release AND
 * when the pointer leaves the button, so both end the repeat without any
 * bookkeeping here. Only one pointer button can be held at a time, so a single
 * static slot is enough.
 */
#define SCROLL_REPEAT_FIRST_MS 300
#define SCROLL_REPEAT_MS 60

static struct {
	fbtk_widget_t *btn;	/* the held arrow button, NULL when idle */
	fbtk_widget_t *scrollw;
	int dir;		/* -1 towards minimum, +1 towards maximum */
	fbtk_callback_type cbt;	/* FBTK_CBT_SCROLLY or FBTK_CBT_SCROLLX */
	fbtk_widget_t *settle;	/* repaint this button once, after release */
} scroll_repeat;

/** One extra post-release repaint of the arrow button (see the release
 * branch of scroll_btn_click for why). */
static void
scroll_btn_settle(void *p)
{
	if (scroll_repeat.settle != NULL) {
		fbtk_request_redraw(scroll_repeat.settle);
		scroll_repeat.settle = NULL;
	}
}

/** One arrow-button step: a page towards dir, clamped like the click
 * handlers clamp. Returns false when the position could not move. */
static bool
scroll_btn_step(fbtk_widget_t *scrollw, int dir, fbtk_callback_type cbt)
{
	int newpos = scrollw->u.scroll.position + dir * scrollw->u.scroll.page;
	int maxpos = scrollw->u.scroll.maximum - scrollw->u.scroll.thumb;

	if (newpos < scrollw->u.scroll.minimum)
		newpos = scrollw->u.scroll.minimum;
	if (newpos > maxpos)
		newpos = maxpos;

	if (newpos == scrollw->u.scroll.position)
		return false;

	fbtk_post_callback(scrollw, cbt, newpos);
	return true;
}

/* documented in widget.h; called from fbtk_destroy_widget() so a still-armed
 * repeat timer never dereferences a freed button or scroll widget */
void
fbtk_scroll_widget_destroyed(fbtk_widget_t *widget)
{
	if (scroll_repeat.btn == widget || scroll_repeat.scrollw == widget)
		scroll_repeat.btn = NULL;
	if (scroll_repeat.settle == widget)
		scroll_repeat.settle = NULL;
}

static void
scroll_btn_repeat(void *p)
{
	if (scroll_repeat.btn == NULL ||
	    !scroll_repeat.btn->u.bitmap.pressed) {
		scroll_repeat.btn = NULL;
		return;
	}

	/* keep the timer armed even when pinned at an end: the other direction
	 * of travel may open up (a page still loading) and, more simply, the
	 * pressed check above is what ends the repeat */
	scroll_btn_step(scroll_repeat.scrollw, scroll_repeat.dir,
			scroll_repeat.cbt);
	framebuffer_schedule(SCROLL_REPEAT_MS, scroll_btn_repeat, NULL);
}

/** Common body of the four arrow-button click handlers. */
static int
scroll_btn_click(fbtk_widget_t *btn, fbtk_callback_info *cbi,
		 int dir, fbtk_callback_type cbt)
{
	fbtk_widget_t *scrollw = cbi->context;

	if (cbi->event->type != NSFB_EVENT_KEY_DOWN) {
		if (scroll_repeat.btn == btn) {
			scroll_repeat.btn = NULL;
			framebuffer_schedule(-1, scroll_btn_repeat, NULL);
			/* The release repaints the button un-pressed at once,
			 * but during a repeat the scroll pipeline is still in
			 * flight and that last frame can be overpainted before
			 * it reaches the window -- the arrow then sits pressed
			 * until the next pointer move (seen 2026-09-20). Paint
			 * it once more after the pipeline has settled. */
			scroll_repeat.settle = btn;
			framebuffer_schedule(150, scroll_btn_settle, NULL);
		}
		return 0;
	}

	scroll_repeat.btn = btn;
	scroll_repeat.scrollw = scrollw;
	scroll_repeat.dir = dir;
	scroll_repeat.cbt = cbt;
	framebuffer_schedule(SCROLL_REPEAT_FIRST_MS, scroll_btn_repeat, NULL);

	scroll_btn_step(scrollw, dir, cbt);
	return 0;
}

/* Vertical scroll widget */

static int
vscroll_redraw(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	int vscroll;
	int vpos;

	nsfb_bbox_t bbox;
	nsfb_bbox_t rect;
	fbtk_widget_t *root = fbtk_get_root_widget(widget);

	fbtk_get_bbox(widget, &bbox);

	nsfb_claim(root->u.root.fb, &bbox);

	rect = bbox;

	/* background */
	nsfb_plot_rectangle_fill(root->u.root.fb, &rect, widget->bg);

	/* scroll well: the full widget box */
	rect.x0 = bbox.x0;
	rect.y0 = bbox.y0;
	rect.x1 = bbox.x1 - 1;
	rect.y1 = bbox.y1 - 1;

	nsfb_plot_rectangle_fill(root->u.root.fb, &rect, widget->fg);
	nsfb_plot_rectangle(root->u.root.fb, &rect, 1, FB_OUTLINE_COLOUR, false, false);
	nsfb_plot_point(root->u.root.fb, rect.x1, rect.y1, FB_OUTLINE_COLOUR);

	/* scroll bar: spans the whole well, ends inclusive */
	scroll_metrics(VSCROLL_TRACK(widget), widget, &vscroll, &vpos);

	/* 2px wider on each side than it used to be: the thumb now runs right
	 * up against the well border on both sides */
	rect.x0 = bbox.x0 + 1;
	rect.y0 = bbox.y0 + VSCROLL_WELL0 + vpos;
	rect.x1 = bbox.x0 + widget->width - 1;
	rect.y1 = rect.y0 + vscroll;

	nsfb_plot_rectangle_fill(root->u.root.fb, &rect, widget->bg);

	/* cap the thumb top and bottom in the border colour */
	nsfb_plot_line(root->u.root.fb,
		       &(nsfb_bbox_t){ rect.x0, rect.y0, rect.x1, rect.y0 },
		       &(nsfb_plot_pen_t){ .stroke_type = NFSB_PLOT_OPTYPE_SOLID,
					   .stroke_width = 1,
					   .stroke_colour = FB_OUTLINE_COLOUR });
	nsfb_plot_line(root->u.root.fb,
		       &(nsfb_bbox_t){ rect.x0, rect.y1 - 1, rect.x1, rect.y1 - 1 },
		       &(nsfb_plot_pen_t){ .stroke_type = NFSB_PLOT_OPTYPE_SOLID,
					   .stroke_width = 1,
					   .stroke_colour = FB_OUTLINE_COLOUR });

	/* Raised look: a light line inside the top border and another inside
	 * the left one, the same two edges a ColibriOS 3D frame lights. */
	nsfb_plot_line(root->u.root.fb,
		       &(nsfb_bbox_t){ rect.x0, rect.y0 + 1, rect.x1, rect.y0 + 1 },
		       &(nsfb_plot_pen_t){ .stroke_type = NFSB_PLOT_OPTYPE_SOLID,
					   .stroke_width = 1,
					   .stroke_colour = FB_HOVER_COLOUR });
	nsfb_plot_line(root->u.root.fb,
		       &(nsfb_bbox_t){ rect.x0, rect.y0 + 1, rect.x0, rect.y1 - 2 },
		       &(nsfb_plot_pen_t){ .stroke_type = NFSB_PLOT_OPTYPE_SOLID,
					   .stroke_width = 1,
					   .stroke_colour = FB_HOVER_COLOUR });

	nsfb_update(root->u.root.fb, &bbox);

	return 0;
}

static int
vscroll_drag(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	int newpos;
	fbtk_widget_t *scrollw = cbi->context;

	newpos = scroll_pos_from_px(VSCROLL_TRACK(widget), widget,
				    widget->u.scroll.drag_position +
					(cbi->y - widget->u.scroll.drag));

	if (newpos < scrollw->u.scroll.minimum)
		newpos = scrollw->u.scroll.minimum;

	if (newpos > (scrollw->u.scroll.maximum - scrollw->u.scroll.thumb ))
		newpos = (scrollw->u.scroll.maximum - scrollw->u.scroll.thumb);

	if (newpos == scrollw->u.scroll.position)
		return 0;

	return fbtk_post_callback(widget, FBTK_CBT_SCROLLY, newpos);
}

static int
vscrollu_click(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	return scroll_btn_click(widget, cbi, -1, FBTK_CBT_SCROLLY);
}

static int
vscrolld_click(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	return scroll_btn_click(widget, cbi, 1, FBTK_CBT_SCROLLY);
}

static int
vscrollarea_click(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	int vscroll;
	int vpos;
	int newpos;
	int ret = 0;

	if (cbi->event->type != NSFB_EVENT_KEY_DOWN) {
		/* end all drags, just in case -- releasing only a grab that
		 * is ours: fbtk_tgrab_pointer() toggles, and with the grab
		 * already gone (a second button mid-drag toggled it off) the
		 * release used to TAKE it, with no drag handler behind it. */
		if (fbtk_set_handler(widget, FBTK_CBT_POINTERMOVE, NULL, NULL) != NULL &&
		    fbtk_get_root_widget(widget)->u.root.grabbed == widget)
			fbtk_tgrab_pointer(widget);
		return 0;
	}

	switch (cbi->event->value.keycode) {

	case NSFB_KEY_MOUSE_4:
		/* scroll up */
		newpos = widget->u.scroll.position - widget->u.scroll.page;
		if (newpos < widget->u.scroll.minimum)
			newpos = widget->u.scroll.minimum;
		ret = fbtk_post_callback(cbi->context, FBTK_CBT_SCROLLY, newpos);
		break;

	case NSFB_KEY_MOUSE_5:
		/* scroll down */
		newpos = widget->u.scroll.position + widget->u.scroll.page;
		if (newpos > widget->u.scroll.maximum)
			newpos = widget->u.scroll.maximum;
		ret = fbtk_post_callback(cbi->context, FBTK_CBT_SCROLLY, newpos);
		break;

	default:

		scroll_metrics(VSCROLL_TRACK(widget), widget, &vscroll, &vpos);
		vpos += VSCROLL_WELL0;

		if (cbi->y < vpos) {
			/* above bar */
			newpos = widget->u.scroll.position - widget->u.scroll.thumb;
			if (newpos < widget->u.scroll.minimum)
				newpos = widget->u.scroll.minimum;
			ret = fbtk_post_callback(cbi->context, FBTK_CBT_SCROLLY, newpos);
		} else if (cbi->y > (vpos + vscroll)) {
			/* below bar */
			newpos = widget->u.scroll.position + widget->u.scroll.thumb;
			if (newpos > widget->u.scroll.maximum)
				newpos = widget->u.scroll.maximum;
			ret = fbtk_post_callback(cbi->context, FBTK_CBT_SCROLLY, newpos);
		} else if (cbi->event->value.keycode == NSFB_KEY_MOUSE_1) {
			/* on bar - start drag (left button only: a second
			 * button while we hold the grab would toggle it off) */
			widget->u.scroll.drag = cbi->y;
			widget->u.scroll.drag_position = vpos;
			fbtk_set_handler(widget, FBTK_CBT_POINTERMOVE, vscroll_drag, widget);
			if (fbtk_get_root_widget(widget)->u.root.grabbed != widget)
				fbtk_tgrab_pointer(widget);
		}
	}
	return ret;
}


/* exported function documented in fbtk.h */
void
fbtk_set_scroll_colours(fbtk_widget_t *widget, colour fg, colour bg)
{
	if (widget == NULL || (widget->type != FB_WIDGET_TYPE_VSCROLL &&
			       widget->type != FB_WIDGET_TYPE_HSCROLL))
		return;
	widget->fg = fg;
	widget->bg = bg;
	fbtk_set_bg(widget->u.scroll.btnul, FB_BUTTON_COLOUR);
	fbtk_set_bg(widget->u.scroll.btndr, FB_BUTTON_COLOUR);
	fbtk_request_redraw(widget);
}

/* exported function documented in fbtk.h */
fbtk_widget_t *
fbtk_create_vscroll(fbtk_widget_t *parent,
		    int x,
		    int y,
		    int width,
		    int height,
		    colour fg,
		    colour bg,
		    fbtk_callback callback,
		    void *context)
{
	fbtk_widget_t *neww;

	neww = fbtk_widget_new(parent,
			       FB_WIDGET_TYPE_VSCROLL,
			       x,
			       y + VSCROLL_BTNU_H,
			       width,
			       height - VSCROLL_BTNU_H - VSCROLL_BTND_H);

	neww->fg = fg;
	neww->bg = bg;
	neww->mapped = true;

	fbtk_set_handler(neww, FBTK_CBT_REDRAW, vscroll_redraw, NULL);

	fbtk_set_handler(neww, FBTK_CBT_CLICK, vscrollarea_click, neww);

	fbtk_set_handler(neww, FBTK_CBT_SCROLLY, callback, context);

	neww->u.scroll.btnul = fbtk_create_button(parent,
						  x,
						  y,
						  width,
						  VSCROLL_BTNU_H,
						  FB_BUTTON_COLOUR,
						  &scrollu,
						  vscrollu_click,
						  neww);

	neww->u.scroll.btndr = fbtk_create_button(parent,
						  x,
						  y + height - VSCROLL_BTND_H,
						  width,
						  VSCROLL_BTND_H,
						  FB_BUTTON_COLOUR,
						  &scrolld,
						  vscrolld_click,
						  neww);

	fbtk_set_handler(neww->u.scroll.btnul, FBTK_CBT_REDRAW,
			 scroll_arrow_redraw, NULL);
	fbtk_set_handler(neww->u.scroll.btndr, FBTK_CBT_REDRAW,
			 scroll_arrow_redraw, NULL);

	return neww;
}


/* exported function documented in fbtk.h */
void
fbtk_reposition_vscroll(fbtk_widget_t *vscroll,
		    int x,
		    int y,
		    int width,
		    int height)
{
	assert(vscroll->type == FB_WIDGET_TYPE_VSCROLL);

	fbtk_set_pos_and_size(vscroll, x, y + VSCROLL_BTNU_H,
			width, height - VSCROLL_BTNU_H - VSCROLL_BTND_H);
	fbtk_set_pos_and_size(vscroll->u.scroll.btnul,
			x, y, width, VSCROLL_BTNU_H);
	fbtk_set_pos_and_size(vscroll->u.scroll.btndr,
			x, y + height - VSCROLL_BTND_H,
			width, VSCROLL_BTND_H);
}

/* Horizontal scroll widget */

static int
hscroll_redraw(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	int hscroll;
	int hpos;
	nsfb_bbox_t bbox;
	nsfb_bbox_t rect;
	fbtk_widget_t *root = fbtk_get_root_widget(widget);

	fbtk_get_bbox(widget, &bbox);

	nsfb_claim(root->u.root.fb, &bbox);

	rect = bbox;

	/* background */
	nsfb_plot_rectangle_fill(root->u.root.fb, &rect, widget->bg);

	/* scroll well: the full widget box, as on the vertical bar */
	rect.x0 = bbox.x0;
	rect.y0 = bbox.y0;
	rect.x1 = bbox.x1 - 1;
	rect.y1 = bbox.y1 - 1;
	nsfb_plot_rectangle_fill(root->u.root.fb, &rect, widget->fg);

	/* scroll well outline */
	nsfb_plot_rectangle(root->u.root.fb, &rect, 1, FB_OUTLINE_COLOUR, false, false);
	nsfb_plot_point(root->u.root.fb, rect.x1, rect.y1, FB_OUTLINE_COLOUR);

	scroll_metrics(HSCROLL_TRACK(widget), widget, &hscroll, &hpos);

	/* thumb spans the well's full thickness, touching the border on both
	   sides -- the vertical bar's proportions, turned on their side */
	rect.x0 = bbox.x0 + HSCROLL_WELL0 + hpos;
	rect.y0 = bbox.y0 + 1;
	rect.x1 = rect.x0 + hscroll;
	rect.y1 = bbox.y0 + widget->height - 1;

	nsfb_plot_rectangle_fill(root->u.root.fb, &rect, widget->bg);

	/* cap the thumb at both ends in the border colour */
	nsfb_plot_line(root->u.root.fb,
		       &(nsfb_bbox_t){ rect.x0, rect.y0, rect.x0, rect.y1 },
		       &(nsfb_plot_pen_t){ .stroke_type = NFSB_PLOT_OPTYPE_SOLID,
					   .stroke_width = 1,
					   .stroke_colour = FB_OUTLINE_COLOUR });
	nsfb_plot_line(root->u.root.fb,
		       &(nsfb_bbox_t){ rect.x1 - 1, rect.y0, rect.x1 - 1, rect.y1 },
		       &(nsfb_plot_pen_t){ .stroke_type = NFSB_PLOT_OPTYPE_SOLID,
					   .stroke_width = 1,
					   .stroke_colour = FB_OUTLINE_COLOUR });

	/* Raised look: a light line inside the top border and another inside
	 * the left one -- the same two edges the vertical thumb lights. */
	nsfb_plot_line(root->u.root.fb,
		       &(nsfb_bbox_t){ rect.x0 + 1, rect.y0, rect.x1 - 2, rect.y0 },
		       &(nsfb_plot_pen_t){ .stroke_type = NFSB_PLOT_OPTYPE_SOLID,
					   .stroke_width = 1,
					   .stroke_colour = FB_HOVER_COLOUR });
	nsfb_plot_line(root->u.root.fb,
		       &(nsfb_bbox_t){ rect.x0 + 1, rect.y0, rect.x0 + 1, rect.y1 },
		       &(nsfb_plot_pen_t){ .stroke_type = NFSB_PLOT_OPTYPE_SOLID,
					   .stroke_width = 1,
					   .stroke_colour = FB_HOVER_COLOUR });

	nsfb_update(root->u.root.fb, &bbox);

	return 0;
}

static int
hscrolll_click(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	return scroll_btn_click(widget, cbi, -1, FBTK_CBT_SCROLLX);
}

static int
hscrollr_click(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	return scroll_btn_click(widget, cbi, 1, FBTK_CBT_SCROLLX);
}

static int
hscroll_drag(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	int newpos;
	fbtk_widget_t *scrollw = cbi->context;

	newpos = scroll_pos_from_px(HSCROLL_TRACK(widget), widget,
				    widget->u.scroll.drag_position +
					(cbi->x - widget->u.scroll.drag));

	if (newpos < scrollw->u.scroll.minimum)
		newpos = scrollw->u.scroll.minimum;

	if (newpos > (scrollw->u.scroll.maximum - scrollw->u.scroll.thumb ))
		newpos = (scrollw->u.scroll.maximum - scrollw->u.scroll.thumb);

	if (newpos == scrollw->u.scroll.position)
		return 0;

	return fbtk_post_callback(widget, FBTK_CBT_SCROLLX, newpos);
}

static int
hscrollarea_click(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	int hscroll;
	int hpos;
	int newpos;
	int ret = 0;

	if (cbi->event->type != NSFB_EVENT_KEY_DOWN) {
		/* end all drags, just in case (see vscrollarea_click) */
		if (fbtk_set_handler(widget, FBTK_CBT_POINTERMOVE, NULL, NULL) != NULL &&
		    fbtk_get_root_widget(widget)->u.root.grabbed == widget)
			fbtk_tgrab_pointer(widget);
		return 0;
	}

	scroll_metrics(HSCROLL_TRACK(widget), widget, &hscroll, &hpos);
	hpos += HSCROLL_WELL0;

	/* Wheel notches, as vscrollarea_click handles them: a KEY_DOWN with
	 * no KEY_UP, which over the thumb used to start a drag that nothing
	 * could end. */
	if (cbi->event->value.keycode == NSFB_KEY_MOUSE_4) {
		newpos = widget->u.scroll.position - widget->u.scroll.page;
		if (newpos < widget->u.scroll.minimum)
			newpos = widget->u.scroll.minimum;
		return fbtk_post_callback(cbi->context, FBTK_CBT_SCROLLX, newpos);
	}
	if (cbi->event->value.keycode == NSFB_KEY_MOUSE_5) {
		newpos = widget->u.scroll.position + widget->u.scroll.page;
		if (newpos > widget->u.scroll.maximum)
			newpos = widget->u.scroll.maximum;
		return fbtk_post_callback(cbi->context, FBTK_CBT_SCROLLX, newpos);
	}

	if (cbi->x < hpos) {
		/* left of  bar */
		newpos = widget->u.scroll.position - widget->u.scroll.page;
		if (newpos < widget->u.scroll.minimum)
			newpos = widget->u.scroll.minimum;
		ret = fbtk_post_callback(cbi->context, FBTK_CBT_SCROLLX, newpos);
	} else if (cbi->x > (hpos + hscroll)) {
		/* right of bar */
		newpos = widget->u.scroll.position + widget->u.scroll.page;
		if (newpos > widget->u.scroll.maximum)
			newpos = widget->u.scroll.maximum;
		ret = fbtk_post_callback(cbi->context, FBTK_CBT_SCROLLX, newpos);
	} else if (cbi->event->value.keycode == NSFB_KEY_MOUSE_1) {
		/* on bar - start drag (left button only) */
		widget->u.scroll.drag = cbi->x;
		widget->u.scroll.drag_position = hpos;
		fbtk_set_handler(widget, FBTK_CBT_POINTERMOVE, hscroll_drag, widget);
		if (fbtk_get_root_widget(widget)->u.root.grabbed != widget)
			fbtk_tgrab_pointer(widget);
	}
	return ret;
}

/* exported function documented in fbtk.h */
fbtk_widget_t *
fbtk_create_hscroll(fbtk_widget_t *parent,
		    int x,
		    int y,
		    int width,
		    int height,
		    colour fg,
		    colour bg,
		    fbtk_callback callback,
		    void *context)
{
	fbtk_widget_t *neww;

	neww = fbtk_widget_new(parent,
			       FB_WIDGET_TYPE_HSCROLL,
			       x + scrolll.width,
			       y,
			       width - scrolll.width - scrollr.width,
			       height);

	neww->fg = fg;
	neww->bg = bg;
	neww->mapped = true;

	fbtk_set_handler(neww, FBTK_CBT_REDRAW, hscroll_redraw, NULL);
	fbtk_set_handler(neww, FBTK_CBT_CLICK, hscrollarea_click, neww);
	fbtk_set_handler(neww, FBTK_CBT_SCROLLX, callback, context);

	neww->u.scroll.btnul = fbtk_create_button(parent,
						  x,
						  y,
						  scrolll.width,
						  height,
						  FB_BUTTON_COLOUR,
						  &scrolll,
						  hscrolll_click,
						  neww);

	neww->u.scroll.btndr = fbtk_create_button(parent,
						  x + width - scrollr.width,
						  y,
						  scrollr.width,
						  height,
						  FB_BUTTON_COLOUR,
						  &scrollr,
						  hscrollr_click,
						  neww);

	fbtk_set_handler(neww->u.scroll.btnul, FBTK_CBT_REDRAW,
			 scroll_arrow_redraw, NULL);
	fbtk_set_handler(neww->u.scroll.btndr, FBTK_CBT_REDRAW,
			 scroll_arrow_redraw, NULL);

	return neww;
}

/* exported function documented in fbtk.h */
void
fbtk_reposition_hscroll(fbtk_widget_t *scrollh,
		    int x,
		    int y,
		    int width,
		    int height)
{
	assert(scrollh->type == FB_WIDGET_TYPE_HSCROLL);

	fbtk_set_pos_and_size(scrollh, x + scrolll.width, y,
			width - scrolll.width - scrollr.width, height);
	fbtk_set_pos_and_size(scrollh->u.scroll.btnul,
			x, y, scrolll.width, height);
	fbtk_set_pos_and_size(scrollh->u.scroll.btndr,
			x + width - scrollr.width, y,
			scrollr.width, height);
}


/* exported function documented in fbtk.h */
void
fbtk_set_scroll_mapping(fbtk_widget_t *scroll, bool map)
{
	if (scroll == NULL)
		return;
	/* The two end arrows are separate widgets parented to the window, so
	 * mapping the scroll track alone leaves them behind. Map all three. */
	fbtk_set_mapping(scroll, map);
	if (scroll->u.scroll.btnul != NULL)
		fbtk_set_mapping(scroll->u.scroll.btnul, map);
	if (scroll->u.scroll.btndr != NULL)
		fbtk_set_mapping(scroll->u.scroll.btndr, map);
}


/* exported function documented in fbtk.h */
bool
fbtk_set_scroll_parameters(fbtk_widget_t *widget,
			   int min,
			   int max,
			   int thumb,
			   int page)
{
	if (widget == NULL)
		return false;

	if ((widget->type != FB_WIDGET_TYPE_HSCROLL) &&
	    (widget->type != FB_WIDGET_TYPE_VSCROLL))
		return false;

	widget->u.scroll.minimum = min;
	widget->u.scroll.maximum = max;
	widget->u.scroll.thumb = thumb;
	widget->u.scroll.page = page;

	if (widget->u.scroll.position > max)
		widget->u.scroll.position = max;
	if (widget->u.scroll.position < min)
		widget->u.scroll.position = min;

	fbtk_request_redraw(widget);

	return true;
}

/* exported function documented in fbtk.h */
bool
fbtk_set_scroll_position(fbtk_widget_t *widget, int position)
{
	if (widget == NULL)
		return false;

	if ((widget->type != FB_WIDGET_TYPE_HSCROLL) &&
	    (widget->type != FB_WIDGET_TYPE_VSCROLL))
		return false;

	if ((position < widget->u.scroll.minimum) ||
	    (position > widget->u.scroll.maximum))
		return false;

	widget->u.scroll.position = position;

	fbtk_request_redraw(widget);

	return true;
}

/*
 * Local Variables:
 * c-basic-offset:8
 * End:
 */
