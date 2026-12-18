/*
 * Display metrics for the CSSOM-View Screen interface.
 *
 * Three kernel calls, kept here rather than in the binding so the JS layer
 * does not grow syscalls of its own:
 *
 *   fn 14      screen size, as MAXIMUM coordinates (so width = x + 1)
 *   fn 48.5    work area, i.e. the screen minus the taskbar, as edges
 *   fn 61.2    bits per pixel of the current video mode
 *
 * Every one of them is a pure read, so there is nothing to cache for
 * correctness and nothing to serialise against.
 */

#include <stdint.h>

#include "kolibrios/kolibri_screen.h"

/* fn 14 -> eax = (width-1) << 16 | (height-1) */
static uint32_t kos_screen_size(void)
{
	uint32_t size;

	__asm__ __volatile__ ("int $0x40"
			      : "=a"(size)
			      : "a"(14));

	return size;
}

/* fn 61.2 -> eax = bits per pixel of the current mode. */
static uint32_t kos_video_bpp(void)
{
	uint32_t bpp;

	__asm__ __volatile__ ("int $0x40"
			      : "=a"(bpp)
			      : "a"(61), "b"(2));

	return bpp;
}

void nsk_screen_metrics(struct nsk_screen *out)
{
	uint32_t size, bpp;
	/* fn 48.5 -> eax = (left << 16) | right, ebx = (top << 16) | bottom
	 * (kernel gui/window.inc:.getScreenWorkingArea). ebx is both an input
	 * (the subfunction) and an output, so it has to be "+b" or GCC may
	 * keep the subfunction number live across the call and read it back
	 * as the answer -- the same trap gui.c documents at window setup. */
	uint32_t wa_x = 0, wa_y = 5;	/* ebx in: subfunction 5, out: edges */

	__asm__ __volatile__ ("int $0x40"
			      : "=a"(wa_x), "+b"(wa_y)
			      : "a"(48) : "memory");

	size = kos_screen_size();
	out->width  = (int)(size >> 16) + 1;
	out->height = (int)(size & 0xffff) + 1;

	out->avail_width  = (int)(wa_x & 0xffff) - (int)(wa_x >> 16) + 1;
	out->avail_height = (int)(wa_y & 0xffff) - (int)(wa_y >> 16) + 1;

	/* A kernel that answers oddly must not turn into a zero-sized screen:
	 * scripts divide by screen.width. Fall back to the full screen, then
	 * to a plausible desktop. */
	if (out->width <= 0 || out->height <= 0) {
		out->width = 1024;
		out->height = 768;
	}
	if (out->avail_width <= 0 || out->avail_width > out->width) {
		out->avail_width = out->width;
	}
	if (out->avail_height <= 0 || out->avail_height > out->height) {
		out->avail_height = out->height;
	}

	bpp = kos_video_bpp();
	out->colour_depth = (bpp == 8 || bpp == 15 || bpp == 16 ||
			     bpp == 24 || bpp == 32) ? (int)bpp : 32;
}
