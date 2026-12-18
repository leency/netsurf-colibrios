/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 * Copyright 2009 John-Mark Bell <jmb@netsurf-browser.org>
 */

#ifndef libcss_computed_h_
#define libcss_computed_h_

#ifdef __cplusplus
extern "C"
{
#endif

#include <libwapcaplet/libwapcaplet.h>

#include <libcss/errors.h>
#include <libcss/functypes.h>
#include <libcss/properties.h>
#include <libcss/types.h>
#include <libcss/unit.h>

struct css_hint;
struct css_select_handler;

typedef struct css_computed_counter {
	lwc_string *name;
	css_fixed value;
} css_computed_counter;

typedef struct css_computed_clip_rect {
	css_fixed top;
	css_fixed right;
	css_fixed bottom;
	css_fixed left;

	css_unit tunit;
	css_unit runit;
	css_unit bunit;
	css_unit lunit;

	bool top_auto;
	bool right_auto;
	bool bottom_auto;
	bool left_auto;
} css_computed_clip_rect;

enum css_computed_content_type {
	CSS_COMPUTED_CONTENT_NONE		= 0,
	CSS_COMPUTED_CONTENT_STRING		= 1,
	CSS_COMPUTED_CONTENT_URI		= 2,
	CSS_COMPUTED_CONTENT_COUNTER		= 3,
	CSS_COMPUTED_CONTENT_COUNTERS		= 4,
	CSS_COMPUTED_CONTENT_ATTR		= 5,
	CSS_COMPUTED_CONTENT_OPEN_QUOTE		= 6,
	CSS_COMPUTED_CONTENT_CLOSE_QUOTE	= 7,
	CSS_COMPUTED_CONTENT_NO_OPEN_QUOTE	= 8,
	CSS_COMPUTED_CONTENT_NO_CLOSE_QUOTE	= 9
};

typedef struct css_computed_content_item {
	uint8_t type;
	union {
		lwc_string *string;
		lwc_string *uri;
		lwc_string *attr;
		struct {
			lwc_string *name;
			uint8_t style;
		} counter;
		struct {
			lwc_string *name;
			lwc_string *sep;
			uint8_t style;
		} counters;
	} data;
} css_computed_content_item;

/**
 * One track sizing function of a grid template (CSS Grid 1 7.2).
 *
 * Every track size is normalised to its minmax() form: `100px` becomes
 * minmax(100px, 100px), `1fr` becomes minmax(auto, 1fr), `auto` becomes
 * minmax(auto, auto). min/max are css_grid_track_type_e; LENGTH carries
 * value+unit (percentages via CSS_UNIT_PCT), FR carries the fraction in
 * value with CSS_UNIT_FR. Arrays are terminated by CSS_GRID_TRACK_END in
 * min_type. `repeat` is a css_grid_track_repeat_e auto-repetition marker.
 *
 * `name` is the line name written immediately BEFORE this track, so line N
 * (1-based, as placement counts them) is tracks[N-1].name -- including the
 * last line, whose name rides on the CSS_GRID_TRACK_END terminator. A group
 * may declare several names for one line; only the first is kept.
 */
typedef struct css_computed_grid_track {
	uint8_t min_type;
	uint8_t max_type;
	uint8_t repeat;
	css_fixed min_value;
	css_unit min_unit;
	css_fixed max_value;
	css_unit max_unit;
	lwc_string *name;
} css_computed_grid_track;

/**
 * The named areas of `grid-template-areas` (CSS Grid 1 7.3).
 *
 * `names` is a row-major n_rows x n_cols array of interned area names, with
 * NULL for a null cell (`.`). The strings are owned by the value: an item
 * naming an area finds its rectangle by scanning for the name, so nothing
 * is precomputed per area.
 */
typedef struct css_computed_grid_areas {
	uint32_t n_rows;
	uint32_t n_cols;
	lwc_string **names;
} css_computed_grid_areas;

/**
 * One function of a `transform` list.
 *
 * The computed value of `transform` is kept as the parsed function list
 * rather than collapsed into a single matrix, because a matrix cannot
 * represent what has not been resolved yet: `translate()` takes percentages
 * of the border box, which is not known until layout. Keeping the list also
 * means a consumer that only understands some functions -- today NetSurf
 * only acts on rotation -- can pick those out and ignore the rest, and gain
 * the others later without the stored value changing shape.
 */
enum css_transform_function_e {
	CSS_TRANSFORM_FN_END			= 0, /**< List terminator. */
	CSS_TRANSFORM_FN_MATRIX,		/**< a b c d e f */
	CSS_TRANSFORM_FN_TRANSLATE,		/**< tx ty */
	CSS_TRANSFORM_FN_SCALE,			/**< sx sy */
	CSS_TRANSFORM_FN_ROTATE,		/**< angle */
	CSS_TRANSFORM_FN_SKEW,			/**< ax ay */
	/** `perspective(<length>)`: a 3D projection. Parsed and stored so
	 * that the rest of the list survives -- an unknown function makes the
	 * whole declaration invalid, and a card stack whose side cards read
	 * `transform: perspective(50px) translate3d(-50%,0,-10px)` then does
	 * not fan out at all (shopify.com's "Grow around the world"). Nothing
	 * acts on it: this port paints in 2D. */
	CSS_TRANSFORM_FN_PERSPECTIVE,
	/** `rotateX(<angle>)`: a turn about the horizontal axis. In a 2D
	 * rendering the only visible part of it is the vertical foreshortening
	 * by cos(angle), which at a half turn is an exact mirror -- and a half
	 * turn is what a page asks for: it is how one chevron serves as both
	 * arrows, and how a flip-card shows its back. Angles between are left
	 * to the consumer, which may ignore them. */
	CSS_TRANSFORM_FN_ROTATE_X,
	/** `rotateY(<angle>)`: the same about the vertical axis. */
	CSS_TRANSFORM_FN_ROTATE_Y
};

/** Largest argument count of any transform function (matrix()). */
#define CSS_TRANSFORM_MAX_ARGS 6

typedef struct css_computed_transform_item {
	uint8_t type;			/**< css_transform_function_e */
	uint8_t n_args;			/**< Arguments actually present */
	css_fixed args[CSS_TRANSFORM_MAX_ARGS];
	/** Unit of the matching argument: an angle unit for rotate/skew, a
	 * length unit (or CSS_UNIT_PCT) for translate, and CSS_UNIT_PX for
	 * the plain numbers of scale() and matrix(). */
	uint8_t units[CSS_TRANSFORM_MAX_ARGS];
} css_computed_transform_item;

/**
 * Which of a background layer's fields the declaration actually gave.
 *
 * A layer past the first is described by whatever set it. The `background`
 * shorthand knows every field and sets them all; `background-image: a, b`
 * knows only the images. A field that is not set falls back to the
 * corresponding value of layer 0 -- which is the right answer whenever the
 * other longhands are single-valued, i.e. nearly always.
 */
enum css_bg_layer_field_e {
	CSS_BG_LAYER_IMAGE			= (1u << 0),
	CSS_BG_LAYER_POSITION			= (1u << 1),
	CSS_BG_LAYER_SIZE			= (1u << 2),
	CSS_BG_LAYER_REPEAT			= (1u << 3),
	CSS_BG_LAYER_ATTACHMENT			= (1u << 4),
	CSS_BG_LAYER_CLIP			= (1u << 5)
};

/**
 * One background layer past the first.
 *
 * Layer 0 stays in the ordinary background-* computed values, so everything
 * that only ever cared about one background keeps working untouched; this
 * describes the layers painted *underneath* it. Lists are terminated by an
 * entry whose  set is zero.
 */
typedef struct css_computed_bg_layer {
	uint8_t set;			/**< css_bg_layer_field_e bits */
	uint8_t image_type;		/**< css_background_image_e */
	uint8_t repeat;			/**< css_background_repeat_e */
	uint8_t attachment;		/**< css_background_attachment_e */
	uint8_t size_type;		/**< css_background_size_e */
	uint8_t clip;			/**< css_background_clip_e */
	uint8_t position_unit_a;	/**< css_unit */
	uint8_t position_unit_b;	/**< css_unit */
	uint8_t size_unit_a;		/**< css_unit */
	uint8_t size_unit_b;		/**< css_unit */
	lwc_string *image;		/**< Referenced; NULL unless URI */
	uint32_t gradient;		/**< css_gradient index, 0 for none */
	css_fixed position_a;
	css_fixed position_b;
	css_fixed size_a;		/**< Negative encodes `auto` */
	css_fixed size_b;		/**< Negative encodes `auto` */
} css_computed_bg_layer;

/**
 * One entry of the animation list (CSS Animations 1, §4).
 *
 * The animation longhands are all comma-separated lists, and each cascades
 * on its own -- `animation-name: spin` in one rule and
 * `animation-direction: reverse` in another must both survive. They are
 * stored as columns of one row array rather than five separate allocations:
 * a row is only wholly meaningful for indices below that column's own count.
 * Read them with css_computed_animation_*_at(), which applies the spec's
 * rule that a short list repeats to fill the length of animation-name.
 */
/** An easing function (CSS Easing 1 section 2). */
typedef struct css_timing_function {
	uint8_t type;			/**< css_timing_function_type_e */
	uint8_t step_position;		/**< css_step_position_e, for STEPS */
	int32_t steps;			/**< step count, for STEPS */
	css_fixed p[4];			/**< x1 y1 x2 y2, for CUBIC_BEZIER */
} css_timing_function;

typedef struct css_computed_animation {
	lwc_string *name;		/**< Referenced; NULL means `none` */
	css_fixed iteration_count;	/**< Negative means `infinite` */
	css_fixed duration_ms;		/**< animation-duration */
	css_fixed delay_ms;		/**< animation-delay, may be negative */
	css_timing_function timing;	/**< animation-timing-function */
	uint8_t direction;		/**< css_anim_direction */
	uint8_t fill_mode;		/**< css_anim_fill_mode */
	uint8_t play_state;		/**< css_anim_play_state */
} css_computed_animation;

/**
 * The animation list of one element.
 *
 * n_rows is the allocation; the per-column counts are what each longhand
 * actually declared. The number of animations is the length of
 * animation-name -- the spec says so explicitly, and it is why a stray
 * `animation-duration: 2s` on an element with no animation-name starts
 * nothing.
 */
typedef struct css_computed_animation_list {
	uint8_t n_rows;
	uint8_t n_name;
	uint8_t n_direction;
	uint8_t n_fill_mode;
	uint8_t n_play_state;
	uint8_t n_iteration_count;
	uint8_t n_duration;
	uint8_t n_delay;
	uint8_t n_timing;
	css_computed_animation items[1];
} css_computed_animation_list;

/**
 * The transition longhands of one element (CSS Transitions 1). Each list
 * repeats to the length of transition-property, as the spec has it.
 */
typedef struct css_computed_transitions {
	uint8_t property_type;		/**< css_transition_property_e */
	uint8_t n_property;
	uint8_t n_timing;
	uint8_t n_delay;
	lwc_string **property;		/**< n_property names, referenced */
	css_timing_function *timing;	/**< n_timing functions */
	css_fixed *delay_ms;		/**< n_delay delays */
} css_computed_transitions;

/** border-image's five longhands (CSS Backgrounds 3 section 6). */
typedef struct css_computed_border_image {
	uint8_t source_type;		/**< css_border_image_source_e */
	uint8_t slice_pct;		/**< bit per side: slice is a % */
	uint8_t fill;			/**< border-image-slice `fill` */
	uint8_t width_kind[4];		/**< css_border_image_width_kind_e */
	uint8_t width_unit[4];
	uint8_t outset_unit[4];		/**< CSS_UNIT_PX for a number */
	uint8_t outset_number[4];	/**< bit: outset is a multiple */
	uint8_t repeat[2];		/**< css_border_image_repeat_value_e */
	lwc_string *source_uri;		/**< referenced, for SOURCE_URI */
	uint32_t source_gradient;	/**< gradient index, for SOURCE_GRADIENT */
	css_fixed slice[4];		/**< top right bottom left */
	css_fixed width[4];
	css_fixed outset[4];
} css_computed_border_image;

css_error css_computed_style_destroy(css_computed_style *style);
/**
 * Take a new reference to a computed style.
 *
 * Computed styles are interned and reference counted, so a caller that wants
 * to hold one beyond the lifetime of whatever handed it over -- a cache
 * keeping a style alive to compare against, say -- takes a reference and
 * releases it with css_computed_style_destroy().
 *
 * \param style  Style to reference, may be NULL
 * \return the same style
 */
css_computed_style *css_computed_style_ref(css_computed_style *style);

/**
 * Read a CSS custom property (`--name`) off a computed style.
 *
 * Custom properties have no fixed grammar and so no generated accessor of
 * their own: their value is a token stream, kept per element and rendered
 * back to text here. This is what getComputedStyle().getPropertyValue("--x")
 * needs, which is how bundled UI code reads a design system's colours.
 *
 * \param style  Computed style to interrogate.
 * \param name   Interned property name, including the leading `--`.
 * \param value  Updated to malloc()ed NUL-terminated text owned by the
 *               caller, or to NULL if the element has no such property.
 * 
eturn CSS_OK on success, appropriate error otherwise.
 */
css_error css_computed_custom_property(const css_computed_style *style,
		lwc_string *name, char **value);

/**
 * Do two computed styles carry the same custom-property environment?
 *
 * The environments are interned, so this is a pointer comparison. A client
 * comparing two styles property by property cannot enumerate the custom
 * properties -- they are named, not indexed -- and this answers the only
 * question it needs: whether anything a descendant's var() could read has
 * changed.
 *
 * \param a First style, may be NULL
 * \param b Second style, may be NULL
 * \return true if the two carry the same environment
 */
bool css_computed_style_same_custom(const css_computed_style *a,
		const css_computed_style *b);

/**
 * Are two computed styles equal in everything but their custom-property
 * environment?
 *
 * An environment rebuilt from a re-parsed sheet is a new object with the same
 * values, so the pointer compare above calls it a change. A style that
 * differs in nothing else paints exactly as before.
 *
 * \param a First style, may be NULL
 * \param b Second style, may be NULL
 * eturn true if equal apart from the environment
 */
bool css_computed_style_equal_but_custom(const css_computed_style *a,
		const css_computed_style *b);

css_error css_computed_style_compose(
		const css_computed_style *restrict parent,
		const css_computed_style *restrict child,
		const css_unit_ctx *unit_ctx,
		css_computed_style **restrict result);

/******************************************************************************
 * speciality formatters                                                      *
 ******************************************************************************/

/**
 * Format a value into a text string controled by a list style
 *
 * \param[in] style The computed style to use for formatting
 * \param[in] value The value to format
 * \param[out] buffer The buffer to recive the formatted result
 * \param[in] buffer_length The length of the buffer
 * \param[out] format_length The complete length of the formatted result which
 *                             may exceed buffer_length in which case the
 *                             buffer data will not be complete.
 * \return CSS_OK on success and the buffer and format_length updated
 */
css_error css_computed_format_list_style(
		const css_computed_style *style,
		int value,
		char *buffer,
		size_t buffer_length,
		size_t *format_length);

/**
 * Format a value with an explicitly named counter style.
 *
 * Unlike css_computed_format_list_style() the style is not taken from a
 * computed style, so this serves the `counter()` / `counters()` content
 * functions, which carry their own style argument. The style's suffix (the
 * "." of a decimal list marker) is NOT part of the result: CSS 2.1 12.2 gives
 * it to list markers only.
 *
 * \param[in] list_style_type A css_list_style_type_e value
 * \param[in] value The value to format
 * \param[out] buffer The buffer to receive the formatted result
 * \param[in] buffer_length The length of the buffer
 * \param[out] format_length The complete length of the formatted result, which
 *                             may exceed buffer_length in which case the
 *                             buffer data will not be complete.
 * \return CSS_OK on success and the buffer and format_length updated
 */
css_error css_format_counter_style(
		uint8_t list_style_type,
		int value,
		char *buffer,
		size_t buffer_length,
		size_t *format_length);

/******************************************************************************
 * Property accessors                                                         *
 ******************************************************************************/

uint8_t css_computed_letter_spacing(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_outline_color(
		const css_computed_style *style, css_color *color);

uint8_t css_computed_outline_width(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_border_spacing(
		const css_computed_style *style,
		css_fixed *hlength, css_unit *hunit,
		css_fixed *vlength, css_unit *vunit);

/* border-radius, one accessor per corner. `hlength` is the radius along the
 * box's horizontal axis and `vlength` the vertical one; either may be
 * CSS_UNIT_PCT, which the client resolves against the border box's width and
 * height respectively. */
uint8_t css_computed_border_top_left_radius(
		const css_computed_style *style,
		css_fixed *hlength, css_unit *hunit,
		css_fixed *vlength, css_unit *vunit);

uint8_t css_computed_border_top_right_radius(
		const css_computed_style *style,
		css_fixed *hlength, css_unit *hunit,
		css_fixed *vlength, css_unit *vunit);

uint8_t css_computed_border_bottom_right_radius(
		const css_computed_style *style,
		css_fixed *hlength, css_unit *hunit,
		css_fixed *vlength, css_unit *vunit);

uint8_t css_computed_border_bottom_left_radius(
		const css_computed_style *style,
		css_fixed *hlength, css_unit *hunit,
		css_fixed *vlength, css_unit *vunit);

uint8_t css_computed_word_spacing(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_counter_increment(
		const css_computed_style *style,
		const css_computed_counter **counters);

uint8_t css_computed_counter_reset(
		const css_computed_style *style,
		const css_computed_counter **counters);

uint8_t css_computed_cursor(
		const css_computed_style *style,
		lwc_string ***urls);

uint8_t css_computed_clip(
		const css_computed_style *style,
		css_computed_clip_rect *rect);

uint8_t css_computed_content(
		const css_computed_style *style,
		const css_computed_content_item **content);

uint8_t css_computed_vertical_align(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_font_size(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_border_top_width(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_border_right_width(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_border_bottom_width(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_border_left_width(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_background_image(
		const css_computed_style *style,
		lwc_string **url);

/**
 * The gradient background-image was given, if it was given one.
 *
 * A gradient and a url() are both <image> values, so both report
 * CSS_BACKGROUND_IMAGE_IMAGE from css_computed_background_image(); which of
 * the two it is, is this. Zero means the image is a url (or there is none).
 *
 * \param style  Style to read
 * 
eturn Interned gradient index for css_gradient_get(), or zero
 */
uint32_t css_computed_background_gradient(
		const css_computed_style *style);

/**
 * The `border-image` gradient, if one was given.
 *
 * Only the <gradient> form of border-image-source is stored: a url() image
 * or `none` reads as zero. The slice/width/outset/repeat components are not
 * kept -- the renderer paints the gradient across the border box, which is
 * what the underline idiom (`border-image: linear-gradient(...) 1`) wants.
 *
 * \param style  Style to read
 * \return Interned gradient index for css_gradient_get(), or zero
 */
uint32_t css_computed_border_gradient(
		const css_computed_style *style);

/**
 * The `box-shadow` list, if one was given.
 *
 * @param style  Style to read
 * @return Interned shadow list index for css_shadow_get(), or zero for none
 */
uint32_t css_computed_box_shadow(
		const css_computed_style *style);

uint8_t css_computed_mask_image(
		const css_computed_style *style,
		lwc_string **url);

/**
 * Could this pointer still be a live computed style?
 *
 * A cheap "has this been freed under me" test for a consumer that holds
 * style pointers across the code that can release them -- a box tree, which
 * outlives the selection results it was built from whenever a refcount is
 * dropped one time too many.
 *
 * It reads only the refcount, which sits at the far end of the block: a
 * released style still has zero there until the allocator hands the memory
 * out again, and a block that HAS been reused holds whatever the new owner
 * wrote -- for the case that prompted this, four bytes of CSS text. Either
 * way the answer is false, and the caller gets to report which of its own
 * objects was pointing at it instead of faulting in a getter.
 *
 * Conservative in the one direction that matters: it can say "live" of a
 * dead style whose count happened to be overwritten with a plausible number,
 * but it never says "dead" of a live one.
 *
 * \param style      Pointer to test; NULL answers false.
 * \param count_out  Optional; updated with the refcount actually read, which
 *                   is what tells "freed, not yet reused" (zero) from
 *                   "reused by something else" (whatever it wrote there).
 * \return true if \a style still looks like a referenced computed style.
 */
bool css_computed_style_is_live(const css_computed_style *style,
		uint32_t *count_out);

/**
 * Read the computed `transform` function list.
 *
 * \param style  Computed style to interrogate.
 * \param items  Updated to the function list, terminated by an item whose
 *               type is CSS_TRANSFORM_FN_END. Untouched unless the return
 *               value is CSS_TRANSFORM_SET.
 * \return CSS_TRANSFORM_NONE or CSS_TRANSFORM_SET.
 */
uint8_t css_computed_transform(
		const css_computed_style *style,
		const css_computed_transform_item **items);

/**
 * Read the background layers painted beneath layer 0.
 *
 * Layers come back in paint order's reverse -- index 0 is CSS layer 1, the
 * one immediately below the ordinary background-image -- so a painter walks
 * the list backwards and then paints layer 0 last.
 *
 * \param style   Computed style to interrogate.
 * \param layers  Updated to the layer list, terminated by an entry whose
 *                 set is zero. Untouched unless the return value is
 *                CSS_BACKGROUND_LAYERS_SET.
 * \return CSS_BACKGROUND_LAYERS_NONE or CSS_BACKGROUND_LAYERS_SET.
 */
uint8_t css_computed_background_layers(
		const css_computed_style *style,
		const css_computed_bg_layer **layers);

/**
 * Read the element's animation list.
 *
 * \param style  Computed style to interrogate.
 * \return the list, or NULL if the element runs no animations.
 */
const css_computed_animation_list *css_computed_animations(
		const css_computed_style *style);

/** Number of animations the list describes (the length of animation-name). */
uint32_t css_computed_animation_count(
		const css_computed_animation_list *list);

/** animation-duration of animation \a n, in milliseconds. */
css_fixed css_computed_animation_duration_at(
		const css_computed_animation_list *list, uint32_t n);
/** animation-delay of animation \a n, in milliseconds. */
css_fixed css_computed_animation_delay_at(
		const css_computed_animation_list *list, uint32_t n);
/** animation-timing-function of animation \a n. */
const css_timing_function *css_computed_animation_timing_at(
		const css_computed_animation_list *list, uint32_t n);

/* ---- addmisc.py ---------------------------------------------------------- */

/**
 * text-overflow. \a start and \a end receive css_text_overflow_end_e; a
 * STRING end's string and a FADE_LENGTH end's length come through the
 * remaining arguments (index 0 = start, 1 = end).
 */
uint8_t css_computed_text_overflow(const css_computed_style *style,
		uint8_t *start, uint8_t *end, lwc_string **strings,
		css_fixed *lengths, css_unit *units);
uint8_t css_computed_outline_offset(const css_computed_style *style,
		css_fixed *length, css_unit *unit);
uint8_t css_computed_caret_color(const css_computed_style *style,
		css_color *color);

/* ---- addbatch3.py ------------------------------------------------------ */

/**
 * The per-axis repeat of a css_background_repeat_e value, either form.
 * \a x and \a y receive css_bg_repeat_axis_e.
 */
void css_background_repeat_axes(uint8_t repeat, uint8_t *x, uint8_t *y);

/** text-underline-position: css_text_underline_position_e bits. */
uint8_t css_computed_text_underline_position(const css_computed_style *style);
/**
 * text-emphasis-style. \a fill and \a shape are filled for the KEYWORD
 * form, \a string (borrowed) for the STRING form.
 */
uint8_t css_computed_text_emphasis_style(const css_computed_style *style,
		uint8_t *fill, uint8_t *shape, lwc_string **string);
uint8_t css_computed_text_emphasis_color(const css_computed_style *style,
		css_color *color);
/** text-emphasis-position: css_text_emphasis_position_e bits. */
uint8_t css_computed_text_emphasis_position(const css_computed_style *style);
/** touch-action: css_touch_action_e bits (CSS_TOUCH_ACTION_AUTO = 0). */
uint16_t css_computed_touch_action(const css_computed_style *style);
/**
 * color-scheme: css_color_scheme_e bits; \a idents receives the custom
 * identifiers, NULL-terminated and borrowed, or NULL.
 */
uint8_t css_computed_color_scheme(const css_computed_style *style,
		lwc_string ***idents);
/**
 * scrollbar-color. For COLORS, thumb and track receive the colours and
 * \a types the css_scrollbar_colour_type_e of each (currentcolor is the
 * client's to resolve).
 */
uint8_t css_computed_scrollbar_color(const css_computed_style *style,
		css_color *thumb, css_color *track, uint8_t types[2]);
/** will-change: the custom identifiers, NULL-terminated, or NULL. */
uint8_t css_computed_will_change(const css_computed_style *style,
		lwc_string ***idents);
/** contain: the css_contain_e bits (CSS_CONTAIN_NONE when none). */
uint8_t css_computed_contain(const css_computed_style *style);
uint8_t css_computed_content_visibility(const css_computed_style *style);
uint8_t css_computed_tab_size(const css_computed_style *style,
		css_fixed *value, css_unit *unit);
uint8_t css_computed_image_orientation(const css_computed_style *style,
		css_fixed *angle, css_unit *unit);
/** font-style's oblique angle in degrees (0 when none was given). */
css_fixed css_computed_font_style_angle(const css_computed_style *style);
uint8_t css_computed_counter_set(const css_computed_style *style,
		const css_computed_counter **counters);
/** The border-image longhands, or NULL when every one is initial. */
const css_computed_border_image *css_computed_border_image_get(
		const css_computed_style *style);
/** The transition longhands, or NULL when every one is initial. */
const css_computed_transitions *css_computed_transitions_get(
		const css_computed_style *style);
/** translate: x, y, z with units (CSS_UNIT_PCT for a percentage). */
uint8_t css_computed_translate(const css_computed_style *style,
		css_fixed *v, css_unit *units);
/** scale: sx, sy, sz. */
uint8_t css_computed_scale(const css_computed_style *style, css_fixed *v);
/** rotate: the axis (x, y, z) and the angle with its unit. */
uint8_t css_computed_rotate(const css_computed_style *style,
		css_fixed *axis, css_fixed *angle, css_unit *unit);
uint8_t css_computed_perspective(const css_computed_style *style,
		css_fixed *length, css_unit *unit);
uint8_t css_computed_perspective_origin(const css_computed_style *style,
		css_fixed *hlength, css_unit *hunit,
		css_fixed *vlength, css_unit *vunit);

/**
 * Read animation \a n's longhands, applying the spec's repetition rule: a
 * list shorter than animation-name is cycled, so
 * `animation-name: a, b; animation-direction: reverse` gives both animations
 * `reverse`.
 *
 * \a n must be below css_computed_animation_count().
 */
lwc_string *css_computed_animation_name_at(
		const css_computed_animation_list *list, uint32_t n);
uint8_t css_computed_animation_direction_at(
		const css_computed_animation_list *list, uint32_t n);
uint8_t css_computed_animation_fill_mode_at(
		const css_computed_animation_list *list, uint32_t n);
uint8_t css_computed_animation_play_state_at(
		const css_computed_animation_list *list, uint32_t n);
css_fixed css_computed_animation_iteration_count_at(
		const css_computed_animation_list *list, uint32_t n);

/**
 * Read the computed `aspect-ratio`.
 *
 * \param style  Computed style to interrogate.
 * \param num    Updated to the width term of the ratio; untouched unless
 *               the return value is CSS_ASPECT_RATIO_SET.
 * \param den    Likewise, the height term (always > 0 when set).
 * \return CSS_ASPECT_RATIO_AUTO or CSS_ASPECT_RATIO_SET.
 */
uint8_t css_computed_aspect_ratio(
		const css_computed_style *style,
		css_fixed *num, css_fixed *den);

/** \return a css_pointer_events_e (never INHERIT on a computed style). */
uint8_t css_computed_pointer_events(const css_computed_style *style);

/** \return a css_background_clip_e (never INHERIT on a computed style). */
uint8_t css_computed_background_clip(const css_computed_style *style);

/** \return a css_background_origin_e (never INHERIT on a computed style). */
uint8_t css_computed_background_origin(const css_computed_style *style);

/**
 * `scroll-snap-type`.
 *
 * \param style       Style to read
 * \param strictness  Receives a css_scroll_snap_strictness_e, or NULL
 * \return a css_scroll_snap_type_e (never INHERIT on a computed style).
 */
uint8_t css_computed_scroll_snap_type(const css_computed_style *style,
		uint8_t *strictness);

/**
 * `scroll-snap-align`.
 *
 * \param style         Style to read
 * \param inline_align  Receives the inline-axis alignment, or NULL
 * \return the block-axis css_scroll_snap_align_e.
 */
uint8_t css_computed_scroll_snap_align(const css_computed_style *style,
		uint8_t *inline_align);

/** \return a css_blend_mode_e (never INHERIT on a computed style). */
uint8_t css_computed_justify_items(const css_computed_style *style);
uint8_t css_computed_justify_self(const css_computed_style *style);
uint8_t css_computed_mix_blend_mode(const css_computed_style *style);

/** \return a css_isolation_e (never INHERIT on a computed style). */
uint8_t css_computed_isolation(const css_computed_style *style);

/** \return a css_blend_mode_e (never INHERIT on a computed style). */
uint8_t css_computed_background_blend_mode(const css_computed_style *style);

/**
 * Read the computed `line-clamp` (the `-webkit-` spelling parses to the
 * same property).
 *
 * \param style  Computed style to interrogate.
 * \param lines  Updated to the line count; untouched unless the return
 *               value is CSS_LINE_CLAMP_SET.
 * \return CSS_LINE_CLAMP_NONE or CSS_LINE_CLAMP_SET.
 */
uint8_t css_computed_line_clamp(const css_computed_style *style,
		int32_t *lines);

/**
 * `transition-duration`, collapsed to the longest DURATION of the
 * declaration in milliseconds (see css_transition_duration_e). The delay is
 * not part of it: read css_computed_transitions_get()->delay_ms to learn
 * when a transition starts, and add the two if you want its end.
 */
uint8_t css_computed_transition_duration(const css_computed_style *style,
		css_fixed *ms);


uint8_t css_computed_color(
		const css_computed_style *style,
		css_color *color);

uint8_t css_computed_list_style_image(
		const css_computed_style *style,
		lwc_string **url);

uint8_t css_computed_quotes(
		const css_computed_style *style,
		lwc_string ***quotes);

uint8_t css_computed_top(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_right(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_bottom(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_left(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_border_top_color(
		const css_computed_style *style,
		css_color *color);

uint8_t css_computed_border_right_color(
		const css_computed_style *style,
		css_color *color);

uint8_t css_computed_border_bottom_color(
		const css_computed_style *style,
		css_color *color);

uint8_t css_computed_border_left_color(
		const css_computed_style *style,
		css_color *color);

uint8_t css_computed_box_sizing(
		const css_computed_style *style);

uint8_t css_computed_height(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_line_height(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_background_color(
		const css_computed_style *style,
		css_color *color);

uint8_t css_computed_z_index(
		const css_computed_style *style,
		int32_t *z_index);

uint8_t css_computed_margin_top(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_margin_right(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_margin_bottom(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_margin_left(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_background_attachment(
		const css_computed_style *style);

uint8_t css_computed_border_collapse(
		const css_computed_style *style);

uint8_t css_computed_caption_side(
		const css_computed_style *style);

uint8_t css_computed_direction(
		const css_computed_style *style);

uint8_t css_computed_max_height(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_max_width(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_width(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_empty_cells(
		const css_computed_style *style);

uint8_t css_computed_float(
		const css_computed_style *style);

uint8_t css_computed_writing_mode(
		const css_computed_style *style);

uint8_t css_computed_font_style(
		const css_computed_style *style);

uint8_t css_computed_min_height(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_min_width(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_background_repeat(
		const css_computed_style *style);

uint8_t css_computed_background_size(
		const css_computed_style *style,
		css_fixed *hlength, css_unit *hunit,
		css_fixed *vlength, css_unit *vunit);

uint8_t css_computed_grid_column_start(
		const css_computed_style *style,
		int32_t *line);

uint8_t css_computed_grid_column_end(
		const css_computed_style *style,
		int32_t *line);

uint8_t css_computed_grid_row_start(
		const css_computed_style *style,
		int32_t *line);

uint8_t css_computed_grid_row_end(
		const css_computed_style *style,
		int32_t *line);

uint8_t css_computed_grid_template_columns(
		const css_computed_style *style,
		const css_computed_grid_track **tracks);

uint8_t css_computed_grid_template_rows(
		const css_computed_style *style,
		const css_computed_grid_track **tracks);

uint8_t css_computed_grid_auto_columns(
		const css_computed_style *style,
		const css_computed_grid_track **tracks);

uint8_t css_computed_grid_auto_rows(
		const css_computed_style *style,
		const css_computed_grid_track **tracks);

uint8_t css_computed_grid_auto_flow(
		const css_computed_style *style);

uint8_t css_computed_grid_template_areas(
		const css_computed_style *style,
		const css_computed_grid_areas **areas);

/**
 * The custom-ident an item's placement names, or NULL if it names none.
 *
 * A named line or area is a placement the four grid-line longhands cannot
 * express as an integer, so the name is carried alongside them: the
 * longhand itself stays `auto` (which is what a consumer that ignores
 * names should do with it) and the name is looked up in the container's
 * grid-template-areas at layout time.
 *
 * \param side  one of CSS_GRID_LINE_COLUMN_START .. CSS_GRID_LINE_ROW_END
 */
lwc_string *css_computed_grid_line_name(
		const css_computed_style *style,
		int side);

enum css_grid_line_side_e {
	CSS_GRID_LINE_COLUMN_START	= 0,
	CSS_GRID_LINE_COLUMN_END	= 1,
	CSS_GRID_LINE_ROW_START		= 2,
	CSS_GRID_LINE_ROW_END		= 3,
	CSS_GRID_LINE_N_SIDES		= 4
};

uint8_t css_computed_object_fit(
		const css_computed_style *style);

uint8_t css_computed_word_break(
		const css_computed_style *style);

uint8_t css_computed_line_break(
		const css_computed_style *style);

/** eturn a css_appearance_e (never INHERIT on a computed style).
 *
 * Only `none` is acted on: it is how an author says a form control must
 * stop being a native widget and take the box decorations and the
 * generated content the sheet gives it instead. */
uint8_t css_computed_appearance(
		const css_computed_style *style);

uint8_t css_computed_scrollbar_width(
		const css_computed_style *style);

uint8_t css_computed_clear(
		const css_computed_style *style);

uint8_t css_computed_padding_top(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_padding_right(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_padding_bottom(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_padding_left(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_overflow_x(
		const css_computed_style *style);

uint8_t css_computed_overflow_y(
		const css_computed_style *style);

uint8_t css_computed_position(
		const css_computed_style *style);

uint8_t css_computed_opacity(
		const css_computed_style *style,
		css_fixed *opacity);

uint8_t css_computed_fill_opacity(
		const css_computed_style *style,
		css_fixed *fill_opacity);

/**
 * The computed `fill` / `stroke` paint (SVG 1.1 11.3).
 *
 * Returns CSS_FILL_UNSET (CSS_STROKE_UNSET) when nothing in the cascade set
 * the property, in which case the element's presentation attribute stands.
 *  color is only meaningful for CSS_FILL_COLOR; CSS_FILL_CURRENT_COLOR
 * resolves against css_computed_color().
 */
uint8_t css_computed_fill(
		const css_computed_style *style,
		css_color *color);

uint8_t css_computed_stroke(
		const css_computed_style *style,
		css_color *color);

uint8_t css_computed_stroke_opacity(
		const css_computed_style *style,
		css_fixed *stroke_opacity);

uint8_t css_computed_text_transform(
		const css_computed_style *style);

uint8_t css_computed_text_indent(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_white_space(
		const css_computed_style *style);

uint8_t css_computed_background_position(
		const css_computed_style *style,
		css_fixed *hlength, css_unit *hunit,
		css_fixed *vlength, css_unit *vunit);

/**
 * `transform-origin`. Always reports CSS_TRANSFORM_ORIGIN_SET; the initial
 * value comes back as 50% 50%.
 */
uint8_t css_computed_transform_origin(
		const css_computed_style *style,
		css_fixed *hlength, css_unit *hunit,
		css_fixed *vlength, css_unit *vunit);

/**
 * `object-position`. Always reports CSS_OBJECT_POSITION_SET; the initial
 * value comes back as 50% 50%.
 */
uint8_t css_computed_object_position(
		const css_computed_style *style,
		css_fixed *hlength, css_unit *hunit,
		css_fixed *vlength, css_unit *vunit);

uint8_t css_computed_break_after(
		const css_computed_style *style);

uint8_t css_computed_break_before(
		const css_computed_style *style);

uint8_t css_computed_break_inside(
		const css_computed_style *style);

uint8_t css_computed_column_count(
		const css_computed_style *style,
		int32_t *column_count);

uint8_t css_computed_column_fill(
		const css_computed_style *style);

uint8_t css_computed_column_gap(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_row_gap(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_column_rule_color(
		const css_computed_style *style,
		css_color *color);

uint8_t css_computed_column_rule_style(
		const css_computed_style *style);

uint8_t css_computed_column_rule_width(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_column_span(
		const css_computed_style *style);

uint8_t css_computed_column_width(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_display(
		const css_computed_style *style, bool root);

uint8_t css_computed_display_static(
		const css_computed_style *style);

uint8_t css_computed_font_variant(
		const css_computed_style *style);

uint8_t css_computed_text_decoration(
		const css_computed_style *style);

uint8_t css_computed_text_decoration_style(
		const css_computed_style *style);

/* The length is returned in its computed unit (em, percentage of 1em, ...);
 * resolve it the way any other length property is resolved. */
uint8_t css_computed_text_decoration_thickness(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

/* Always returns CSS_TEXT_DECORATION_COLOR_COLOR: currentColor is resolved
 * against the element's computed `color` here. */
uint8_t css_computed_text_decoration_color(
		const css_computed_style *style,
		css_color *color);

/* Returns CSS_ACCENT_COLOR_AUTO -- leaving *color untouched -- or
 * CSS_ACCENT_COLOR_COLOR with currentColor already resolved. */
uint8_t css_computed_accent_color(
		const css_computed_style *style,
		css_color *color);

uint8_t css_computed_font_family(
		const css_computed_style *style,
		lwc_string ***names);

uint8_t css_computed_border_top_style(
		const css_computed_style *style);

uint8_t css_computed_border_right_style(
		const css_computed_style *style);

uint8_t css_computed_border_bottom_style(
		const css_computed_style *style);

uint8_t css_computed_border_left_style(
		const css_computed_style *style);

uint8_t css_computed_font_weight(
		const css_computed_style *style);

uint8_t css_computed_list_style_type(
		const css_computed_style *style);

uint8_t css_computed_outline_style(
		const css_computed_style *style);

uint8_t css_computed_table_layout(
		const css_computed_style *style);

uint8_t css_computed_unicode_bidi(
		const css_computed_style *style);

uint8_t css_computed_visibility(
		const css_computed_style *style);

uint8_t css_computed_list_style_position(
		const css_computed_style *style);

uint8_t css_computed_text_align(
		const css_computed_style *style);

uint8_t css_computed_page_break_after(
		const css_computed_style *style);

uint8_t css_computed_page_break_before(
		const css_computed_style *style);

uint8_t css_computed_page_break_inside(
		const css_computed_style *style);

uint8_t css_computed_orphans(
		const css_computed_style *style,
		int32_t *orphans);

uint8_t css_computed_widows(
		const css_computed_style *style,
		int32_t *widows);

uint8_t css_computed_align_content(
		const css_computed_style *style);

uint8_t css_computed_align_items(
		const css_computed_style *style);

uint8_t css_computed_align_self(
		const css_computed_style *style);

uint8_t css_computed_flex_basis(
		const css_computed_style *style,
		css_fixed *length,
		css_unit *unit);

uint8_t css_computed_flex_direction(
		const css_computed_style *style);

uint8_t css_computed_flex_grow(
		const css_computed_style *style,
		css_fixed *number);

uint8_t css_computed_flex_shrink(
		const css_computed_style *style,
		css_fixed *number);

uint8_t css_computed_overflow_wrap(
		const css_computed_style *style);

uint8_t css_computed_flex_wrap(
		const css_computed_style *style);

uint8_t css_computed_justify_content(
		const css_computed_style *style);

uint8_t css_computed_order(
		const css_computed_style *style,
		int32_t *order);

#ifdef __cplusplus
}
#endif

/* CSS Scroll Snap 1. Sides are 0 top, 1 right, 2 bottom, 3 left. */
uint8_t css_computed_scroll_margin(const css_computed_style *style,
		int side, css_fixed *length, css_unit *unit);
uint8_t css_computed_scroll_padding(const css_computed_style *style,
		int side, css_fixed *length, css_unit *unit);

/* CSS Masking 1. Lists, one entry per layer; a list shorter than
 * mask-image repeats (section 7). NULL means nothing set (initial). */
typedef struct css_mask_image_item {
	uint8_t type;		/**< css_background_image_e: NONE or IMAGE */
	lwc_string *uri;	/**< Referenced; NULL unless IMAGE */
	uint32_t gradient;	/**< css_gradient index, 0 for none */
} css_mask_image_item;

typedef struct css_mask_position_item {
	css_fixed a, b;
	uint8_t ua, ub;		/**< css_unit */
} css_mask_position_item;

typedef struct css_mask_size_item {
	uint8_t type;		/**< css_background_size_e */
	uint8_t ua, ub;
	css_fixed a, b;		/**< Negative encodes `auto` */
} css_mask_size_item;

typedef struct css_computed_mask {
	uint8_t n_image, n_mode, n_repeat, n_position;
	uint8_t n_clip, n_origin, n_size, n_composite;
	uint8_t inherit;	/**< bit per longhand, awaiting compose */
	css_mask_image_item *image;
	uint8_t *mode;		/**< css_mask_mode_e */
	uint8_t *repeat;	/**< css_background_repeat_e */
	css_mask_position_item *position;
	uint8_t *clip;		/**< css_mask_box_e */
	uint8_t *origin;	/**< css_mask_box_e */
	css_mask_size_item *size;
	uint8_t *composite;	/**< css_mask_composite_e */
} css_computed_mask;

/* Bits of css_computed_mask.inherit */
enum css_mask_longhand_e {
	CSS_MASK_LH_IMAGE = 1, CSS_MASK_LH_MODE = 2, CSS_MASK_LH_REPEAT = 4,
	CSS_MASK_LH_POSITION = 8, CSS_MASK_LH_CLIP = 16,
	CSS_MASK_LH_ORIGIN = 32, CSS_MASK_LH_SIZE = 64,
	CSS_MASK_LH_COMPOSITE = 128
};

/* clip-path. The values are (length, unit) pairs, laid out per shape:
 * inset: 4 insets (top right bottom left) then 8 radii (tl tr br bl,
 * horizontal then vertical); circle: radius, x, y; ellipse: rx, ry, x, y;
 * polygon: n points (x, y each). radius_kind says whether a circle/ellipse
 * radius is closest-side, farthest-side or the length in v. uri is the
 * url() target, or the path() data. */
typedef struct css_computed_clip_path {
	uint8_t type;		/**< css_clip_path_e */
	uint8_t box;		/**< css_mask_box_e, NONE if not given */
	uint8_t fill_rule;	/**< css_clip_fill_e */
	uint8_t radius_kind[2];	/**< css_clip_radius_e */
	uint16_t n;		/**< Number of (length, unit) pairs */
	lwc_string *uri;
	css_fixed *v;
	uint8_t *u;
} css_computed_clip_path;

const css_computed_mask *css_computed_mask_get(const css_computed_style *style);
const css_computed_clip_path *css_computed_clip_path_get(
		const css_computed_style *style);

/* CSS Fonts 3/4 */
typedef struct css_font_setting {
	uint32_t tag;		/**< Four ASCII characters, big-endian */
	css_fixed value;	/**< An integer for features, a number for
				 *   variations */
} css_font_setting;

typedef struct css_font_settings {
	uint32_t n;
	css_font_setting e[1];	/**< n entries */
} css_font_settings;

#define CSS_FONT_ALTERNATE_MAX_IDENTS 8

typedef struct css_font_alternate {
	uint8_t kind;		/**< css_font_alternate_e */
	uint8_t n;
	lwc_string *idents[CSS_FONT_ALTERNATE_MAX_IDENTS];
} css_font_alternate;

typedef struct css_font_alternates {
	uint8_t historical_forms;
	uint8_t n;
	css_font_alternate e[1];	/**< n entries */
} css_font_alternates;

uint8_t css_computed_font_size_adjust(const css_computed_style *style,
		uint8_t *metric, bool *from_font, css_fixed *value);
uint16_t css_computed_font_variant_ligatures(const css_computed_style *style);
uint8_t css_computed_font_variant_numeric(const css_computed_style *style);
uint8_t css_computed_font_variant_east_asian(const css_computed_style *style);
const css_font_alternates *css_computed_font_variant_alternates(
		const css_computed_style *style);
const css_font_settings *css_computed_font_feature_settings(
		const css_computed_style *style);
const css_font_settings *css_computed_font_variation_settings(
		const css_computed_style *style);
lwc_string *css_computed_font_language_override(
		const css_computed_style *style);
uint8_t css_computed_font_palette(const css_computed_style *style,
		lwc_string **name);

#endif
