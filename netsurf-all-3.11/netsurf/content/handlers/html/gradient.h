/*
 * Copyright 2026 NetSurf KolibriOS port
 *
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * Minimal CSS linear-gradient() support (ColibriOS extension).
 *
 * libcss has no notion of linear-gradient(), so any declaration that uses
 * one as a background image is dropped whole. As a pragmatic approximation
 * we pre-process the stylesheet source before it reaches libcss and rewrite
 *
 *     background: linear-gradient(to bottom, #96A5C4, #606F8E)
 * into
 *     background-image: url("x-grad:<hex>")
 *
 * libcss happily stores the (opaque) url; box construction decodes the hex
 * back into a struct nsk_gradient and hangs it on the box, and the redraw
 * code paints it with horizontal/vertical solid strips through the ordinary
 * rectangle plotter. Only axis-aligned gradients (to top/bottom/left/right,
 * or an angle that is a multiple of 90deg) with hex/rgb[a] colour stops are
 * handled; anything else is left untouched (and thus dropped, as before).
 */

#ifndef netsurf_html_gradient_h_
#define netsurf_html_gradient_h_

#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>

struct rect;
struct redraw_context;
struct css_gradient;

/**
 * Stylesheet source rewrite pass: linear-gradient(...) -> url("x-grad:...").
 *
 * \param src      Stylesheet source bytes (need not be NUL-terminated)
 * \param len      Number of bytes in \a src
 * \param out_len  Updated with the length of the returned buffer
 * \return malloc()ed rewritten source, or NULL if nothing changed
 */
char *nscss_rewrite_gradients(const char *src, size_t len, size_t *out_len);

/**
 * The same rewrite, offered one offset at a time so the fused declaration
 * pass (nscss_rewrite_decls()) can run it alongside the others in a single
 * walk instead of giving it a whole pass of its own.
 *
 * \param src      Stylesheet source bytes
 * \param len      Number of bytes in \a src
 * \param i        Offset to attempt a rewrite at
 * \param rep      Updated with the replacement text (owned by this module,
 *                 valid until the next call) when the return value is > \a i
 * \param replen   Updated with the length of \a rep
 * \param back     Updated with the number of bytes to un-emit AHEAD of \a i
 *                 (a vendor prefix the rewrite has to swallow)
 * \param skip     Updated with an offset this rewrite must not be retried
 *                 before, when it declines a gradient it has already read
 * \return offset just past the consumed source, or 0 if nothing matched
 */
size_t nscss_try_gradient(const char *src, size_t len, size_t i,
		const char **rep, size_t *replen, size_t *back, size_t *skip);

/**
 * Find the gradient argument lists the rewrite would expand var() in.
 *
 * Every linear-/radial-gradient() whose argument list mentions var(), in
 * source order; a gradient nested inside one is covered by the outer list.
 * These are the only places the rewrite reads the custom-property palette,
 * so they are what a compiled sheet's dependence on the palette comes down
 * to.
 *
 * \param src        Stylesheet source bytes
 * \param len        Number of bytes in \a src
 * \param args_out   Updated with a malloc()ed array of (offset, length)
 *                   pairs, or NULL when there are none
 * \param count_out  Updated with the number of pairs
 * \return false on allocation failure (nothing is returned then)
 */
bool nsk_gradient_var_args(const char *src, size_t len, uint32_t **args_out,
		uint32_t *count_out);

/**
 * Hash what those argument lists expand to against the current palette.
 *
 * Two palettes that give every listed argument the same expansion give the
 * sheet the same rewrite, whatever else differs between them.
 *
 * \param src    The source \a args was found in (or identical bytes)
 * \param args   Pairs from nsk_gradient_var_args()
 * \param count  Number of pairs
 * \return 64-bit hash of the expansions
 */
uint64_t nsk_gradient_palette_hash(const char *src, const uint32_t *args,
		uint32_t count);

/**
 * Decode an "x-grad:<hex>" url (as produced by the rewrite pass) into a
 * gradient descriptor allocated under the given talloc context.
 *
 * \param url   URL string (need not be NUL-terminated)
 * \param len   Length of \a url
 * \param tctx  talloc context to allocate the descriptor under
 * \return descriptor (opaque struct nsk_gradient *) or NULL if not ours
 */
void *nsk_gradient_decode(const char *url, size_t len, void *tctx);

/**
 * Paint a decoded gradient covering the border box (bx,by,bw,bh), clipped
 * to \a clip. Coordinates are device pixels.
 *
 * \param ctx    redraw context
 * \param grad   descriptor from nsk_gradient_decode()
 * \param bx,by  top-left of the box the gradient spans
 * \param bw,bh  width/height of that box
 * \param scale  current redraw scale (for px colour-stop positions)
 * \param bg     opaque background colour, for pre-blending translucent stops
 * \param clip   rectangle to clip the fill to
 * \return true on success
 */
bool nsk_gradient_plot(const struct redraw_context *ctx, void *grad,
		int bx, int by, int bw, int bh, float scale,
		unsigned int bg, const struct rect *clip);

/**
 * Convert a gradient libcss parsed for itself into a paintable descriptor.
 *
 * The source rewrite above can only reach a gradient it can READ: a
 * `linear-gradient()` whose arguments are still var() references at rewrite
 * time (Tailwind v4 builds every gradient that way -- the stop list arrives
 * through `--tw-gradient-stops`) is left alone, and libcss then parses it as
 * a real <image> value. That path had no renderer, so xe.com's hero -- a
 * `bg-linear-to-l from-blue-850 to-blue-700` banner of white text on navy --
 * painted white on white.
 *
 * Linear gradients only; a radial or conic one has no strip renderer to go to.
 *
 * \param cg    Descriptor from css_gradient_get()
 * \param tctx  talloc context to allocate under
 * \return descriptor (opaque struct nsk_gradient *), or NULL if this
 *         gradient cannot be painted
 */
void *nsk_gradient_from_css(const struct css_gradient *cg, void *tctx);

/**
 * Build a two-stop top-to-bottom ramp, without going through CSS source.
 *
 * The rewrite above only ever runs over AUTHOR sheets, so a
 * `linear-gradient()` written in the UA stylesheet reaches libcss untouched
 * and is dropped -- there is no x-grad url for box construction to decode.
 * The port's own widget faces therefore build their ramp here instead.
 *
 * \param top     0xRRGGBB at the top edge
 * \param bottom  0xRRGGBB at the bottom edge
 * \param tctx    talloc context to allocate the descriptor under
 * \return descriptor (opaque struct nsk_gradient *), or NULL on OOM
 */
void *nsk_gradient_vertical(unsigned int top, unsigned int bottom, void *tctx);

/**
 * Average colour of a gradient's stops, as a NetSurf colour whose top byte is
 * the INVERSE mean alpha (0 = opaque): composite it over what is behind with
 * nsk_blend_bg() before using it as a backdrop. Used as the background-colour
 * hint for text anti-aliasing (and translucent borders) over the gradient.
 */
unsigned int nsk_gradient_avg(void *grad);

/**
 * The one colour that best stands in for the whole ramp: what fast mode
 * paints instead of a gradient.
 *
 * Not the mean of the stops the way nsk_gradient_avg() is -- that answers a
 * different question and answers it badly here. `#fff 0%, #fff 90%, #000
 * 100%` has a stop mean of mid-grey and covers the box in white, and it is
 * the coverage that has to win: this integrates the ramp over the box (over
 * its AREA for a radial, whose outer rings are much the larger part of it),
 * so a colour that holds nine tenths of the box comes out nine tenths of the
 * way to that colour. Where one colour dominates, that colour is the answer;
 * where two share the box, the answer is the blend of them.
 *
 * Alpha is carried, both through the integration (premultiplied, so a fade to
 * transparent does not pull the result toward black) and into the returned
 * colour's inverse-alpha byte, so the caller can drop a ramp that turns out
 * to be transparent throughout rather than painting a slab.
 *
 * \param grad   descriptor from nsk_gradient_decode()
 * \param bw,bh  size of the box the gradient spans, for px stop positions
 * \param scale  current redraw scale
 * \return a NetSurf colour, inverse alpha in the top byte
 */
unsigned int nsk_gradient_flat(void *grad, int bw, int bh, float scale);

/**
 * True if the gradient runs left/right rather than top/bottom. A gradient the
 * strip renderer cannot express (NSK_DIR_FLAT) reports false and has one
 * constant colour.
 */
bool nsk_gradient_is_horizontal(void *grad);

/**
 * The gradient's colour at one device coordinate along its own axis -- the x
 * for a horizontal gradient, the y otherwise. Same geometry arguments as
 * nsk_gradient_plot(), so the answer agrees with what that would paint at the
 * same place. Used by `background-clip: text`, which paints glyphs rather
 * than rectangles and so has no alpha to carry: the result is always opaque.
 */
unsigned int nsk_gradient_colour_at(void *grad, int bx, int by,
		int bw, int bh, float scale, int coord);

/**
 * True if any stop of the gradient is not fully opaque.
 *
 * Distinguishes a translucent scrim -- which only means anything painted OVER
 * the content it shades -- from an opaque decorative background layer.
 */
bool nsk_gradient_is_translucent(void *grad);

#endif
