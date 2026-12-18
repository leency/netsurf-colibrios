/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 * Copyright 2009 John-Mark Bell <jmb@netsurf-browser.org>
 */

#ifndef libcss_properties_h_
#define libcss_properties_h_

#ifdef __cplusplus
extern "C"
{
#endif

enum css_properties_e {
	CSS_PROP_AZIMUTH			= 0x000,
	CSS_PROP_BACKGROUND_ATTACHMENT		= 0x001,
	CSS_PROP_BACKGROUND_COLOR		= 0x002,
	CSS_PROP_BACKGROUND_IMAGE		= 0x003,
	CSS_PROP_BACKGROUND_POSITION		= 0x004,
	CSS_PROP_BACKGROUND_REPEAT		= 0x005,
	CSS_PROP_BORDER_COLLAPSE		= 0x006,
	CSS_PROP_BORDER_SPACING			= 0x007,
	CSS_PROP_BORDER_TOP_COLOR		= 0x008,
	CSS_PROP_BORDER_RIGHT_COLOR		= 0x009,
	CSS_PROP_BORDER_BOTTOM_COLOR		= 0x00a,
	CSS_PROP_BORDER_LEFT_COLOR		= 0x00b,
	CSS_PROP_BORDER_TOP_STYLE		= 0x00c,
	CSS_PROP_BORDER_RIGHT_STYLE		= 0x00d,
	CSS_PROP_BORDER_BOTTOM_STYLE		= 0x00e,
	CSS_PROP_BORDER_LEFT_STYLE		= 0x00f,
	CSS_PROP_BORDER_TOP_WIDTH		= 0x010,
	CSS_PROP_BORDER_RIGHT_WIDTH		= 0x011,
	CSS_PROP_BORDER_BOTTOM_WIDTH		= 0x012,
	CSS_PROP_BORDER_LEFT_WIDTH		= 0x013,
	CSS_PROP_BOTTOM				= 0x014,
	CSS_PROP_CAPTION_SIDE			= 0x015,
	CSS_PROP_CLEAR				= 0x016,
	CSS_PROP_CLIP				= 0x017,
	CSS_PROP_COLOR				= 0x018,
	CSS_PROP_CONTENT			= 0x019,
	CSS_PROP_COUNTER_INCREMENT		= 0x01a,
	CSS_PROP_COUNTER_RESET			= 0x01b,
	CSS_PROP_CUE_AFTER			= 0x01c,
	CSS_PROP_CUE_BEFORE			= 0x01d,
	CSS_PROP_CURSOR				= 0x01e,
	CSS_PROP_DIRECTION			= 0x01f,
	CSS_PROP_DISPLAY			= 0x020,
	CSS_PROP_ELEVATION			= 0x021,
	CSS_PROP_EMPTY_CELLS			= 0x022,
	CSS_PROP_FLOAT				= 0x023,
	CSS_PROP_FONT_FAMILY			= 0x024,
	CSS_PROP_FONT_SIZE			= 0x025,
	CSS_PROP_FONT_STYLE			= 0x026,
	CSS_PROP_FONT_VARIANT			= 0x027,
	CSS_PROP_FONT_WEIGHT			= 0x028,
	CSS_PROP_HEIGHT				= 0x029,
	CSS_PROP_LEFT				= 0x02a,
	CSS_PROP_LETTER_SPACING			= 0x02b,
	CSS_PROP_LINE_HEIGHT			= 0x02c,
	CSS_PROP_LIST_STYLE_IMAGE		= 0x02d,
	CSS_PROP_LIST_STYLE_POSITION		= 0x02e,
	CSS_PROP_LIST_STYLE_TYPE		= 0x02f,
	CSS_PROP_MARGIN_TOP			= 0x030,
	CSS_PROP_MARGIN_RIGHT			= 0x031,
	CSS_PROP_MARGIN_BOTTOM			= 0x032,
	CSS_PROP_MARGIN_LEFT			= 0x033,
	CSS_PROP_MAX_HEIGHT			= 0x034,
	CSS_PROP_MAX_WIDTH			= 0x035,
	CSS_PROP_MIN_HEIGHT			= 0x036,
	CSS_PROP_MIN_WIDTH			= 0x037,
	CSS_PROP_ORPHANS			= 0x038,
	CSS_PROP_OUTLINE_COLOR			= 0x039,
	CSS_PROP_OUTLINE_STYLE			= 0x03a,
	CSS_PROP_OUTLINE_WIDTH			= 0x03b,
	CSS_PROP_OVERFLOW_X			= 0x03c,
	CSS_PROP_PADDING_TOP			= 0x03d,
	CSS_PROP_PADDING_RIGHT			= 0x03e,
	CSS_PROP_PADDING_BOTTOM			= 0x03f,
	CSS_PROP_PADDING_LEFT			= 0x040,
	CSS_PROP_PAGE_BREAK_AFTER		= 0x041,
	CSS_PROP_PAGE_BREAK_BEFORE		= 0x042,
	CSS_PROP_PAGE_BREAK_INSIDE		= 0x043,
	CSS_PROP_PAUSE_AFTER			= 0x044,
	CSS_PROP_PAUSE_BEFORE			= 0x045,
	CSS_PROP_PITCH_RANGE			= 0x046,
	CSS_PROP_PITCH				= 0x047,
	CSS_PROP_PLAY_DURING			= 0x048,
	CSS_PROP_POSITION			= 0x049,
	CSS_PROP_QUOTES				= 0x04a,
	CSS_PROP_RICHNESS			= 0x04b,
	CSS_PROP_RIGHT				= 0x04c,
	CSS_PROP_SPEAK_HEADER			= 0x04d,
	CSS_PROP_SPEAK_NUMERAL			= 0x04e,
	CSS_PROP_SPEAK_PUNCTUATION		= 0x04f,
	CSS_PROP_SPEAK				= 0x050,
	CSS_PROP_SPEECH_RATE			= 0x051,
	CSS_PROP_STRESS				= 0x052,
	CSS_PROP_TABLE_LAYOUT			= 0x053,
	CSS_PROP_TEXT_ALIGN			= 0x054,
	CSS_PROP_TEXT_DECORATION		= 0x055,
	CSS_PROP_TEXT_INDENT			= 0x056,
	CSS_PROP_TEXT_TRANSFORM			= 0x057,
	CSS_PROP_TOP				= 0x058,
	CSS_PROP_UNICODE_BIDI			= 0x059,
	CSS_PROP_VERTICAL_ALIGN			= 0x05a,
	CSS_PROP_VISIBILITY			= 0x05b,
	CSS_PROP_VOICE_FAMILY			= 0x05c,
	CSS_PROP_VOLUME				= 0x05d,
	CSS_PROP_WHITE_SPACE			= 0x05e,
	CSS_PROP_WIDOWS				= 0x05f,
	CSS_PROP_WIDTH				= 0x060,
	CSS_PROP_WORD_SPACING			= 0x061,
	CSS_PROP_Z_INDEX			= 0x062,
	CSS_PROP_OPACITY			= 0x063,
	CSS_PROP_BREAK_AFTER			= 0x064,
	CSS_PROP_BREAK_BEFORE			= 0x065,
	CSS_PROP_BREAK_INSIDE			= 0x066,
	CSS_PROP_COLUMN_COUNT			= 0x067,
	CSS_PROP_COLUMN_FILL			= 0x068,
	CSS_PROP_COLUMN_GAP			= 0x069,
	CSS_PROP_COLUMN_RULE_COLOR		= 0x06a,
	CSS_PROP_COLUMN_RULE_STYLE		= 0x06b,
	CSS_PROP_COLUMN_RULE_WIDTH		= 0x06c,
	CSS_PROP_COLUMN_SPAN			= 0x06d,
	CSS_PROP_COLUMN_WIDTH			= 0x06e,
	CSS_PROP_WRITING_MODE			= 0x06f,
	CSS_PROP_OVERFLOW_Y			= 0x070,
	CSS_PROP_BOX_SIZING			= 0x071,
	CSS_PROP_ALIGN_CONTENT			= 0x072,
	CSS_PROP_ALIGN_ITEMS			= 0x073,
	CSS_PROP_ALIGN_SELF			= 0x074,
	CSS_PROP_FLEX_BASIS			= 0x075,
	CSS_PROP_FLEX_DIRECTION			= 0x076,
	CSS_PROP_FLEX_GROW			= 0x077,
	CSS_PROP_FLEX_SHRINK			= 0x078,
	CSS_PROP_FLEX_WRAP			= 0x079,
	CSS_PROP_JUSTIFY_CONTENT		= 0x07a,
	CSS_PROP_ORDER				= 0x07b,
	CSS_PROP_FILL_OPACITY			= 0x07c,
	CSS_PROP_STROKE_OPACITY			= 0x07d,
	CSS_PROP_OVERFLOW_WRAP			= 0x07e,
	CSS_PROP_BACKGROUND_SIZE		= 0x07f,
	CSS_PROP_OBJECT_FIT			= 0x080,
	CSS_PROP_GRID_COLUMN_START		= 0x081,
	CSS_PROP_GRID_COLUMN_END		= 0x082,
	CSS_PROP_GRID_ROW_START			= 0x083,
	CSS_PROP_GRID_ROW_END			= 0x084,
	CSS_PROP_MASK_IMAGE			= 0x085,
	CSS_PROP_ROW_GAP			= 0x086,
	CSS_PROP_TRANSFORM			= 0x087,
	CSS_PROP_GRID_TEMPLATE_COLUMNS		= 0x088,
	CSS_PROP_GRID_TEMPLATE_ROWS		= 0x089,
	CSS_PROP_GRID_AUTO_COLUMNS		= 0x08a,
	CSS_PROP_GRID_AUTO_ROWS			= 0x08b,
	CSS_PROP_GRID_AUTO_FLOW			= 0x08c,
	CSS_PROP_GRID_TEMPLATE_AREAS		= 0x08d,
	CSS_PROP_BORDER_TOP_LEFT_RADIUS		= 0x08e,
	CSS_PROP_BORDER_TOP_RIGHT_RADIUS	= 0x08f,
	CSS_PROP_BORDER_BOTTOM_RIGHT_RADIUS	= 0x090,
	CSS_PROP_BORDER_BOTTOM_LEFT_RADIUS	= 0x091,
	CSS_PROP_FILL				= 0x092,
	CSS_PROP_STROKE				= 0x093,
	CSS_PROP_ASPECT_RATIO			= 0x094,
	CSS_PROP_POINTER_EVENTS			= 0x095,
	CSS_PROP_MIX_BLEND_MODE			= 0x096,
	CSS_PROP_BACKGROUND_BLEND_MODE		= 0x097,
	CSS_PROP_LINE_CLAMP			= 0x098,
	CSS_PROP_SCROLL_SNAP_TYPE		= 0x099,
	CSS_PROP_SCROLL_SNAP_ALIGN		= 0x09a,
	CSS_PROP_JUSTIFY_ITEMS			= 0x09b,
	CSS_PROP_TRANSITION_DURATION		= 0x09c,
	CSS_PROP_BACKGROUND_CLIP		= 0x09d,
	CSS_PROP_JUSTIFY_SELF			= 0x09e,
	CSS_PROP_TEXT_DECORATION_STYLE		= 0x09f,
	CSS_PROP_TEXT_DECORATION_COLOR		= 0x0a0,
	CSS_PROP_BACKGROUND_LAYERS		= 0x0a1,
	CSS_PROP_TEXT_DECORATION_THICKNESS	= 0x0a2,
	CSS_PROP_ANIMATION_NAME			= 0x0a3,
	CSS_PROP_ANIMATION_DIRECTION		= 0x0a4,
	CSS_PROP_ANIMATION_FILL_MODE		= 0x0a5,
	CSS_PROP_ANIMATION_ITERATION_COUNT	= 0x0a6,
	CSS_PROP_ANIMATION_PLAY_STATE		= 0x0a7,
	CSS_PROP_BACKGROUND_POSITION_X		= 0x0a8,
	CSS_PROP_BACKGROUND_POSITION_Y		= 0x0a9,
	CSS_PROP_ACCENT_COLOR			= 0x0aa,
	CSS_PROP_TRANSFORM_ORIGIN		= 0x0ab,
	CSS_PROP_OBJECT_POSITION		= 0x0ac,

	/* Added by hosttools/addprops.py: parsed, not computed. */
	CSS_PROP_TEXT_ALIGN_LAST                 = 0x0ad,
	CSS_PROP_WORD_BREAK                      = 0x0ae,
	CSS_PROP_LINE_BREAK                      = 0x0af,
	CSS_PROP_HYPHENS                         = 0x0b0,
	CSS_PROP_TEXT_WRAP_MODE                  = 0x0b1,
	CSS_PROP_TEXT_WRAP_STYLE                 = 0x0b2,
	CSS_PROP_WHITE_SPACE_COLLAPSE            = 0x0b3,
	CSS_PROP_TEXT_GROUP_ALIGN                = 0x0b4,
	CSS_PROP_TEXT_DECORATION_SKIP_INK        = 0x0b5,
	CSS_PROP_TEXT_DECORATION_SKIP_BOX        = 0x0b6,
	CSS_PROP_TEXT_ORIENTATION                = 0x0b7,
	CSS_PROP_OVERFLOW_BLOCK                  = 0x0b8,
	CSS_PROP_OVERFLOW_INLINE                 = 0x0b9,
	CSS_PROP_OVERFLOW_ANCHOR                 = 0x0ba,
	CSS_PROP_OVERSCROLL_BEHAVIOR_X           = 0x0bb,
	CSS_PROP_OVERSCROLL_BEHAVIOR_Y           = 0x0bc,
	CSS_PROP_OVERSCROLL_BEHAVIOR_INLINE      = 0x0bd,
	CSS_PROP_OVERSCROLL_BEHAVIOR_BLOCK       = 0x0be,
	CSS_PROP_SCROLLBAR_WIDTH                 = 0x0bf,
	CSS_PROP_SCROLL_SNAP_STOP                = 0x0c0,
	CSS_PROP_ISOLATION                       = 0x0c1,
	CSS_PROP_TRANSFORM_BOX                   = 0x0c2,
	CSS_PROP_TRANSFORM_STYLE                 = 0x0c3,
	CSS_PROP_BACKFACE_VISIBILITY             = 0x0c4,
	CSS_PROP_BOX_DECORATION_BREAK            = 0x0c5,
	CSS_PROP_BACKGROUND_ORIGIN               = 0x0c6,
	CSS_PROP_FONT_KERNING                    = 0x0c7,
	CSS_PROP_FONT_VARIANT_CAPS               = 0x0c8,
	CSS_PROP_FONT_VARIANT_POSITION           = 0x0c9,
	CSS_PROP_FONT_VARIANT_EMOJI              = 0x0ca,
	CSS_PROP_FONT_OPTICAL_SIZING             = 0x0cb,
	CSS_PROP_FONT_SYNTHESIS_WEIGHT           = 0x0cc,
	CSS_PROP_FONT_SYNTHESIS_STYLE            = 0x0cd,
	CSS_PROP_FONT_SYNTHESIS_SMALL_CAPS       = 0x0ce,
	CSS_PROP_FONT_STRETCH                    = 0x0cf,
	CSS_PROP_PRINT_COLOR_ADJUST              = 0x0d0,
	CSS_PROP_FORCED_COLOR_ADJUST             = 0x0d1,
	CSS_PROP_MASK_TYPE                       = 0x0d2,
	CSS_PROP_CLIP_RULE                       = 0x0d3,
	CSS_PROP_FILL_RULE                       = 0x0d4,
	CSS_PROP_TEXT_ANCHOR                     = 0x0d5,
	CSS_PROP_DOMINANT_BASELINE               = 0x0d6,
	CSS_PROP_ALIGNMENT_BASELINE              = 0x0d7,
	CSS_PROP_BASELINE_SOURCE                 = 0x0d8,
	CSS_PROP_TEXT_BOX_TRIM                   = 0x0d9,
	CSS_PROP_USER_SELECT                     = 0x0da,
	CSS_PROP_RESIZE                          = 0x0db,
	CSS_PROP_CARET_SHAPE                     = 0x0dc,
	CSS_PROP_FIELD_SIZING                    = 0x0dd,
	CSS_PROP_INPUT_SECURITY                  = 0x0de,
	CSS_PROP_APPEARANCE                      = 0x0df,
	CSS_PROP_IMAGE_RENDERING                 = 0x0e0,
	CSS_PROP_RUBY_ALIGN                      = 0x0e1,
	CSS_PROP_RUBY_OVERHANG                   = 0x0e2,
	CSS_PROP_RUBY_MERGE                      = 0x0e3,
	CSS_PROP_MARKER_SIDE                     = 0x0e4,
	CSS_PROP_MATH_STYLE                      = 0x0e5,
	CSS_PROP_MATH_SHIFT                      = 0x0e6,
	CSS_PROP_BOX_SHADOW                      = 0x0e7,
	CSS_PROP_BORDER_IMAGE                    = 0x0e8,

	/* CSS Logical Properties 1 (addlogical.py) */
	CSS_PROP_MARGIN_BLOCK_START              = 0x0e9,
	CSS_PROP_MARGIN_BLOCK_END                = 0x0ea,
	CSS_PROP_MARGIN_INLINE_START             = 0x0eb,
	CSS_PROP_MARGIN_INLINE_END               = 0x0ec,
	CSS_PROP_PADDING_BLOCK_START             = 0x0ed,
	CSS_PROP_PADDING_BLOCK_END               = 0x0ee,
	CSS_PROP_PADDING_INLINE_START            = 0x0ef,
	CSS_PROP_PADDING_INLINE_END              = 0x0f0,
	CSS_PROP_INSET_BLOCK_START               = 0x0f1,
	CSS_PROP_INSET_BLOCK_END                 = 0x0f2,
	CSS_PROP_INSET_INLINE_START              = 0x0f3,
	CSS_PROP_INSET_INLINE_END                = 0x0f4,
	CSS_PROP_BLOCK_SIZE                      = 0x0f5,
	CSS_PROP_INLINE_SIZE                     = 0x0f6,
	CSS_PROP_MIN_BLOCK_SIZE                  = 0x0f7,
	CSS_PROP_MIN_INLINE_SIZE                 = 0x0f8,
	CSS_PROP_MAX_BLOCK_SIZE                  = 0x0f9,
	CSS_PROP_MAX_INLINE_SIZE                 = 0x0fa,
	CSS_PROP_BORDER_BLOCK_START_WIDTH        = 0x0fb,
	CSS_PROP_BORDER_BLOCK_END_WIDTH          = 0x0fc,
	CSS_PROP_BORDER_INLINE_START_WIDTH       = 0x0fd,
	CSS_PROP_BORDER_INLINE_END_WIDTH         = 0x0fe,
	CSS_PROP_BORDER_BLOCK_START_STYLE        = 0x0ff,
	CSS_PROP_BORDER_BLOCK_END_STYLE          = 0x100,
	CSS_PROP_BORDER_INLINE_START_STYLE       = 0x101,
	CSS_PROP_BORDER_INLINE_END_STYLE         = 0x102,
	CSS_PROP_BORDER_BLOCK_START_COLOR        = 0x103,
	CSS_PROP_BORDER_BLOCK_END_COLOR          = 0x104,
	CSS_PROP_BORDER_INLINE_START_COLOR       = 0x105,
	CSS_PROP_BORDER_INLINE_END_COLOR         = 0x106,
	CSS_PROP_BORDER_START_START_RADIUS       = 0x107,
	CSS_PROP_BORDER_START_END_RADIUS         = 0x108,
	CSS_PROP_BORDER_END_START_RADIUS         = 0x109,
	CSS_PROP_BORDER_END_END_RADIUS           = 0x10a,

	/* CSS Scroll Snap 1, flow-relative (addscroll.py) */
	CSS_PROP_SCROLL_MARGIN_BLOCK_START       = 0x10b,
	CSS_PROP_SCROLL_MARGIN_BLOCK_END         = 0x10c,
	CSS_PROP_SCROLL_MARGIN_INLINE_START      = 0x10d,
	CSS_PROP_SCROLL_MARGIN_INLINE_END        = 0x10e,
	CSS_PROP_SCROLL_PADDING_BLOCK_START      = 0x10f,
	CSS_PROP_SCROLL_PADDING_BLOCK_END        = 0x110,
	CSS_PROP_SCROLL_PADDING_INLINE_START     = 0x111,
	CSS_PROP_SCROLL_PADDING_INLINE_END       = 0x112,

	/* CSS Scroll Snap 1 (addscroll.py) */
	CSS_PROP_SCROLL_MARGIN_TOP               = 0x113,
	CSS_PROP_SCROLL_MARGIN_RIGHT             = 0x114,
	CSS_PROP_SCROLL_MARGIN_BOTTOM            = 0x115,
	CSS_PROP_SCROLL_MARGIN_LEFT              = 0x116,
	CSS_PROP_SCROLL_PADDING_TOP              = 0x117,
	CSS_PROP_SCROLL_PADDING_RIGHT            = 0x118,
	CSS_PROP_SCROLL_PADDING_BOTTOM           = 0x119,
	CSS_PROP_SCROLL_PADDING_LEFT             = 0x11a,

	/* CSS Masking 1 (addmask.py) */
	CSS_PROP_MASK_IMAGES                     = 0x11b,
	CSS_PROP_MASK_MODE                       = 0x11c,
	CSS_PROP_MASK_REPEAT                     = 0x11d,
	CSS_PROP_MASK_POSITION                   = 0x11e,
	CSS_PROP_MASK_CLIP                       = 0x11f,
	CSS_PROP_MASK_ORIGIN                     = 0x120,
	CSS_PROP_MASK_SIZE                       = 0x121,
	CSS_PROP_MASK_COMPOSITE                  = 0x122,
	CSS_PROP_CLIP_PATH                       = 0x123,

	/* CSS Fonts 3/4 (addfonts.py) */
	CSS_PROP_FONT_SIZE_ADJUST                = 0x124,
	CSS_PROP_FONT_VARIANT_LIGATURES          = 0x125,
	CSS_PROP_FONT_VARIANT_NUMERIC            = 0x126,
	CSS_PROP_FONT_VARIANT_EAST_ASIAN         = 0x127,
	CSS_PROP_FONT_VARIANT_ALTERNATES         = 0x128,
	CSS_PROP_FONT_FEATURE_SETTINGS           = 0x129,
	CSS_PROP_FONT_VARIATION_SETTINGS         = 0x12a,
	CSS_PROP_FONT_LANGUAGE_OVERRIDE          = 0x12b,
	CSS_PROP_FONT_PALETTE                    = 0x12c,

	/* CSS UI 3/4, Text 3, Will Change, Containment, Images 3 (addmisc.py) */
	CSS_PROP_TEXT_OVERFLOW                   = 0x12d,
	CSS_PROP_OUTLINE_OFFSET                  = 0x12e,
	CSS_PROP_CARET_COLOR                     = 0x12f,
	CSS_PROP_WILL_CHANGE                     = 0x130,
	CSS_PROP_CONTAIN                         = 0x131,
	CSS_PROP_CONTENT_VISIBILITY              = 0x132,
	CSS_PROP_TAB_SIZE                        = 0x133,
	CSS_PROP_IMAGE_ORIENTATION               = 0x134,

	/* CSS Lists 3 counter-set (addmisc.py) */
	CSS_PROP_COUNTER_SET                     = 0x135,

	/* CSS Backgrounds 3 border-image longhands (addmisc.py) */
	CSS_PROP_BORDER_IMAGE_SOURCE             = 0x136,
	CSS_PROP_BORDER_IMAGE_SLICE              = 0x137,
	CSS_PROP_BORDER_IMAGE_WIDTH              = 0x138,
	CSS_PROP_BORDER_IMAGE_OUTSET             = 0x139,
	CSS_PROP_BORDER_IMAGE_REPEAT             = 0x13a,

	/* CSS Transitions 1 / Animations 1 timing longhands (addmisc.py) */
	CSS_PROP_TRANSITION_PROPERTY             = 0x13b,
	CSS_PROP_TRANSITION_TIMING_FUNCTION      = 0x13c,
	CSS_PROP_TRANSITION_DELAY                = 0x13d,
	CSS_PROP_ANIMATION_DURATION              = 0x13e,
	CSS_PROP_ANIMATION_TIMING_FUNCTION       = 0x13f,
	CSS_PROP_ANIMATION_DELAY                 = 0x140,

	/* CSS Transforms 2 individual properties (addmisc.py) */
	CSS_PROP_TRANSLATE                       = 0x141,
	CSS_PROP_SCALE                           = 0x142,
	CSS_PROP_ROTATE                          = 0x143,
	CSS_PROP_PERSPECTIVE                     = 0x144,
	CSS_PROP_PERSPECTIVE_ORIGIN              = 0x145,

	/* CSS Text Decoration 3 (addbatch3.py) */
	CSS_PROP_TEXT_UNDERLINE_POSITION         = 0x146,
	CSS_PROP_TEXT_EMPHASIS_STYLE             = 0x147,
	CSS_PROP_TEXT_EMPHASIS_COLOR             = 0x148,
	CSS_PROP_TEXT_EMPHASIS_POSITION          = 0x149,

	/* Pointer Events, Color Adjust 1, Scrollbars 1 (addbatch3.py) */
	CSS_PROP_TOUCH_ACTION                    = 0x14a,
	CSS_PROP_COLOR_SCHEME                    = 0x14b,
	CSS_PROP_SCROLLBAR_COLOR                 = 0x14c,

	/* Added by hosttools/addprops.py: parsed, not computed. */
	CSS_PROP_TEXT_JUSTIFY                    = 0x14d,

	CSS_N_PROPERTIES
};
/**
 * `transition-duration` -- CSS Transitions 1, section 2.3.  Computed here as
 * ONE number: the longest duration over the comma list, in milliseconds,
 * which is all the engine wants (it has no animator; the value times the
 * deferred `transitionend` event).  The `transition` shorthand feeds the
 * same slot, and feeds it the duration alone -- `transition: opacity 3s
 * linear 1s` computes a duration of 3s and a transition-delay of 1s, so
 * getComputedStyle() reads back what the sheet said.  A caller that wants
 * "when is it over" adds the delay itself.
 */
enum css_transition_duration_e {
	CSS_TRANSITION_DURATION_INHERIT		= 0x0,
	CSS_TRANSITION_DURATION_SET		= 0x1
};

/**
 * The internal `background-layers` property: the layers a comma-separated
 * `background` / `background-image` declares past the first. See
 * css_computed_bg_layer in computed.h.
 */
enum css_background_layers_e {
	CSS_BACKGROUND_LAYERS_INHERIT		= 0x0,
	CSS_BACKGROUND_LAYERS_NONE		= 0x1,
	CSS_BACKGROUND_LAYERS_SET		= 0x2
};

/**
 * `background-clip` -- CSS Backgrounds 3, section 3.6, plus the `text` value
 * from the (widely shipped) `-webkit-background-clip` extension.
 *
 * All four values are honoured by the ColibriOS port. `padding-box` and
 * `content-box` simply pull the background's clip rectangle in off the border
 * (and the padding); `text` cannot be done the way a compositing engine does
 * it, so the background layer is suppressed and its paint handed to the text
 * instead -- see html/gradient.h and the handling in html/redraw.c.
 */
enum css_background_clip_e {
	CSS_BACKGROUND_CLIP_INHERIT		= 0x0,
	CSS_BACKGROUND_CLIP_BORDER_BOX		= 0x1,
	CSS_BACKGROUND_CLIP_PADDING_BOX		= 0x2,
	CSS_BACKGROUND_CLIP_CONTENT_BOX		= 0x3,
	CSS_BACKGROUND_CLIP_TEXT		= 0x4
};

/**
 * `background-origin` -- the box the background POSITIONING area is measured
 * from, which is a different question from `background-clip`'s "what area is
 * painted". The two are set together by the single-<box> form of the
 * `background` shorthand and are otherwise independent: a border-box origin
 * with the default border-box clip moves the image out under the border
 * without changing what is painted, which is exactly what a sheet asking for
 * `background-position: 100% 100%` flush with the border corner wants.
 */
enum css_background_origin_e {
	CSS_BACKGROUND_ORIGIN_INHERIT		= 0x0,
	CSS_BACKGROUND_ORIGIN_BORDER_BOX	= 0x1,
	CSS_BACKGROUND_ORIGIN_PADDING_BOX	= 0x2,
	CSS_BACKGROUND_ORIGIN_CONTENT_BOX	= 0x3
};


enum css_line_clamp_e {
	CSS_LINE_CLAMP_INHERIT			= 0x0,
	CSS_LINE_CLAMP_NONE			= 0x1,
	CSS_LINE_CLAMP_SET			= 0x2
};

/**
 * `scroll-snap-type` -- CSS Scroll Snap 1, section 6.1.  The axis and the
 * strictness are separate computed values, as the spec has them, but travel
 * together in one declaration.
 */
/* CSS Fonts 3/4 */
enum css_font_size_adjust_e {
	CSS_FONT_SIZE_ADJUST_INHERIT		= 0x0,
	CSS_FONT_SIZE_ADJUST_NONE		= 0x1,
	CSS_FONT_SIZE_ADJUST_SET		= 0x2
};

enum css_font_size_adjust_metric_e {
	CSS_FONT_SIZE_ADJUST_EX_HEIGHT		= 0x0,
	CSS_FONT_SIZE_ADJUST_CAP_HEIGHT		= 0x1,
	CSS_FONT_SIZE_ADJUST_CH_WIDTH		= 0x2,
	CSS_FONT_SIZE_ADJUST_IC_WIDTH		= 0x3,
	CSS_FONT_SIZE_ADJUST_IC_HEIGHT		= 0x4
};

/* Bit sets: a value is the OR of one choice per group. */
enum css_font_variant_ligatures_e {
	CSS_FONT_VARIANT_LIGATURES_NORMAL		= 0x000,
	CSS_FONT_VARIANT_LIGATURES_COMMON		= 0x001,
	CSS_FONT_VARIANT_LIGATURES_NO_COMMON		= 0x002,
	CSS_FONT_VARIANT_LIGATURES_DISCRETIONARY	= 0x004,
	CSS_FONT_VARIANT_LIGATURES_NO_DISCRETIONARY	= 0x008,
	CSS_FONT_VARIANT_LIGATURES_HISTORICAL		= 0x010,
	CSS_FONT_VARIANT_LIGATURES_NO_HISTORICAL	= 0x020,
	CSS_FONT_VARIANT_LIGATURES_CONTEXTUAL		= 0x040,
	CSS_FONT_VARIANT_LIGATURES_NO_CONTEXTUAL	= 0x080,
	CSS_FONT_VARIANT_LIGATURES_NONE			= 0x100
};

enum css_font_variant_numeric_e {
	CSS_FONT_VARIANT_NUMERIC_NORMAL		= 0x00,
	CSS_FONT_VARIANT_NUMERIC_LINING		= 0x01,
	CSS_FONT_VARIANT_NUMERIC_OLDSTYLE	= 0x02,
	CSS_FONT_VARIANT_NUMERIC_PROPORTIONAL	= 0x04,
	CSS_FONT_VARIANT_NUMERIC_TABULAR	= 0x08,
	CSS_FONT_VARIANT_NUMERIC_DIAGONAL	= 0x10,
	CSS_FONT_VARIANT_NUMERIC_STACKED	= 0x20,
	CSS_FONT_VARIANT_NUMERIC_ORDINAL	= 0x40,
	CSS_FONT_VARIANT_NUMERIC_SLASHED_ZERO	= 0x80
};

/* The variant is a 3-bit field (bits 0-2), width a 2-bit field (3-4). */
enum css_font_variant_east_asian_e {
	CSS_FONT_VARIANT_EAST_ASIAN_NORMAL		= 0x00,
	CSS_FONT_VARIANT_EAST_ASIAN_JIS78		= 0x01,
	CSS_FONT_VARIANT_EAST_ASIAN_JIS83		= 0x02,
	CSS_FONT_VARIANT_EAST_ASIAN_JIS90		= 0x03,
	CSS_FONT_VARIANT_EAST_ASIAN_JIS04		= 0x04,
	CSS_FONT_VARIANT_EAST_ASIAN_SIMPLIFIED		= 0x05,
	CSS_FONT_VARIANT_EAST_ASIAN_TRADITIONAL		= 0x06,
	CSS_FONT_VARIANT_EAST_ASIAN_FULL_WIDTH		= 0x08,
	CSS_FONT_VARIANT_EAST_ASIAN_PROPORTIONAL_WIDTH	= 0x10,
	CSS_FONT_VARIANT_EAST_ASIAN_RUBY		= 0x20
};

enum css_font_alternate_e {
	CSS_FONT_ALTERNATE_STYLISTIC		= 0x0,
	CSS_FONT_ALTERNATE_STYLESET		= 0x1,
	CSS_FONT_ALTERNATE_CHARACTER_VARIANT	= 0x2,
	CSS_FONT_ALTERNATE_SWASH		= 0x3,
	CSS_FONT_ALTERNATE_ORNAMENTS		= 0x4,
	CSS_FONT_ALTERNATE_ANNOTATION		= 0x5
};

enum css_font_palette_e {
	CSS_FONT_PALETTE_NORMAL			= 0x0,
	CSS_FONT_PALETTE_LIGHT			= 0x1,
	CSS_FONT_PALETTE_DARK			= 0x2,
	CSS_FONT_PALETTE_NAMED			= 0x3
};

/* CSS Masking 1 */
enum css_mask_mode_e {
	CSS_MASK_MODE_MATCH_SOURCE		= 0x0,
	CSS_MASK_MODE_ALPHA			= 0x1,
	CSS_MASK_MODE_LUMINANCE			= 0x2
};

enum css_mask_composite_e {
	CSS_MASK_COMPOSITE_ADD			= 0x0,
	CSS_MASK_COMPOSITE_SUBTRACT		= 0x1,
	CSS_MASK_COMPOSITE_INTERSECT		= 0x2,
	CSS_MASK_COMPOSITE_EXCLUDE		= 0x3
};

/* <geometry-box>, for mask-clip, mask-origin and clip-path */
enum css_mask_box_e {
	CSS_MASK_BOX_CONTENT			= 0x0,
	CSS_MASK_BOX_PADDING			= 0x1,
	CSS_MASK_BOX_BORDER			= 0x2,
	CSS_MASK_BOX_MARGIN			= 0x3,
	CSS_MASK_BOX_FILL			= 0x4,
	CSS_MASK_BOX_STROKE			= 0x5,
	CSS_MASK_BOX_VIEW			= 0x6,
	CSS_MASK_BOX_NO_CLIP			= 0x7,
	CSS_MASK_BOX_NONE			= 0xff
};

enum css_clip_path_e {
	CSS_CLIP_PATH_INHERIT			= 0x0,
	CSS_CLIP_PATH_NONE			= 0x1,
	CSS_CLIP_PATH_URI			= 0x2,
	CSS_CLIP_PATH_INSET			= 0x3,
	CSS_CLIP_PATH_CIRCLE			= 0x4,
	CSS_CLIP_PATH_ELLIPSE			= 0x5,
	CSS_CLIP_PATH_POLYGON			= 0x6,
	CSS_CLIP_PATH_PATH			= 0x7,
	CSS_CLIP_PATH_BOX			= 0x8
};

enum css_clip_radius_e {
	CSS_CLIP_RADIUS_CLOSEST_SIDE		= 0x0,
	CSS_CLIP_RADIUS_FARTHEST_SIDE		= 0x1,
	CSS_CLIP_RADIUS_LENGTH			= 0x2
};

enum css_clip_fill_e {
	CSS_CLIP_FILL_NONZERO			= 0x0,
	CSS_CLIP_FILL_EVENODD			= 0x1
};

enum css_scroll_margin_e {
	CSS_SCROLL_MARGIN_INHERIT		= 0x0,
	CSS_SCROLL_MARGIN_SET			= 0x1
};

enum css_scroll_padding_e {
	CSS_SCROLL_PADDING_INHERIT		= 0x0,
	CSS_SCROLL_PADDING_SET			= 0x1,
	CSS_SCROLL_PADDING_AUTO			= 0x2
};

enum css_scroll_snap_type_e {
	CSS_SCROLL_SNAP_TYPE_INHERIT		= 0x0,
	CSS_SCROLL_SNAP_TYPE_NONE		= 0x1,
	CSS_SCROLL_SNAP_TYPE_X			= 0x2,
	CSS_SCROLL_SNAP_TYPE_Y			= 0x3,
	CSS_SCROLL_SNAP_TYPE_BLOCK		= 0x4,
	CSS_SCROLL_SNAP_TYPE_INLINE		= 0x5,
	CSS_SCROLL_SNAP_TYPE_BOTH		= 0x6
};

enum css_scroll_snap_strictness_e {
	CSS_SCROLL_SNAP_STRICTNESS_INHERIT	= 0x0,
	CSS_SCROLL_SNAP_STRICTNESS_PROXIMITY	= 0x1,
	CSS_SCROLL_SNAP_STRICTNESS_MANDATORY	= 0x2
};

/**
 * `scroll-snap-align` -- CSS Scroll Snap 1, section 4.1.  One value sets
 * both axes; two set block then inline.
 */
enum css_scroll_snap_align_e {
	CSS_SCROLL_SNAP_ALIGN_INHERIT		= 0x0,
	CSS_SCROLL_SNAP_ALIGN_NONE		= 0x1,
	CSS_SCROLL_SNAP_ALIGN_START		= 0x2,
	CSS_SCROLL_SNAP_ALIGN_END		= 0x3,
	CSS_SCROLL_SNAP_ALIGN_CENTER		= 0x4
};

/* justify-items: the inline-axis counterpart of align-items. `normal`
 * behaves as `stretch` for grid items, which is why it is the initial
 * value rather than STRETCH itself. */
enum css_justify_items_e {
	CSS_JUSTIFY_ITEMS_INHERIT		= 0x0,
	CSS_JUSTIFY_ITEMS_NORMAL		= 0x1,
	CSS_JUSTIFY_ITEMS_STRETCH		= 0x2,
	CSS_JUSTIFY_ITEMS_CENTER		= 0x3,
	CSS_JUSTIFY_ITEMS_START			= 0x4,
	CSS_JUSTIFY_ITEMS_END			= 0x5,
	CSS_JUSTIFY_ITEMS_FLEX_START		= 0x6,
	CSS_JUSTIFY_ITEMS_FLEX_END		= 0x7,
	CSS_JUSTIFY_ITEMS_BASELINE		= 0x8,
	CSS_JUSTIFY_ITEMS_LAST_BASELINE		= 0x9,
	CSS_JUSTIFY_ITEMS_SELF_START		= 0xa,
	CSS_JUSTIFY_ITEMS_SELF_END		= 0xb,
	CSS_JUSTIFY_ITEMS_LEFT			= 0xc,
	CSS_JUSTIFY_ITEMS_RIGHT			= 0xd,
	CSS_JUSTIFY_ITEMS_LEGACY		= 0xe,
	CSS_JUSTIFY_ITEMS_LEGACY_LEFT		= 0xf,
	CSS_JUSTIFY_ITEMS_LEGACY_RIGHT		= 0x10,
	CSS_JUSTIFY_ITEMS_LEGACY_CENTER		= 0x11
};

/* justify-self: the per-item override of the container's justify-items.
 * `auto` -- the initial value -- defers to it. */
enum css_justify_self_e {
	CSS_JUSTIFY_SELF_INHERIT		= 0x0,
	CSS_JUSTIFY_SELF_AUTO			= 0x1,
	CSS_JUSTIFY_SELF_NORMAL			= 0x2,
	CSS_JUSTIFY_SELF_STRETCH		= 0x3,
	CSS_JUSTIFY_SELF_CENTER			= 0x4,
	CSS_JUSTIFY_SELF_START			= 0x5,
	CSS_JUSTIFY_SELF_END			= 0x6,
	CSS_JUSTIFY_SELF_FLEX_START		= 0x7,
	CSS_JUSTIFY_SELF_FLEX_END		= 0x8,
	CSS_JUSTIFY_SELF_BASELINE		= 0x9,
	CSS_JUSTIFY_SELF_LAST_BASELINE		= 0xa,
	CSS_JUSTIFY_SELF_SELF_START		= 0xb,
	CSS_JUSTIFY_SELF_SELF_END		= 0xc,
	CSS_JUSTIFY_SELF_LEFT			= 0xd,
	CSS_JUSTIFY_SELF_RIGHT			= 0xe
};

enum css_aspect_ratio_e {
	CSS_ASPECT_RATIO_INHERIT		= 0x0,
	CSS_ASPECT_RATIO_AUTO			= 0x1,
	CSS_ASPECT_RATIO_SET			= 0x2
};

/**
 * `pointer-events`. The SVG-only values (visiblePainted and friends) are
 * parsed so a declaration using them is not dropped, and all behave as
 * `auto` -- NetSurf hit-tests boxes, not painted geometry.
 */
enum css_pointer_events_e {
	CSS_POINTER_EVENTS_INHERIT		= 0x0,
	CSS_POINTER_EVENTS_AUTO			= 0x1,
	CSS_POINTER_EVENTS_NONE			= 0x2
};

/**
 * Separable blend modes, shared by `mix-blend-mode` and
 * `background-blend-mode`. The non-separable modes (hue, saturation, color,
 * luminosity) parse but compute to NORMAL: they need a full HSL round trip
 * per pixel, which the compositor does not implement.
 */
enum css_blend_mode_e {
	CSS_BLEND_MODE_INHERIT			= 0x0,
	CSS_BLEND_MODE_NORMAL			= 0x1,
	CSS_BLEND_MODE_MULTIPLY			= 0x2,
	CSS_BLEND_MODE_SCREEN			= 0x3,
	CSS_BLEND_MODE_OVERLAY			= 0x4,
	CSS_BLEND_MODE_DARKEN			= 0x5,
	CSS_BLEND_MODE_LIGHTEN			= 0x6,
	CSS_BLEND_MODE_COLOR_DODGE		= 0x7,
	CSS_BLEND_MODE_COLOR_BURN		= 0x8,
	CSS_BLEND_MODE_HARD_LIGHT		= 0x9,
	CSS_BLEND_MODE_SOFT_LIGHT		= 0xa,
	CSS_BLEND_MODE_DIFFERENCE		= 0xb,
	CSS_BLEND_MODE_EXCLUSION		= 0xc
};

enum css_isolation_e {
	CSS_ISOLATION_INHERIT			= 0x0,
	CSS_ISOLATION_AUTO			= 0x1,
	CSS_ISOLATION_ISOLATE			= 0x2
};

/* CSS Box Alignment 3.
 *
 * An alignment value is a position, optionally qualified by `safe`. `unsafe`
 * is not recorded: it asks for the behaviour that already happens when
 * nothing is said, so mapping it onto the bare position loses nothing.
 * `safe` does change what happens -- an item that would overflow is aligned
 * to the start edge instead -- so it rides in the top bits of the same byte.
 *
 * `first baseline` is `baseline`; the spec makes them synonyms.
 */
#define CSS_ALIGN_POSITION_MASK			0x3f
#define CSS_ALIGN_SAFE				0x40

enum css_align_content_e {
	CSS_ALIGN_CONTENT_INHERIT		= 0x0,
	CSS_ALIGN_CONTENT_STRETCH		= 0x1,
	CSS_ALIGN_CONTENT_FLEX_START		= 0x2,
	CSS_ALIGN_CONTENT_FLEX_END		= 0x3,
	CSS_ALIGN_CONTENT_CENTER		= 0x4,
	CSS_ALIGN_CONTENT_SPACE_BETWEEN		= 0x5,
	CSS_ALIGN_CONTENT_SPACE_AROUND		= 0x6,
	CSS_ALIGN_CONTENT_SPACE_EVENLY		= 0x7,
	CSS_ALIGN_CONTENT_NORMAL		= 0x8,
	CSS_ALIGN_CONTENT_BASELINE		= 0x9,
	CSS_ALIGN_CONTENT_LAST_BASELINE		= 0xa
};

enum css_align_items_e {
	CSS_ALIGN_ITEMS_INHERIT			= 0x0,
	CSS_ALIGN_ITEMS_STRETCH			= 0x1,
	CSS_ALIGN_ITEMS_FLEX_START		= 0x2,
	CSS_ALIGN_ITEMS_FLEX_END		= 0x3,
	CSS_ALIGN_ITEMS_CENTER			= 0x4,
	CSS_ALIGN_ITEMS_BASELINE		= 0x5,
	CSS_ALIGN_ITEMS_NORMAL			= 0x7,
	CSS_ALIGN_ITEMS_LAST_BASELINE		= 0x8,
	CSS_ALIGN_ITEMS_SELF_START		= 0x9,
	CSS_ALIGN_ITEMS_SELF_END		= 0xa
};

enum css_align_self_e {
	CSS_ALIGN_SELF_INHERIT			= CSS_ALIGN_ITEMS_INHERIT,
	CSS_ALIGN_SELF_STRETCH			= CSS_ALIGN_ITEMS_STRETCH,
	CSS_ALIGN_SELF_FLEX_START		= CSS_ALIGN_ITEMS_FLEX_START,
	CSS_ALIGN_SELF_FLEX_END			= CSS_ALIGN_ITEMS_FLEX_END,
	CSS_ALIGN_SELF_CENTER			= CSS_ALIGN_ITEMS_CENTER,
	CSS_ALIGN_SELF_BASELINE			= CSS_ALIGN_ITEMS_BASELINE,
	CSS_ALIGN_SELF_AUTO			= 0x6,
	CSS_ALIGN_SELF_NORMAL			= CSS_ALIGN_ITEMS_NORMAL,
	CSS_ALIGN_SELF_LAST_BASELINE		= CSS_ALIGN_ITEMS_LAST_BASELINE,
	CSS_ALIGN_SELF_SELF_START		= CSS_ALIGN_ITEMS_SELF_START,
	CSS_ALIGN_SELF_SELF_END			= CSS_ALIGN_ITEMS_SELF_END
};

enum css_background_attachment_e {
	CSS_BACKGROUND_ATTACHMENT_INHERIT	= 0x0,
	CSS_BACKGROUND_ATTACHMENT_FIXED		= 0x1,
	CSS_BACKGROUND_ATTACHMENT_SCROLL	= 0x2
};

enum css_background_color_e {
	CSS_BACKGROUND_COLOR_INHERIT		= 0x0,
	CSS_BACKGROUND_COLOR_COLOR		= 0x1,
	CSS_BACKGROUND_COLOR_CURRENT_COLOR	= 0x2
};

enum css_background_image_e {
	CSS_BACKGROUND_IMAGE_INHERIT		= 0x0,
	/* Consult pointer in struct to determine which */
	CSS_BACKGROUND_IMAGE_NONE		= 0x1,
	CSS_BACKGROUND_IMAGE_IMAGE		= 0x1
};

enum css_transform_e {
	CSS_TRANSFORM_INHERIT			= 0x0,
	CSS_TRANSFORM_NONE			= 0x1,
	CSS_TRANSFORM_SET			= 0x2
};

enum css_mask_image_e {
	CSS_MASK_IMAGE_INHERIT			= 0x0,
	/* Consult pointer in struct to determine which */
	CSS_MASK_IMAGE_NONE			= 0x1,
	CSS_MASK_IMAGE_IMAGE			= 0x1
};

enum css_background_position_e {
	CSS_BACKGROUND_POSITION_INHERIT		= 0x0,
	CSS_BACKGROUND_POSITION_SET		= 0x1
};

enum css_transform_origin_e {
	CSS_TRANSFORM_ORIGIN_INHERIT		= 0x0,
	CSS_TRANSFORM_ORIGIN_SET		= 0x1
};

enum css_object_position_e {
	CSS_OBJECT_POSITION_INHERIT		= 0x0,
	CSS_OBJECT_POSITION_SET			= 0x1
};

enum css_background_size_e {
	CSS_BACKGROUND_SIZE_INHERIT		= 0x0,
	CSS_BACKGROUND_SIZE_AUTO		= 0x1,
	CSS_BACKGROUND_SIZE_COVER		= 0x2,
	CSS_BACKGROUND_SIZE_CONTAIN		= 0x3,
	/* Explicit dimensions; lengths from the getter's out-params.
	 * A negative length means that component is `auto`. */
	CSS_BACKGROUND_SIZE_DIMS		= 0x4
};

/**
 * `word-break` -- CSS Text 3, section 5.1, and `line-break` -- section 5.2.
 *
 * Only the keywords that change where a line may break in a Latin-script
 * run are acted on by the layout: BREAK_ALL and ANYWHERE. The CJK-only
 * distinctions (KEEP_ALL, and LOOSE/NORMAL/STRICT) are stored so that the
 * cascade and getComputedStyle are truthful, and behave as `normal` -- the
 * breaker has no CJK line-breaking tables, and inventing an answer would be
 * worse than declining to have one.
 */
enum css_word_break_e {
	CSS_WORD_BREAK_INHERIT			= 0x0,
	CSS_WORD_BREAK_NORMAL			= 0x1,
	CSS_WORD_BREAK_KEEP_ALL			= 0x2,
	CSS_WORD_BREAK_BREAK_ALL		= 0x3,
	CSS_WORD_BREAK_BREAK_WORD		= 0x4,
	CSS_WORD_BREAK_MANUAL			= 0x5,
	CSS_WORD_BREAK_AUTO_PHRASE		= 0x6
};

enum css_appearance_e {
	CSS_APPEARANCE_INHERIT			= 0x00,
	CSS_APPEARANCE_NONE			= 0x01,
	CSS_APPEARANCE_AUTO			= 0x02,
	CSS_APPEARANCE_BASE			= 0x03,
	CSS_APPEARANCE_TEXTFIELD		= 0x04,
	CSS_APPEARANCE_MENULIST_BUTTON		= 0x05,
	CSS_APPEARANCE_SEARCHFIELD		= 0x06,
	CSS_APPEARANCE_TEXTAREA			= 0x07,
	CSS_APPEARANCE_PUSH_BUTTON		= 0x08,
	CSS_APPEARANCE_SLIDER_HORIZONTAL	= 0x09,
	CSS_APPEARANCE_CHECKBOX			= 0x0a,
	CSS_APPEARANCE_RADIO			= 0x0b,
	CSS_APPEARANCE_SQUARE_BUTTON		= 0x0c,
	CSS_APPEARANCE_MENULIST			= 0x0d,
	CSS_APPEARANCE_LISTBOX			= 0x0e,
	CSS_APPEARANCE_METER			= 0x0f,
	CSS_APPEARANCE_PROGRESS_BAR		= 0x10,
	CSS_APPEARANCE_BUTTON			= 0x11
};

enum css_scrollbar_width_e {
	CSS_SCROLLBAR_WIDTH_INHERIT		= 0x0,
	CSS_SCROLLBAR_WIDTH_AUTO		= 0x1,
	CSS_SCROLLBAR_WIDTH_THIN		= 0x2,
	CSS_SCROLLBAR_WIDTH_NONE		= 0x3
};

enum css_line_break_e {
	CSS_LINE_BREAK_INHERIT			= 0x0,
	CSS_LINE_BREAK_AUTO			= 0x1,
	CSS_LINE_BREAK_LOOSE			= 0x2,
	CSS_LINE_BREAK_NORMAL			= 0x3,
	CSS_LINE_BREAK_STRICT			= 0x4,
	CSS_LINE_BREAK_ANYWHERE			= 0x5
};

enum css_object_fit_e {
	CSS_OBJECT_FIT_INHERIT			= 0x0,
	CSS_OBJECT_FIT_FILL			= 0x1,
	CSS_OBJECT_FIT_CONTAIN			= 0x2,
	CSS_OBJECT_FIT_COVER			= 0x3,
	CSS_OBJECT_FIT_NONE			= 0x4,
	CSS_OBJECT_FIT_SCALE_DOWN		= 0x5
};

enum css_background_repeat_e {
	CSS_BACKGROUND_REPEAT_INHERIT		= 0x0,
	CSS_BACKGROUND_REPEAT_REPEAT_X		= 0x1,
	CSS_BACKGROUND_REPEAT_REPEAT_Y		= 0x2,
	CSS_BACKGROUND_REPEAT_REPEAT		= 0x3,
	CSS_BACKGROUND_REPEAT_NO_REPEAT		= 0x4,
	/* Two-value form with space or round on an axis:
	 * 0x8 | horizontal << 2 | vertical, each a css_bg_repeat_axis_e.
	 * css_background_repeat_axes() reads either form. */
	CSS_BACKGROUND_REPEAT_AXES		= 0x8
};
enum css_bg_repeat_axis_e {
	CSS_BG_REPEAT_AXIS_REPEAT		= 0x0,
	CSS_BG_REPEAT_AXIS_NO_REPEAT		= 0x1,
	CSS_BG_REPEAT_AXIS_SPACE		= 0x2,
	CSS_BG_REPEAT_AXIS_ROUND		= 0x3
};

enum css_border_collapse_e {
	CSS_BORDER_COLLAPSE_INHERIT		= 0x0,
	CSS_BORDER_COLLAPSE_SEPARATE		= 0x1,
	CSS_BORDER_COLLAPSE_COLLAPSE		= 0x2
};

enum css_border_spacing_e {
	CSS_BORDER_SPACING_INHERIT		= 0x0,
	CSS_BORDER_SPACING_SET			= 0x1
};

/* Each corner carries a horizontal and a vertical radius (the `/` form of the
 * border-radius shorthand); both may be percentages, resolved by the client
 * against the border box's width and height respectively. */
enum css_border_top_left_radius_e {
	CSS_BORDER_TOP_LEFT_RADIUS_INHERIT	= 0x0,
	CSS_BORDER_TOP_LEFT_RADIUS_SET		= 0x1
};

enum css_border_top_right_radius_e {
	CSS_BORDER_TOP_RIGHT_RADIUS_INHERIT	= 0x0,
	CSS_BORDER_TOP_RIGHT_RADIUS_SET		= 0x1
};

enum css_border_bottom_right_radius_e {
	CSS_BORDER_BOTTOM_RIGHT_RADIUS_INHERIT	= 0x0,
	CSS_BORDER_BOTTOM_RIGHT_RADIUS_SET	= 0x1
};

enum css_border_bottom_left_radius_e {
	CSS_BORDER_BOTTOM_LEFT_RADIUS_INHERIT	= 0x0,
	CSS_BORDER_BOTTOM_LEFT_RADIUS_SET	= 0x1
};

enum css_border_color_e {
	CSS_BORDER_COLOR_INHERIT		= CSS_BACKGROUND_COLOR_INHERIT,
	CSS_BORDER_COLOR_COLOR			= CSS_BACKGROUND_COLOR_COLOR,
	CSS_BORDER_COLOR_CURRENT_COLOR		= CSS_BACKGROUND_COLOR_CURRENT_COLOR
};

enum css_border_style_e {
	CSS_BORDER_STYLE_INHERIT		= 0x0,
	CSS_BORDER_STYLE_NONE			= 0x1,
	CSS_BORDER_STYLE_HIDDEN			= 0x2,
	CSS_BORDER_STYLE_DOTTED			= 0x3,
	CSS_BORDER_STYLE_DASHED			= 0x4,
	CSS_BORDER_STYLE_SOLID			= 0x5,
	CSS_BORDER_STYLE_DOUBLE			= 0x6,
	CSS_BORDER_STYLE_GROOVE			= 0x7,
	CSS_BORDER_STYLE_RIDGE			= 0x8,
	CSS_BORDER_STYLE_INSET			= 0x9,
	CSS_BORDER_STYLE_OUTSET			= 0xa
};

enum css_border_width_e {
	CSS_BORDER_WIDTH_INHERIT		= 0x0,
	CSS_BORDER_WIDTH_THIN			= 0x1,
	CSS_BORDER_WIDTH_MEDIUM			= 0x2,
	CSS_BORDER_WIDTH_THICK			= 0x3,
	CSS_BORDER_WIDTH_WIDTH			= 0x4
};

enum css_bottom_e {
	CSS_BOTTOM_INHERIT			= 0x0,
	CSS_BOTTOM_SET				= 0x1,
	CSS_BOTTOM_AUTO				= 0x2
};

enum css_box_sizing_e {
	CSS_BOX_SIZING_INHERIT			= 0x0,
	CSS_BOX_SIZING_CONTENT_BOX		= 0x1,
	CSS_BOX_SIZING_BORDER_BOX		= 0x2
};

enum css_break_after_e {
	CSS_BREAK_AFTER_INHERIT			= 0x0,
	CSS_BREAK_AFTER_AUTO			= 0x1,
	CSS_BREAK_AFTER_AVOID			= 0x2,
	CSS_BREAK_AFTER_ALWAYS			= 0x3,
	CSS_BREAK_AFTER_LEFT			= 0x4,
	CSS_BREAK_AFTER_RIGHT			= 0x5,
	CSS_BREAK_AFTER_PAGE			= 0x6,
	CSS_BREAK_AFTER_COLUMN			= 0x7,
	CSS_BREAK_AFTER_AVOID_PAGE		= 0x8,
	CSS_BREAK_AFTER_AVOID_COLUMN		= 0x9,
	CSS_BREAK_AFTER_RECTO			= 0xa,
	CSS_BREAK_AFTER_VERSO			= 0xb,
	CSS_BREAK_AFTER_REGION			= 0xc,
	CSS_BREAK_AFTER_AVOID_REGION		= 0xd
};

enum css_break_before_e {
	CSS_BREAK_BEFORE_INHERIT		= CSS_BREAK_AFTER_INHERIT,
	CSS_BREAK_BEFORE_AUTO			= CSS_BREAK_AFTER_AUTO,
	CSS_BREAK_BEFORE_AVOID			= CSS_BREAK_AFTER_AVOID,
	CSS_BREAK_BEFORE_ALWAYS			= CSS_BREAK_AFTER_ALWAYS,
	CSS_BREAK_BEFORE_LEFT			= CSS_BREAK_AFTER_LEFT,
	CSS_BREAK_BEFORE_RIGHT			= CSS_BREAK_AFTER_RIGHT,
	CSS_BREAK_BEFORE_PAGE			= CSS_BREAK_AFTER_PAGE,
	CSS_BREAK_BEFORE_COLUMN			= CSS_BREAK_AFTER_COLUMN,
	CSS_BREAK_BEFORE_AVOID_PAGE		= CSS_BREAK_AFTER_AVOID_PAGE,
	CSS_BREAK_BEFORE_AVOID_COLUMN		= CSS_BREAK_AFTER_AVOID_COLUMN,
	CSS_BREAK_BEFORE_RECTO			= CSS_BREAK_AFTER_RECTO,
	CSS_BREAK_BEFORE_VERSO			= CSS_BREAK_AFTER_VERSO,
	CSS_BREAK_BEFORE_REGION			= CSS_BREAK_AFTER_REGION,
	CSS_BREAK_BEFORE_AVOID_REGION		= CSS_BREAK_AFTER_AVOID_REGION
};

enum css_break_inside_e {
	CSS_BREAK_INSIDE_INHERIT		= CSS_BREAK_AFTER_INHERIT,
	CSS_BREAK_INSIDE_AUTO			= CSS_BREAK_AFTER_AUTO,
	CSS_BREAK_INSIDE_AVOID			= CSS_BREAK_AFTER_AVOID,
	CSS_BREAK_INSIDE_AVOID_PAGE		= CSS_BREAK_AFTER_AVOID_PAGE,
	CSS_BREAK_INSIDE_AVOID_COLUMN		= CSS_BREAK_AFTER_AVOID_COLUMN,
	CSS_BREAK_INSIDE_AVOID_REGION		= CSS_BREAK_AFTER_AVOID_REGION
};

enum css_caption_side_e {
	CSS_CAPTION_SIDE_INHERIT		= 0x0,
	CSS_CAPTION_SIDE_TOP			= 0x1,
	CSS_CAPTION_SIDE_BOTTOM			= 0x2
};

enum css_clear_e {
	CSS_CLEAR_INHERIT			= 0x0,
	CSS_CLEAR_NONE				= 0x1,
	CSS_CLEAR_LEFT				= 0x2,
	CSS_CLEAR_RIGHT				= 0x3,
	CSS_CLEAR_BOTH				= 0x4
};

enum css_clip_e {
	CSS_CLIP_INHERIT			= 0x0,
	CSS_CLIP_AUTO				= 0x1,
	CSS_CLIP_RECT				= 0x2
};

enum css_color_e {
	CSS_COLOR_INHERIT			= 0x0,
	CSS_COLOR_COLOR				= 0x1
};

enum css_column_count_e {
	CSS_COLUMN_COUNT_INHERIT		= 0x0,
	CSS_COLUMN_COUNT_AUTO			= 0x1,
	CSS_COLUMN_COUNT_SET			= 0x2
};

enum css_column_fill_e {
	CSS_COLUMN_FILL_INHERIT			= 0x0,
	CSS_COLUMN_FILL_BALANCE			= 0x1,
	CSS_COLUMN_FILL_AUTO			= 0x2
};

enum css_column_gap_e {
	CSS_COLUMN_GAP_INHERIT			= 0x0,
	CSS_COLUMN_GAP_SET			= 0x1,
	CSS_COLUMN_GAP_NORMAL			= 0x2
};

enum css_row_gap_e {
	CSS_ROW_GAP_INHERIT			= CSS_COLUMN_GAP_INHERIT,
	CSS_ROW_GAP_SET				= CSS_COLUMN_GAP_SET,
	CSS_ROW_GAP_NORMAL			= CSS_COLUMN_GAP_NORMAL
};

enum css_column_rule_color_e {
	CSS_COLUMN_RULE_COLOR_INHERIT		= CSS_BACKGROUND_COLOR_INHERIT,
	CSS_COLUMN_RULE_COLOR_COLOR		= CSS_BACKGROUND_COLOR_COLOR,
	CSS_COLUMN_RULE_COLOR_CURRENT_COLOR	= CSS_BACKGROUND_COLOR_CURRENT_COLOR
};

enum css_column_rule_style_e {
	CSS_COLUMN_RULE_STYLE_INHERIT		= CSS_BORDER_STYLE_INHERIT,
	CSS_COLUMN_RULE_STYLE_NONE		= CSS_BORDER_STYLE_NONE,
	CSS_COLUMN_RULE_STYLE_HIDDEN		= CSS_BORDER_STYLE_HIDDEN,
	CSS_COLUMN_RULE_STYLE_DOTTED		= CSS_BORDER_STYLE_DOTTED,
	CSS_COLUMN_RULE_STYLE_DASHED		= CSS_BORDER_STYLE_DASHED,
	CSS_COLUMN_RULE_STYLE_SOLID		= CSS_BORDER_STYLE_SOLID,
	CSS_COLUMN_RULE_STYLE_DOUBLE		= CSS_BORDER_STYLE_DOUBLE,
	CSS_COLUMN_RULE_STYLE_GROOVE		= CSS_BORDER_STYLE_GROOVE,
	CSS_COLUMN_RULE_STYLE_RIDGE		= CSS_BORDER_STYLE_RIDGE,
	CSS_COLUMN_RULE_STYLE_INSET		= CSS_BORDER_STYLE_INSET,
	CSS_COLUMN_RULE_STYLE_OUTSET		= CSS_BORDER_STYLE_OUTSET
};

enum css_column_rule_width_e {
	CSS_COLUMN_RULE_WIDTH_INHERIT		= CSS_BORDER_WIDTH_INHERIT,
	CSS_COLUMN_RULE_WIDTH_THIN		= CSS_BORDER_WIDTH_THIN,
	CSS_COLUMN_RULE_WIDTH_MEDIUM		= CSS_BORDER_WIDTH_MEDIUM,
	CSS_COLUMN_RULE_WIDTH_THICK		= CSS_BORDER_WIDTH_THICK,
	CSS_COLUMN_RULE_WIDTH_WIDTH		= CSS_BORDER_WIDTH_WIDTH
};

enum css_column_span_e {
	CSS_COLUMN_SPAN_INHERIT			= 0x0,
	CSS_COLUMN_SPAN_NONE			= 0x1,
	CSS_COLUMN_SPAN_ALL			= 0x2
};

enum css_column_width_e {
	CSS_COLUMN_WIDTH_INHERIT		= 0x0,
	CSS_COLUMN_WIDTH_SET			= 0x1,
	CSS_COLUMN_WIDTH_AUTO			= 0x2
};

enum css_content_e {
	CSS_CONTENT_INHERIT			= 0x0,
	CSS_CONTENT_NONE			= 0x1,
	CSS_CONTENT_NORMAL			= 0x2,
	CSS_CONTENT_SET				= 0x3
};

enum css_counter_increment_e {
	CSS_COUNTER_INCREMENT_INHERIT		= 0x0,
	/* Consult pointer in struct to determine which */
	CSS_COUNTER_INCREMENT_NAMED		= 0x1,
	CSS_COUNTER_INCREMENT_NONE		= 0x1
};

enum css_counter_reset_e {
	CSS_COUNTER_RESET_INHERIT		= 0x0,
	/* Consult pointer in struct to determine which */
	CSS_COUNTER_RESET_NAMED			= 0x1,
	CSS_COUNTER_RESET_NONE			= 0x1
};

enum css_cursor_e {
	CSS_CURSOR_INHERIT			= 0x00,
	/* URLs exist if pointer is non-NULL */
	CSS_CURSOR_AUTO				= 0x01,
	CSS_CURSOR_CROSSHAIR			= 0x02,
	CSS_CURSOR_DEFAULT			= 0x03,
	CSS_CURSOR_POINTER			= 0x04,
	CSS_CURSOR_MOVE				= 0x05,
	CSS_CURSOR_E_RESIZE			= 0x06,
	CSS_CURSOR_NE_RESIZE			= 0x07,
	CSS_CURSOR_NW_RESIZE			= 0x08,
	CSS_CURSOR_N_RESIZE			= 0x09,
	CSS_CURSOR_SE_RESIZE			= 0x0a,
	CSS_CURSOR_SW_RESIZE			= 0x0b,
	CSS_CURSOR_S_RESIZE			= 0x0c,
	CSS_CURSOR_W_RESIZE			= 0x0d,
	CSS_CURSOR_TEXT				= 0x0e,
	CSS_CURSOR_WAIT				= 0x0f,
	CSS_CURSOR_HELP				= 0x10,
	CSS_CURSOR_PROGRESS			= 0x11,
	CSS_CURSOR_NONE				= 0x12,
	CSS_CURSOR_CONTEXT_MENU			= 0x13,
	CSS_CURSOR_CELL				= 0x14,
	CSS_CURSOR_VERTICAL_TEXT		= 0x15,
	CSS_CURSOR_ALIAS			= 0x16,
	CSS_CURSOR_COPY				= 0x17,
	CSS_CURSOR_NO_DROP			= 0x18,
	CSS_CURSOR_NOT_ALLOWED			= 0x19,
	CSS_CURSOR_EW_RESIZE			= 0x1a,
	CSS_CURSOR_NS_RESIZE			= 0x1b,
	CSS_CURSOR_NESW_RESIZE			= 0x1c,
	CSS_CURSOR_NWSE_RESIZE			= 0x1d,
	CSS_CURSOR_COL_RESIZE			= 0x1e,
	CSS_CURSOR_ROW_RESIZE			= 0x1f,
	CSS_CURSOR_ALL_SCROLL			= 0x20,
	CSS_CURSOR_GRAB				= 0x21,
	CSS_CURSOR_GRABBING			= 0x22,
	CSS_CURSOR_ZOOM_IN			= 0x23,
	CSS_CURSOR_ZOOM_OUT			= 0x24
};

enum css_direction_e {
	CSS_DIRECTION_INHERIT			= 0x0,
	CSS_DIRECTION_LTR			= 0x1,
	CSS_DIRECTION_RTL			= 0x2
};

enum css_display_e {
	CSS_DISPLAY_INHERIT			= 0x00,
	CSS_DISPLAY_INLINE			= 0x01,
	CSS_DISPLAY_BLOCK			= 0x02,
	CSS_DISPLAY_LIST_ITEM			= 0x03,
	CSS_DISPLAY_RUN_IN			= 0x04,
	CSS_DISPLAY_INLINE_BLOCK		= 0x05,
	CSS_DISPLAY_TABLE			= 0x06,
	CSS_DISPLAY_INLINE_TABLE		= 0x07,
	CSS_DISPLAY_TABLE_ROW_GROUP		= 0x08,
	CSS_DISPLAY_TABLE_HEADER_GROUP		= 0x09,
	CSS_DISPLAY_TABLE_FOOTER_GROUP		= 0x0a,
	CSS_DISPLAY_TABLE_ROW			= 0x0b,
	CSS_DISPLAY_TABLE_COLUMN_GROUP		= 0x0c,
	CSS_DISPLAY_TABLE_COLUMN		= 0x0d,
	CSS_DISPLAY_TABLE_CELL			= 0x0e,
	CSS_DISPLAY_TABLE_CAPTION		= 0x0f,
	CSS_DISPLAY_NONE			= 0x10,
	CSS_DISPLAY_FLEX			= 0x11,
	CSS_DISPLAY_INLINE_FLEX			= 0x12,
	CSS_DISPLAY_GRID			= 0x13,
	CSS_DISPLAY_INLINE_GRID			= 0x14,
	CSS_DISPLAY_CONTENTS			= 0x15,
	/* CSS Display 3: a block that establishes a block formatting
	 * context, so it contains its floats. */
	CSS_DISPLAY_FLOW_ROOT			= 0x16
};

enum css_empty_cells_e {
	CSS_EMPTY_CELLS_INHERIT			= 0x0,
	CSS_EMPTY_CELLS_SHOW			= 0x1,
	CSS_EMPTY_CELLS_HIDE			= 0x2
};

/**
 * SVG paint properties (SVG 1.1 11.3). Only the values a browser can honour
 * without a paint server are represented: `none`, `currentColor` and a
 * colour. A `url(#paint)` reference is rejected by the parser, leaving the
 * element's own `fill`/`stroke` presentation attribute in charge.
 *
 * UNSET is the initial value, and is not a value the author can write: it
 * means no declaration reached the element. SVG gives presentation
 * attributes the weight of an author rule of specificity 0, i.e. any real
 * declaration beats them but their absence leaves them alone -- UNSET is how
 * a client tells those two cases apart.
 */
enum css_fill_e {
	CSS_FILL_INHERIT			= 0x0,
	CSS_FILL_UNSET				= 0x1,
	CSS_FILL_NONE				= 0x2,
	CSS_FILL_CURRENT_COLOR			= 0x3,
	CSS_FILL_COLOR				= 0x4
};

enum css_stroke_e {
	CSS_STROKE_INHERIT			= 0x0,
	CSS_STROKE_UNSET			= 0x1,
	CSS_STROKE_NONE				= 0x2,
	CSS_STROKE_CURRENT_COLOR		= 0x3,
	CSS_STROKE_COLOR			= 0x4
};

enum css_fill_opacity_e {
	CSS_FILL_OPACITY_INHERIT		= 0x0,
	CSS_FILL_OPACITY_SET			= 0x1
};

enum css_flex_basis_e {
	CSS_FLEX_BASIS_INHERIT			= 0x0,
	CSS_FLEX_BASIS_SET			= 0x1,
	CSS_FLEX_BASIS_AUTO			= 0x2,
	CSS_FLEX_BASIS_CONTENT			= 0x3,
	CSS_FLEX_BASIS_MIN_CONTENT		= 0x4,
	CSS_FLEX_BASIS_MAX_CONTENT		= 0x5,
	CSS_FLEX_BASIS_FIT_CONTENT		= 0x6,
	CSS_FLEX_BASIS_STRETCH			= 0x7,
	CSS_FLEX_BASIS_FIT_CONTENT_LEN		= 0x8	/**< fit-content(<lp>): the length is the argument */
};

enum css_flex_direction_e {
	CSS_FLEX_DIRECTION_INHERIT		= 0x0,
	CSS_FLEX_DIRECTION_ROW			= 0x1,
	CSS_FLEX_DIRECTION_ROW_REVERSE		= 0x2,
	CSS_FLEX_DIRECTION_COLUMN		= 0x3,
	CSS_FLEX_DIRECTION_COLUMN_REVERSE	= 0x4
};

enum css_flex_grow_e {
	CSS_FLEX_GROW_INHERIT			= 0x0,
	CSS_FLEX_GROW_SET			= 0x1
};

enum css_flex_shrink_e {
	CSS_FLEX_SHRINK_INHERIT			= 0x0,
	CSS_FLEX_SHRINK_SET			= 0x1
};

enum css_flex_wrap_e {
	CSS_FLEX_WRAP_INHERIT			= 0x0,
	CSS_FLEX_WRAP_NOWRAP			= 0x1,
	CSS_FLEX_WRAP_WRAP			= 0x2,
	CSS_FLEX_WRAP_WRAP_REVERSE		= 0x3
};

enum css_overflow_wrap_e {
	CSS_OVERFLOW_WRAP_INHERIT		= 0x0,
	CSS_OVERFLOW_WRAP_NORMAL		= 0x1,
	CSS_OVERFLOW_WRAP_BREAK_WORD		= 0x2,
	CSS_OVERFLOW_WRAP_ANYWHERE		= 0x3
};

enum css_float_e {
	CSS_FLOAT_INHERIT			= 0x0,
	CSS_FLOAT_LEFT				= 0x1,
	CSS_FLOAT_RIGHT				= 0x2,
	CSS_FLOAT_NONE				= 0x3
};

enum css_font_family_e {
	CSS_FONT_FAMILY_INHERIT			= 0x0,
	/* Named fonts exist if pointer is non-NULL */
	CSS_FONT_FAMILY_SERIF			= 0x1,
	CSS_FONT_FAMILY_SANS_SERIF		= 0x2,
	CSS_FONT_FAMILY_CURSIVE			= 0x3,
	CSS_FONT_FAMILY_FANTASY			= 0x4,
	CSS_FONT_FAMILY_MONOSPACE		= 0x5
};

enum css_font_size_e {
	CSS_FONT_SIZE_INHERIT			= 0x0,
	CSS_FONT_SIZE_XX_SMALL			= 0x1,
	CSS_FONT_SIZE_X_SMALL			= 0x2,
	CSS_FONT_SIZE_SMALL			= 0x3,
	CSS_FONT_SIZE_MEDIUM			= 0x4,
	CSS_FONT_SIZE_LARGE			= 0x5,
	CSS_FONT_SIZE_X_LARGE			= 0x6,
	CSS_FONT_SIZE_XX_LARGE			= 0x7,
	CSS_FONT_SIZE_LARGER			= 0x8,
	CSS_FONT_SIZE_SMALLER			= 0x9,
	CSS_FONT_SIZE_DIMENSION			= 0xa
};

enum css_font_style_e {
	CSS_FONT_STYLE_INHERIT			= 0x0,
	CSS_FONT_STYLE_NORMAL			= 0x1,
	CSS_FONT_STYLE_ITALIC			= 0x2,
	CSS_FONT_STYLE_OBLIQUE			= 0x3
};

enum css_font_variant_e {
	CSS_FONT_VARIANT_INHERIT		= 0x0,
	CSS_FONT_VARIANT_NORMAL			= 0x1,
	CSS_FONT_VARIANT_SMALL_CAPS		= 0x2
};

enum css_font_weight_e {
	CSS_FONT_WEIGHT_INHERIT			= 0x0,
	CSS_FONT_WEIGHT_NORMAL			= 0x1,
	CSS_FONT_WEIGHT_BOLD			= 0x2,
	CSS_FONT_WEIGHT_BOLDER			= 0x3,
	CSS_FONT_WEIGHT_LIGHTER			= 0x4,
	CSS_FONT_WEIGHT_100			= 0x5,
	CSS_FONT_WEIGHT_200			= 0x6,
	CSS_FONT_WEIGHT_300			= 0x7,
	CSS_FONT_WEIGHT_400			= 0x8,
	CSS_FONT_WEIGHT_500			= 0x9,
	CSS_FONT_WEIGHT_600			= 0xa,
	CSS_FONT_WEIGHT_700			= 0xb,
	CSS_FONT_WEIGHT_800			= 0xc,
	CSS_FONT_WEIGHT_900			= 0xd
};

/* CSS Sizing 3/4 intrinsic sizes.
 *
 * These do not fit the two-bit type field the computed style gives a size
 * property, so they share its last code: the storage records "one of the
 * intrinsic sizes" and keeps which one in the unit bits, which carry nothing
 * unless the type is SET. set_height()/get_height() in
 * select/autogenerated_prop{set,get}.h are the only code that sees the
 * packing; everything else reads these values.
 */
enum css_height_e {
	CSS_HEIGHT_INHERIT			= 0x0,
	CSS_HEIGHT_SET				= 0x1,
	CSS_HEIGHT_AUTO				= 0x2,
	CSS_HEIGHT_FIT_CONTENT			= 0x3,
	CSS_HEIGHT_MIN_CONTENT			= 0x4,
	CSS_HEIGHT_MAX_CONTENT			= 0x5,
	CSS_HEIGHT_STRETCH				= 0x6,
	/* fit-content(<length-percentage>); the length is reported. */
	CSS_HEIGHT_FIT_CONTENT_LEN		= 0x7
};

enum css_justify_content_e {
	CSS_JUSTIFY_CONTENT_INHERIT		= 0x0,
	CSS_JUSTIFY_CONTENT_FLEX_START		= 0x1,
	CSS_JUSTIFY_CONTENT_FLEX_END		= 0x2,
	CSS_JUSTIFY_CONTENT_CENTER		= 0x3,
	CSS_JUSTIFY_CONTENT_SPACE_BETWEEN	= 0x4,
	CSS_JUSTIFY_CONTENT_SPACE_AROUND	= 0x5,
	CSS_JUSTIFY_CONTENT_SPACE_EVENLY	= 0x6,
	CSS_JUSTIFY_CONTENT_NORMAL		= 0x7,
	CSS_JUSTIFY_CONTENT_STRETCH		= 0x8,
	CSS_JUSTIFY_CONTENT_BASELINE		= 0x9,
	CSS_JUSTIFY_CONTENT_LAST_BASELINE	= 0xa,
	CSS_JUSTIFY_CONTENT_LEFT		= 0xb,
	CSS_JUSTIFY_CONTENT_RIGHT		= 0xc,
	/* `start` / `end` are the writing-mode edges (CSS Box Alignment
	 * 5.1), NOT flex-start / flex-end: on a row-reverse container `end`
	 * is still the right edge, where flex-end would be the left one.
	 * They used to be parsed as the flex-* pair, which packed a
	 * `justify-content: end; flex-direction: row-reverse` header
	 * (washingtonpost.com's Save-and-subscribe / Sign-in group) against
	 * the LEFT edge of its half, on top of the centred logo. */
	CSS_JUSTIFY_CONTENT_START		= 0xd,
	CSS_JUSTIFY_CONTENT_END			= 0xe
};

enum css_left_e {
	CSS_LEFT_INHERIT			= 0x0,
	CSS_LEFT_SET				= 0x1,
	CSS_LEFT_AUTO				= 0x2
};

enum css_letter_spacing_e {
	CSS_LETTER_SPACING_INHERIT		= CSS_COLUMN_GAP_INHERIT,
	CSS_LETTER_SPACING_SET			= CSS_COLUMN_GAP_SET,
	CSS_LETTER_SPACING_NORMAL		= CSS_COLUMN_GAP_NORMAL
};

enum css_line_height_e {
	CSS_LINE_HEIGHT_INHERIT			= 0x0,
	CSS_LINE_HEIGHT_NUMBER			= 0x1,
	CSS_LINE_HEIGHT_DIMENSION		= 0x2,
	CSS_LINE_HEIGHT_NORMAL			= 0x3
};

enum css_list_style_image_e {
	CSS_LIST_STYLE_IMAGE_INHERIT		= 0x0,
	/* Consult pointer in struct to determine which */
	CSS_LIST_STYLE_IMAGE_URI		= 0x1,
	CSS_LIST_STYLE_IMAGE_NONE		= 0x1
};

enum css_list_style_position_e {
	CSS_LIST_STYLE_POSITION_INHERIT		= 0x0,
	CSS_LIST_STYLE_POSITION_INSIDE		= 0x1,
	CSS_LIST_STYLE_POSITION_OUTSIDE		= 0x2
};

enum css_list_style_type_e {
	CSS_LIST_STYLE_TYPE_INHERIT		= 0x0,
	CSS_LIST_STYLE_TYPE_DISC		= 0x1,
	CSS_LIST_STYLE_TYPE_CIRCLE		= 0x2,
	CSS_LIST_STYLE_TYPE_SQUARE		= 0x3,
	CSS_LIST_STYLE_TYPE_DECIMAL		= 0x4,
	CSS_LIST_STYLE_TYPE_DECIMAL_LEADING_ZERO= 0x5,
	CSS_LIST_STYLE_TYPE_LOWER_ROMAN		= 0x6,
	CSS_LIST_STYLE_TYPE_UPPER_ROMAN		= 0x7,
	CSS_LIST_STYLE_TYPE_LOWER_GREEK		= 0x8,
	CSS_LIST_STYLE_TYPE_LOWER_LATIN		= 0x9,
	CSS_LIST_STYLE_TYPE_UPPER_LATIN		= 0xa,
	CSS_LIST_STYLE_TYPE_ARMENIAN		= 0xb,
	CSS_LIST_STYLE_TYPE_GEORGIAN		= 0xc,
	CSS_LIST_STYLE_TYPE_LOWER_ALPHA		= 0xd,
	CSS_LIST_STYLE_TYPE_UPPER_ALPHA		= 0xe,
	CSS_LIST_STYLE_TYPE_NONE		= 0xf,
	CSS_LIST_STYLE_TYPE_BINARY		= 0x10,
	CSS_LIST_STYLE_TYPE_OCTAL		= 0x11,
	CSS_LIST_STYLE_TYPE_LOWER_HEXADECIMAL	= 0x12,
	CSS_LIST_STYLE_TYPE_UPPER_HEXADECIMAL	= 0x13,
	CSS_LIST_STYLE_TYPE_ARABIC_INDIC	= 0x14,
	CSS_LIST_STYLE_TYPE_LOWER_ARMENIAN	= 0x15,
	CSS_LIST_STYLE_TYPE_UPPER_ARMENIAN	= 0x16,
	CSS_LIST_STYLE_TYPE_BENGALI		= 0x17,
	CSS_LIST_STYLE_TYPE_CAMBODIAN		= 0x18,
	CSS_LIST_STYLE_TYPE_KHMER		= 0x19,
	CSS_LIST_STYLE_TYPE_CJK_DECIMAL		= 0x1a,
	CSS_LIST_STYLE_TYPE_DEVANAGARI		= 0x1b,
	CSS_LIST_STYLE_TYPE_GUJARATI		= 0x1c,
	CSS_LIST_STYLE_TYPE_GURMUKHI		= 0x1d,
	CSS_LIST_STYLE_TYPE_HEBREW		= 0x1e,
	CSS_LIST_STYLE_TYPE_KANNADA		= 0x1f,
	CSS_LIST_STYLE_TYPE_LAO			= 0x20,
	CSS_LIST_STYLE_TYPE_MALAYALAM		= 0x21,
	CSS_LIST_STYLE_TYPE_MONGOLIAN		= 0x22,
	CSS_LIST_STYLE_TYPE_MYANMAR		= 0x23,
	CSS_LIST_STYLE_TYPE_ORIYA		= 0x24,
	CSS_LIST_STYLE_TYPE_PERSIAN		= 0x25,
	CSS_LIST_STYLE_TYPE_TAMIL		= 0x26,
	CSS_LIST_STYLE_TYPE_TELUGU		= 0x27,
	CSS_LIST_STYLE_TYPE_THAI		= 0x28,
	CSS_LIST_STYLE_TYPE_TIBETAN		= 0x29,
	CSS_LIST_STYLE_TYPE_CJK_EARTHLY_BRANCH	= 0x2a,
	CSS_LIST_STYLE_TYPE_CJK_HEAVENLY_STEM	= 0x2b,
	CSS_LIST_STYLE_TYPE_HIAGANA		= 0x2c,
	CSS_LIST_STYLE_TYPE_HIAGANA_IROHA	= 0x2d,
	CSS_LIST_STYLE_TYPE_KATAKANA		= 0x2e,
	CSS_LIST_STYLE_TYPE_KATAKANA_IROHA	= 0x2f,
	CSS_LIST_STYLE_TYPE_JAPANESE_INFORMAL	= 0x30,
	CSS_LIST_STYLE_TYPE_JAPANESE_FORMAL	= 0x31,
	CSS_LIST_STYLE_TYPE_KOREAN_HANGUL_FORMAL	= 0x32,
	CSS_LIST_STYLE_TYPE_KOREAN_HANJA_INFORMAL	= 0x33,
	CSS_LIST_STYLE_TYPE_KOREAN_HANJA_FORMAL	= 0x34
};

enum css_margin_e {
	CSS_MARGIN_INHERIT			= 0x0,
	CSS_MARGIN_SET				= 0x1,
	CSS_MARGIN_AUTO				= 0x2
};

/* CSS Sizing 3/4 intrinsic sizes.
 *
 * These do not fit the two-bit type field the computed style gives a size
 * property, so they share its last code: the storage records "one of the
 * intrinsic sizes" and keeps which one in the unit bits, which carry nothing
 * unless the type is SET. set_max_height()/get_max_height() in
 * select/autogenerated_prop{set,get}.h are the only code that sees the
 * packing; everything else reads these values.
 */
enum css_max_height_e {
	CSS_MAX_HEIGHT_INHERIT			= 0x0,
	CSS_MAX_HEIGHT_SET			= 0x1,
	CSS_MAX_HEIGHT_NONE			= 0x2,
	CSS_MAX_HEIGHT_FIT_CONTENT			= 0x3,
	CSS_MAX_HEIGHT_MIN_CONTENT			= 0x4,
	CSS_MAX_HEIGHT_MAX_CONTENT			= 0x5,
	CSS_MAX_HEIGHT_STRETCH				= 0x6,
	/* fit-content(<length-percentage>); the length is reported. */
	CSS_MAX_HEIGHT_FIT_CONTENT_LEN		= 0x7
};

/* CSS Sizing 3/4 intrinsic sizes.
 *
 * These do not fit the two-bit type field the computed style gives a size
 * property, so they share its last code: the storage records "one of the
 * intrinsic sizes" and keeps which one in the unit bits, which carry nothing
 * unless the type is SET. set_max_width()/get_max_width() in
 * select/autogenerated_prop{set,get}.h are the only code that sees the
 * packing; everything else reads these values.
 */
enum css_max_width_e {
	CSS_MAX_WIDTH_INHERIT			= 0x0,
	CSS_MAX_WIDTH_SET			= 0x1,
	CSS_MAX_WIDTH_NONE			= 0x2,
	CSS_MAX_WIDTH_FIT_CONTENT			= 0x3,
	CSS_MAX_WIDTH_MIN_CONTENT			= 0x4,
	CSS_MAX_WIDTH_MAX_CONTENT			= 0x5,
	CSS_MAX_WIDTH_STRETCH				= 0x6,
	/* fit-content(<length-percentage>); the length is reported. */
	CSS_MAX_WIDTH_FIT_CONTENT_LEN		= 0x7
};

/* CSS Sizing 3/4 intrinsic sizes.
 *
 * These do not fit the two-bit type field the computed style gives a size
 * property, so they share its last code: the storage records "one of the
 * intrinsic sizes" and keeps which one in the unit bits, which carry nothing
 * unless the type is SET. set_min_height()/get_min_height() in
 * select/autogenerated_prop{set,get}.h are the only code that sees the
 * packing; everything else reads these values.
 */
enum css_min_height_e {
	CSS_MIN_HEIGHT_INHERIT			= 0x0,
	CSS_MIN_HEIGHT_SET			= 0x1,
	CSS_MIN_HEIGHT_AUTO			= 0x2,
	CSS_MIN_HEIGHT_FIT_CONTENT			= 0x3,
	CSS_MIN_HEIGHT_MIN_CONTENT			= 0x4,
	CSS_MIN_HEIGHT_MAX_CONTENT			= 0x5,
	CSS_MIN_HEIGHT_STRETCH				= 0x6,
	/* fit-content(<length-percentage>); the length is reported. */
	CSS_MIN_HEIGHT_FIT_CONTENT_LEN		= 0x7
};

/* CSS Sizing 3/4 intrinsic sizes.
 *
 * These do not fit the two-bit type field the computed style gives a size
 * property, so they share its last code: the storage records "one of the
 * intrinsic sizes" and keeps which one in the unit bits, which carry nothing
 * unless the type is SET. set_min_width()/get_min_width() in
 * select/autogenerated_prop{set,get}.h are the only code that sees the
 * packing; everything else reads these values.
 */
enum css_min_width_e {
	CSS_MIN_WIDTH_INHERIT			= 0x0,
	CSS_MIN_WIDTH_SET			= 0x1,
	CSS_MIN_WIDTH_AUTO			= 0x2,
	CSS_MIN_WIDTH_FIT_CONTENT		= 0x3,
	CSS_MIN_WIDTH_MIN_CONTENT			= 0x4,
	CSS_MIN_WIDTH_MAX_CONTENT			= 0x5,
	CSS_MIN_WIDTH_STRETCH				= 0x6,
	/* fit-content(<length-percentage>); the length is reported. */
	CSS_MIN_WIDTH_FIT_CONTENT_LEN		= 0x7
};

enum css_opacity_e {
	CSS_OPACITY_INHERIT			= 0x0,
	CSS_OPACITY_SET				= 0x1
};

enum css_order_e {
	CSS_ORDER_INHERIT			= 0x0,
	CSS_ORDER_SET				= 0x1
};

enum css_outline_color_e {
	CSS_OUTLINE_COLOR_INHERIT		= CSS_BACKGROUND_COLOR_INHERIT,
	CSS_OUTLINE_COLOR_COLOR			= CSS_BACKGROUND_COLOR_COLOR,
	CSS_OUTLINE_COLOR_CURRENT_COLOR		= CSS_BACKGROUND_COLOR_CURRENT_COLOR,
	CSS_OUTLINE_COLOR_INVERT		= 0x3
};

enum css_outline_style_e {
	CSS_OUTLINE_STYLE_INHERIT		= CSS_BORDER_STYLE_INHERIT,
	CSS_OUTLINE_STYLE_NONE			= CSS_BORDER_STYLE_NONE,
	CSS_OUTLINE_STYLE_DOTTED		= CSS_BORDER_STYLE_DOTTED,
	CSS_OUTLINE_STYLE_DASHED		= CSS_BORDER_STYLE_DASHED,
	CSS_OUTLINE_STYLE_SOLID			= CSS_BORDER_STYLE_SOLID,
	CSS_OUTLINE_STYLE_DOUBLE		= CSS_BORDER_STYLE_DOUBLE,
	CSS_OUTLINE_STYLE_GROOVE		= CSS_BORDER_STYLE_GROOVE,
	CSS_OUTLINE_STYLE_RIDGE			= CSS_BORDER_STYLE_RIDGE,
	CSS_OUTLINE_STYLE_INSET			= CSS_BORDER_STYLE_INSET,
	CSS_OUTLINE_STYLE_OUTSET		= CSS_BORDER_STYLE_OUTSET,
	CSS_OUTLINE_STYLE_AUTO			= CSS_BORDER_STYLE_OUTSET + 1
};

enum css_outline_width_e {
	CSS_OUTLINE_WIDTH_INHERIT		= CSS_BORDER_WIDTH_INHERIT,
	CSS_OUTLINE_WIDTH_THIN			= CSS_BORDER_WIDTH_THIN,
	CSS_OUTLINE_WIDTH_MEDIUM		= CSS_BORDER_WIDTH_MEDIUM,
	CSS_OUTLINE_WIDTH_THICK			= CSS_BORDER_WIDTH_THICK,
	CSS_OUTLINE_WIDTH_WIDTH			= CSS_BORDER_WIDTH_WIDTH
};

enum css_overflow_e {
	CSS_OVERFLOW_INHERIT			= 0x0,
	CSS_OVERFLOW_VISIBLE			= 0x1,
	CSS_OVERFLOW_HIDDEN			= 0x2,
	CSS_OVERFLOW_SCROLL			= 0x3,
	CSS_OVERFLOW_AUTO			= 0x4,
	/* CSS Overflow 3: clips like hidden but is NOT a scroll container,
	 * and does not force the opposite axis away from `visible`. */
	CSS_OVERFLOW_CLIP			= 0x5
};

enum css_orphans_e {
	CSS_ORPHANS_INHERIT			= 0x0,
	CSS_ORPHANS_SET				= 0x1
};

enum css_padding_e {
	CSS_PADDING_INHERIT			= 0x0,
	CSS_PADDING_SET				= 0x1
};

enum css_page_break_after_e {
	CSS_PAGE_BREAK_AFTER_INHERIT		= CSS_BREAK_AFTER_INHERIT,
	CSS_PAGE_BREAK_AFTER_AUTO		= CSS_BREAK_AFTER_AUTO,
	CSS_PAGE_BREAK_AFTER_AVOID		= CSS_BREAK_AFTER_AVOID,
	CSS_PAGE_BREAK_AFTER_ALWAYS		= CSS_BREAK_AFTER_ALWAYS,
	CSS_PAGE_BREAK_AFTER_LEFT		= CSS_BREAK_AFTER_LEFT,
	CSS_PAGE_BREAK_AFTER_RIGHT		= CSS_BREAK_AFTER_RIGHT
};

enum css_page_break_before_e {
	CSS_PAGE_BREAK_BEFORE_INHERIT		= CSS_BREAK_AFTER_INHERIT,
	CSS_PAGE_BREAK_BEFORE_AUTO		= CSS_BREAK_AFTER_AUTO,
	CSS_PAGE_BREAK_BEFORE_AVOID		= CSS_BREAK_AFTER_AVOID,
	CSS_PAGE_BREAK_BEFORE_ALWAYS		= CSS_BREAK_AFTER_ALWAYS,
	CSS_PAGE_BREAK_BEFORE_LEFT		= CSS_BREAK_AFTER_LEFT,
	CSS_PAGE_BREAK_BEFORE_RIGHT		= CSS_BREAK_AFTER_RIGHT
};

enum css_page_break_inside_e {
	CSS_PAGE_BREAK_INSIDE_INHERIT		= CSS_BREAK_AFTER_INHERIT,
	CSS_PAGE_BREAK_INSIDE_AUTO		= CSS_BREAK_AFTER_AUTO,
	CSS_PAGE_BREAK_INSIDE_AVOID		= CSS_BREAK_AFTER_AVOID
};

enum css_position_e {
	CSS_POSITION_INHERIT			= 0x0,
	CSS_POSITION_STATIC			= 0x1,
	CSS_POSITION_RELATIVE			= 0x2,
	CSS_POSITION_ABSOLUTE			= 0x3,
	CSS_POSITION_FIXED			= 0x4,
	CSS_POSITION_STICKY			= 0x5
};

enum css_quotes_e {
	CSS_QUOTES_INHERIT			= 0x0,
	/* Consult pointer in struct to determine which */
	CSS_QUOTES_STRING			= 0x1,
	CSS_QUOTES_NONE				= 0x1
};

enum css_right_e {
	CSS_RIGHT_INHERIT			= 0x0,
	CSS_RIGHT_SET				= 0x1,
	CSS_RIGHT_AUTO				= 0x2
};

enum css_stroke_opacity_e {
	CSS_STROKE_OPACITY_INHERIT		= 0x0,
	CSS_STROKE_OPACITY_SET			= 0x1
};

enum css_table_layout_e {
	CSS_TABLE_LAYOUT_INHERIT		= 0x0,
	CSS_TABLE_LAYOUT_AUTO			= 0x1,
	CSS_TABLE_LAYOUT_FIXED			= 0x2
};

enum css_text_align_e {
	CSS_TEXT_ALIGN_INHERIT			= 0x0,
	CSS_TEXT_ALIGN_INHERIT_IF_NON_MAGIC	= 0x1,
	CSS_TEXT_ALIGN_LEFT			= 0x2,
	CSS_TEXT_ALIGN_RIGHT			= 0x3,
	CSS_TEXT_ALIGN_CENTER			= 0x4,
	CSS_TEXT_ALIGN_JUSTIFY			= 0x5,
	CSS_TEXT_ALIGN_DEFAULT			= 0x6,
	CSS_TEXT_ALIGN_LIBCSS_LEFT		= 0x7,
	CSS_TEXT_ALIGN_LIBCSS_CENTER		= 0x8,
	CSS_TEXT_ALIGN_LIBCSS_RIGHT		= 0x9,
	/* `text-align: end` -- the far edge for the element's direction, the
	 * mirror of CSS_TEXT_ALIGN_DEFAULT (which is `start`). `start` needs
	 * no value of its own: it is what DEFAULT already means, and
	 * getComputedStyle has always serialised DEFAULT as "start". */
	CSS_TEXT_ALIGN_END			= 0xa
};

enum css_text_decoration_e {
	CSS_TEXT_DECORATION_INHERIT		= 0x00,
	CSS_TEXT_DECORATION_NONE		= 0x10,
	CSS_TEXT_DECORATION_BLINK		= (1<<3),
	CSS_TEXT_DECORATION_LINE_THROUGH	= (1<<2),
	CSS_TEXT_DECORATION_OVERLINE		= (1<<1),
	CSS_TEXT_DECORATION_UNDERLINE		= (1<<0)
};

/* CSS Text Decoration 3, section 2.2. Not inherited, but propagated to
 * in-flow descendants along with the decoration itself. */
enum css_text_decoration_style_e {
	CSS_TEXT_DECORATION_STYLE_INHERIT	= 0x0,
	CSS_TEXT_DECORATION_STYLE_SOLID		= 0x1,
	CSS_TEXT_DECORATION_STYLE_DOUBLE	= 0x2,
	CSS_TEXT_DECORATION_STYLE_DOTTED	= 0x3,
	CSS_TEXT_DECORATION_STYLE_DASHED	= 0x4,
	CSS_TEXT_DECORATION_STYLE_WAVY		= 0x5
};

/* CSS Text Decoration 4, section 2.3. A percentage is relative to 1em and is
 * resolved to a length here, so the client only ever sees px (or AUTO, which
 * means "a UA-chosen thickness"). */
enum css_text_decoration_thickness_e {
	CSS_TEXT_DECORATION_THICKNESS_INHERIT	= 0x0,
	CSS_TEXT_DECORATION_THICKNESS_AUTO	= 0x1,
	CSS_TEXT_DECORATION_THICKNESS_FROM_FONT	= 0x2,
	CSS_TEXT_DECORATION_THICKNESS_SET	= 0x3
};

/* CSS UI 4, section 6.1: the accent a UA paints its own form widgets in.
 * Initial value is `auto`, which leaves the choice to the UA. */
enum css_accent_color_e {
	CSS_ACCENT_COLOR_INHERIT		= 0x0,
	CSS_ACCENT_COLOR_COLOR			= 0x1,
	CSS_ACCENT_COLOR_CURRENT_COLOR		= 0x2,
	CSS_ACCENT_COLOR_AUTO			= 0x3
};

/* CSS Text Decoration 3, section 2.3. Initial value is `currentColor`. */
enum css_text_decoration_color_e {
	CSS_TEXT_DECORATION_COLOR_INHERIT	= CSS_BACKGROUND_COLOR_INHERIT,
	CSS_TEXT_DECORATION_COLOR_COLOR		= CSS_BACKGROUND_COLOR_COLOR,
	CSS_TEXT_DECORATION_COLOR_CURRENT_COLOR	=
					CSS_BACKGROUND_COLOR_CURRENT_COLOR
};

enum css_text_indent_e {
	CSS_TEXT_INDENT_INHERIT			= 0x0,
	CSS_TEXT_INDENT_SET			= 0x1
};

enum css_text_transform_e {
	CSS_TEXT_TRANSFORM_INHERIT		= 0x0,
	CSS_TEXT_TRANSFORM_CAPITALIZE		= 0x1,
	CSS_TEXT_TRANSFORM_UPPERCASE		= 0x2,
	CSS_TEXT_TRANSFORM_LOWERCASE		= 0x3,
	CSS_TEXT_TRANSFORM_NONE			= 0x4
};

enum css_top_e {
	CSS_TOP_INHERIT				= 0x0,
	CSS_TOP_SET				= 0x1,
	CSS_TOP_AUTO				= 0x2
};

enum css_unicode_bidi_e {
	CSS_UNICODE_BIDI_INHERIT		= 0x0,
	CSS_UNICODE_BIDI_NORMAL			= 0x1,
	CSS_UNICODE_BIDI_EMBED			= 0x2,
	CSS_UNICODE_BIDI_BIDI_OVERRIDE		= 0x3,
	CSS_UNICODE_BIDI_ISOLATE		= 0x4,
	CSS_UNICODE_BIDI_ISOLATE_OVERRIDE	= 0x5,
	CSS_UNICODE_BIDI_PLAINTEXT		= 0x6
};

enum css_vertical_align_e {
	CSS_VERTICAL_ALIGN_INHERIT		= 0x0,
	CSS_VERTICAL_ALIGN_BASELINE		= 0x1,
	CSS_VERTICAL_ALIGN_SUB			= 0x2,
	CSS_VERTICAL_ALIGN_SUPER		= 0x3,
	CSS_VERTICAL_ALIGN_TOP			= 0x4,
	CSS_VERTICAL_ALIGN_TEXT_TOP		= 0x5,
	CSS_VERTICAL_ALIGN_MIDDLE		= 0x6,
	CSS_VERTICAL_ALIGN_BOTTOM		= 0x7,
	CSS_VERTICAL_ALIGN_TEXT_BOTTOM		= 0x8,
	CSS_VERTICAL_ALIGN_SET			= 0x9
};

enum css_visibility_e {
	CSS_VISIBILITY_INHERIT			= 0x0,
	CSS_VISIBILITY_VISIBLE			= 0x1,
	CSS_VISIBILITY_HIDDEN			= 0x2,
	CSS_VISIBILITY_COLLAPSE			= 0x3
};

enum css_white_space_e {
	CSS_WHITE_SPACE_INHERIT			= 0x0,
	CSS_WHITE_SPACE_NORMAL			= 0x1,
	CSS_WHITE_SPACE_PRE			= 0x2,
	CSS_WHITE_SPACE_NOWRAP			= 0x3,
	CSS_WHITE_SPACE_PRE_WRAP		= 0x4,
	CSS_WHITE_SPACE_PRE_LINE		= 0x5,
	/* Internal, cascade-only: `text-wrap-mode` was declared on an element
	 * whose white-space is still inherited, so the wrap half is known but
	 * the collapse half is not. css__compose_white_space() resolves these
	 * against the parent and they never reach a client -- the getter maps
	 * them too. See select/properties/text_wrap_mode.c. */
	CSS_WHITE_SPACE_INHERIT_WRAP		= 0x6,
	CSS_WHITE_SPACE_INHERIT_NOWRAP		= 0x7,
	CSS_WHITE_SPACE_BREAK_SPACES		= 0x8
};

enum css_widows_e {
	CSS_WIDOWS_INHERIT			= 0x0,
	CSS_WIDOWS_SET				= 0x1
};

/* CSS Sizing 3/4 intrinsic sizes.
 *
 * These do not fit the two-bit type field the computed style gives a size
 * property, so they share its last code: the storage records "one of the
 * intrinsic sizes" and keeps which one in the unit bits, which carry nothing
 * unless the type is SET. set_width()/get_width() in
 * select/autogenerated_prop{set,get}.h are the only code that sees the
 * packing; everything else reads these values.
 */
enum css_width_e {
	CSS_WIDTH_INHERIT			= 0x0,
	CSS_WIDTH_SET				= 0x1,
	CSS_WIDTH_AUTO				= 0x2,
	CSS_WIDTH_FIT_CONTENT			= 0x3,
	CSS_WIDTH_MIN_CONTENT			= 0x4,
	CSS_WIDTH_MAX_CONTENT			= 0x5,
	CSS_WIDTH_STRETCH				= 0x6,
	/* fit-content(<length-percentage>); the length is reported. */
	CSS_WIDTH_FIT_CONTENT_LEN		= 0x7
};

enum css_word_spacing_e {
	CSS_WORD_SPACING_INHERIT		= CSS_COLUMN_GAP_INHERIT,
	CSS_WORD_SPACING_SET			= CSS_COLUMN_GAP_SET,
	CSS_WORD_SPACING_NORMAL			= CSS_COLUMN_GAP_NORMAL
};

enum css_writing_mode_e {
	CSS_WRITING_MODE_INHERIT		= 0x0,
	CSS_WRITING_MODE_HORIZONTAL_TB		= 0x1,
	CSS_WRITING_MODE_VERTICAL_RL		= 0x2,
	CSS_WRITING_MODE_VERTICAL_LR		= 0x3
};

/**
 * CSS Grid line placement (CSS Grid 1 8.3): `auto`, an explicit
 * <integer> grid line, or `span <integer>` tracks from the opposite
 * edge. Named lines and `subgrid` are not represented.
 */
enum css_grid_column_start_e {
	CSS_GRID_COLUMN_START_INHERIT		= 0x0,
	CSS_GRID_COLUMN_START_AUTO		= 0x1,
	CSS_GRID_COLUMN_START_SET		= 0x2,
	CSS_GRID_COLUMN_START_SPAN		= 0x3
};

/**
 * CSS Grid line placement (CSS Grid 1 8.3): `auto`, an explicit
 * <integer> grid line, or `span <integer>` tracks from the opposite
 * edge. Named lines and `subgrid` are not represented.
 */
enum css_grid_column_end_e {
	CSS_GRID_COLUMN_END_INHERIT		= 0x0,
	CSS_GRID_COLUMN_END_AUTO		= 0x1,
	CSS_GRID_COLUMN_END_SET		= 0x2,
	CSS_GRID_COLUMN_END_SPAN		= 0x3
};

/**
 * CSS Grid line placement (CSS Grid 1 8.3): `auto`, an explicit
 * <integer> grid line, or `span <integer>` tracks from the opposite
 * edge. Named lines and `subgrid` are not represented.
 */
enum css_grid_row_start_e {
	CSS_GRID_ROW_START_INHERIT		= 0x0,
	CSS_GRID_ROW_START_AUTO		= 0x1,
	CSS_GRID_ROW_START_SET		= 0x2,
	CSS_GRID_ROW_START_SPAN		= 0x3
};

/**
 * CSS Grid line placement (CSS Grid 1 8.3): `auto`, an explicit
 * <integer> grid line, or `span <integer>` tracks from the opposite
 * edge. Named lines and `subgrid` are not represented.
 */
enum css_grid_row_end_e {
	CSS_GRID_ROW_END_INHERIT		= 0x0,
	CSS_GRID_ROW_END_AUTO		= 0x1,
	CSS_GRID_ROW_END_SET		= 0x2,
	CSS_GRID_ROW_END_SPAN		= 0x3
};

/**
 * CSS Grid track lists (CSS Grid 1 7.2): `none`, or an explicit list of
 * track sizing functions exposed as a css_computed_grid_track array.
 * Shared by grid-template-columns/rows and grid-auto-columns/rows.
 */
enum css_grid_template_e {
	CSS_GRID_TEMPLATE_INHERIT		= 0x0,
	CSS_GRID_TEMPLATE_NONE			= 0x1,
	CSS_GRID_TEMPLATE_SET			= 0x2
};

/**
 * One breadth of a track sizing function (CSS Grid 1 7.2.1). A plain
 * track size is stored as minmax() of itself per the spec's equivalence;
 * `fit-content(l)` is stored as minmax(auto, l) -- the max-content clamp
 * happens at layout time.
 */
enum css_grid_track_type_e {
	CSS_GRID_TRACK_END			= 0x0, /**< array terminator */
	CSS_GRID_TRACK_LENGTH			= 0x1, /**< length or percentage */
	CSS_GRID_TRACK_FR			= 0x2, /**< <flex> fraction */
	CSS_GRID_TRACK_AUTO			= 0x3,
	CSS_GRID_TRACK_MIN_CONTENT		= 0x4,
	CSS_GRID_TRACK_MAX_CONTENT		= 0x5
};

/**
 * Auto-repetition marker (CSS Grid 1 7.2.3.2). Tracks parsed inside
 * `repeat(auto-fill, ...)` / `repeat(auto-fit, ...)` carry the marker;
 * the layout engine repeats the marked group as many times as fit the
 * container. At most one auto-repeat may appear in a track list.
 */
enum css_grid_track_repeat_e {
	CSS_GRID_TRACK_REPEAT_NONE		= 0x0,
	CSS_GRID_TRACK_REPEAT_AUTO_FILL		= 0x1,
	CSS_GRID_TRACK_REPEAT_AUTO_FIT		= 0x2
};

/**
 * grid-template-areas (CSS Grid 1 7.3): `none`, or a rectangle of named
 * areas exposed as a css_computed_grid_areas.
 */
enum css_grid_template_areas_e {
	CSS_GRID_TEMPLATE_AREAS_INHERIT		= 0x0,
	CSS_GRID_TEMPLATE_AREAS_NONE		= 0x1,
	CSS_GRID_TEMPLATE_AREAS_SET		= 0x2
};

enum css_grid_auto_flow_e {
	CSS_GRID_AUTO_FLOW_INHERIT		= 0x0,
	CSS_GRID_AUTO_FLOW_ROW			= 0x1,
	CSS_GRID_AUTO_FLOW_COLUMN		= 0x2,
	CSS_GRID_AUTO_FLOW_ROW_DENSE		= 0x3,
	CSS_GRID_AUTO_FLOW_COLUMN_DENSE		= 0x4
};

enum css_z_index_e {
	CSS_Z_INDEX_INHERIT			= 0x0,
	CSS_Z_INDEX_SET				= 0x1,
	CSS_Z_INDEX_AUTO			= 0x2
};

/**
 * CSS Animations 1.
 *
 * Every animation longhand is a comma-separated list, so the computed value
 * of each is "a list of n items", and the per-item value lives in the list
 * (see css_computed_animation in computed.h) rather than in the OPV. What
 * the OPV records is only whether the declaration was inherited or set --
 * except for animation-name, where `none` is worth distinguishing from an
 * empty list so that a later declaration can be seen to have turned the
 * animation off.
 */
enum css_animation_name_e {
	CSS_ANIMATION_NAME_INHERIT		= 0x0,
	CSS_ANIMATION_NAME_NONE			= 0x1,
	CSS_ANIMATION_NAME_SET			= 0x2
};

enum css_animation_direction_e {
	CSS_ANIMATION_DIRECTION_INHERIT		= 0x0,
	CSS_ANIMATION_DIRECTION_SET		= 0x1
};

enum css_animation_fill_mode_e {
	CSS_ANIMATION_FILL_MODE_INHERIT		= 0x0,
	CSS_ANIMATION_FILL_MODE_SET		= 0x1
};

enum css_animation_iteration_count_e {
	CSS_ANIMATION_ITERATION_COUNT_INHERIT	= 0x0,
	CSS_ANIMATION_ITERATION_COUNT_SET	= 0x1
};

enum css_animation_play_state_e {
	CSS_ANIMATION_PLAY_STATE_INHERIT	= 0x0,
	CSS_ANIMATION_PLAY_STATE_SET		= 0x1
};

/** Per-item value of animation-direction. */
typedef enum css_anim_direction {
	CSS_ANIM_DIRECTION_NORMAL		= 0,
	CSS_ANIM_DIRECTION_REVERSE		= 1,
	CSS_ANIM_DIRECTION_ALTERNATE		= 2,
	CSS_ANIM_DIRECTION_ALTERNATE_REVERSE	= 3
} css_anim_direction;

/** Per-item value of animation-fill-mode. */
typedef enum css_anim_fill_mode {
	CSS_ANIM_FILL_MODE_NONE			= 0,
	CSS_ANIM_FILL_MODE_FORWARDS		= 1,
	CSS_ANIM_FILL_MODE_BACKWARDS		= 2,
	CSS_ANIM_FILL_MODE_BOTH			= 3
} css_anim_fill_mode;

/** Per-item value of animation-play-state. */
typedef enum css_anim_play_state {
	CSS_ANIM_PLAY_STATE_RUNNING		= 0,
	CSS_ANIM_PLAY_STATE_PAUSED		= 1
} css_anim_play_state;

/* ---- addmisc.py ---------------------------------------------------------- */

/** One end of text-overflow (CSS UI 4 section 5.1). */
enum css_text_overflow_end_e {
	CSS_TEXT_OVERFLOW_END_CLIP		= 0x0,
	CSS_TEXT_OVERFLOW_END_ELLIPSIS		= 0x1,
	CSS_TEXT_OVERFLOW_END_STRING		= 0x2,
	CSS_TEXT_OVERFLOW_END_FADE		= 0x3,
	CSS_TEXT_OVERFLOW_END_FADE_LENGTH	= 0x4
};
enum css_text_overflow_e {
	CSS_TEXT_OVERFLOW_INHERIT		= 0x0,
	CSS_TEXT_OVERFLOW_SET			= 0x1
};

enum css_outline_offset_e {
	CSS_OUTLINE_OFFSET_INHERIT		= 0x0,
	CSS_OUTLINE_OFFSET_SET			= 0x1
};

enum css_caret_color_e {
	CSS_CARET_COLOR_INHERIT			= 0x0,
	CSS_CARET_COLOR_AUTO			= 0x1,
	CSS_CARET_COLOR_COLOR			= 0x2,
	CSS_CARET_COLOR_CURRENT_COLOR		= 0x3
};

enum css_will_change_e {
	CSS_WILL_CHANGE_INHERIT			= 0x0,
	CSS_WILL_CHANGE_AUTO			= 0x1,
	CSS_WILL_CHANGE_SET			= 0x2
};

/** contain: a bit set; `strict` and `content` are expanded to their bits. */
enum css_contain_e {
	CSS_CONTAIN_INHERIT			= 0x00,
	CSS_CONTAIN_NONE			= 0x01,
	CSS_CONTAIN_SIZE			= 0x02,
	CSS_CONTAIN_INLINE_SIZE			= 0x04,
	CSS_CONTAIN_LAYOUT			= 0x08,
	CSS_CONTAIN_STYLE			= 0x10,
	CSS_CONTAIN_PAINT			= 0x20
};

enum css_content_visibility_e {
	CSS_CONTENT_VISIBILITY_INHERIT		= 0x0,
	CSS_CONTENT_VISIBILITY_VISIBLE		= 0x1,
	CSS_CONTENT_VISIBILITY_AUTO		= 0x2,
	CSS_CONTENT_VISIBILITY_HIDDEN		= 0x3
};

enum css_tab_size_e {
	CSS_TAB_SIZE_INHERIT			= 0x0,
	CSS_TAB_SIZE_NUMBER			= 0x1,
	CSS_TAB_SIZE_LENGTH			= 0x2
};

enum css_image_orientation_e {
	CSS_IMAGE_ORIENTATION_INHERIT		= 0x0,
	CSS_IMAGE_ORIENTATION_FROM_IMAGE	= 0x1,
	CSS_IMAGE_ORIENTATION_NONE		= 0x2,
	CSS_IMAGE_ORIENTATION_ANGLE		= 0x3,
	CSS_IMAGE_ORIENTATION_ANGLE_FLIP	= 0x4
};

enum css_counter_set_e {
	CSS_COUNTER_SET_INHERIT			= 0x0,
	CSS_COUNTER_SET_NAMED			= 0x1,
	CSS_COUNTER_SET_NONE			= 0x1
};

enum css_border_image_source_e {
	CSS_BORDER_IMAGE_SOURCE_INHERIT		= 0x0,
	CSS_BORDER_IMAGE_SOURCE_NONE		= 0x1,
	CSS_BORDER_IMAGE_SOURCE_URI		= 0x2,
	CSS_BORDER_IMAGE_SOURCE_GRADIENT	= 0x3
};
enum css_border_image_slice_e {
	CSS_BORDER_IMAGE_SLICE_INHERIT		= 0x0,
	CSS_BORDER_IMAGE_SLICE_SET		= 0x1
};
/** What one side of border-image-width / -outset holds. */
enum css_border_image_width_kind_e {
	CSS_BORDER_IMAGE_WIDTH_LENGTH		= 0x0,	/* a length or % */
	CSS_BORDER_IMAGE_WIDTH_NUMBER		= 0x1,	/* a border-width multiple */
	CSS_BORDER_IMAGE_WIDTH_AUTO		= 0x2
};
enum css_border_image_width_e {
	CSS_BORDER_IMAGE_WIDTH_INHERIT		= 0x0,
	CSS_BORDER_IMAGE_WIDTH_SET		= 0x1
};
enum css_border_image_outset_e {
	CSS_BORDER_IMAGE_OUTSET_INHERIT		= 0x0,
	CSS_BORDER_IMAGE_OUTSET_SET		= 0x1
};
enum css_border_image_repeat_e {
	CSS_BORDER_IMAGE_REPEAT_INHERIT		= 0x0,
	CSS_BORDER_IMAGE_REPEAT_SET		= 0x1
};
enum css_border_image_repeat_value_e {
	CSS_BORDER_IMAGE_REPEAT_STRETCH		= 0x0,
	CSS_BORDER_IMAGE_REPEAT_REPEAT		= 0x1,
	CSS_BORDER_IMAGE_REPEAT_ROUND		= 0x2,
	CSS_BORDER_IMAGE_REPEAT_SPACE		= 0x3
};

enum css_transition_property_e {
	CSS_TRANSITION_PROPERTY_INHERIT		= 0x0,
	CSS_TRANSITION_PROPERTY_NONE		= 0x1,
	CSS_TRANSITION_PROPERTY_ALL		= 0x2,
	CSS_TRANSITION_PROPERTY_SET		= 0x3
};
enum css_transition_timing_function_e {
	CSS_TRANSITION_TIMING_FUNCTION_INHERIT	= 0x0,
	CSS_TRANSITION_TIMING_FUNCTION_SET	= 0x1
};
enum css_transition_delay_e {
	CSS_TRANSITION_DELAY_INHERIT		= 0x0,
	CSS_TRANSITION_DELAY_SET		= 0x1
};
enum css_animation_duration_e {
	CSS_ANIMATION_DURATION_INHERIT		= 0x0,
	CSS_ANIMATION_DURATION_SET		= 0x1
};
enum css_animation_timing_function_e {
	CSS_ANIMATION_TIMING_FUNCTION_INHERIT	= 0x0,
	CSS_ANIMATION_TIMING_FUNCTION_SET	= 0x1
};
enum css_animation_delay_e {
	CSS_ANIMATION_DELAY_INHERIT		= 0x0,
	CSS_ANIMATION_DELAY_SET			= 0x1
};
/** An easing function (CSS Easing 1). */
enum css_timing_function_type_e {
	CSS_TIMING_EASE				= 0x0,
	CSS_TIMING_LINEAR			= 0x1,
	CSS_TIMING_EASE_IN			= 0x2,
	CSS_TIMING_EASE_OUT			= 0x3,
	CSS_TIMING_EASE_IN_OUT			= 0x4,
	CSS_TIMING_STEP_START			= 0x5,
	CSS_TIMING_STEP_END			= 0x6,
	CSS_TIMING_CUBIC_BEZIER			= 0x7,	/* four numbers */
	CSS_TIMING_STEPS			= 0x8	/* count, position */
};
enum css_step_position_e {
	CSS_STEP_JUMP_END			= 0x0,	/* also `end` */
	CSS_STEP_JUMP_START			= 0x1,	/* also `start` */
	CSS_STEP_JUMP_NONE			= 0x2,
	CSS_STEP_JUMP_BOTH			= 0x3
};

enum css_translate_e {
	CSS_TRANSLATE_INHERIT			= 0x0,
	CSS_TRANSLATE_NONE			= 0x1,
	CSS_TRANSLATE_SET			= 0x2
};
enum css_scale_e {
	CSS_SCALE_INHERIT			= 0x0,
	CSS_SCALE_NONE				= 0x1,
	CSS_SCALE_SET				= 0x2
};
enum css_rotate_e {
	CSS_ROTATE_INHERIT			= 0x0,
	CSS_ROTATE_NONE				= 0x1,
	CSS_ROTATE_SET				= 0x2
};
enum css_perspective_e {
	CSS_PERSPECTIVE_INHERIT			= 0x0,
	CSS_PERSPECTIVE_NONE			= 0x1,
	CSS_PERSPECTIVE_SET			= 0x2
};
enum css_perspective_origin_e {
	CSS_PERSPECTIVE_ORIGIN_INHERIT		= 0x0,
	CSS_PERSPECTIVE_ORIGIN_SET		= 0x1
};

/* ---- addbatch3.py ------------------------------------------------------ */

/* text-underline-position (CSS Text Decoration 3/4): bits; 0 is auto. */
enum css_text_underline_position_e {
	CSS_TEXT_UNDERLINE_POSITION_INHERIT	= 0x80,
	CSS_TEXT_UNDERLINE_POSITION_AUTO	= 0x0,
	CSS_TEXT_UNDERLINE_POSITION_UNDER	= 0x1,
	CSS_TEXT_UNDERLINE_POSITION_LEFT	= 0x2,
	CSS_TEXT_UNDERLINE_POSITION_RIGHT	= 0x4,
	CSS_TEXT_UNDERLINE_POSITION_FROM_FONT	= 0x8
};

enum css_text_emphasis_style_e {
	CSS_TEXT_EMPHASIS_STYLE_INHERIT		= 0x0,
	CSS_TEXT_EMPHASIS_STYLE_NONE		= 0x1,
	CSS_TEXT_EMPHASIS_STYLE_KEYWORD		= 0x2,	/**< fill + shape */
	CSS_TEXT_EMPHASIS_STYLE_STRING		= 0x3
};
enum css_text_emphasis_fill_e {
	CSS_TEXT_EMPHASIS_FILLED		= 0x0,
	CSS_TEXT_EMPHASIS_OPEN			= 0x1
};
/* The computed shape: a keyword without one computes to circle (section
 * 3.1.1, horizontal typographic mode), so 0 never reaches a client. */
enum css_text_emphasis_shape_e {
	CSS_TEXT_EMPHASIS_SHAPE_DOT		= 0x1,
	CSS_TEXT_EMPHASIS_SHAPE_CIRCLE		= 0x2,
	CSS_TEXT_EMPHASIS_SHAPE_DOUBLE_CIRCLE	= 0x3,
	CSS_TEXT_EMPHASIS_SHAPE_TRIANGLE	= 0x4,
	CSS_TEXT_EMPHASIS_SHAPE_SESAME		= 0x5
};

enum css_text_emphasis_color_e {
	CSS_TEXT_EMPHASIS_COLOR_INHERIT		= 0x0,
	CSS_TEXT_EMPHASIS_COLOR_CURRENT_COLOR	= 0x1,
	CSS_TEXT_EMPHASIS_COLOR_COLOR		= 0x2
};

/* text-emphasis-position: bits; `over right` (the initial value) is 0. */
enum css_text_emphasis_position_e {
	CSS_TEXT_EMPHASIS_POSITION_INHERIT	= 0x80,
	CSS_TEXT_EMPHASIS_POSITION_OVER_RIGHT	= 0x0,
	CSS_TEXT_EMPHASIS_POSITION_UNDER	= 0x1,
	CSS_TEXT_EMPHASIS_POSITION_LEFT		= 0x2
};

/* touch-action (Pointer Events 3): auto, none, or a set of the pan / zoom
 * bits; manipulation is its own bit (it is pan-x pan-y pinch-zoom, spelled
 * as the keyword it was written as). */
enum css_touch_action_e {
	CSS_TOUCH_ACTION_INHERIT		= 0x8000,
	CSS_TOUCH_ACTION_AUTO			= 0x0000,
	CSS_TOUCH_ACTION_NONE			= 0x0001,
	CSS_TOUCH_ACTION_PAN_X			= 0x0002,
	CSS_TOUCH_ACTION_PAN_LEFT		= 0x0004,
	CSS_TOUCH_ACTION_PAN_RIGHT		= 0x0008,
	CSS_TOUCH_ACTION_PAN_Y			= 0x0010,
	CSS_TOUCH_ACTION_PAN_UP			= 0x0020,
	CSS_TOUCH_ACTION_PAN_DOWN		= 0x0040,
	CSS_TOUCH_ACTION_PINCH_ZOOM		= 0x0080,
	CSS_TOUCH_ACTION_MANIPULATION		= 0x0100
};

/* color-scheme (CSS Color Adjust 1): normal, or the schemes named. The
 * custom idents come back as a list from css_computed_color_scheme(). */
enum css_color_scheme_e {
	CSS_COLOR_SCHEME_INHERIT		= 0x80,
	CSS_COLOR_SCHEME_NORMAL			= 0x0,
	CSS_COLOR_SCHEME_LIGHT			= 0x1,
	CSS_COLOR_SCHEME_DARK			= 0x2,
	CSS_COLOR_SCHEME_ONLY			= 0x4,
	CSS_COLOR_SCHEME_CUSTOM			= 0x8	/**< at least one custom ident */
};

/* scrollbar-color (CSS Scrollbars 1): auto, or a thumb and a track colour. */
enum css_scrollbar_color_e {
	CSS_SCROLLBAR_COLOR_INHERIT		= 0x0,
	CSS_SCROLLBAR_COLOR_AUTO		= 0x1,
	CSS_SCROLLBAR_COLOR_COLORS		= 0x2
};
/* One of the two scrollbar colours, or a text-emphasis-color. */
enum css_scrollbar_colour_type_e {
	CSS_SCROLLBAR_COLOUR_CURRENT_COLOR	= 0x0,
	CSS_SCROLLBAR_COLOUR_TRANSPARENT	= 0x1,
	CSS_SCROLLBAR_COLOUR_SET		= 0x2
};

#ifdef __cplusplus
}
#endif

#endif
