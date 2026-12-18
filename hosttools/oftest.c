/* Host harness: check the object-fit geometry maths from html/redraw.c
 * against known cases.
 * Build/run with tcc:
 *   tcc -Ishimh -I../netsurf-all-3.11/netsurf -run oftest.c
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;

/* --- copy of html_redraw_fit_object(), kept in step by hand -------------- */

enum fit { FIT_FILL = 1, FIT_CONTAIN, FIT_COVER, FIT_NONE, FIT_SCALE_DOWN };

static void fit_object(enum fit fit, int iw, int ih, int bw, int bh,
		int *ox, int *oy, int *ow, int *oh)
{
	int nw, nh;

	*ox = *oy = 0;
	*ow = bw;
	*oh = bh;

	if (fit == FIT_FILL || iw <= 0 || ih <= 0 || bw <= 0 || bh <= 0)
		return;

	if (fit == FIT_SCALE_DOWN)
		fit = (iw <= bw && ih <= bh) ? FIT_NONE : FIT_CONTAIN;

	if (fit == FIT_NONE) {
		*ow = iw;
		*oh = ih;
		*ox = (bw - iw) / 2;
		*oy = (bh - ih) / 2;
		return;
	}

	if (((long long) iw * bh > (long long) ih * bw) == (fit == FIT_CONTAIN)) {
		nw = bw;
		nh = (int) (((long long) ih * bw + iw / 2) / iw);
	} else {
		nh = bh;
		nw = (int) (((long long) iw * bh + ih / 2) / ih);
	}
	if (nw <= 0 || nh <= 0)
		return;

	*ow = nw; *oh = nh;
	*ox = (bw - nw) / 2;
	*oy = (bh - nh) / 2;
}

static void geom(const char *what, enum fit f, int iw, int ih, int bw, int bh,
		int wx, int wy, int ww, int wh)
{
	int ox, oy, ow, oh;
	fit_object(f, iw, ih, bw, bh, &ox, &oy, &ow, &oh);
	if (ox != wx || oy != wy || ow != ww || oh != wh) {
		printf("FAIL  %s: want %d,%d %dx%d got %d,%d %dx%d\n",
			what, wx, wy, ww, wh, ox, oy, ow, oh);
		fails++;
	} else {
		printf("ok    %s: %d,%d %dx%d\n", what, ox, oy, ow, oh);
	}
}

int main(void)
{
	puts("-- fit geometry --");
	/* 16:9 photo in a square box */
	geom("cover 1600x900 -> 400x400", FIT_COVER, 1600, 900, 400, 400,
		-155, 0, 711, 400);
	geom("contain 1600x900 -> 400x400", FIT_CONTAIN, 1600, 900, 400, 400,
		0, 87, 400, 225);
	/* portrait photo in a wide box */
	/* offsets truncate toward zero, sizes round half up: -511/2 == -255,
	 * and 900*200/1600 == 112.5 -> 113 */
	geom("cover 900x1600 -> 400x200", FIT_COVER, 900, 1600, 400, 200,
		0, -255, 400, 711);
	geom("contain 900x1600 -> 400x200", FIT_CONTAIN, 900, 1600, 400, 200,
		143, 0, 113, 200);
	/* already the right shape: no change either way */
	geom("cover square in square", FIT_COVER, 500, 500, 200, 200,
		0, 0, 200, 200);
	geom("contain square in square", FIT_CONTAIN, 500, 500, 200, 200,
		0, 0, 200, 200);
	/* unknown intrinsic size falls back to stretching */
	geom("cover, no intrinsic size", FIT_COVER, 0, 0, 300, 120,
		0, 0, 300, 120);

	puts("");
	puts("-- none / scale-down --");
	/* none always paints at the intrinsic size, centred; it may overflow
	 * the box (negative offsets), and the clip crops it. */
	geom("none small in big", FIT_NONE, 100, 50, 400, 200,
		150, 75, 100, 50);
	geom("none big in small", FIT_NONE, 800, 400, 400, 200,
		-200, -100, 800, 400);
	/* scale-down picks whichever of none/contain is smaller */
	geom("scale-down small (= none)", FIT_SCALE_DOWN, 100, 50, 400, 200,
		150, 75, 100, 50);
	geom("scale-down big (= contain)", FIT_SCALE_DOWN, 800, 400, 400, 200,
		0, 0, 400, 200);
	geom("scale-down 1600x900 -> 400x400", FIT_SCALE_DOWN, 1600, 900,
		400, 400, 0, 87, 400, 225);
	/* fill is the initial value and never rescales */
	geom("fill 1600x900 -> 400x400", FIT_FILL, 1600, 900, 400, 400,
		0, 0, 400, 400);

	printf("\n%s (%d failure%s)\n", fails ? "FAILED" : "PASSED",
		fails, fails == 1 ? "" : "s");
	return fails != 0;
}
