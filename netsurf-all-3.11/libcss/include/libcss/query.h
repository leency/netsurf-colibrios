/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 */

#ifndef libcss_query_h_
#define libcss_query_h_

#ifdef __cplusplus
extern "C"
{
#endif

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <libcss/errors.h>
#include <libcss/stylesheet.h>

/**
 * Ask the engine what it can parse.
 *
 * The parser already answers this question for `@supports`, and CSSOM asks
 * exactly the same one from the other side: `CSS.supports()` is the script
 * spelling of an `@supports` condition, and setting a property through
 * `element.style` must leave the declaration untouched when the value does
 * not parse. Both need one authority on what "supported" means, and the only
 * defensible authority is the property parser itself -- a table kept
 * alongside it would drift the moment a property was added.
 */

/**
 * Number of properties this engine can parse.
 *
 * \return Property count; indices 0..count-1 are valid for css_property_name()
 */
uint32_t css_property_count(void);

/**
 * Get the name of a property by index
 *
 * \param idx   Property index, 0..css_property_count()-1
 * \param name  Pointer to location to receive the name, NOT NUL-terminated
 * \param len   Pointer to location to receive the name's length
 * \return CSS_OK on success, CSS_BADPARM if the index is out of range
 *
 * The names come out in the parser's own order, which is neither alphabetical
 * nor stable across releases: properties are appended as they are
 * implemented. Callers wanting an order must impose their own.
 *
 * The storage is static and outlives any call.
 */
css_error css_property_name(uint32_t idx, const char **name, size_t *len);

/**
 * Evaluate an `@supports` condition
 *
 * \param condition  Condition text, without the `@supports` keyword, in the
 *                   syntax of the at-rule's prelude: `(display: grid)`,
 *                   `(a: b) and (c: d)`, `not (x: y)`, `selector(:has(a))`
 * \param len        Length of condition, in bytes
 * \param color      Resolver for system colour names, or NULL to treat them
 *                   as unknown. Pass the same one the client's real sheets
 *                   use: whether `(color: buttonface)` parses is decided by
 *                   this callback, so a probe without it answers false for
 *                   declarations the engine would in fact accept.
 * \param color_pw   Client data for \a color
 * \param result     Pointer to location to receive the answer
 * \return CSS_OK on success, appropriate error otherwise
 *
 * A condition that is well-formed but names things the engine knows nothing
 * about is false, not an error. CSS_INVALID means the text is not a condition
 * at all.
 */
css_error css_supports(const char *condition, size_t len,
		css_color_resolution_fn color, void *color_pw, bool *result);

/**
 * Would `name: value` take inside an @font-face rule?
 *
 * The CSSOM's answer for a descriptor: what CSSFontFaceRule.style reports
 * for a descriptor is what the @font-face parser accepts, and this asks
 * that parser. Unknown descriptors and invalid values are false.
 *
 * \param name      Descriptor name
 * \param namelen   Length of \a name
 * \param value     Value text
 * \param valuelen  Length of \a value
 * \param result    Pointer to location to receive the answer
 * \return CSS_OK on success, appropriate error otherwise
 */
css_error css_font_face_descriptor_supported(const char *name, size_t namelen,
		const char *value, size_t valuelen, bool *result);

#ifdef __cplusplus
}
#endif

#endif
