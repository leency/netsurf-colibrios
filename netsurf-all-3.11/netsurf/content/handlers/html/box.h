/*
 * Copyright 2005 James Bursa <bursa@users.sourceforge.net>
 * Copyright 2003 Phil Mellor <monkeyson@users.sourceforge.net>
 * Copyright 2020 Vincent Sanders <vince@netsurf-browser.org>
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

/**
 * \file
 * Box interface.
 *
 */

#ifndef NETSURF_HTML_BOX_H
#define NETSURF_HTML_BOX_H

#include <limits.h>
#include <stdbool.h>
#include <libcss/libcss.h>

#include "netsurf/types.h"
#include "content/handlers/css/utils.h"

struct content;
struct box;
struct browser_window;
struct html_content;
struct nsurl;
struct dom_node;
struct dom_string;
struct rect;

#define UNKNOWN_WIDTH INT_MAX
#define UNKNOWN_MAX_WIDTH INT_MAX


typedef void (*box_construct_complete_cb)(struct html_content *c, bool success);


/**
 * Type of a struct box.
 */
typedef enum {
	BOX_BLOCK,
	BOX_INLINE_CONTAINER,
	BOX_INLINE,
	BOX_TABLE,
	BOX_TABLE_ROW,
	BOX_TABLE_CELL,
	BOX_TABLE_ROW_GROUP,
	BOX_FLOAT_LEFT,
	BOX_FLOAT_RIGHT,
	BOX_INLINE_BLOCK,
	BOX_BR,
	BOX_TEXT,
	BOX_INLINE_END,
	BOX_NONE,
	BOX_FLEX,
	BOX_INLINE_FLEX,
	BOX_GRID,
	BOX_INLINE_GRID,
} box_type;


/**
 * Flags for a struct box.
 */
typedef enum {
	NEW_LINE    = 1 << 0,	/* first inline on a new line */
	STYLE_OWNED = 1 << 1,	/* style is owned by this box */
	PRINTED     = 1 << 2,	/* box has already been printed */
	PRE_STRIP   = 1 << 3,	/* PRE tag needing leading newline stripped */
	CLONE       = 1 << 4,	/* continuation of previous box from wrapping */
	MEASURED    = 1 << 5,	/* text box width has been measured */
	HAS_HEIGHT  = 1 << 6,	/* box has height (perhaps due to children) */
	MAKE_HEIGHT = 1 << 7,	/* box causes its own height */
	NEED_MIN    = 1 << 8,	/* minimum width is required for layout */
	REPLACE_DIM = 1 << 9,	/* replaced element has given dimensions */
	IFRAME      = 1 << 10,	/* box contains an iframe */
	CONVERT_CHILDREN = 1 << 11,  /* wanted children converting */
	IS_REPLACED = 1 << 12,	/* box is a replaced element */
	VIDEO_HOLDER = 1 << 13,	/* <video> with no object to paint: draw a
				 * placeholder. Set when the media was fetched
				 * (and may yet arrive) and when there was
				 * nothing to fetch at all */
	VIDEO_POSTER = 1 << 26,	/* the <video>'s poster has already been sent
				 * for as a fallback after its media failed.
				 * A one-shot latch: the poster is an object on
				 * the same box, so without it a poster that
				 * also fails would ask for itself again, and
				 * again */
	SCALED_HIT  = 1 << 14,	/* box is, or is inside, a `transform: scale()`
				 * carrier: its painted position is not its
				 * layout position, so the hit test has to undo
				 * the scale before testing this box. Set by
				 * layout_apply_transforms(); a gate, so the
				 * ancestor walk stays off untransformed pages */
	FLEX_MAXH_BIT = 1 << 15,	/* flex item whose `max-height` really bit:
				 * its content came out taller than the cap, so
				 * the used height IS the cap and a `height:
				 * <pct>` child resolves against it. Set by
				 * layout_flex.c, read by
				 * lh__box_relative_height_basis() -- which
				 * cannot tell on its own, the content being
				 * the thing it is in the middle of laying
				 * out. */
	FLEX_HSTRETCH = 1 << 16,	/* flex item height set by cross-axis stretch */
	FLEX_MAINSET = 1 << 22,	/* flex item height resolved as its MAIN size by
				 * the column container it sits in; definite
				 * (CSS Flexbox 9.8), so a nested container must
				 * not re-derive it from CSS */
	IS_MULTICOL = 1 << 17,	/* CSS column-count container proxied onto the grid engine (column-first) */
	SVG_AUTO_SIZE = 1 << 18,	/* inline <svg> sized by SVG2's auto = 100% */
	PROGRESS_BAR = 1 << 19,	/* <progress>: draw the track and its fill */
	METER_BAR    = 1 << 20,	/* <meter>: as above, coloured by the gauge */
	INLINE_SVG  = 1 << 23,	/* box is an inline <svg> ELEMENT, serialised
				 * into an image object. Replaced for layout,
				 * but unlike a raster image its content has no
				 * minimum size of its own: it is a viewport
				 * with a preserveAspectRatio, so it scales to
				 * whatever box it is given. That is the
				 * difference the flex automatic minimum size
				 * turns on -- see layout_flex.c. */
	VERTICAL_WM = 1 << 24,	/* `writing-mode: vertical-rl` / `vertical-lr`:
				 * the box's line is laid out along the
				 * horizontal as usual and then stood up by a
				 * quarter turn at paint time. Set by
				 * layout_minmax_block(), which also fills in
				 * #wm_extent. See layout_box_is_vertical() */
	VSCROLL_RESERVED = 1 << 25,	/* this layout run has already taken
				 * SCROLLBAR_WIDTH out of the box's width for
				 * its own vertical scrollbar. Only the flex
				 * item path sets it: an item is laid out
				 * several times inside one layout_flex() run
				 * and, unlike the block walk, nothing resets
				 * its padding in between, so without the flag
				 * the reservation would be taken once per
				 * pass. Cleared where the padding IS reset --
				 * layout_flex__collect_items(). */
	UA_BUTTON_FACE = 1 << 21, /* button still wearing the UA face: the port
				  * paints its ramp and bevel lines. Set by
				  * box_construct; an author background clears
				  * the condition and the flag is never set. */
	NORMALISED_FLEX = 1 << 28, /* box_normalise_flex() has visited this
				   * flex or grid container, so its children
				   * have had anonymous items put round them.
				   * A container reaching layout WITHOUT this
				   * is repaired there -- see
				   * layout_flex__repair_items(). */
	INTRINSIC_DIM = 1 << 29, /* replaced content whose CSS `width` and
				  * `height` must NOT apply. A `content: url()`
				  * pseudo element is a non-replaced INLINE box
				  * with a replaced child, and neither property
				  * applies to a non-replaced inline (CSS 2.1
				  * 10.2, 10.5) -- the image draws at its
				  * intrinsic size. We build such a pseudo as an
				  * inline-block so the image has somewhere to be
				  * drawn, and an inline-block WOULD honour them,
				  * so the flag takes them back off.
				  *
				  * cnn.com's `More` caret is
				  * `content:url(gray-caret.svg)` under
				  * `width:20px;height:20px`, and the file is
				  * 24x24: honouring the pair drew it a fifth
				  * smaller than every other browser, and two
				  * pixels lower, since a shorter box sitting on
				  * the same baseline starts further down. */
	IS_LEGEND   = 1 << 30,	/* the `<legend>` a `<fieldset>` renders on its
				 * block-start border. Set by box_legend() only
				 * for the first legend child of a fieldset,
				 * which is the one HTML says is rendered; a
				 * second one is an ordinary block. Layout
				 * lifts it onto the border edge and redraw
				 * runs the border round it -- see
				 * layout_calculate_descendant_bboxes() and
				 * html_redraw_legend(). */
	FIXED_HIT   = 1 << 27	/* box is, or is inside, a `position: fixed`
				 * box. Layout leaves those at the document
				 * origin and paint puts them back on the
				 * viewport, so every walk that works in
				 * document coordinates -- box_at_point() and
				 * the pointer arithmetic around it -- has to
				 * take the viewport scroll off the point
				 * before testing one of these. Set by
				 * layout_apply_transforms(), alongside
				 * SCALED_HIT and for the same reason. */
} box_flags;

/* Box made for generated content -- ::before/::after runs and what they
 * hold -- with no DOM text behind it. Set by box_create_pseudo(); the
 * ::first-letter box, which does carry DOM text, clears it. The DOM-position
 * walks in textselection.c skip these, or every caret after a ::before (and
 * after a list marker) was off by the generated text's length. Bit 31, kept
 * out of the enum so the enum's values stay within int. */
#define GENERATED_CONTENT (1u << 31)


/**
 * The flat background-colours the port's own stylesheets paint a button face
 * with: the system grey every button gets from default.css, the accent blue
 * used wherever a button is the page's main action -- the default action on
 * the internal query pages (internal.css `input.default-action`) and Search
 * on the welcome page, which is where the shade comes from -- and the red
 * that marks a button which commits something (Save on about:settings, whose
 * stylesheet is generated in about/settings.c).
 *
 * A face is nothing but its colour: box_construct derives the ramp from
 * whichever of them it finds and redraw derives the bottom bevel from the
 * same value, so a new face is a constant here plus a stylesheet rule and
 * nothing more. Keep them in step with those rules -- a button whose colour
 * is not one of these is a button an author styled, and it keeps what it
 * asked for, unpainted over.
 */
#define UA_FACE_GREY 0xddddddu
#define UA_FACE_BLUE 0xcedaffu
#define UA_FACE_RED  0xffccccu

/**
 * Shift every channel of an 0xRRGGBB colour by \a delta, clamped to [0,255].
 * The face's ramp and bevel are the same face lit from above and shaded
 * below, which is the one cue that makes a flat rectangle read as raised.
 */
static inline unsigned int ua_face_shade(unsigned int rgb, int delta)
{
	int i, out = 0;

	for (i = 16; i >= 0; i -= 8) {
		int c = (int)((rgb >> i) & 0xff) + delta;

		if (c < 0)
			c = 0;
		if (c > 255)
			c = 255;
		out |= c << i;
	}

	return (unsigned int)out;
}


/**
 * Sides of a box
 */
enum box_side { TOP, RIGHT, BOTTOM, LEFT };


/**
 * Container for box border details
 */
struct box_border {
	enum css_border_style_e style;	/**< border-style */
	css_color c;			/**< border-color value */
	int width;			/**< border-width (pixels) */
};


/**
 * The table-column and table-column-group styles of a table, by column.
 *
 * Columns build no box of their own, so without this their backgrounds and
 * their borders in the collapsing model had nowhere to come from (CSS 2.1
 * 17.5.1, 17.6.2). Filled in by box_construct_element() as the column
 * elements go by; hangs off the BOX_TABLE and dies with it.
 */
struct box_table_cols {
	unsigned int n;		/**< columns described so far */
	unsigned int cap;	/**< allocated entries */
	/** per column: the table-column's own style, or NULL */
	const css_computed_style **col;
	/** per column: its column group's style, or NULL */
	const css_computed_style **group;
	/** per column: 1 where a column group begins / ends */
	unsigned char *group_start;
	unsigned char *group_end;
	/** selection results the styles above live in, released with it */
	void **keep;
	unsigned int nkeep;
};

/**
 * Table column data.
 */
struct column {
	/**
	 * Type of column.
	 */
	enum {
	      COLUMN_WIDTH_UNKNOWN,
	      COLUMN_WIDTH_FIXED,
	      COLUMN_WIDTH_AUTO,
	      COLUMN_WIDTH_PERCENT,
	      COLUMN_WIDTH_RELATIVE
	} type;

	/**
	 * Preferred width of column. Pixels for FIXED, percentage for
	 *  PERCENT, relative units for RELATIVE, unused for AUTO.
	 */
	int width;

	/**
	 * Minimum width of content.
	 */
	int min;

	/**
	 * Maximum width of content.
	 */
	int max;

	/**
	 * Whether all of column's cells are css positioned.
	 */
	bool positioned;
};


/**
 * Linked list of object element parameters.
 */
struct object_param {
	char *name;
	char *value;
	char *type;
	char *valuetype;
	struct object_param *next;
};


/**
 * Parameters for object element and similar elements.
 */
struct object_params {
	struct nsurl *data;
	char *type;
	char *codetype;
	struct nsurl *codebase;
	struct nsurl *classid;
	struct object_param *params;
};


/**
 * Node in box tree. All dimensions are in pixels.
 */
/**
 * One background layer past the first.
 *
 * CSS paints a comma-separated `background` bottom-up, last layer first, and
 * layer 0 -- the ordinary #background / #gradient -- goes on top. Only one of
 * the two members is ever set: a layer names either a URL to fetch or one of
 * the port's rewritten x-grad gradients.
 */
struct box_bg_layer {
	struct hlcache_handle *content;	/**< Fetched image, or NULL */
	void *gradient;			/**< Decoded x-grad, or NULL */
};

struct box {
	/**
	 * Type of box.
	 */
	box_type type;

	/**
	 * Box flags
	 */
	box_flags flags;

	/**
	 * DOM node that generated this box or NULL
	 */
	struct dom_node *node;

	/**
	 * Computed styles for elements and their pseudo elements.
	 *  NULL on non-element boxes.
	 */
	css_select_results *styles;

	/**
	 * Style for this box. 0 for INLINE_CONTAINER and
	 *  FLOAT_*. Pointer into a box's 'styles' select results,
	 *  except for implied boxes, where it is a pointer to an
	 *  owned computed style.
	 */
	css_computed_style *style;

	/**
	 *  value of id attribute (or name for anchors)
	 */
	lwc_string *id;


	/**
	 * Next sibling box, or NULL.
	 */
	struct box *next;

	/**
	 * Previous sibling box, or NULL.
	 */
	struct box *prev;

	/**
	 * First child box, or NULL.
	 */
	struct box *children;

	/**
	 * Last child box, or NULL.
	 */
	struct box *last;

	/**
	 * Parent box, or NULL.
	 */
	struct box *parent;

	/**
	 * INLINE_END box corresponding to this INLINE box, or INLINE
	 * box corresponding to this INLINE_END box.
	 */
	struct box *inline_end;


	/**
	 * First float child box, or NULL. Float boxes are in the tree
	 * twice, in this list for the block box which defines the
	 * area for floats, and also in the standard tree given by
	 * children, next, prev, etc.
	 */
	struct box *float_children;

	/**
	 * Next sibling float box.
	 */
	struct box *next_float;

	/**
	 * Position of this float in its container's float list in DOCUMENT
	 * order. float_children is sorted by descending bottom edge, which
	 * find_sides() wants but painting does not: floats paint in tree
	 * order (CSS 2.1 Appendix E step 5), and for a page whose sections
	 * are each `float:left; width:100%` that list is exactly backwards.
	 * add_float_to_container() stamps this as floats are placed, which is
	 * document order within one container.
	 */
	unsigned float_seq;

	/**
	 * Paint-generation cache for redraw.c's stacking predicates
	 * (stacks-in-place verdict, trapped z-index level, subtree-hoists,
	 * subtree-has-fixed). They read only styles and tree structure, and
	 * anything that can change those reformats first, so
	 * layout_document() bumps the global generation and each verdict is
	 * computed at most once in between -- they used to be recomputed per
	 * paint pass, per hit test and per sibling's scan. Flag bits and the
	 * generation counter live in redraw.c (nsk_stack_cache()).
	 * nsk_trapped is html_box_trapped_zindex()'s usable answer
	 * (0 = none, or something loose rides along).
	 */
	unsigned nsk_stack_gen;
	unsigned short nsk_stack_flags;
	int nsk_trapped;

	/**
	 * If box is a float, points to box's containing block
	 */
	struct box *float_container;

	/**
	 * Level below which subsequent floats must be cleared.  This
	 * is used only for boxes with float_children
	 */
	int clear_level;

	/**
	 * Level below which floats have been placed.
	 */
	int cached_place_below_level;

	/**
	 * Memo of the last subtree layout applied through layout_flex_item():
	 * the inputs it ran with and the w/h it produced. Layout is
	 * deterministic on its inputs, so a repeat request with the same
	 * inputs can restore the outputs and skip the subtree walk -- see
	 * layout_flex_item(). Valid only while flex_memo_gen matches the
	 * current reflow pass (layout_flex__memo_gen); box_create() leaves it
	 * at 0, which never matches.
	 */
	unsigned flex_memo_gen;
	int flex_memo_avail;
	int flex_memo_w_in;
	int flex_memo_h_in;
	int flex_memo_w_out;
	int flex_memo_h_out;

	/**
	 * Coordinate of left padding edge relative to parent box, or
	 * relative to ancestor that contains this box in
	 * float_children for FLOAT_.
	 */
	int x;
	/**
	 * Coordinate of top padding edge, relative as for x.
	 */
	int y;

	/**
	 * Size of the grid area an absolutely positioned child of a POSITIONED
	 * grid container is placed in, or -1 when it has no definite grid
	 * placement (or is not one).
	 *
	 * CSS Grid 1 s9: such a child's containing block is its grid area, not
	 * the grid container's padding box.  `x`/`y` carry the area's origin
	 * -- that is where layout_absolute() reads the static position from --
	 * and these carry the size a percentage or an inset resolves against.
	 */
	int grid_abs_w;
	int grid_abs_h;

	/**
	 * Width of content box (excluding padding etc.).
	 */
	int width;
	/**
	 * Height of content box (excluding padding etc.).
	 */
	int height;

	/* These four variables determine the maximum extent of a box's
	 * descendants. They are relative to the x,y coordinates of the box.
	 *
	 * Their use depends on the overflow CSS property:
	 *
	 * Overflow:	Usage:
	 * visible	The content of the box is displayed within these
	 *		dimensions.
	 * hidden	These are ignored. Content is plotted within the box
	 *		dimensions.
	 * scroll	These are used to determine the extent of the
	 *		scrollable area.
	 * auto		As "scroll".
	 */
	int descendant_x0;  /**< left edge of descendants */
	int descendant_y0;  /**< top edge of descendants */
	int descendant_x1;  /**< right edge of descendants */
	int descendant_y1;  /**< bottom edge of descendants */

	/**
	 * Same as descendant_x1/y1, but excluding position:fixed subtrees.
	 *
	 * A fixed-position box is anchored to the viewport, so per CSS it
	 * never contributes to the scrollable overflow of the document
	 * (css-overflow-3 s3). Sites park closed drawers offscreen with
	 * `position:fixed; right:-100%` on exactly that guarantee --
	 * samsung.com's GNB menu is 360px wide at x=1634 in a 997px viewport
	 * -- and counting it doubled the document width. The descendant bbox
	 * proper still includes them: redraw culls subtrees against it.
	 */
	int scroll_x1;      /**< right edge, ignoring fixed boxes */
	int scroll_y1;      /**< bottom edge, ignoring fixed boxes */

	/**
	 * Scroll extent of absolutely positioned descendants whose
	 * containing block lies ABOVE this box, relative to this box.
	 *
	 * An absolute box contributes to the scrollable overflow of its
	 * containing block and of that block's ancestors, not of the static
	 * boxes it merely sits inside (css-overflow-3 s2.2). These carry up
	 * the tree until a positioned ancestor folds them into its own
	 * scroll_x1/y1. music.youtube.com's player page is `position:fixed`
	 * and its static `.content { overflow-y: auto }` holds the
	 * `position:absolute; height:100%` backdrop and gradient: counted as
	 * .content's own overflow they gave the 64px bar a scrollbar and a
	 * 1000px scroll range.
	 */
	int abs_scroll_x1;
	int abs_scroll_y1;

	/**
	 * How far the last paint pushed this `position: sticky` box off its
	 * flow position, in layout px; 0 for every other box.
	 *
	 * Where a sticky box lands depends on the scroll, so only the paint
	 * knows it (html_sticky_shift()). The hit test walks the tree from
	 * box_coords() instead of from a paint's running origin, so it has
	 * no way to work the same answer out -- it reads it back from here,
	 * the way it reads the viewport offset back for a fixed box. Kept on
	 * the box rather than in a side table so it cannot outlive the tree.
	 */
	int sticky_dy;

	/**
	 * Margin: TOP, RIGHT, BOTTOM, LEFT.
	 */
	int margin[4];

	/**
	 * Padding: TOP, RIGHT, BOTTOM, LEFT.
	 */
	int padding[4];

	/**
	 * Border: TOP, RIGHT, BOTTOM, LEFT.
	 */
	struct box_border border[4];

	/**
	 * Horizontal scroll.
	 */
	struct scrollbar *scroll_x;

	/**
	 * Vertical scroll.
	 */
	struct scrollbar *scroll_y;

	/**
	 * Width of box taking all line breaks (including margins
	 * etc). Must be non-negative.
	 */
	int min_width;

	/**
	 * Width that would be taken with no line breaks. Must be
	 * non-negative.
	 */
	int max_width;

	/**
	 * Content-based minimum width, before a declared `width` replaced
	 * min_width; -1 when nothing measured one.
	 *
	 * min_width answers two different questions and they part company on
	 * a flex item. What the item contributes to an ancestor's intrinsic
	 * width is its declared width (css-sizing-3 5.2.2), so
	 * layout_minmax_block() writes that into min_width. What flex-shrink
	 * may not take it below is its AUTOMATIC MINIMUM SIZE, which
	 * css-flexbox-1 4.5 defines as the SMALLER of the specified size
	 * suggestion and the content size suggestion -- so the declared width
	 * is a cap on it, never the value itself. Reading min_width for both
	 * froze every `width:400px` item in a 300px row at 400px: the shrink
	 * was computed and then handed straight back as a min violation.
	 */
	int content_min_width;

	/**
	 * Inline extent of a #VERTICAL_WM box: the width its content wants
	 * with no line breaks, measured along the horizontal, before the
	 * quarter turn stands it up. It is what layout_block_context() lays
	 * the line out at -- the box's own `width` by then is the line's
	 * HEIGHT, which would wrap it into a column one character wide.
	 */
	int wm_extent;


	/**
	 * Text, or NULL if none. Unterminated.
	 */
	char *text;

	/**
	 * Length of text.
	 */
	size_t length;

	/**
	 * Width of space after current text (depends on font and size).
	 */
	int space;

	/**
	 * Byte offset within a textual representation of this content.
	 */
	size_t byte_offset;


	/**
	 * Link, or NULL.
	 */
	struct nsurl *href;

	/**
	 * Link target, or NULL.
	 */
	const char *target;

	/**
	 * Title, or NULL.
	 */
	const char *title;


	/**
	 * Number of columns for TABLE / TABLE_CELL.
	 */
	unsigned int columns;

	/**
	 * Number of rows for TABLE only.
	 */
	unsigned int rows;

	/**
	 * Start column for TABLE_CELL only.
	 */
	unsigned int start_column;

	/**
	 * Array of table column data for TABLE only.
	 */
	struct column *col;

	/**
	 * List item value.
	 */
	int list_value;

	/**
	 * List marker box if this is a list-item, or NULL.
	 */
	struct box *list_marker;


	/**
	 * Form control data, or NULL if not a form control.
	 */
	struct form_control* gadget;


	/**
	 * (Image)map to use with this object, or NULL if none
	 */
	char *usemap;


	/**
	 * Background image for this box, or NULL if none
	 */
	struct hlcache_handle *background;

	/**
	 * CSS mask-image for this box, or NULL if none. The box's own
	 * background is clipped to this image's alpha.
	 */
	struct hlcache_handle *mask;

	/**
	 * CSS Masking 1: the mask-image layers, in the order of the
	 * computed list (css_computed_mask_get). Decoded gradients live
	 * here; a url() layer's image is #mask for the first such layer
	 * (the fetch above) and NULL for any later one. talloc'd under the
	 * box context like bg_layers.
	 */
	struct box_bg_layer *mask_layers;
	unsigned int n_mask_layers;

	/**
	 * Cached result of compositing the background colour through
	 * #mask, valid for exactly mask_fill_width x mask_fill_height at
	 * colour mask_fill_colour. Owned by the box; released in
	 * box_free_box().
	 */
	struct bitmap *mask_fill;
	int mask_fill_width;
	int mask_fill_height;
	int mask_fill_turns;
	colour mask_fill_colour;

	/**
	 * Cached result of compositing this box's background image with the
	 * backdrop under a CSS blend mode, valid for exactly
	 * blend_bg_width x blend_bg_height over backdrop blend_bg_backdrop.
	 * Owned by the box; released in box_free_box().
	 */
	struct bitmap *blend_bg;
	int blend_bg_width;
	int blend_bg_height;
	int blend_bg_mode;
	colour blend_bg_backdrop;
	/** The part of the padding box the raster covers, box-local device
	 * px. Whole-box for an ordinary box; a box over
	 * NSK_OFFSCREEN_BLEND_PIXELS is rasterised only around the visible
	 * part, and the cache holds until the visible part leaves this
	 * window. */
	int blend_bg_x;
	int blend_bg_y;
	int blend_bg_rw;
	int blend_bg_rh;


	/**
	 * Object in this box (usually an image), or NULL if none.
	 */
	struct hlcache_handle* object;

	/**
	 * Parameters for the object, or NULL.
	 */
	struct object_params *object_params;


	/**
	 * Iframe's browser_window, or NULL if none
	 */
	struct browser_window *iframe;

	/**
	 * Decoded CSS linear-gradient() background (ColibriOS extension),
	 * or NULL if none. Allocated under the box talloc context, so it is
	 * released automatically with the box tree. See html/gradient.h.
	 */
	void *gradient;

	/**
	 * Decoded `border-image` gradient (ColibriOS extension), or NULL.
	 * The border sides paint this instead of their colour -- the
	 * underline idiom `border-width:0 0 2px 0; border-image:
	 * linear-gradient(...) 1`, whose fallback colour is currentColor
	 * and would paint solid black. Same lifetime as #gradient.
	 */
	void *border_gradient;

	/**
	 * The background layers painted beneath #background / #gradient,
	 * or NULL if the box has only one. Index 0 is CSS layer 1, so the
	 * array is walked backwards to paint bottom-up. Allocated under the
	 * box talloc context; the contents are ordinary object handles owned
	 * by the document's object list.
	 */
	struct box_bg_layer *bg_layers;
	unsigned int n_bg_layers;

	/**
	 * BOX_TABLE only: the styles of its columns and column groups, or
	 * NULL when it has none. See struct box_table_cols.
	 */
	struct box_table_cols *table_cols;

};


#endif
