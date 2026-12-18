/*
 * Kernel-font (fn 4) glyphs copied into libnsfb's canvas.
 * See kolibri_kostext.h for why they cannot be drawn there directly.
 */

#include <stdint.h>
#include <string.h>

#include "kolibrios/kolibri_kostext.h"

/* fn 4 redirect target: {dword width, dword height} then the pixels. */
#define KOS_SCRATCH_W 32
#define KOS_SCRATCH_H 20
static uint32_t scratch[2 + KOS_SCRATCH_W * KOS_SCRATCH_H];

/* Any colour works as the marker: the kernel writes the dword
 * 0xFF000000|colour for each glyph pixel and touches nothing else,
 * and the buffer is zeroed first. */
#define GLYPH_MARK 0xFF000000u

void nsk_kostext_size(unsigned int font, const char *text, int *w, int *h)
{
	int len = (text != NULL) ? (int)strlen(text) : 0;
	int large = (font & 0x30) != 0;
	int mul = (int)(font & 7) + 1;	/* SSS = multiplier - 1 */

	*w = (large ? NSK_KOSTEXT_LARGE_W : NSK_KOSTEXT_SMALL_W) * len * mul;
	*h = (large ? NSK_KOSTEXT_LARGE_H : NSK_KOSTEXT_SMALL_H) * mul;
}

/* Render text into scratch; false if it does not fit. */
static int kostext_render(unsigned int font, const char *text,
			  int *tw, int *th)
{
	if (text == NULL || text[0] == 0)
		return 0;

	nsk_kostext_size(font, text, tw, th);
	if (*tw <= 0 || *tw > KOS_SCRATCH_W || *th > KOS_SCRATCH_H)
		return 0;

	scratch[0] = KOS_SCRATCH_W;
	scratch[1] = KOS_SCRATCH_H;
	memset(scratch + 2, 0, sizeof(scratch) - 2 * sizeof(uint32_t));

	__asm__ __volatile__ ("int $0x40"
			      :
			      : "a"(4), "b"(0),
				"c"(((uint32_t)font << 24) | (1u << 27)),
				"d"(text), "S"(0), "D"(scratch)
			      : "memory", "cc");
	return 1;
}

void nsk_kostext_ink(unsigned int font, const char *text,
		     int *x, int *y, int *w, int *h)
{
	const uint32_t *src = scratch + 2;
	int tw, th, row, col;
	int x0 = KOS_SCRATCH_W, y0 = KOS_SCRATCH_H, x1 = -1, y1 = -1;

	*x = *y = *w = *h = 0;
	if (!kostext_render(font, text, &tw, &th))
		return;

	for (row = 0; row < th; row++)
		for (col = 0; col < tw; col++) {
			if ((src[row * KOS_SCRATCH_W + col] & GLYPH_MARK) == 0)
				continue;
			if (col < x0) x0 = col;
			if (col > x1) x1 = col;
			if (row < y0) y0 = row;
			if (row > y1) y1 = row;
		}
	if (x1 < 0)
		return;

	*x = x0;
	*y = y0;
	*w = x1 - x0 + 1;
	*h = y1 - y0 + 1;
}

void nsk_kostext_draw(uint8_t *dst, int linelen, int dst_w, int dst_h,
		      int x, int y, unsigned int font,
		      uint32_t fg, const char *text)
{
	int tw, th, row, col;
	uint32_t canvas_px;
	const uint32_t *src = scratch + 2;

	if (dst == NULL || !kostext_render(font, text, &tw, &th))
		return;

	/* The canvas is blitted from a one-byte offset, so the pixel the
	 * screen shows lives in bytes 1..3 of the dword: B, G, R. Compose
	 * that layout from the libnsfb colour (0xAABBGGRR). */
	canvas_px = (((fg >> 16) & 0xFFu) << 8) |	/* B */
		    ((fg & 0x00FF00u) << 8) |		/* G */
		    ((fg & 0x0000FFu) << 24) |		/* R */
		    0xFFu;	/* the left neighbour's alpha in the +1 blit */

	for (row = 0; row < th; row++) {
		int dy = y + row;
		uint32_t *drow;

		if (dy < 0 || dy >= dst_h)
			continue;

		drow = (uint32_t *)(dst + (size_t)dy * linelen);

		for (col = 0; col < tw; col++) {
			int dx = x + col;

			if (dx < 0 || dx >= dst_w)
				continue;
			if ((src[row * KOS_SCRATCH_W + col] & GLYPH_MARK) == 0)
				continue;	/* not a glyph pixel */

			drow[dx] = canvas_px;
		}
	}
}
