/* Host harness: `preserveAspectRatio` parsing, and the fit it implies.
 *
 * redhat.com draws a 613x145 viewBox into a 32x24 box with
 * `xMinYMid slice` -- scale to COVER and crop, which is why the browser shows
 * only the hat. svgtiny ignored the attribute and image/svg.c assumed
 * "xMidYMid meet", so the whole wordmark was fitted into 32x24 and became an
 * illegible smudge.
 *
 * Build & run:
 *   ./build-svgpartest.sh && ./svgpartest.exe
 */
#include <stdio.h>
#include <string.h>
#include <math.h>

#include "svgtiny_par.h"

static int fails;

static const char *fitname(enum svgtiny_par_fit f)
{
	return f == svgtiny_PAR_MEET ? "meet" :
	       f == svgtiny_PAR_SLICE ? "slice" : "none";
}

static const char *alname(enum svgtiny_par_align a)
{
	return a == svgtiny_PAR_MIN ? "min" :
	       a == svgtiny_PAR_MID ? "mid" : "max";
}

static void chk(const char *in, enum svgtiny_par_fit wf,
		enum svgtiny_par_align wx, enum svgtiny_par_align wy)
{
	enum svgtiny_par_fit f;
	enum svgtiny_par_align ax, ay;
	int ok;

	svgtiny_parse_par(in, &f, &ax, &ay);
	ok = (f == wf && ax == wx && ay == wy);
	printf("%-28s -> %-5s %-3s %-3s  %s\n", in ? in : "(absent)",
		fitname(f), alname(ax), alname(ay), ok ? "ok" : "FAIL");
	if (!ok) {
		printf("%34swant %s %s %s\n", "", fitname(wf), alname(wx),
			alname(wy));
		fails++;
	}
}

/* The arithmetic image/svg.c does: fit a cw x ch diagram into a w x h box. */
static void chk_fit(const char *what, const char *par,
		float cw, float ch, float w, float h,
		float ws, float wtx, float wty)
{
	enum svgtiny_par_fit f;
	enum svgtiny_par_align ax, ay;
	float sx, sy, s, tx, ty;
	int ok;

	svgtiny_parse_par(par, &f, &ax, &ay);
	sx = w / cw;
	sy = h / ch;
	if (f == svgtiny_PAR_NONE) {
		s = 0;			/* anisotropic: not one scale */
		tx = ty = 0;
	} else {
		s = (f == svgtiny_PAR_SLICE) ? ((sx > sy) ? sx : sy)
					     : ((sx < sy) ? sx : sy);
		tx = svgtiny_par_offset(ax, w - cw * s);
		ty = svgtiny_par_offset(ay, h - ch * s);
	}

	ok = fabs(s - ws) < 0.001 && fabs(tx - wtx) < 0.01 &&
		fabs(ty - wty) < 0.01;
	printf("%-28s -> s=%.4f t=(%.2f,%.2f)  %s\n", what, s, tx, ty,
		ok ? "ok" : "FAIL");
	if (!ok) {
		printf("%34swant s=%.4f t=(%.2f,%.2f)\n", "", ws, wtx, wty);
		fails++;
	}
}

int main(void)
{
	printf("--- parsing ---\n");
	chk(NULL, svgtiny_PAR_MEET, svgtiny_PAR_MID, svgtiny_PAR_MID);
	chk("", svgtiny_PAR_MEET, svgtiny_PAR_MID, svgtiny_PAR_MID);
	chk("xMinYMid slice", svgtiny_PAR_SLICE, svgtiny_PAR_MIN,
			svgtiny_PAR_MID);
	chk("xMidYMid meet", svgtiny_PAR_MEET, svgtiny_PAR_MID,
			svgtiny_PAR_MID);
	chk("xMidYMid", svgtiny_PAR_MEET, svgtiny_PAR_MID, svgtiny_PAR_MID);
	chk("xMaxYMax slice", svgtiny_PAR_SLICE, svgtiny_PAR_MAX,
			svgtiny_PAR_MAX);
	chk("xMinYMin", svgtiny_PAR_MEET, svgtiny_PAR_MIN, svgtiny_PAR_MIN);
	chk("none", svgtiny_PAR_NONE, svgtiny_PAR_MID, svgtiny_PAR_MID);
	/* whitespace, and the SVG 1.1 "defer" prefix */
	chk("  xMinYMax   slice  ", svgtiny_PAR_SLICE, svgtiny_PAR_MIN,
			svgtiny_PAR_MAX);
	chk("defer xMinYMid slice", svgtiny_PAR_SLICE, svgtiny_PAR_MIN,
			svgtiny_PAR_MID);
	/* `none` ignores any meetOrSlice after it */
	chk("none slice", svgtiny_PAR_NONE, svgtiny_PAR_MID, svgtiny_PAR_MID);
	/* garbage must not move the rendering off the initial value */
	chk("xBogusYMid slice", svgtiny_PAR_MEET, svgtiny_PAR_MID,
			svgtiny_PAR_MID);
	chk("xMidYMid nonsense", svgtiny_PAR_MEET, svgtiny_PAR_MID,
			svgtiny_PAR_MID);
	chk("xMidYMidslice", svgtiny_PAR_MEET, svgtiny_PAR_MID,
			svgtiny_PAR_MID);
	chk("slice", svgtiny_PAR_MEET, svgtiny_PAR_MID, svgtiny_PAR_MID);

	printf("\n--- fitting ---\n");
	/* The Red Hat logo: 613x145 normalised to 300x71, drawn into 32x24.
	 * slice takes the LARGER scale (24/71) and xMin pins the left edge,
	 * so the box shows the leftmost 32/0.338 = 95 units -- the hat. */
	chk_fit("redhat 300x71 -> 32x24", "xMinYMid slice",
			300, 71, 32, 24,
			24.0f / 71.0f, 0.0f, 0.0f);
	/* Same box, default meet: the whole 300 units squeezed into 32px. */
	chk_fit("same, meet (the old bug)", "xMidYMid meet",
			300, 71, 32, 24,
			32.0f / 300.0f, 0.0f, (24 - 71 * (32.0f / 300.0f)) / 2);
	/* Square icon in a square box: meet and slice agree. */
	chk_fit("square 18x18 -> 18x18", "xMidYMid meet",
			18, 18, 18, 18, 1.0f, 0.0f, 0.0f);
	/* Letterboxing centres; xMax pushes to the far edge. */
	chk_fit("meet centres", "xMidYMid meet",
			100, 100, 200, 100, 1.0f, 50.0f, 0.0f);
	chk_fit("xMaxYMax meet", "xMaxYMax meet",
			100, 100, 200, 100, 1.0f, 100.0f, 0.0f);
	chk_fit("xMinYMin meet", "xMinYMin meet",
			100, 100, 200, 100, 1.0f, 0.0f, 0.0f);
	/* Slicing overflows, so the offset goes negative for mid/max. */
	chk_fit("slice centres (negative)", "xMidYMid slice",
			100, 100, 200, 100, 2.0f, 0.0f, -50.0f);
	chk_fit("xMinYMin slice", "xMinYMin slice",
			100, 100, 200, 100, 2.0f, 0.0f, 0.0f);

	printf("\n%s\n", fails ? "FAILURES" : "all ok");
	return fails != 0;
}
