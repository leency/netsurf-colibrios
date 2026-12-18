#ifndef KOLIBRI_KOSTEXT_H
#define KOLIBRI_KOSTEXT_H

#include <stdint.h>

/* Text drawn with the kernel's own bitmap font (fn 4) instead of FreeType.
 *
 * Used for the single glyphs of the tab strip -- the close 'x' and the new-tab
 * '+' -- so they look exactly like every other ColibriOS application.
 *
 * fn 4 renders into a small private scratch buffer (redirect mode, ecx bit
 * 27), and the glyph pixels alone are then stored into libnsfb's canvas.
 * Drawing directly into the canvas is NOT possible: the canvas is blitted
 * from a one-byte offset (the XBGR->BGRX trick in surface/kolibri.c), so the
 * byte the screen reads as red is the dword's top byte -- exactly where fn 4
 * unconditionally writes its FF alpha. Any directly-drawn glyph comes out
 * red, whatever colour is asked for.
 */

#define NSK_KOSTEXT_FONT_SMALL 0x80	/* 6x9  system font, ASCIIZ */
#define NSK_KOSTEXT_FONT_LARGE 0x90	/* 8x16 system font, ASCIIZ */
#define NSK_KOSTEXT_FONT_SMALL_X2 0x81	/* 6x9 doubled, the C-- close 'x' */

#define NSK_KOSTEXT_SMALL_W 6
#define NSK_KOSTEXT_SMALL_H 9
#define NSK_KOSTEXT_LARGE_W 8
#define NSK_KOSTEXT_LARGE_H 16

/**
 * Draw a short ASCIIZ string into a canvas with the kernel font.
 *
 * \param dst     canvas pixels (nsfb->ptr)
 * \param linelen canvas stride in bytes
 * \param dst_w   canvas size, for clipping
 * \param dst_h
 * \param x,y     top-left of the text, canvas coordinates
 * \param font    NSK_KOSTEXT_FONT_SMALL or NSK_KOSTEXT_FONT_LARGE
 * \param fg      text colour, libnsfb order (alpha ignored)
 * \param text    short ASCIIZ string
 *
 * Only the glyph pixels are written; whatever the widget painted shows
 * between them.
 */
void nsk_kostext_draw(uint8_t *dst, int linelen, int dst_w, int dst_h,
		      int x, int y, unsigned int font,
		      uint32_t fg, const char *text);

/** Pixel size of  text in the given font. */
void nsk_kostext_size(unsigned int font, const char *text, int *w, int *h);

/** Box of the lit pixels of text, relative to its top-left; 0 if none. */
void nsk_kostext_ink(unsigned int font, const char *text,
		     int *x, int *y, int *w, int *h);

#endif /* KOLIBRI_KOSTEXT_H */
