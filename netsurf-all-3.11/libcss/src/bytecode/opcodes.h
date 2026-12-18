/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 * Copyright 2008 John-Mark Bell <jmb@netsurf-browser.org>
 */

#ifndef css_bytecode_opcodes_h_
#define css_bytecode_opcodes_h_

#include <libcss/properties.h>

#include <inttypes.h>

enum op_align_content {
	ALIGN_CONTENT_STRETCH		= CSS_ALIGN_CONTENT_STRETCH,
	ALIGN_CONTENT_FLEX_START	= CSS_ALIGN_CONTENT_FLEX_START,
	ALIGN_CONTENT_FLEX_END		= CSS_ALIGN_CONTENT_FLEX_END,
	ALIGN_CONTENT_CENTER		= CSS_ALIGN_CONTENT_CENTER,
	ALIGN_CONTENT_SPACE_BETWEEN	= CSS_ALIGN_CONTENT_SPACE_BETWEEN,
	ALIGN_CONTENT_SPACE_AROUND	= CSS_ALIGN_CONTENT_SPACE_AROUND,
	ALIGN_CONTENT_SPACE_EVENLY	= CSS_ALIGN_CONTENT_SPACE_EVENLY
};

enum op_align_items {
	/* CSS Box Alignment values are numbered here exactly as
	 * enum css_align_items_e numbers them, so the cascade needs no
	 * translation table: the byte the parser emits is the byte the
	 * computed style stores. The `safe` qualifier rides in the same
	 * CSS_ALIGN_SAFE bit. */
	ALIGN_ITEMS_STRETCH		= CSS_ALIGN_ITEMS_STRETCH,
	ALIGN_ITEMS_FLEX_START		= CSS_ALIGN_ITEMS_FLEX_START,
	ALIGN_ITEMS_FLEX_END		= CSS_ALIGN_ITEMS_FLEX_END,
	ALIGN_ITEMS_CENTER		= CSS_ALIGN_ITEMS_CENTER,
	ALIGN_ITEMS_BASELINE		= CSS_ALIGN_ITEMS_BASELINE
};

enum op_align_self {
	ALIGN_SELF_STRETCH		= CSS_ALIGN_SELF_STRETCH,
	ALIGN_SELF_FLEX_START		= CSS_ALIGN_SELF_FLEX_START,
	ALIGN_SELF_FLEX_END		= CSS_ALIGN_SELF_FLEX_END,
	ALIGN_SELF_CENTER		= CSS_ALIGN_SELF_CENTER,
	ALIGN_SELF_BASELINE		= CSS_ALIGN_SELF_BASELINE,
	ALIGN_SELF_AUTO			= CSS_ALIGN_SELF_AUTO
};

enum op_azimuth {
	AZIMUTH_ANGLE			= 0x0080,

	AZIMUTH_LEFTWARDS		= 0x0040,
	AZIMUTH_RIGHTWARDS		= 0x0041,

	AZIMUTH_BEHIND			= (1<<5),
	AZIMUTH_LEFT_SIDE		= 0x0000,
	AZIMUTH_FAR_LEFT		= 0x0001,
	AZIMUTH_LEFT			= 0x0002,
	AZIMUTH_CENTER_LEFT		= 0x0003,
	AZIMUTH_CENTER			= 0x0004,
	AZIMUTH_CENTER_RIGHT		= 0x0005,
	AZIMUTH_RIGHT			= 0x0006,
	AZIMUTH_FAR_RIGHT		= 0x0007,
	AZIMUTH_RIGHT_SIDE		= 0x0008
};

enum op_background_attachment {
	BACKGROUND_ATTACHMENT_FIXED	= 0x0000,
	BACKGROUND_ATTACHMENT_SCROLL	= 0x0001
};

enum op_background_color {
	BACKGROUND_COLOR_TRANSPARENT	= 0x0000,
	BACKGROUND_COLOR_CURRENT_COLOR	= 0x0001,
	BACKGROUND_COLOR_SET		= 0x0080
};

enum op_background_image {
	BACKGROUND_IMAGE_URI		= 0x0080,
	BACKGROUND_IMAGE_NONE		= 0x0000,
	/* A <gradient>; the operand is its interned index. */
	BACKGROUND_IMAGE_GRADIENT	= 0x0001
};

/* TRANSFORM_SET is followed by the function list: one word holding the
 * function type, one holding its argument count, then that many (value, unit)
 * word pairs. The list ends with a CSS_TRANSFORM_FN_END type word. */
enum op_transform {
	TRANSFORM_NONE			= 0x0000,
	TRANSFORM_SET			= 0x0080
};

enum op_mask_image {
	MASK_IMAGE_URI			= 0x0080,
	MASK_IMAGE_NONE			= 0x0000
};

/* BACKGROUND_LAYERS_SET is followed by a word of css_bg_layer_field_e bits
 * naming the fields the declaration is authoritative for -- ORed with
 * BACKGROUND_LAYERS_MERGE when it must be folded into whatever layers are
 * already cascaded rather than replacing them -- then one word holding the
 * layer count, then that many layer records. A record is a word of
 * css_bg_layer_field_e bits followed only by the words the bits ask for, in
 * bit order:
 *
 *   IMAGE       1 word (op_background_image value) + 1 string number if URI
 *   POSITION    4 words (value, unit) x2
 *   SIZE        1 word (op_background_size value) + 4 words if DIMS
 *   REPEAT      1 word
 *   ATTACHMENT  1 word
 *   CLIP        1 word
 *
 * css__make_style_important() walks the same shape; keep the two in step. */
enum op_background_layers {
	BACKGROUND_LAYERS_NONE		= 0x0000,
	BACKGROUND_LAYERS_SET		= 0x0080
};

/* Set in the field word, never in a layer record's own mask. `background` and
 * `background-image` hand the cascade a whole layer list and replace what was
 * there; a comma list written as any other longhand --
 * `background-position: 86% 90%, 50%` -- says something about its own field
 * only, and has to leave the images the neighbouring `background-image`
 * declared alone. */
#define BACKGROUND_LAYERS_MERGE 0x80000000u

enum op_background_position {
	BACKGROUND_POSITION_HORZ_SET	= 0x0080,
	BACKGROUND_POSITION_HORZ_CENTER	= 0x0000,
	BACKGROUND_POSITION_HORZ_RIGHT	= 0x0010,
	BACKGROUND_POSITION_HORZ_LEFT	= 0x0020,

	BACKGROUND_POSITION_VERT_SET	= 0x0008,
	BACKGROUND_POSITION_VERT_CENTER	= 0x0000,
	BACKGROUND_POSITION_VERT_BOTTOM	= 0x0001,
	BACKGROUND_POSITION_VERT_TOP	= 0x0002
};

/* `transform-origin` reuses background-position's axis encoding wholesale:
 * the parser below it is the same code parameterised by property. */
enum op_object_position {
	OBJECT_POSITION_HORZ_SET	= BACKGROUND_POSITION_HORZ_SET,
	OBJECT_POSITION_VERT_SET	= BACKGROUND_POSITION_VERT_SET
};

enum op_transform_origin {
	TRANSFORM_ORIGIN_HORZ_SET	= BACKGROUND_POSITION_HORZ_SET,
	TRANSFORM_ORIGIN_VERT_SET	= BACKGROUND_POSITION_VERT_SET
};

enum op_background_size {
	BACKGROUND_SIZE_AUTO		= 0x0000,
	BACKGROUND_SIZE_COVER		= 0x0001,
	BACKGROUND_SIZE_CONTAIN		= 0x0002,
	/* followed by 4 words: length_a, unit_a, length_b, unit_b;
	 * a negative length encodes `auto` for that component */
	BACKGROUND_SIZE_DIMS		= 0x0003
};

enum op_object_fit {
	OBJECT_FIT_FILL			= 0x0000,
	OBJECT_FIT_CONTAIN		= 0x0001,
	OBJECT_FIT_COVER		= 0x0002,
	OBJECT_FIT_NONE			= 0x0003,
	OBJECT_FIT_SCALE_DOWN		= 0x0004
};

enum op_grid_column_start {
	GRID_COLUMN_START_AUTO		= 0x0000,
	GRID_COLUMN_START_SET		= 0x0080,
	GRID_COLUMN_START_SPAN		= 0x0081,
	/* Named line or area: operand is a string number. */
	GRID_COLUMN_START_NAME		= 0x0082,
	/* A name together with a line number, and `span` with a name:
	 * two operands, the string number then the integer. */
	GRID_COLUMN_START_NAME_SET		= 0x0083,
	GRID_COLUMN_START_SPAN_NAME		= 0x0084
};

enum op_grid_column_end {
	GRID_COLUMN_END_AUTO		= 0x0000,
	GRID_COLUMN_END_SET		= 0x0080,
	GRID_COLUMN_END_SPAN		= 0x0081,
	/* Named line or area: operand is a string number. */
	GRID_COLUMN_END_NAME		= 0x0082,
	/* A name together with a line number, and `span` with a name:
	 * two operands, the string number then the integer. */
	GRID_COLUMN_END_NAME_SET		= 0x0083,
	GRID_COLUMN_END_SPAN_NAME		= 0x0084
};

enum op_grid_row_start {
	GRID_ROW_START_AUTO		= 0x0000,
	GRID_ROW_START_SET		= 0x0080,
	GRID_ROW_START_SPAN		= 0x0081,
	/* Named line or area: operand is a string number. */
	GRID_ROW_START_NAME		= 0x0082,
	/* A name together with a line number, and `span` with a name:
	 * two operands, the string number then the integer. */
	GRID_ROW_START_NAME_SET		= 0x0083,
	GRID_ROW_START_SPAN_NAME		= 0x0084
};

enum op_grid_row_end {
	GRID_ROW_END_AUTO		= 0x0000,
	GRID_ROW_END_SET		= 0x0080,
	GRID_ROW_END_SPAN		= 0x0081,
	/* Named line or area: operand is a string number. */
	GRID_ROW_END_NAME		= 0x0082,
	/* A name together with a line number, and `span` with a name:
	 * two operands, the string number then the integer. */
	GRID_ROW_END_NAME_SET		= 0x0083,
	GRID_ROW_END_SPAN_NAME		= 0x0084
};

/* Shared by grid-template-columns/rows and grid-auto-columns/rows.
 * With _SET the OPV is followed by a sequence of track records:
 * one word (min_type | max_type << 8 | repeat << 16 | GRID_TRACK_HAS_NAME),
 * zero-terminated, where a head with GRID_TRACK_HAS_NAME appends the string
 * number of the line name preceding the track, then LENGTH breadths append
 * (value, unit) word pairs and FR breadths append a single value word. One
 * further word follows the zero terminator: the string number naming the
 * line after the last track, or 0. */
enum op_grid_template {
	GRID_TEMPLATE_NONE		= 0x0000,
	GRID_TEMPLATE_SET		= 0x0080
};

#define GRID_TRACK_HAS_NAME		0x01000000

/* With _SET the OPV is followed by the row count, the column count, and
 * then n_rows * n_cols string numbers in row-major order, 0 for a null
 * cell (`.`). */
enum op_grid_template_areas {
	GRID_TEMPLATE_AREAS_NONE	= 0x0000,
	GRID_TEMPLATE_AREAS_SET		= 0x0080
};

enum op_grid_auto_flow {
	GRID_AUTO_FLOW_ROW		= 0x0000,
	GRID_AUTO_FLOW_COLUMN		= 0x0001,
	GRID_AUTO_FLOW_ROW_DENSE	= 0x0002,
	GRID_AUTO_FLOW_COLUMN_DENSE	= 0x0003
};

/* The single-axis longhands. Their values are the shorthand's, so the
 * cascade below can hand them straight to the same slot. */
enum op_background_position_x {
	BACKGROUND_POSITION_X_SET	= BACKGROUND_POSITION_HORZ_SET,
	BACKGROUND_POSITION_X_CENTER	= BACKGROUND_POSITION_HORZ_CENTER,
	BACKGROUND_POSITION_X_RIGHT	= BACKGROUND_POSITION_HORZ_RIGHT,
	BACKGROUND_POSITION_X_LEFT	= BACKGROUND_POSITION_HORZ_LEFT
};

enum op_background_position_y {
	BACKGROUND_POSITION_Y_SET	= BACKGROUND_POSITION_VERT_SET,
	BACKGROUND_POSITION_Y_CENTER	= BACKGROUND_POSITION_VERT_CENTER,
	BACKGROUND_POSITION_Y_BOTTOM	= BACKGROUND_POSITION_VERT_BOTTOM,
	BACKGROUND_POSITION_Y_TOP	= BACKGROUND_POSITION_VERT_TOP
};

/* The four one-keyword values keep their codes. Any other combination of the
 * two-value <repeat-style> syntax (CSS Backgrounds 3 section 3.4) is the AXES
 * form: 0x8 | horizontal << 2 | vertical, each axis a css_bg_repeat_axis_e.
 * The parser normalises: a pair that has a one-keyword spelling (repeat
 * no-repeat is repeat-x) is emitted as that keyword, so the AXES form always
 * involves space or round. The public enum uses the same numbers. */
enum op_background_repeat {
	BACKGROUND_REPEAT_NO_REPEAT	= 0x0000,
	BACKGROUND_REPEAT_REPEAT_X	= 0x0001,
	BACKGROUND_REPEAT_REPEAT_Y	= 0x0002,
	BACKGROUND_REPEAT_REPEAT	= 0x0003,
	BACKGROUND_REPEAT_AXES		= 0x0008
};
enum op_background_repeat_axis {
	BG_REPEAT_AXIS_REPEAT		= 0x0,
	BG_REPEAT_AXIS_NO_REPEAT	= 0x1,
	BG_REPEAT_AXIS_SPACE		= 0x2,
	BG_REPEAT_AXIS_ROUND		= 0x3
};

enum op_border_collapse {
	BORDER_COLLAPSE_SEPARATE	= 0x0000,
	BORDER_COLLAPSE_COLLAPSE	= 0x0001
};

enum op_border_spacing {
	BORDER_SPACING_SET		= 0x0080
};

/* One per corner; the value carries a horizontal and a vertical radius. */
enum op_border_radius {
	BORDER_RADIUS_SET		= 0x0080
};

enum op_border_color {
	BORDER_COLOR_TRANSPARENT	= 0x0000,
	BORDER_COLOR_CURRENT_COLOR	= 0x0001,
	BORDER_COLOR_SET		= 0x0080
};

enum op_border_style {
	BORDER_STYLE_NONE		= 0x0000,
	BORDER_STYLE_HIDDEN		= 0x0001,
	BORDER_STYLE_DOTTED		= 0x0002,
	BORDER_STYLE_DASHED		= 0x0003,
	BORDER_STYLE_SOLID		= 0x0004,
	BORDER_STYLE_DOUBLE		= 0x0005,
	BORDER_STYLE_GROOVE		= 0x0006,
	BORDER_STYLE_RIDGE		= 0x0007,
	BORDER_STYLE_INSET		= 0x0008,
	BORDER_STYLE_OUTSET		= 0x0009
};

enum op_border_width {
	BORDER_WIDTH_SET		= 0x0080,
	BORDER_WIDTH_THIN		= 0x0000,
	BORDER_WIDTH_MEDIUM		= 0x0001,
	BORDER_WIDTH_THICK		= 0x0002
};

enum op_bottom {
	BOTTOM_SET			= 0x0080,
	BOTTOM_AUTO			= 0x0000
};

enum op_box_sizing {
	BOX_SIZING_CONTENT_BOX		= 0x0000,
	BOX_SIZING_BORDER_BOX		= 0x0001
};

enum op_break_after {
	BREAK_AFTER_AUTO		= 0x0000,
	BREAK_AFTER_ALWAYS		= 0x0001,
	BREAK_AFTER_AVOID		= 0x0002,
	BREAK_AFTER_LEFT		= 0x0003,
	BREAK_AFTER_RIGHT		= 0x0004,
	BREAK_AFTER_PAGE		= 0x0005,
	BREAK_AFTER_COLUMN		= 0x0006,
	BREAK_AFTER_AVOID_PAGE		= 0x0007,
	BREAK_AFTER_AVOID_COLUMN	= 0x0008,
	BREAK_AFTER_RECTO		= 0x0009,
	BREAK_AFTER_VERSO		= 0x000a,
	BREAK_AFTER_REGION		= 0x000b,
	BREAK_AFTER_AVOID_REGION	= 0x000c
};

enum op_break_before {
	BREAK_BEFORE_AUTO		= 0x0000,
	BREAK_BEFORE_ALWAYS		= 0x0001,
	BREAK_BEFORE_AVOID		= 0x0002,
	BREAK_BEFORE_LEFT		= 0x0003,
	BREAK_BEFORE_RIGHT		= 0x0004,
	BREAK_BEFORE_PAGE		= 0x0005,
	BREAK_BEFORE_COLUMN		= 0x0006,
	BREAK_BEFORE_AVOID_PAGE		= 0x0007,
	BREAK_BEFORE_AVOID_COLUMN	= 0x0008,
	BREAK_BEFORE_RECTO		= 0x0009,
	BREAK_BEFORE_VERSO		= 0x000a,
	BREAK_BEFORE_REGION		= 0x000b,
	BREAK_BEFORE_AVOID_REGION	= 0x000c
};

enum op_break_inside {
	BREAK_INSIDE_AUTO		= 0x0000,
	BREAK_INSIDE_AVOID		= 0x0001,
	BREAK_INSIDE_AVOID_PAGE		= 0x0002,
	BREAK_INSIDE_AVOID_COLUMN	= 0x0003,
	BREAK_INSIDE_AVOID_REGION	= 0x0004
};

enum op_caption_side {
	CAPTION_SIDE_TOP		= 0x0000,
	CAPTION_SIDE_BOTTOM		= 0x0001
};

enum op_clear {
	CLEAR_NONE			= 0x0000,
	CLEAR_LEFT			= 0x0001,
	CLEAR_RIGHT			= 0x0002,
	CLEAR_BOTH			= 0x0003
};

enum op_clip {
	CLIP_SHAPE_MASK			= 0x0087,
	CLIP_SHAPE_RECT			= 0x0080,

	CLIP_RECT_TOP_AUTO		= 0x0008,
	CLIP_RECT_RIGHT_AUTO		= 0x0010,
	CLIP_RECT_BOTTOM_AUTO		= 0x0020,
	CLIP_RECT_LEFT_AUTO		= 0x0040,

	CLIP_AUTO			= 0x0000
};

enum op_color {
	COLOR_TRANSPARENT		= 0x0000,
	COLOR_CURRENT_COLOR		= 0x0001,
	COLOR_SET			= 0x0080
};

/* SVG paint (SVG 1.1 11.3). The colour values share op_color's encoding so
 * that css__parse_colour_specifier()'s result can be used verbatim; `none` is
 * the one addition. */
enum op_fill {
	FILL_TRANSPARENT		= COLOR_TRANSPARENT,
	FILL_CURRENT_COLOR		= COLOR_CURRENT_COLOR,
	FILL_NONE			= 0x0002,
	FILL_SET			= COLOR_SET
};

enum op_stroke {
	STROKE_TRANSPARENT		= COLOR_TRANSPARENT,
	STROKE_CURRENT_COLOR		= COLOR_CURRENT_COLOR,
	STROKE_NONE			= 0x0002,
	STROKE_SET			= COLOR_SET
};

enum op_column_count {
	COLUMN_COUNT_AUTO		= 0x0000,
	COLUMN_COUNT_SET		= 0x0080
};

enum op_column_fill {
	COLUMN_FILL_BALANCE		= 0x0000,
	COLUMN_FILL_AUTO		= 0x0001
};

enum op_column_gap {
	COLUMN_GAP_NORMAL		= 0x0000,
	COLUMN_GAP_SET			= 0x0080
};

enum op_row_gap {
	ROW_GAP_NORMAL			= 0x0000,
	ROW_GAP_SET			= 0x0080
};

enum op_column_rule_color {
	COLUMN_RULE_COLOR_TRANSPARENT	= COLOR_TRANSPARENT,
	COLUMN_RULE_COLOR_CURRENT_COLOR	= COLOR_CURRENT_COLOR,
	COLUMN_RULE_COLOR_SET		= COLOR_SET
};

enum op_column_rule_style {
	COLUMN_RULE_STYLE_NONE		= BORDER_STYLE_NONE,
	COLUMN_RULE_STYLE_HIDDEN	= BORDER_STYLE_HIDDEN,
	COLUMN_RULE_STYLE_DOTTED	= BORDER_STYLE_DOTTED,
	COLUMN_RULE_STYLE_DASHED	= BORDER_STYLE_DASHED,
	COLUMN_RULE_STYLE_SOLID		= BORDER_STYLE_SOLID,
	COLUMN_RULE_STYLE_DOUBLE	= BORDER_STYLE_DOUBLE,
	COLUMN_RULE_STYLE_GROOVE	= BORDER_STYLE_GROOVE,
	COLUMN_RULE_STYLE_RIDGE		= BORDER_STYLE_RIDGE,
	COLUMN_RULE_STYLE_INSET		= BORDER_STYLE_INSET,
	COLUMN_RULE_STYLE_OUTSET	= BORDER_STYLE_OUTSET
};

enum op_column_rule_width {
	COLUMN_RULE_WIDTH_SET		= BORDER_WIDTH_SET,
	COLUMN_RULE_WIDTH_THIN		= BORDER_WIDTH_THIN,
	COLUMN_RULE_WIDTH_MEDIUM	= BORDER_WIDTH_MEDIUM,
	COLUMN_RULE_WIDTH_THICK		= BORDER_WIDTH_THICK
};

enum op_column_span {
	COLUMN_SPAN_NONE		= 0x0000,
	COLUMN_SPAN_ALL			= 0x0001
};

enum op_column_width {
	COLUMN_WIDTH_AUTO		= 0x0000,
	COLUMN_WIDTH_SET		= 0x0080
};

enum op_content {
	CONTENT_STRING			= 0x0080,
	CONTENT_URI			= 0x0081,
	CONTENT_COUNTER			= 0x0082,
	CONTENT_COUNTERS		= 0x0083,
	CONTENT_ATTR			= 0x0084,

	CONTENT_COUNTER_STYLE_SHIFT	= 8,
	CONTENT_COUNTERS_STYLE_SHIFT	= 8,

	CONTENT_NORMAL			= 0x0000,
	CONTENT_NONE			= 0x0001,
	CONTENT_OPEN_QUOTE		= 0x0002,
	CONTENT_CLOSE_QUOTE		= 0x0003,
	CONTENT_NO_OPEN_QUOTE		= 0x0004,
	CONTENT_NO_CLOSE_QUOTE		= 0x0005
};

enum op_counter_increment {
	COUNTER_INCREMENT_NAMED		= 0x0080,

	COUNTER_INCREMENT_NONE		= 0x0000
};

enum op_counter_reset {
	COUNTER_RESET_NAMED		= 0x0080,

	COUNTER_RESET_NONE		= 0x0000
};

enum op_cue_after {
	CUE_AFTER_URI			= 0x0080,
	CUE_AFTER_NONE			= 0x0000
};

enum op_cue_before {
	CUE_BEFORE_URI			= 0x0080,
	CUE_BEFORE_NONE			= 0x0000
};

enum op_cursor {
	CURSOR_URI			= 0x0080,

	CURSOR_AUTO			= 0x0000,
	CURSOR_CROSSHAIR		= 0x0001,
	CURSOR_DEFAULT			= 0x0002,
	CURSOR_POINTER			= 0x0003,
	CURSOR_MOVE			= 0x0004,
	CURSOR_E_RESIZE			= 0x0005,
	CURSOR_NE_RESIZE		= 0x0006,
	CURSOR_NW_RESIZE		= 0x0007,
	CURSOR_N_RESIZE			= 0x0008,
	CURSOR_SE_RESIZE		= 0x0009,
	CURSOR_SW_RESIZE		= 0x000a,
	CURSOR_S_RESIZE			= 0x000b,
	CURSOR_W_RESIZE			= 0x000c,
	CURSOR_TEXT			= 0x000d,
	CURSOR_WAIT			= 0x000e,
	CURSOR_HELP			= 0x000f,
	CURSOR_PROGRESS			= 0x0010,
	CURSOR_NONE			= 0x0011,
	CURSOR_CONTEXT_MENU		= 0x0012,
	CURSOR_CELL			= 0x0013,
	CURSOR_VERTICAL_TEXT		= 0x0014,
	CURSOR_ALIAS			= 0x0015,
	CURSOR_COPY			= 0x0016,
	CURSOR_NO_DROP			= 0x0017,
	CURSOR_NOT_ALLOWED		= 0x0018,
	CURSOR_EW_RESIZE		= 0x0019,
	CURSOR_NS_RESIZE		= 0x001a,
	CURSOR_NESW_RESIZE		= 0x001b,
	CURSOR_NWSE_RESIZE		= 0x001c,
	CURSOR_COL_RESIZE		= 0x001d,
	CURSOR_ROW_RESIZE		= 0x001e,
	CURSOR_ALL_SCROLL		= 0x001f,
	CURSOR_GRAB			= 0x0020,
	CURSOR_GRABBING			= 0x0021,
	CURSOR_ZOOM_IN			= 0x0022,
	CURSOR_ZOOM_OUT			= 0x0023
};

enum op_direction {
	DIRECTION_LTR			= 0x0000,
	DIRECTION_RTL			= 0x0001
};

enum op_display {
	DISPLAY_INLINE			= 0x0000,
	DISPLAY_BLOCK			= 0x0001,
	DISPLAY_LIST_ITEM		= 0x0002,
	DISPLAY_RUN_IN			= 0x0003,
	DISPLAY_INLINE_BLOCK		= 0x0004,
	DISPLAY_TABLE			= 0x0005,
	DISPLAY_INLINE_TABLE		= 0x0006,
	DISPLAY_TABLE_ROW_GROUP		= 0x0007,
	DISPLAY_TABLE_HEADER_GROUP	= 0x0008,
	DISPLAY_TABLE_FOOTER_GROUP	= 0x0009,
	DISPLAY_TABLE_ROW		= 0x000a,
	DISPLAY_TABLE_COLUMN_GROUP	= 0x000b,
	DISPLAY_TABLE_COLUMN		= 0x000c,
	DISPLAY_TABLE_CELL		= 0x000d,
	DISPLAY_TABLE_CAPTION		= 0x000e,
	DISPLAY_NONE			= 0x000f,
	DISPLAY_FLEX			= 0x0010,
	DISPLAY_INLINE_FLEX		= 0x0011,
	DISPLAY_GRID			= 0x0012,
	DISPLAY_INLINE_GRID		= 0x0013,
	DISPLAY_CONTENTS		= 0x0014,
	DISPLAY_FLOW_ROOT		= 0x0015
};

enum op_elevation {
	ELEVATION_ANGLE			= 0x0080,
	ELEVATION_BELOW			= 0x0000,
	ELEVATION_LEVEL			= 0x0001,
	ELEVATION_ABOVE			= 0x0002,
	ELEVATION_HIGHER		= 0x0003,
	ELEVATION_LOWER			= 0x0004
};

enum op_empty_cells {
	EMPTY_CELLS_SHOW		= 0x0000,
	EMPTY_CELLS_HIDE		= 0x0001
};

enum op_fill_opacity {
	FILL_OPACITY_SET		= 0x0080
};


enum op_flex_basis {
	FLEX_BASIS_AUTO			= 0x0000,
	FLEX_BASIS_CONTENT		= 0x0001,
	FLEX_BASIS_MIN_CONTENT		= 0x0002,
	FLEX_BASIS_MAX_CONTENT		= 0x0003,
	FLEX_BASIS_FIT_CONTENT		= 0x0004,
	FLEX_BASIS_STRETCH		= 0x0005,
	FLEX_BASIS_SET			= 0x0080,
	FLEX_BASIS_FIT_CONTENT_LEN	= 0x0081	/* fit-content(<lp>) */
};

enum op_flex_direction {
	FLEX_DIRECTION_ROW		= 0x0000,
	FLEX_DIRECTION_ROW_REVERSE	= 0x0001,
	FLEX_DIRECTION_COLUMN		= 0x0002,
	FLEX_DIRECTION_COLUMN_REVERSE	= 0x0003
};

enum op_flex_grow {
	FLEX_GROW_SET			= 0x0080
};

enum op_flex_shrink {
	FLEX_SHRINK_SET			= 0x0080
};

enum op_flex_wrap {
	FLEX_WRAP_NOWRAP		= 0x0000,
	FLEX_WRAP_WRAP			= 0x0001,
	FLEX_WRAP_WRAP_REVERSE		= 0x0002
};

enum op_overflow_wrap {
	OVERFLOW_WRAP_NORMAL		= 0x0000,
	OVERFLOW_WRAP_BREAK_WORD	= 0x0001,
	OVERFLOW_WRAP_ANYWHERE		= 0x0002
};

enum op_float {
	FLOAT_LEFT			= 0x0000,
	FLOAT_RIGHT			= 0x0001,
	FLOAT_NONE			= 0x0002
};

enum op_font_family {
	FONT_FAMILY_STRING		= 0x0080,
	FONT_FAMILY_IDENT_LIST		= 0x0081,

	FONT_FAMILY_END			= 0x0000,

	FONT_FAMILY_SERIF		= 0x0001,
	FONT_FAMILY_SANS_SERIF		= 0x0002,
	FONT_FAMILY_CURSIVE		= 0x0003,
	FONT_FAMILY_FANTASY		= 0x0004,
	FONT_FAMILY_MONOSPACE		= 0x0005
};

enum op_font_size {
	FONT_SIZE_DIMENSION		= 0x0080,

	FONT_SIZE_XX_SMALL		= 0x0000,
	FONT_SIZE_X_SMALL		= 0x0001,
	FONT_SIZE_SMALL			= 0x0002,
	FONT_SIZE_MEDIUM		= 0x0003,
	FONT_SIZE_LARGE			= 0x0004,
	FONT_SIZE_X_LARGE		= 0x0005,
	FONT_SIZE_XX_LARGE		= 0x0006,
	FONT_SIZE_LARGER		= 0x0007,
	FONT_SIZE_SMALLER		= 0x0008
};

enum op_font_style {
	FONT_STYLE_NORMAL		= 0x0000,
	FONT_STYLE_ITALIC		= 0x0001,
	FONT_STYLE_OBLIQUE		= 0x0002
};

enum op_font_variant {
	FONT_VARIANT_NORMAL		= 0x0000,
	FONT_VARIANT_SMALL_CAPS		= 0x0001
};

enum op_font_weight {
	FONT_WEIGHT_NORMAL		= 0x0000,
	FONT_WEIGHT_BOLD		= 0x0001,
	FONT_WEIGHT_BOLDER		= 0x0002,
	FONT_WEIGHT_LIGHTER		= 0x0003,
	FONT_WEIGHT_100			= 0x0004,
	FONT_WEIGHT_200			= 0x0005,
	FONT_WEIGHT_300			= 0x0006,
	FONT_WEIGHT_400			= 0x0007,
	FONT_WEIGHT_500			= 0x0008,
	FONT_WEIGHT_600			= 0x0009,
	FONT_WEIGHT_700			= 0x000a,
	FONT_WEIGHT_800			= 0x000b,
	FONT_WEIGHT_900			= 0x000c
};

enum op_height {
	HEIGHT_SET			= 0x0080,
	HEIGHT_AUTO			= 0x0000,
	HEIGHT_FIT_CONTENT              = 0x0001,
	HEIGHT_MIN_CONTENT              = 0x0002,
	HEIGHT_MAX_CONTENT              = 0x0003,
	HEIGHT_STRETCH                  = 0x0004,
	/* fit-content(<length-percentage>): length + unit follow, as for SET. */
	HEIGHT_FIT_CONTENT_LEN		= 0x0081
};

enum op_justify_content {
	JUSTIFY_CONTENT_FLEX_START	= CSS_JUSTIFY_CONTENT_FLEX_START,
	JUSTIFY_CONTENT_FLEX_END	= CSS_JUSTIFY_CONTENT_FLEX_END,
	JUSTIFY_CONTENT_CENTER		= CSS_JUSTIFY_CONTENT_CENTER,
	JUSTIFY_CONTENT_SPACE_BETWEEN	= CSS_JUSTIFY_CONTENT_SPACE_BETWEEN,
	JUSTIFY_CONTENT_SPACE_AROUND	= CSS_JUSTIFY_CONTENT_SPACE_AROUND,
	JUSTIFY_CONTENT_SPACE_EVENLY	= CSS_JUSTIFY_CONTENT_SPACE_EVENLY
};

enum op_left {
	LEFT_SET			= BOTTOM_SET,
	LEFT_AUTO			= BOTTOM_AUTO
};

enum op_letter_spacing {
	LETTER_SPACING_SET		= 0x0080,
	LETTER_SPACING_NORMAL		= 0x0000
};

enum op_line_height {
	LINE_HEIGHT_NUMBER		= 0x0080,
	LINE_HEIGHT_DIMENSION		= 0x0081,
	LINE_HEIGHT_NORMAL		= 0x0000
};

enum op_list_style_image {
	LIST_STYLE_IMAGE_URI		= 0x0080,
	LIST_STYLE_IMAGE_NONE		= 0x0000
};

enum op_list_style_position {
	LIST_STYLE_POSITION_INSIDE	= 0x0000,
	LIST_STYLE_POSITION_OUTSIDE	= 0x0001
};

enum op_list_style_type {
	LIST_STYLE_TYPE_DISC		= 0x0000,
	LIST_STYLE_TYPE_CIRCLE		= 0x0001,
	LIST_STYLE_TYPE_SQUARE		= 0x0002,
	LIST_STYLE_TYPE_DECIMAL		= 0x0003,
	LIST_STYLE_TYPE_DECIMAL_LEADING_ZERO	= 0x0004,
	LIST_STYLE_TYPE_LOWER_ROMAN	= 0x0005,
	LIST_STYLE_TYPE_UPPER_ROMAN	= 0x0006,
	LIST_STYLE_TYPE_LOWER_GREEK	= 0x0007,
	LIST_STYLE_TYPE_LOWER_LATIN	= 0x0008,
	LIST_STYLE_TYPE_UPPER_LATIN	= 0x0009,
	LIST_STYLE_TYPE_ARMENIAN	= 0x000a,
	LIST_STYLE_TYPE_GEORGIAN	= 0x000b,
	LIST_STYLE_TYPE_LOWER_ALPHA	= 0x000c,
	LIST_STYLE_TYPE_UPPER_ALPHA	= 0x000d,
	LIST_STYLE_TYPE_NONE		= 0x000e,
	LIST_STYLE_TYPE_BINARY		= 0x000f,
	LIST_STYLE_TYPE_OCTAL		= 0x0010,
	LIST_STYLE_TYPE_LOWER_HEXADECIMAL	= 0x0011,
	LIST_STYLE_TYPE_UPPER_HEXADECIMAL	= 0x0012,
	LIST_STYLE_TYPE_ARABIC_INDIC	= 0x0013,
	LIST_STYLE_TYPE_LOWER_ARMENIAN	= 0x0014,
	LIST_STYLE_TYPE_UPPER_ARMENIAN	= 0x0015,
	LIST_STYLE_TYPE_BENGALI		= 0x0016,
	LIST_STYLE_TYPE_CAMBODIAN	= 0x0017,
	LIST_STYLE_TYPE_KHMER		= 0x0018,
	LIST_STYLE_TYPE_CJK_DECIMAL	= 0x0019,
	LIST_STYLE_TYPE_DEVANAGARI	= 0x001a,
	LIST_STYLE_TYPE_GUJARATI	= 0x001b,
	LIST_STYLE_TYPE_GURMUKHI	= 0x001c,
	LIST_STYLE_TYPE_HEBREW		= 0x001d,
	LIST_STYLE_TYPE_KANNADA		= 0x001e,
	LIST_STYLE_TYPE_LAO		= 0x001f,
	LIST_STYLE_TYPE_MALAYALAM	= 0x0020,
	LIST_STYLE_TYPE_MONGOLIAN	= 0x0021,
	LIST_STYLE_TYPE_MYANMAR		= 0x0022,
	LIST_STYLE_TYPE_ORIYA		= 0x0023,
	LIST_STYLE_TYPE_PERSIAN		= 0x0024,
	LIST_STYLE_TYPE_TAMIL		= 0x0025,
	LIST_STYLE_TYPE_TELUGU		= 0x0026,
	LIST_STYLE_TYPE_THAI		= 0x0027,
	LIST_STYLE_TYPE_TIBETAN		= 0x0028,
	LIST_STYLE_TYPE_CJK_EARTHLY_BRANCH	= 0x0029,
	LIST_STYLE_TYPE_CJK_HEAVENLY_STEM	= 0x002a,
	LIST_STYLE_TYPE_HIAGANA		= 0x002b,
	LIST_STYLE_TYPE_HIAGANA_IROHA	= 0x002c,
	LIST_STYLE_TYPE_KATAKANA	= 0x002d,
	LIST_STYLE_TYPE_KATAKANA_IROHA	= 0x002e,
	LIST_STYLE_TYPE_JAPANESE_INFORMAL	= 0x002f,
	LIST_STYLE_TYPE_JAPANESE_FORMAL	= 0x0030,
	LIST_STYLE_TYPE_KOREAN_HANGUL_FORMAL	= 0x0031,
	LIST_STYLE_TYPE_KOREAN_HANJA_INFORMAL	= 0x0032,
	LIST_STYLE_TYPE_KOREAN_HANJA_FORMAL	= 0x0033
};

enum op_margin {
	MARGIN_SET			= 0x0080,
	MARGIN_AUTO			= 0x0000
};

enum op_max_height {
	MAX_HEIGHT_SET			= 0x0080,
	MAX_HEIGHT_NONE			= 0x0000,
	MAX_HEIGHT_FIT_CONTENT          = 0x0001,
	MAX_HEIGHT_MIN_CONTENT          = 0x0002,
	MAX_HEIGHT_MAX_CONTENT          = 0x0003,
	MAX_HEIGHT_STRETCH              = 0x0004,
	/* fit-content(<length-percentage>): length + unit follow, as for SET. */
	MAX_HEIGHT_FIT_CONTENT_LEN		= 0x0081
};

enum op_max_width {
	MAX_WIDTH_SET			= 0x0080,
	MAX_WIDTH_NONE			= 0x0000,
	MAX_WIDTH_FIT_CONTENT           = 0x0001,
	MAX_WIDTH_MIN_CONTENT           = 0x0002,
	MAX_WIDTH_MAX_CONTENT           = 0x0003,
	MAX_WIDTH_STRETCH               = 0x0004,
	/* fit-content(<length-percentage>): length + unit follow, as for SET. */
	MAX_WIDTH_FIT_CONTENT_LEN		= 0x0081
};

enum op_min_height {
	MIN_HEIGHT_SET			= 0x0080,
	MIN_HEIGHT_AUTO			= 0x0000,
	MIN_HEIGHT_FIT_CONTENT          = 0x0001,
	MIN_HEIGHT_MIN_CONTENT          = 0x0002,
	MIN_HEIGHT_MAX_CONTENT          = 0x0003,
	MIN_HEIGHT_STRETCH              = 0x0004,
	/* fit-content(<length-percentage>): length + unit follow, as for SET. */
	MIN_HEIGHT_FIT_CONTENT_LEN		= 0x0081
};

enum op_min_width {
	MIN_WIDTH_SET			= 0x0080,
	MIN_WIDTH_AUTO			= 0x0000,
	MIN_WIDTH_FIT_CONTENT		= 0x0001,
	MIN_WIDTH_MIN_CONTENT           = 0x0002,
	MIN_WIDTH_MAX_CONTENT           = 0x0003,
	MIN_WIDTH_STRETCH               = 0x0004,
	/* fit-content(<length-percentage>): length + unit follow, as for SET. */
	MIN_WIDTH_FIT_CONTENT_LEN		= 0x0081
};

enum op_opacity {
	OPACITY_SET			= 0x0080
};

enum op_order {
	ORDER_SET			= 0x0080
};

enum op_orphans {
	ORPHANS_SET			= 0x0080
};

enum op_accent_color {
	ACCENT_COLOR_AUTO		= 0x0002,
	ACCENT_COLOR_TRANSPARENT	= COLOR_TRANSPARENT,
	ACCENT_COLOR_CURRENT_COLOR	= COLOR_CURRENT_COLOR,
	ACCENT_COLOR_SET		= COLOR_SET
};

enum op_outline_color {
	OUTLINE_COLOR_TRANSPARENT	= 0x0000,
	OUTLINE_COLOR_CURRENT_COLOR	= 0x0001,
	OUTLINE_COLOR_INVERT		= 0x0002,
	OUTLINE_COLOR_SET		= 0x0080
};

enum op_outline_style {
	OUTLINE_STYLE_NONE		= BORDER_STYLE_NONE,
	OUTLINE_STYLE_HIDDEN		= BORDER_STYLE_HIDDEN,
	OUTLINE_STYLE_DOTTED		= BORDER_STYLE_DOTTED,
	OUTLINE_STYLE_DASHED		= BORDER_STYLE_DASHED,
	OUTLINE_STYLE_SOLID		= BORDER_STYLE_SOLID,
	OUTLINE_STYLE_DOUBLE		= BORDER_STYLE_DOUBLE,
	OUTLINE_STYLE_GROOVE		= BORDER_STYLE_GROOVE,
	OUTLINE_STYLE_RIDGE		= BORDER_STYLE_RIDGE,
	OUTLINE_STYLE_INSET		= BORDER_STYLE_INSET,
	OUTLINE_STYLE_OUTSET		= BORDER_STYLE_OUTSET,
	OUTLINE_STYLE_AUTO		= BORDER_STYLE_OUTSET + 1
};

enum op_outline_width {
	OUTLINE_WIDTH_SET		= BORDER_WIDTH_SET,
	OUTLINE_WIDTH_THIN		= BORDER_WIDTH_THIN,
	OUTLINE_WIDTH_MEDIUM		= BORDER_WIDTH_MEDIUM,
	OUTLINE_WIDTH_THICK		= BORDER_WIDTH_THICK
};

enum op_overflow {
	OVERFLOW_VISIBLE		= 0x0000,
	OVERFLOW_HIDDEN			= 0x0001,
	OVERFLOW_SCROLL			= 0x0002,
	OVERFLOW_AUTO			= 0x0003,
	OVERFLOW_CLIP			= 0x0004
};

enum op_padding {
	PADDING_SET			= 0x0080
};

enum op_page_break_after {
	PAGE_BREAK_AFTER_AUTO		= 0x0000,
	PAGE_BREAK_AFTER_ALWAYS		= 0x0001,
	PAGE_BREAK_AFTER_AVOID		= 0x0002,
	PAGE_BREAK_AFTER_LEFT		= 0x0003,
	PAGE_BREAK_AFTER_RIGHT		= 0x0004
};

enum op_page_break_before {
	PAGE_BREAK_BEFORE_AUTO		= 0x0000,
	PAGE_BREAK_BEFORE_ALWAYS	= 0x0001,
	PAGE_BREAK_BEFORE_AVOID		= 0x0002,
	PAGE_BREAK_BEFORE_LEFT		= 0x0003,
	PAGE_BREAK_BEFORE_RIGHT		= 0x0004
};

enum op_page_break_inside {
	PAGE_BREAK_INSIDE_AUTO		= 0x0000,
	PAGE_BREAK_INSIDE_AVOID		= 0x0001
};

enum op_pause_after {
	PAUSE_AFTER_SET			= 0x0080
};

enum op_pause_before {
	PAUSE_BEFORE_SET		= 0x0080
};

enum op_pitch_range {
	PITCH_RANGE_SET			= 0x0080
};

enum op_pitch {
	PITCH_FREQUENCY			= 0x0080,

	PITCH_X_LOW			= 0x0000,
	PITCH_LOW			= 0x0001,
	PITCH_MEDIUM			= 0x0002,
	PITCH_HIGH			= 0x0003,
	PITCH_X_HIGH			= 0x0004
};

enum op_play_during {
	PLAY_DURING_TYPE_MASK		= 0x009f,
	PLAY_DURING_URI			= 0x0080,
	PLAY_DURING_MIX			= (1<<6),
	PLAY_DURING_REPEAT		= (1<<5),

	PLAY_DURING_AUTO		= 0x0000,
	PLAY_DURING_NONE		= 0x0001
};

enum op_position {
	POSITION_STATIC			= 0x0000,
	POSITION_RELATIVE		= 0x0001,
	POSITION_ABSOLUTE		= 0x0002,
	POSITION_FIXED			= 0x0003,
	POSITION_STICKY			= 0x0004
};

enum op_quotes {
	QUOTES_STRING			= 0x0080,

	QUOTES_NONE			= 0x0000
};

enum op_richness {
	RICHNESS_SET			= 0x0080
};

enum op_right {
	RIGHT_SET			= BOTTOM_SET,
	RIGHT_AUTO			= BOTTOM_AUTO
};

enum op_speak_header {
	SPEAK_HEADER_ONCE		= 0x0000,
	SPEAK_HEADER_ALWAYS		= 0x0001
};

enum op_speak_numeral {
	SPEAK_NUMERAL_DIGITS		= 0x0000,
	SPEAK_NUMERAL_CONTINUOUS	= 0x0001
};

enum op_speak_punctuation {
	SPEAK_PUNCTUATION_CODE		= 0x0000,
	SPEAK_PUNCTUATION_NONE		= 0x0001
};

enum op_speak {
	SPEAK_NORMAL			= 0x0000,
	SPEAK_NONE			= 0x0001,
	SPEAK_SPELL_OUT			= 0x0002
};

enum op_speech_rate {
	SPEECH_RATE_SET			= 0x0080,

	SPEECH_RATE_X_SLOW		= 0x0000,
	SPEECH_RATE_SLOW		= 0x0001,
	SPEECH_RATE_MEDIUM		= 0x0002,
	SPEECH_RATE_FAST		= 0x0003,
	SPEECH_RATE_X_FAST		= 0x0004,
	SPEECH_RATE_FASTER		= 0x0005,
	SPEECH_RATE_SLOWER		= 0x0006
};

enum op_stress {
	STRESS_SET			= 0x0080
};

enum op_stroke_opacity {
	STROKE_OPACITY_SET		= 0x0080
};

enum op_table_layout {
	TABLE_LAYOUT_AUTO		= 0x0000,
	TABLE_LAYOUT_FIXED		= 0x0001
};

enum op_text_align {
	TEXT_ALIGN_LEFT			= 0x0000,
	TEXT_ALIGN_RIGHT		= 0x0001,
	TEXT_ALIGN_CENTER		= 0x0002,
	TEXT_ALIGN_JUSTIFY		= 0x0003,
	TEXT_ALIGN_LIBCSS_LEFT		= 0x0004,
	TEXT_ALIGN_LIBCSS_CENTER	= 0x0005,
	TEXT_ALIGN_LIBCSS_RIGHT		= 0x0006,
	/* CSS Text 3 logical values. `start` is what `text-align`'s initial
	 * value already means, so it computes to CSS_TEXT_ALIGN_DEFAULT; only
	 * `end` needs a value of its own. */
	TEXT_ALIGN_START		= 0x0007,
	TEXT_ALIGN_END			= 0x0008
};

enum op_text_decoration {
	TEXT_DECORATION_NONE		= 0x0000,

	TEXT_DECORATION_BLINK		= (1<<3),
	TEXT_DECORATION_LINE_THROUGH	= (1<<2),
	TEXT_DECORATION_OVERLINE	= (1<<1),
	TEXT_DECORATION_UNDERLINE	= (1<<0)
};

enum op_text_indent {
	TEXT_INDENT_SET			= 0x0080
};

enum op_text_transform {
	TEXT_TRANSFORM_CAPITALIZE	= 0x0000,
	TEXT_TRANSFORM_UPPERCASE	= 0x0001,
	TEXT_TRANSFORM_LOWERCASE	= 0x0002,
	TEXT_TRANSFORM_NONE		= 0x0003
};

enum op_top {
	TOP_SET				= BOTTOM_SET,
	TOP_AUTO			= BOTTOM_AUTO
};

enum op_unicode_bidi {
	UNICODE_BIDI_NORMAL		= 0x0000,
	UNICODE_BIDI_EMBED		= 0x0001,
	UNICODE_BIDI_BIDI_OVERRIDE	= 0x0002,
	UNICODE_BIDI_ISOLATE		= 0x0003,
	UNICODE_BIDI_ISOLATE_OVERRIDE	= 0x0004,
	UNICODE_BIDI_PLAINTEXT		= 0x0005
};

enum op_vertical_align {
	VERTICAL_ALIGN_SET		= 0x0080,

	VERTICAL_ALIGN_BASELINE		= 0x0000,
	VERTICAL_ALIGN_SUB		= 0x0001,
	VERTICAL_ALIGN_SUPER		= 0x0002,
	VERTICAL_ALIGN_TOP		= 0x0003,
	VERTICAL_ALIGN_TEXT_TOP		= 0x0004,
	VERTICAL_ALIGN_MIDDLE		= 0x0005,
	VERTICAL_ALIGN_BOTTOM		= 0x0006,
	VERTICAL_ALIGN_TEXT_BOTTOM	= 0x0007
};

enum op_visibility {
	VISIBILITY_VISIBLE		= 0x0000,
	VISIBILITY_HIDDEN		= 0x0001,
	VISIBILITY_COLLAPSE		= 0x0002
};

enum op_voice_family {
	VOICE_FAMILY_STRING		= 0x0080,
	VOICE_FAMILY_IDENT_LIST		= 0x0081,

	VOICE_FAMILY_END		= 0x0000,

	VOICE_FAMILY_MALE		= 0x0001,
	VOICE_FAMILY_FEMALE		= 0x0002,
	VOICE_FAMILY_CHILD		= 0x0003
};

enum op_volume {
	VOLUME_NUMBER			= 0x0080,
	VOLUME_DIMENSION		= 0x0081,

	VOLUME_SILENT			= 0x0000,
	VOLUME_X_SOFT			= 0x0001,
	VOLUME_SOFT			= 0x0002,
	VOLUME_MEDIUM			= 0x0003,
	VOLUME_LOUD			= 0x0004,
	VOLUME_X_LOUD			= 0x0005
};

enum op_white_space {
	WHITE_SPACE_NORMAL		= 0x0000,
	WHITE_SPACE_PRE			= 0x0001,
	WHITE_SPACE_NOWRAP		= 0x0002,
	WHITE_SPACE_PRE_WRAP		= 0x0003,
	WHITE_SPACE_PRE_LINE		= 0x0004,
	WHITE_SPACE_BREAK_SPACES	= 0x0005
};

enum op_widows {
	WIDOWS_SET			= 0x0080
};

enum op_width {
	WIDTH_SET			= 0x0080,

	WIDTH_AUTO			= 0x0000,
	WIDTH_FIT_CONTENT		= 0x0001,
	WIDTH_MIN_CONTENT               = 0x0002,
	WIDTH_MAX_CONTENT               = 0x0003,
	WIDTH_STRETCH                   = 0x0004,
	/* fit-content(<length-percentage>): length + unit follow, as for SET. */
	WIDTH_FIT_CONTENT_LEN		= 0x0081
};

enum op_word_spacing {
	WORD_SPACING_SET		= 0x0080,

	WORD_SPACING_NORMAL		= 0x0000
};

enum op_writing_mode {
	WRITING_MODE_HORIZONTAL_TB	= 0x0000,
	WRITING_MODE_VERTICAL_RL	= 0x0001,
	WRITING_MODE_VERTICAL_LR	= 0x0002
};

enum op_z_index {
	Z_INDEX_SET			= 0x0080,

	Z_INDEX_AUTO			= 0x0000
};

enum op_background_clip {
	BACKGROUND_CLIP_BORDER_BOX	= 0x0000,
	BACKGROUND_CLIP_PADDING_BOX	= 0x0001,
	BACKGROUND_CLIP_CONTENT_BOX	= 0x0002,
	BACKGROUND_CLIP_TEXT		= 0x0003
};

enum op_line_clamp {
	LINE_CLAMP_SET			= 0x0080,

	LINE_CLAMP_NONE			= 0x0000
};

/* One appended word: the longest duration of the declaration, as a css_fixed
 * count of MILLISECONDS (converted at parse time, so selection never sees a
 * unit). The delay is a list of its own (transition-delay) and is not folded
 * in here -- adding the two is the caller's job. */
enum op_transition_duration {
	TRANSITION_DURATION_SET		= 0x0080
};


/* scroll-snap-type: axis in the low nibble, strictness in the next one, so
 * one OPV value carries the whole declaration and no extra bytecode word is
 * needed (nothing in important.c to skip). */
enum op_scroll_snap_type {
	SCROLL_SNAP_TYPE_NONE		= 0x0000,
	SCROLL_SNAP_TYPE_X		= 0x0001,
	SCROLL_SNAP_TYPE_Y		= 0x0002,
	SCROLL_SNAP_TYPE_BLOCK		= 0x0003,
	SCROLL_SNAP_TYPE_INLINE		= 0x0004,
	SCROLL_SNAP_TYPE_BOTH		= 0x0005,

	SCROLL_SNAP_TYPE_AXIS_MASK	= 0x000f,

	SCROLL_SNAP_TYPE_PROXIMITY	= 0x0010,
	SCROLL_SNAP_TYPE_MANDATORY	= 0x0020,

	SCROLL_SNAP_TYPE_STRICT_MASK	= 0x00f0,
	SCROLL_SNAP_TYPE_STRICT_SHIFT	= 4
};

/* scroll-snap-align: block alignment in the low nibble, inline in the next */
enum op_scroll_snap_align {
	SCROLL_SNAP_ALIGN_NONE		= 0x0000,
	SCROLL_SNAP_ALIGN_START		= 0x0001,
	SCROLL_SNAP_ALIGN_END		= 0x0002,
	SCROLL_SNAP_ALIGN_CENTER	= 0x0003,

	SCROLL_SNAP_ALIGN_MASK		= 0x000f,
	SCROLL_SNAP_ALIGN_INLINE_SHIFT	= 4
};

enum op_justify_self {
	JUSTIFY_SELF_AUTO		= CSS_JUSTIFY_SELF_AUTO,
	JUSTIFY_SELF_NORMAL		= CSS_JUSTIFY_SELF_NORMAL,
	JUSTIFY_SELF_STRETCH		= CSS_JUSTIFY_SELF_STRETCH,
	JUSTIFY_SELF_CENTER		= CSS_JUSTIFY_SELF_CENTER,
	JUSTIFY_SELF_START		= CSS_JUSTIFY_SELF_START,
	JUSTIFY_SELF_END		= CSS_JUSTIFY_SELF_END,
	JUSTIFY_SELF_FLEX_START		= CSS_JUSTIFY_SELF_FLEX_START,
	JUSTIFY_SELF_FLEX_END		= CSS_JUSTIFY_SELF_FLEX_END
};

enum op_justify_items {
	JUSTIFY_ITEMS_NORMAL		= CSS_JUSTIFY_ITEMS_NORMAL,
	JUSTIFY_ITEMS_STRETCH		= CSS_JUSTIFY_ITEMS_STRETCH,
	JUSTIFY_ITEMS_CENTER		= CSS_JUSTIFY_ITEMS_CENTER,
	JUSTIFY_ITEMS_START		= CSS_JUSTIFY_ITEMS_START,
	JUSTIFY_ITEMS_END		= CSS_JUSTIFY_ITEMS_END,
	JUSTIFY_ITEMS_FLEX_START	= CSS_JUSTIFY_ITEMS_FLEX_START,
	JUSTIFY_ITEMS_FLEX_END		= CSS_JUSTIFY_ITEMS_FLEX_END
};

enum op_pointer_events {
	POINTER_EVENTS_AUTO		= 0x0000,
	POINTER_EVENTS_NONE		= 0x0001
};

/* Shared by mix-blend-mode and background-blend-mode. */
enum op_blend_mode {
	BLEND_MODE_NORMAL		= 0x0000,
	BLEND_MODE_MULTIPLY		= 0x0001,
	BLEND_MODE_SCREEN		= 0x0002,
	BLEND_MODE_OVERLAY		= 0x0003,
	BLEND_MODE_DARKEN		= 0x0004,
	BLEND_MODE_LIGHTEN		= 0x0005,
	BLEND_MODE_COLOR_DODGE		= 0x0006,
	BLEND_MODE_COLOR_BURN		= 0x0007,
	BLEND_MODE_HARD_LIGHT		= 0x0008,
	BLEND_MODE_SOFT_LIGHT		= 0x0009,
	BLEND_MODE_DIFFERENCE		= 0x000a,
	BLEND_MODE_EXCLUSION		= 0x000b
};

/* CSS Backgrounds 3, section 5. SET carries one operand word: the interned
 * shadow list's index. */
enum op_box_shadow {
	BOX_SHADOW_SET			= 0x0080,

	BOX_SHADOW_NONE			= 0x0000
};

/* CSS Backgrounds 3, section 6. GRADIENT carries one operand word: the
 * interned gradient's index. A url() source parses but stores nothing. */
enum op_border_image {
	BORDER_IMAGE_GRADIENT		= 0x0080,

	BORDER_IMAGE_NONE		= 0x0000
};

enum op_aspect_ratio {
	ASPECT_RATIO_SET		= 0x0080,

	ASPECT_RATIO_AUTO		= 0x0000
};

/* CSS Text Decoration 3, section 2.2. Solid is the initial value, so it must
 * be 0. */
enum op_text_decoration_style {
	TEXT_DECORATION_STYLE_SOLID	= 0x0000,
	TEXT_DECORATION_STYLE_DOUBLE	= 0x0001,
	TEXT_DECORATION_STYLE_DOTTED	= 0x0002,
	TEXT_DECORATION_STYLE_DASHED	= 0x0003,
	TEXT_DECORATION_STYLE_WAVY	= 0x0004
};

/* CSS Text Decoration 4, section 2.2. Two appended words when SET (length and
 * unit), so important.c has to know about it. */
enum op_text_decoration_thickness {
	TEXT_DECORATION_THICKNESS_SET		= 0x0080,

	TEXT_DECORATION_THICKNESS_AUTO		= 0x0000,
	TEXT_DECORATION_THICKNESS_FROM_FONT	= 0x0001
};

/* CSS Text Decoration 3, section 2.3. One appended word when SET, so
 * important.c has to know about it. */
enum op_text_decoration_color {
	TEXT_DECORATION_COLOR_TRANSPARENT	= COLOR_TRANSPARENT,
	TEXT_DECORATION_COLOR_CURRENT_COLOR	= COLOR_CURRENT_COLOR,
	TEXT_DECORATION_COLOR_SET		= COLOR_SET
};

/* CSS Animations 1. Every one of these is a list, so the bytecode is a count
 * word followed by that many items, and important.c has to skip them:
 *
 *   animation-name             count, then 2 words per item (a tag saying
 *                              whether the item is `none` or a name, and the
 *                              name's string table index)
 *   animation-direction        count, then 1 word per item (css_anim_direction)
 *   animation-fill-mode        count, then 1 word per item (css_anim_fill_mode)
 *   animation-play-state       count, then 1 word per item (css_anim_play_state)
 *   animation-iteration-count  count, then 1 css_fixed per item, negative
 *                              standing for `infinite`
 */
enum op_animation_name {
	ANIMATION_NAME_NONE			= 0x0000,
	ANIMATION_NAME_SET			= 0x0080
};

/** Per-item tag inside an animation-name list. */
enum op_animation_name_item {
	ANIMATION_NAME_ITEM_NONE		= 0x0000,
	ANIMATION_NAME_ITEM_IDENT		= 0x0001
};

enum op_animation_direction {
	ANIMATION_DIRECTION_SET			= 0x0080
};

enum op_animation_fill_mode {
	ANIMATION_FILL_MODE_SET			= 0x0080
};

enum op_animation_iteration_count {
	ANIMATION_ITERATION_COUNT_SET		= 0x0080
};

enum op_animation_play_state {
	ANIMATION_PLAY_STATE_SET		= 0x0080
};

/* Added by hosttools/addprops.py. */

enum op_text_align_last {
	TEXT_ALIGN_LAST_AUTO                    = 0x0000,
	TEXT_ALIGN_LAST_START                   = 0x0001,
	TEXT_ALIGN_LAST_END                     = 0x0002,
	TEXT_ALIGN_LAST_LEFT                    = 0x0003,
	TEXT_ALIGN_LAST_RIGHT                   = 0x0004,
	TEXT_ALIGN_LAST_CENTER                  = 0x0005,
	TEXT_ALIGN_LAST_JUSTIFY                 = 0x0006,
	TEXT_ALIGN_LAST_MATCH_PARENT            = 0x0007
};

enum op_word_break {
	WORD_BREAK_NORMAL                       = 0x0000,
	WORD_BREAK_KEEP_ALL                     = 0x0001,
	WORD_BREAK_BREAK_ALL                    = 0x0002,
	WORD_BREAK_BREAK_WORD                   = 0x0003,
	WORD_BREAK_MANUAL                       = 0x0004,
	WORD_BREAK_AUTO_PHRASE                  = 0x0005
};

enum op_line_break {
	LINE_BREAK_AUTO                         = 0x0000,
	LINE_BREAK_LOOSE                        = 0x0001,
	LINE_BREAK_NORMAL                       = 0x0002,
	LINE_BREAK_STRICT                       = 0x0003,
	LINE_BREAK_ANYWHERE                     = 0x0004
};

enum op_hyphens {
	HYPHENS_NONE                            = 0x0000,
	HYPHENS_MANUAL                          = 0x0001,
	HYPHENS_AUTO                            = 0x0002
};

enum op_text_wrap_mode {
	TEXT_WRAP_MODE_WRAP                     = 0x0000,
	TEXT_WRAP_MODE_NOWRAP                   = 0x0001
};

enum op_text_wrap_style {
	TEXT_WRAP_STYLE_AUTO                    = 0x0000,
	TEXT_WRAP_STYLE_BALANCE                 = 0x0001,
	TEXT_WRAP_STYLE_STABLE                  = 0x0002,
	TEXT_WRAP_STYLE_PRETTY                  = 0x0003
};

enum op_white_space_collapse {
	WHITE_SPACE_COLLAPSE_COLLAPSE           = 0x0000,
	WHITE_SPACE_COLLAPSE_DISCARD            = 0x0001,
	WHITE_SPACE_COLLAPSE_PRESERVE           = 0x0002,
	WHITE_SPACE_COLLAPSE_PRESERVE_BREAKS    = 0x0003,
	WHITE_SPACE_COLLAPSE_PRESERVE_SPACES    = 0x0004,
	WHITE_SPACE_COLLAPSE_BREAK_SPACES       = 0x0005
};

enum op_text_group_align {
	TEXT_GROUP_ALIGN_NONE                   = 0x0000,
	TEXT_GROUP_ALIGN_START                  = 0x0001,
	TEXT_GROUP_ALIGN_END                    = 0x0002,
	TEXT_GROUP_ALIGN_LEFT                   = 0x0003,
	TEXT_GROUP_ALIGN_RIGHT                  = 0x0004,
	TEXT_GROUP_ALIGN_CENTER                 = 0x0005
};

enum op_text_decoration_skip_ink {
	TEXT_DECORATION_SKIP_INK_AUTO           = 0x0000,
	TEXT_DECORATION_SKIP_INK_NONE           = 0x0001,
	TEXT_DECORATION_SKIP_INK_ALL            = 0x0002
};

enum op_text_decoration_skip_box {
	TEXT_DECORATION_SKIP_BOX_NONE           = 0x0000,
	TEXT_DECORATION_SKIP_BOX_ALL            = 0x0001
};

enum op_text_orientation {
	TEXT_ORIENTATION_MIXED                  = 0x0000,
	TEXT_ORIENTATION_UPRIGHT                = 0x0001,
	TEXT_ORIENTATION_SIDEWAYS               = 0x0002
};

enum op_overflow_block {
	OVERFLOW_BLOCK_VISIBLE                  = 0x0000,
	OVERFLOW_BLOCK_HIDDEN                   = 0x0001,
	OVERFLOW_BLOCK_CLIP                     = 0x0002,
	OVERFLOW_BLOCK_SCROLL                   = 0x0003,
	OVERFLOW_BLOCK_AUTO                     = 0x0004
};

enum op_overflow_inline {
	OVERFLOW_INLINE_VISIBLE                 = 0x0000,
	OVERFLOW_INLINE_HIDDEN                  = 0x0001,
	OVERFLOW_INLINE_CLIP                    = 0x0002,
	OVERFLOW_INLINE_SCROLL                  = 0x0003,
	OVERFLOW_INLINE_AUTO                    = 0x0004
};

enum op_overflow_anchor {
	OVERFLOW_ANCHOR_AUTO                    = 0x0000,
	OVERFLOW_ANCHOR_NONE                    = 0x0001
};

enum op_overscroll_behavior_x {
	OVERSCROLL_BEHAVIOR_X_AUTO              = 0x0000,
	OVERSCROLL_BEHAVIOR_X_CONTAIN           = 0x0001,
	OVERSCROLL_BEHAVIOR_X_NONE              = 0x0002
};

enum op_overscroll_behavior_y {
	OVERSCROLL_BEHAVIOR_Y_AUTO              = 0x0000,
	OVERSCROLL_BEHAVIOR_Y_CONTAIN           = 0x0001,
	OVERSCROLL_BEHAVIOR_Y_NONE              = 0x0002
};

enum op_overscroll_behavior_inline {
	OVERSCROLL_BEHAVIOR_INLINE_AUTO         = 0x0000,
	OVERSCROLL_BEHAVIOR_INLINE_CONTAIN      = 0x0001,
	OVERSCROLL_BEHAVIOR_INLINE_NONE         = 0x0002
};

enum op_overscroll_behavior_block {
	OVERSCROLL_BEHAVIOR_BLOCK_AUTO          = 0x0000,
	OVERSCROLL_BEHAVIOR_BLOCK_CONTAIN       = 0x0001,
	OVERSCROLL_BEHAVIOR_BLOCK_NONE          = 0x0002
};

enum op_scrollbar_width {
	SCROLLBAR_WIDTH_AUTO                    = 0x0000,
	SCROLLBAR_WIDTH_THIN                    = 0x0001,
	SCROLLBAR_WIDTH_NONE                    = 0x0002
};

enum op_scroll_snap_stop {
	SCROLL_SNAP_STOP_NORMAL                 = 0x0000,
	SCROLL_SNAP_STOP_ALWAYS                 = 0x0001
};

enum op_isolation {
	ISOLATION_AUTO                          = 0x0000,
	ISOLATION_ISOLATE                       = 0x0001
};

enum op_transform_box {
	TRANSFORM_BOX_CONTENT_BOX               = 0x0000,
	TRANSFORM_BOX_BORDER_BOX                = 0x0001,
	TRANSFORM_BOX_FILL_BOX                  = 0x0002,
	TRANSFORM_BOX_STROKE_BOX                = 0x0003,
	TRANSFORM_BOX_VIEW_BOX                  = 0x0004
};

enum op_transform_style {
	TRANSFORM_STYLE_FLAT                    = 0x0000,
	TRANSFORM_STYLE_PRESERVE_3D             = 0x0001
};

enum op_backface_visibility {
	BACKFACE_VISIBILITY_VISIBLE             = 0x0000,
	BACKFACE_VISIBILITY_HIDDEN              = 0x0001
};

enum op_box_decoration_break {
	BOX_DECORATION_BREAK_SLICE              = 0x0000,
	BOX_DECORATION_BREAK_CLONE              = 0x0001
};

enum op_background_origin {
	BACKGROUND_ORIGIN_BORDER_BOX            = 0x0000,
	BACKGROUND_ORIGIN_PADDING_BOX           = 0x0001,
	BACKGROUND_ORIGIN_CONTENT_BOX           = 0x0002
};

enum op_font_kerning {
	FONT_KERNING_AUTO                       = 0x0000,
	FONT_KERNING_NORMAL                     = 0x0001,
	FONT_KERNING_NONE                       = 0x0002
};

enum op_font_variant_caps {
	FONT_VARIANT_CAPS_NORMAL                = 0x0000,
	FONT_VARIANT_CAPS_SMALL_CAPS            = 0x0001,
	FONT_VARIANT_CAPS_ALL_SMALL_CAPS        = 0x0002,
	FONT_VARIANT_CAPS_PETITE_CAPS           = 0x0003,
	FONT_VARIANT_CAPS_ALL_PETITE_CAPS       = 0x0004,
	FONT_VARIANT_CAPS_TITLING_CAPS          = 0x0005,
	FONT_VARIANT_CAPS_UNICASE               = 0x0006
};

enum op_font_variant_position {
	FONT_VARIANT_POSITION_NORMAL            = 0x0000,
	FONT_VARIANT_POSITION_SUB               = 0x0001,
	FONT_VARIANT_POSITION_SUPER             = 0x0002
};

enum op_font_variant_emoji {
	FONT_VARIANT_EMOJI_NORMAL               = 0x0000,
	FONT_VARIANT_EMOJI_TEXT                 = 0x0001,
	FONT_VARIANT_EMOJI_EMOJI                = 0x0002,
	FONT_VARIANT_EMOJI_UNICODE              = 0x0003
};

enum op_font_optical_sizing {
	FONT_OPTICAL_SIZING_AUTO                = 0x0000,
	FONT_OPTICAL_SIZING_NONE                = 0x0001
};

enum op_font_synthesis_weight {
	FONT_SYNTHESIS_WEIGHT_AUTO              = 0x0000,
	FONT_SYNTHESIS_WEIGHT_NONE              = 0x0001
};

enum op_font_synthesis_style {
	FONT_SYNTHESIS_STYLE_AUTO               = 0x0000,
	FONT_SYNTHESIS_STYLE_NONE               = 0x0001,
	FONT_SYNTHESIS_STYLE_OBLIQUE_ONLY       = 0x0002
};

enum op_font_synthesis_small_caps {
	FONT_SYNTHESIS_SMALL_CAPS_AUTO          = 0x0000,
	FONT_SYNTHESIS_SMALL_CAPS_NONE          = 0x0001
};

enum op_font_stretch {
	FONT_STRETCH_NORMAL                     = 0x0000,
	FONT_STRETCH_ULTRA_CONDENSED            = 0x0001,
	FONT_STRETCH_EXTRA_CONDENSED            = 0x0002,
	FONT_STRETCH_CONDENSED                  = 0x0003,
	FONT_STRETCH_SEMI_CONDENSED             = 0x0004,
	FONT_STRETCH_SEMI_EXPANDED              = 0x0005,
	FONT_STRETCH_EXPANDED                   = 0x0006,
	FONT_STRETCH_EXTRA_EXPANDED             = 0x0007,
	FONT_STRETCH_ULTRA_EXPANDED             = 0x0008
};

enum op_print_color_adjust {
	PRINT_COLOR_ADJUST_ECONOMY              = 0x0000,
	PRINT_COLOR_ADJUST_EXACT                = 0x0001
};

enum op_forced_color_adjust {
	FORCED_COLOR_ADJUST_AUTO                = 0x0000,
	FORCED_COLOR_ADJUST_NONE                = 0x0001,
	FORCED_COLOR_ADJUST_PRESERVE_PARENT_COLOR= 0x0002
};

enum op_mask_type {
	MASK_TYPE_LUMINANCE                     = 0x0000,
	MASK_TYPE_ALPHA                         = 0x0001
};

enum op_clip_rule {
	CLIP_RULE_NONZERO                       = 0x0000,
	CLIP_RULE_EVENODD                       = 0x0001
};

enum op_fill_rule {
	FILL_RULE_NONZERO                       = 0x0000,
	FILL_RULE_EVENODD                       = 0x0001
};

enum op_text_anchor {
	TEXT_ANCHOR_START                       = 0x0000,
	TEXT_ANCHOR_MIDDLE                      = 0x0001,
	TEXT_ANCHOR_END                         = 0x0002
};

enum op_dominant_baseline {
	DOMINANT_BASELINE_AUTO                  = 0x0000,
	DOMINANT_BASELINE_TEXT_BOTTOM           = 0x0001,
	DOMINANT_BASELINE_ALPHABETIC            = 0x0002,
	DOMINANT_BASELINE_IDEOGRAPHIC           = 0x0003,
	DOMINANT_BASELINE_MIDDLE                = 0x0004,
	DOMINANT_BASELINE_CENTRAL               = 0x0005,
	DOMINANT_BASELINE_MATHEMATICAL          = 0x0006,
	DOMINANT_BASELINE_HANGING               = 0x0007,
	DOMINANT_BASELINE_TEXT_TOP              = 0x0008
};

enum op_alignment_baseline {
	ALIGNMENT_BASELINE_BASELINE             = 0x0000,
	ALIGNMENT_BASELINE_TEXT_BOTTOM          = 0x0001,
	ALIGNMENT_BASELINE_ALPHABETIC           = 0x0002,
	ALIGNMENT_BASELINE_IDEOGRAPHIC          = 0x0003,
	ALIGNMENT_BASELINE_MIDDLE               = 0x0004,
	ALIGNMENT_BASELINE_CENTRAL              = 0x0005,
	ALIGNMENT_BASELINE_MATHEMATICAL         = 0x0006,
	ALIGNMENT_BASELINE_TEXT_TOP             = 0x0007
};

enum op_baseline_source {
	BASELINE_SOURCE_AUTO                    = 0x0000,
	BASELINE_SOURCE_FIRST                   = 0x0001,
	BASELINE_SOURCE_LAST                    = 0x0002
};

enum op_text_box_trim {
	TEXT_BOX_TRIM_NONE                      = 0x0000,
	TEXT_BOX_TRIM_TRIM_START                = 0x0001,
	TEXT_BOX_TRIM_TRIM_END                  = 0x0002,
	TEXT_BOX_TRIM_TRIM_BOTH                 = 0x0003
};

enum op_user_select {
	USER_SELECT_AUTO                        = 0x0000,
	USER_SELECT_TEXT                        = 0x0001,
	USER_SELECT_NONE                        = 0x0002,
	USER_SELECT_CONTAIN                     = 0x0003,
	USER_SELECT_ALL                         = 0x0004
};

enum op_resize {
	RESIZE_NONE                             = 0x0000,
	RESIZE_BOTH                             = 0x0001,
	RESIZE_HORIZONTAL                       = 0x0002,
	RESIZE_VERTICAL                         = 0x0003,
	RESIZE_BLOCK                            = 0x0004,
	RESIZE_INLINE                           = 0x0005
};

enum op_caret_shape {
	CARET_SHAPE_AUTO                        = 0x0000,
	CARET_SHAPE_BAR                         = 0x0001,
	CARET_SHAPE_BLOCK                       = 0x0002,
	CARET_SHAPE_UNDERSCORE                  = 0x0003
};

enum op_field_sizing {
	FIELD_SIZING_FIXED                      = 0x0000,
	FIELD_SIZING_CONTENT                    = 0x0001
};

enum op_input_security {
	INPUT_SECURITY_AUTO                     = 0x0000,
	INPUT_SECURITY_NONE                     = 0x0001
};

enum op_appearance {
	APPEARANCE_NONE                         = 0x0000,
	APPEARANCE_AUTO                         = 0x0001,
	APPEARANCE_BASE                         = 0x0002,
	APPEARANCE_TEXTFIELD                    = 0x0003,
	APPEARANCE_MENULIST_BUTTON              = 0x0004,
	APPEARANCE_SEARCHFIELD                  = 0x0005,
	APPEARANCE_TEXTAREA                     = 0x0006,
	APPEARANCE_PUSH_BUTTON                  = 0x0007,
	APPEARANCE_SLIDER_HORIZONTAL            = 0x0008,
	APPEARANCE_CHECKBOX                     = 0x0009,
	APPEARANCE_RADIO                        = 0x000a,
	APPEARANCE_SQUARE_BUTTON                = 0x000b,
	APPEARANCE_MENULIST                     = 0x000c,
	APPEARANCE_LISTBOX                      = 0x000d,
	APPEARANCE_METER                        = 0x000e,
	APPEARANCE_PROGRESS_BAR                 = 0x000f,
	APPEARANCE_BUTTON                       = 0x0010
};

enum op_image_rendering {
	IMAGE_RENDERING_AUTO                    = 0x0000,
	IMAGE_RENDERING_SMOOTH                  = 0x0001,
	IMAGE_RENDERING_HIGH_QUALITY            = 0x0002,
	IMAGE_RENDERING_CRISP_EDGES             = 0x0003,
	IMAGE_RENDERING_PIXELATED               = 0x0004
};

enum op_ruby_align {
	RUBY_ALIGN_START                        = 0x0000,
	RUBY_ALIGN_CENTER                       = 0x0001,
	RUBY_ALIGN_SPACE_BETWEEN                = 0x0002,
	RUBY_ALIGN_SPACE_AROUND                 = 0x0003
};

enum op_ruby_overhang {
	RUBY_OVERHANG_AUTO                      = 0x0000,
	RUBY_OVERHANG_NONE                      = 0x0001
};

enum op_ruby_merge {
	RUBY_MERGE_SEPARATE                     = 0x0000,
	RUBY_MERGE_COLLAPSE                     = 0x0001,
	RUBY_MERGE_AUTO                         = 0x0002
};

enum op_marker_side {
	MARKER_SIDE_MATCH_SELF                  = 0x0000,
	MARKER_SIDE_MATCH_PARENT                = 0x0001
};

enum op_math_style {
	MATH_STYLE_NORMAL                       = 0x0000,
	MATH_STYLE_COMPACT                      = 0x0001
};

enum op_math_shift {
	MATH_SHIFT_NORMAL                       = 0x0000,
	MATH_SHIFT_COMPACT                      = 0x0001
};

/* CSS Scroll Snap 1 (parse/properties/scroll.c). */
enum op_scroll_margin {
	SCROLL_MARGIN_SET			= 0x0080
};

enum op_scroll_padding {
	SCROLL_PADDING_AUTO			= 0x0000,
	SCROLL_PADDING_SET			= 0x0080
};

/* CSS Masking 1 (parse/properties/mask.c). Every mask longhand is a list:
 * the OPV carries MASK_LIST_SET, then the item count and the items. */
enum op_mask_list {
	MASK_LIST_SET				= 0x0080
};

enum op_mask_mode {
	MASK_MODE_MATCH_SOURCE			= 0x0000,
	MASK_MODE_ALPHA				= 0x0001,
	MASK_MODE_LUMINANCE			= 0x0002
};

enum op_mask_composite {
	MASK_COMPOSITE_ADD			= 0x0000,
	MASK_COMPOSITE_SUBTRACT			= 0x0001,
	MASK_COMPOSITE_INTERSECT		= 0x0002,
	MASK_COMPOSITE_EXCLUDE			= 0x0003
};

/* <geometry-box> for mask-clip, mask-origin and clip-path; NONE marks
 * "not given" in a clip-path declaration. */
enum op_mask_box {
	MASK_BOX_CONTENT			= 0x0000,
	MASK_BOX_PADDING			= 0x0001,
	MASK_BOX_BORDER				= 0x0002,
	MASK_BOX_MARGIN				= 0x0003,
	MASK_BOX_FILL				= 0x0004,
	MASK_BOX_STROKE				= 0x0005,
	MASK_BOX_VIEW				= 0x0006,
	MASK_BOX_NO_CLIP			= 0x0007,
	MASK_BOX_NONE				= 0x00ff
};

/* clip-path: the value names the shape; a <geometry-box> word follows
 * every non-NONE, non-URI value, then the shape's own words. */
enum op_clip_path {
	CLIP_PATH_NONE				= 0x0000,
	CLIP_PATH_URI				= 0x0080,
	CLIP_PATH_INSET				= 0x0081,
	CLIP_PATH_CIRCLE			= 0x0082,
	CLIP_PATH_ELLIPSE			= 0x0083,
	CLIP_PATH_POLYGON			= 0x0084,
	CLIP_PATH_PATH				= 0x0085,
	CLIP_PATH_BOX				= 0x0086
};

enum op_clip_radius {
	CLIP_RADIUS_CLOSEST_SIDE		= 0x0000,
	CLIP_RADIUS_FARTHEST_SIDE		= 0x0001,
	CLIP_RADIUS_LENGTH			= 0x0002
};

enum op_clip_fill {
	CLIP_FILL_NONZERO			= 0x0000,
	CLIP_FILL_EVENODD			= 0x0001
};

/* CSS Fonts 3/4 (parse/properties/fonts.c). The three keyword-set
 * longhands (ligatures, numeric, east-asian) carry their bits in the OPV
 * value as css_font_variant_*_e; no words follow. */
enum op_font_size_adjust {
	FONT_SIZE_ADJUST_NONE			= 0x0000,
	/* SET | [FROM_FONT] | metric (0..4); a number word follows unless
	 * FROM_FONT. */
	FONT_SIZE_ADJUST_FROM_FONT		= 0x0040,
	FONT_SIZE_ADJUST_SET			= 0x0080
};

enum op_font_variant_alternates {
	FONT_VARIANT_ALTERNATES_NORMAL		= 0x0000,
	/* flags, n, then n x (kind, count, count string indices) */
	FONT_VARIANT_ALTERNATES_SET		= 0x0080
};

/* font-feature-settings and font-variation-settings: n, then n x (tag,
 * value) -- the value an integer or a css_fixed respectively. */
enum op_font_settings {
	FONT_SETTINGS_NORMAL			= 0x0000,
	FONT_SETTINGS_SET			= 0x0080
};

enum op_font_language_override {
	FONT_LANGUAGE_OVERRIDE_NORMAL		= 0x0000,
	FONT_LANGUAGE_OVERRIDE_SET		= 0x0080	/* string index */
};

enum op_font_palette {
	FONT_PALETTE_NORMAL			= 0x0000,
	FONT_PALETTE_LIGHT			= 0x0001,
	FONT_PALETTE_DARK			= 0x0002,
	FONT_PALETTE_SET			= 0x0080	/* string index */
};

/* ---- addmisc.py: CSS UI 3/4, Text 3, Containment, Images 3, Backgrounds 3
 * longhands, Transitions/Animations timing, Transforms 2 -------------------- */

/* text-overflow: the value holds the start end in bits 0-2 and the end end
 * in bits 3-5 (css_text_overflow_end_e); a string word follows each STRING
 * end, and a length+unit pair follows each FADE_LENGTH end, start first. */
enum op_text_overflow {
	TEXT_OVERFLOW_CLIP			= 0x0000,
	TEXT_OVERFLOW_ELLIPSIS			= 0x0001,
	TEXT_OVERFLOW_STRING			= 0x0002,
	TEXT_OVERFLOW_FADE			= 0x0003,
	TEXT_OVERFLOW_FADE_LENGTH		= 0x0004,
	TEXT_OVERFLOW_END_SHIFT			= 3,
	TEXT_OVERFLOW_END_MASK			= 0x0007
};

enum op_outline_offset {
	OUTLINE_OFFSET_SET			= 0x0000	/* length, unit */
};

enum op_caret_color {
	CARET_COLOR_AUTO			= 0x0000,
	CARET_COLOR_TRANSPARENT			= 0x0001,
	CARET_COLOR_CURRENT_COLOR		= 0x0002,
	CARET_COLOR_SET				= 0x0080	/* colour word */
};

/* will-change: AUTO, or SET followed by n, then n x (kind, string) where the
 * string word is meaningful for IDENT kinds only. */
enum op_will_change {
	WILL_CHANGE_AUTO			= 0x0000,
	WILL_CHANGE_SET				= 0x0080
};
enum op_will_change_item {
	WILL_CHANGE_ITEM_SCROLL_POSITION	= 0x0000,
	WILL_CHANGE_ITEM_CONTENTS		= 0x0001,
	WILL_CHANGE_ITEM_IDENT			= 0x0002
};

/* contain: the value carries the css_contain_e bits; no words follow. */
enum op_contain {
	CONTAIN_NONE				= 0x0000
};

enum op_content_visibility {
	CONTENT_VISIBILITY_VISIBLE		= 0x0000,
	CONTENT_VISIBILITY_AUTO			= 0x0001,
	CONTENT_VISIBILITY_HIDDEN		= 0x0002
};

enum op_tab_size {
	TAB_SIZE_NUMBER				= 0x0000,	/* number word */
	TAB_SIZE_LENGTH				= 0x0001	/* length, unit */
};

enum op_image_orientation {
	IMAGE_ORIENTATION_FROM_IMAGE		= 0x0000,
	IMAGE_ORIENTATION_NONE			= 0x0001,
	IMAGE_ORIENTATION_ANGLE			= 0x0002,	/* angle, unit */
	IMAGE_ORIENTATION_ANGLE_FLIP		= 0x0003	/* angle, unit */
};

/* font-style: the generated three, plus oblique with an angle. */
enum op_font_style_angle {
	FONT_STYLE_OBLIQUE_ANGLE		= 0x0003	/* angle, unit */
};

enum op_counter_set {
	COUNTER_SET_NAMED			= 0x0080,
	COUNTER_SET_NONE			= 0x0000
};

/* border-image-source: NONE; URI (string word); GRADIENT (gradient index). */
enum op_border_image_source {
	BORDER_IMAGE_SOURCE_NONE		= 0x0000,
	BORDER_IMAGE_SOURCE_URI			= 0x0080,
	BORDER_IMAGE_SOURCE_GRADIENT		= 0x0081
};
/* border-image-slice: bit 0x40 = fill; then four (value, kind) pairs where
 * kind is 0 for a number and 1 for a percentage. */
enum op_border_image_slice {
	BORDER_IMAGE_SLICE_SET			= 0x0080,
	BORDER_IMAGE_SLICE_FILL			= 0x0040
};
/* border-image-width / -outset: four (kind, value, unit) triples; kind is
 * css_border_image_width_kind_e (auto carries a 0 value). */
enum op_border_image_width {
	BORDER_IMAGE_WIDTH_SET			= 0x0080
};
enum op_border_image_outset {
	BORDER_IMAGE_OUTSET_SET			= 0x0080
};
/* border-image-repeat: horizontal in bits 0-1, vertical in bits 2-3
 * (css_border_image_repeat_e). */
enum op_border_image_repeat {
	BORDER_IMAGE_REPEAT_SET			= 0x0000
};

/* transition-property: NONE, ALL, or SET followed by n and n string words.
 * `all` inside a list is the string "all"; the cascade keeps it as such. */
enum op_transition_property {
	TRANSITION_PROPERTY_NONE		= 0x0000,
	TRANSITION_PROPERTY_ALL			= 0x0001,
	TRANSITION_PROPERTY_SET			= 0x0080
};
/* The timing-function lists (transition- and animation-): n, then per
 * item a css_timing_function_type_e word, followed by four css_fixed for
 * CUBIC_BEZIER or (count, css_step_position_e) for STEPS. */
enum op_timing_function {
	TIMING_FUNCTION_SET			= 0x0080
};
/* The time lists (transition-delay, animation-duration, animation-delay):
 * n, then n milliseconds as css_fixed. */
enum op_time_list {
	TIME_LIST_SET				= 0x0080
};

/* translate: NONE, or SET then three (length, unit) pairs, z included. */
enum op_translate {
	TRANSLATE_NONE				= 0x0000,
	TRANSLATE_SET				= 0x0080
};
/* scale: NONE, or SET then three numbers. */
enum op_scale {
	SCALE_NONE				= 0x0000,
	SCALE_SET				= 0x0080
};
/* rotate: NONE, or SET then axis x, y, z (numbers) and the angle + unit. */
enum op_rotate {
	ROTATE_NONE				= 0x0000,
	ROTATE_SET				= 0x0080
};
enum op_perspective {
	PERSPECTIVE_NONE			= 0x0000,
	PERSPECTIVE_SET				= 0x0080	/* length, unit */
};
/* perspective-origin uses the background-position encoding. */

/* ---- addbatch3.py ------------------------------------------------------ */

/* text-underline-position: AUTO, or the bits of css_text_underline_position_e
 * (under, left, right, from-font) in the value. */
enum op_text_underline_position {
	TEXT_UNDERLINE_POSITION_AUTO		= 0x0000,
	TEXT_UNDERLINE_POSITION_UNDER		= 0x0001,
	TEXT_UNDERLINE_POSITION_LEFT		= 0x0002,
	TEXT_UNDERLINE_POSITION_RIGHT		= 0x0004,
	TEXT_UNDERLINE_POSITION_FROM_FONT	= 0x0008
};

/* text-emphasis-style: NONE; KEYWORD | fill << 1 | shape << 2 (shape 0 when
 * only filled/open was written); STRING followed by one string word. */
enum op_text_emphasis_style {
	TEXT_EMPHASIS_STYLE_NONE		= 0x0000,
	TEXT_EMPHASIS_STYLE_KEYWORD		= 0x0001,
	TEXT_EMPHASIS_STYLE_STRING		= 0x0040
};
#define TEXT_EMPHASIS_STYLE_FILL_SHIFT	1
#define TEXT_EMPHASIS_STYLE_SHAPE_SHIFT	2
#define TEXT_EMPHASIS_STYLE_SHAPE_MASK	0x7

enum op_text_emphasis_color {
	TEXT_EMPHASIS_COLOR_CURRENT_COLOR	= 0x0000,
	TEXT_EMPHASIS_COLOR_TRANSPARENT		= 0x0001,
	TEXT_EMPHASIS_COLOR_SET			= 0x0080	/* colour word */
};

/* text-emphasis-position: bits; over right (the initial value) is 0. */
enum op_text_emphasis_position {
	TEXT_EMPHASIS_POSITION_UNDER		= 0x0001,
	TEXT_EMPHASIS_POSITION_LEFT		= 0x0002
};

/* touch-action: AUTO, NONE, or the bits of css_touch_action_e. */
enum op_touch_action {
	TOUCH_ACTION_AUTO			= 0x0000,
	TOUCH_ACTION_NONE			= 0x0001,
	TOUCH_ACTION_PAN_X			= 0x0002,
	TOUCH_ACTION_PAN_LEFT			= 0x0004,
	TOUCH_ACTION_PAN_RIGHT			= 0x0008,
	TOUCH_ACTION_PAN_Y			= 0x0010,
	TOUCH_ACTION_PAN_UP			= 0x0020,
	TOUCH_ACTION_PAN_DOWN			= 0x0040,
	TOUCH_ACTION_PINCH_ZOOM			= 0x0080,
	TOUCH_ACTION_MANIPULATION		= 0x0100
};

/* color-scheme: NORMAL, or SET | bits, then a count n and n string words for
 * the custom idents (in source order, light/dark excluded). */
enum op_color_scheme {
	COLOR_SCHEME_NORMAL			= 0x0000,
	COLOR_SCHEME_LIGHT			= 0x0001,
	COLOR_SCHEME_DARK			= 0x0002,
	COLOR_SCHEME_ONLY			= 0x0004,
	COLOR_SCHEME_SET			= 0x0080
};

/* scrollbar-color: AUTO, or SET then thumb and track, each as a colour type
 * word (TEXT_EMPHASIS_COLOR_* numbering) followed by a colour word. */
enum op_scrollbar_color {
	SCROLLBAR_COLOR_AUTO			= 0x0000,
	SCROLLBAR_COLOR_SET			= 0x0080
};

/* Added by hosttools/addprops.py. */

enum op_text_justify {
	TEXT_JUSTIFY_AUTO                       = 0x0000,
	TEXT_JUSTIFY_INTER_WORD                 = 0x0001,
	TEXT_JUSTIFY_INTER_CHARACTER            = 0x0002,
	TEXT_JUSTIFY_NONE                       = 0x0003,
	TEXT_JUSTIFY_DISTRIBUTE                 = 0x0004
};

#endif
