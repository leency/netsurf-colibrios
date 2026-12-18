/*
 * ColibriOS native hardware mouse cursors (ported from the 3.4 nskolibrios
 * port). Loads res/cursors/*.png as ARGB 32x32 images and installs them as
 * real ColibriOS cursors via syscall 37.4 (load indirect) / 37.5 (set for
 * window), instead of the framebuffer frontend's software-drawn pointer.
 */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <setjmp.h>
#include <stdint.h>

#include <png.h>

#include <libnsfb.h>              /* nsfb_t, nsfb_event_t, bbox_t (fbtk.h needs them) */
#include <libnsfb_event.h>
#include <libnsfb_plot.h>

#include "kolibrios/gui.h"      /* bbox_t (needed by fbtk.h) */
#include "kolibrios/fbtk.h"     /* struct fbtk_bitmap */
#include "netsurf/mouse.h"        /* gui_pointer_shape, GUI_POINTER_* */

#include "kolibrios/kolibri_cursors.h"
#include "kolibrios/kolibri_split.h"

extern char **respaths;           /* <exe dir>/res, from findfile.c */

/* Decode a PNG file into an fbtk_bitmap (B,G,R,A order, like the rest of fbtk). */
static bool kolibri_load_icon_png(const char *path, struct fbtk_bitmap *bmp)
{
	FILE *fp;
	png_structp png;
	png_infop info;
	png_uint_32 w, h, y;
	int bit_depth, color_type;
	png_bytep *rows = NULL;
	uint8_t *pix = NULL;

	fp = fopen(path, "rb");
	if (fp == NULL)
		return false;

	png = png_create_read_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
	if (png == NULL) {
		fclose(fp);
		return false;
	}
	info = png_create_info_struct(png);
	if (info == NULL) {
		png_destroy_read_struct(&png, NULL, NULL);
		fclose(fp);
		return false;
	}

	if (setjmp(png_jmpbuf(png))) {
		free(rows);
		free(pix);
		png_destroy_read_struct(&png, &info, NULL);
		fclose(fp);
		return false;
	}

	png_init_io(png, fp);
	png_read_info(png, info);
	w = png_get_image_width(png, info);
	h = png_get_image_height(png, info);
	bit_depth = png_get_bit_depth(png, info);
	color_type = png_get_color_type(png, info);

	/* Normalise everything to 8-bit RGBA. */
	if (color_type == PNG_COLOR_TYPE_PALETTE)
		png_set_palette_to_rgb(png);
	if (color_type == PNG_COLOR_TYPE_GRAY && bit_depth < 8)
		png_set_expand_gray_1_2_4_to_8(png);
	if (png_get_valid(png, info, PNG_INFO_tRNS))
		png_set_tRNS_to_alpha(png);
	if (bit_depth == 16)
		png_set_strip_16(png);
	if (color_type == PNG_COLOR_TYPE_GRAY ||
	    color_type == PNG_COLOR_TYPE_GRAY_ALPHA)
		png_set_gray_to_rgb(png);
	if (!(color_type & PNG_COLOR_MASK_ALPHA))
		png_set_filler(png, 0xff, PNG_FILLER_AFTER);
	png_read_update_info(png, info);

	pix = malloc((size_t) w * h * 4);
	rows = malloc(sizeof(png_bytep) * h);
	if (pix == NULL || rows == NULL)
		longjmp(png_jmpbuf(png), 1);

	for (y = 0; y < h; y++)
		rows[y] = (png_bytep)(pix + (size_t) y * w * 4);
	png_read_image(png, rows);
	png_read_end(png, NULL);

	/* libpng yields R,G,B,A; fbtk wants B,G,R,A -> swap R<->B. */
	{
		size_t i, n = (size_t) w * h;
		bool opaque = true;
		for (i = 0; i < n; i++) {
			uint8_t r = pix[i * 4 + 0];
			pix[i * 4 + 0] = pix[i * 4 + 2];
			pix[i * 4 + 2] = r;
			if (pix[i * 4 + 3] != 0xff)
				opaque = false;
		}
		bmp->opaque = opaque;
	}

	free(rows);
	png_destroy_read_struct(&png, &info, NULL);
	fclose(fp);

	bmp->width = (int) w;
	bmp->height = (int) h;
	bmp->pixdata = pix;
	return true;
}

static void *kolibri_cursors[GUI_POINTER_PROGRESS + 1];

/* fn 37.4 LOAD_INDIRECT: ecx = ARGB 32x32 image, edx = 0xXXYY0002 (hotspot) */
static void *kolibri_load_cursor_indirect(void *argb32, int hot_x, int hot_y)
{
	void *handle;
	unsigned edx = (((unsigned)hot_x & 0xFF) << 24) |
		       (((unsigned)hot_y & 0xFF) << 16) | 2u;
	__asm__ __volatile__ ("int $0x40"
		: "=a"(handle)
		: "a"(37), "b"(4), "c"(argb32), "d"(edx)
		: "memory");
	return handle;
}

/* fn 37.5: set cursor for this window (0 restores the default arrow). */
static void *kolibri_set_hw_cursor(void *handle)
{
	void *old;
	__asm__ __volatile__ ("int $0x40"
		: "=a"(old)
		: "a"(37), "b"(5), "c"(handle));
	return old;
}

/* cross.png's marker is (0,255,25) rather than pure green, so allow a margin.
   Data is B,G,R,A. */
static bool kolibri_marker_pixel(const unsigned char *p)
{
	return p[3] == 255 && p[1] == 255 && p[2] < 64 && p[0] < 64;
}

/* Detect NetSurf's green hotspot markers: row 0 and column 0 each carry a
   single green pixel giving the hotspot x/y. The rest of that row and column
   can legitimately be artwork (point.png's hand reaches column 0), so only the
   marker pixels themselves are considered, and only they are erased -- cropping
   the row/column would clip those cursors. */
static int kolibri_cursor_hotspot(unsigned char *p, int w, int h,
		int *hx, int *hy)
{
	int i, nx = 0, ny = 0;

	*hx = 0;
	*hy = 0;

	for (i = 0; i < w; i++) {
		if (kolibri_marker_pixel(p + (size_t)i * 4)) {
			nx++;
			*hx = i;
		}
	}
	for (i = 0; i < h; i++) {
		if (kolibri_marker_pixel(p + (size_t)i * w * 4)) {
			ny++;
			*hy = i;
		}
	}
	if (nx != 1 || ny != 1)
		return 0;

	memset(p + (size_t)(*hx) * 4, 0, 4);
	memset(p + (size_t)(*hy) * w * 4, 0, 4);
	return 1;
}

static void *kolibri_load_one_cursor(const char *base, const char *file,
		int fb_hx, int fb_hy)
{
	struct fbtk_bitmap tmp;
	char path[256];
	unsigned char *cur;
	void *handle = NULL;
	int y, w, h;
	int hx = fb_hx, hy = fb_hy;
	int mhx, mhy;

	memset(&tmp, 0, sizeof(tmp));
	snprintf(path, sizeof(path), "%s/cursors/%s", base, file);
	if (kolibri_load_icon_png(path, &tmp) == false) {
		snprintf(path, sizeof(path), "%s/pointers/%s", base, file);
		if (kolibri_load_icon_png(path, &tmp) == false)
			return NULL;
	}

	if (kolibri_cursor_hotspot((unsigned char *)tmp.pixdata, tmp.width,
				   tmp.height, &mhx, &mhy)) {
		hx = mhx;
		hy = mhy;
	}

	cur = calloc(32 * 32, 4);
	if (cur != NULL) {
		w = tmp.width  > 32 ? 32 : tmp.width;
		h = tmp.height > 32 ? 32 : tmp.height;
		for (y = 0; y < h; y++) {
			memcpy(cur + (size_t)y * 32 * 4,
			       (unsigned char *)tmp.pixdata +
			         (size_t)y * tmp.width * 4,
			       (size_t)w * 4);
		}
		handle = kolibri_load_cursor_indirect(cur, hx, hy);
		/* LOAD_INDIRECT copies the image into the kernel's own
		 * cursor object; ours is done with. */
		free(cur);
	}

	free((void *)tmp.pixdata);
	return handle;
}

/* exported: load all cursor shapes. Call after respaths is set. */
void kolibri_load_cursors(void)
{
	static const struct {
		int shape; const char *file; int hx, hy;
	} map[] = {
		{ GUI_POINTER_DEFAULT,     "default.png",     0,  0 },
		{ GUI_POINTER_POINT,       "point.png",       5,  0 },
		{ GUI_POINTER_CARET,       "caret.png",       4, 10 },
		{ GUI_POINTER_MENU,        "menu.png",        0,  0 },
		{ GUI_POINTER_UP,          "up-down.png",     6,  9 },
		{ GUI_POINTER_DOWN,        "up-down.png",     6,  9 },
		{ GUI_POINTER_LEFT,        "left-right.png",  9,  6 },
		{ GUI_POINTER_RIGHT,       "left-right.png",  9,  6 },
		{ GUI_POINTER_RU,          "ru-ld.png",       7,  7 },
		{ GUI_POINTER_LD,          "ru-ld.png",       7,  7 },
		{ GUI_POINTER_LU,          "lu-rd.png",       7,  7 },
		{ GUI_POINTER_RD,          "lu-rd.png",       7,  7 },
		{ GUI_POINTER_CROSS,       "cross.png",       8,  8 },
		{ GUI_POINTER_MOVE,        "move.png",        8, 11 },
		{ GUI_POINTER_WAIT,        "wait.png",        8, 11 },
		{ GUI_POINTER_HELP,        "help.png",        0,  0 },
		{ GUI_POINTER_NO_DROP,     "no_drop.png",     8, 11 },
		{ GUI_POINTER_NOT_ALLOWED, "not_allowed.png",10, 10 },
		{ GUI_POINTER_PROGRESS,    "progress.png",    0,  0 },
	};
	const char *base;
	unsigned i;

	if (respaths == NULL || *respaths == NULL)
		return;
	base = *respaths;

	for (i = 0; i < (sizeof(map) / sizeof(map[0])); i++)
		kolibri_cursors[map[i].shape] =
			kolibri_load_one_cursor(base, map[i].file,
						map[i].hx, map[i].hy);
}

/* The cursor handle currently requested by the core. ColibriOS resets the
 * window's cursor to the default arrow on every fn 0 (window redraw), so it
 * must be re-applied after each redraw (see kolibri_reapply_cursor). */
static void *kolibri_current_cursor = NULL;

/* exported: switch the window cursor to the shape the core requested. */
void kolibri_gui_set_pointer(int shape)
{
	void *handle = NULL;

	/* The page process has no window; the shape goes to the one that
	 * does. */
	if (nsk_split_role == NSK_SPLIT_WORKER) {
		nsk_split_set_cursor(shape);
		return;
	}

	/* TEMPORARY (compressor.io: no hand over a <button>). The core does
	 * compute POINT for it -- the box walk reads `cursor: pointer` off
	 * the box -- so either that shape never arrives here or something
	 * puts the arrow back immediately afterwards. Log the shape and the
	 * caller (symbolize with tools/sym.py) so the stomper can be named
	 * instead of guessed at; a run of POINT,DEFAULT pairs is the tell.
	 * Take this back out once it has answered. */
	{
		extern void nsk_log(const char *);
		static int budget = 60;
		static int last = -1;

		if (budget > 0 && shape != last) {
			char b[96];

			budget--;
			last = shape;
			snprintf(b, sizeof b, "PTR shape=%d loaded=%d from=%p\n",
				 shape,
				 (shape >= 0 && shape <= GUI_POINTER_PROGRESS) ?
					(kolibri_cursors[shape] != NULL) : -1,
				 __builtin_return_address(0));
			nsk_log(b);
		}
	}

	if (shape >= 0 && shape <= GUI_POINTER_PROGRESS)
		handle = kolibri_cursors[shape];
	if (handle == NULL)
		handle = kolibri_cursors[GUI_POINTER_DEFAULT];

	kolibri_current_cursor = handle;
	kolibri_set_hw_cursor(handle);
}

/* exported: re-assert the current cursor after a window redraw (fn 0), which
 * otherwise reverts the window to the default arrow. */
void kolibri_reapply_cursor(void)
{
	if (kolibri_current_cursor != NULL)
		kolibri_set_hw_cursor(kolibri_current_cursor);
}
