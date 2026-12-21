/*
 * Copyright 2016 Nina Kalinina <ninacarrot@ya.ru>
 * Copyright 2016 Ashish Gupta <ashmew2@gmail.com>
 *
 * This file is a part of libnsfb, http://www.netsurf-browser.org/
 * Licenced under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "libnsfb.h"
#include "libnsfb_event.h"
#include "libnsfb_plot.h"
#include "libnsfb_plot_util.h"

#include "nsfb.h"
#include "surface.h"
#include "palette.h"
#include "plot.h"
#include "cursor.h"

/* Define codes for ColibriOS' events  */
#define EVENT_REDRAW              (1 << 0)
#define EVENT_KEY                 (1 << 1)
#define EVENT_BUTTON              (1 << 2)
#define EVENT_END_REQUEST         (1 << 3)
#define EVENT_DESKTOP_BACK_DRAW   (1 << 4)
#define EVENT_MOUSE_CHANGE        (1 << 5)
#define EVENT_IPC                 (1 << 6)
#define EVENT_NETWORK             (1 << 7)
#define EVENT_INACTIVE_NO_CURSOR  (1 << 30)
#define EVENT_INACTIVE_NO_MOUSE   (1 << 31)

/* Pixel array which we need to pass around. */
/* The canvas is allocated with an 8-byte {dword width, dword height} header
   in front of it: exactly the block kernel fn 4 (and fn 7/65 relatives) takes
   in "redirect" mode, so the system font can be drawn straight into the
   framebuffer -- see kolibri_canvas_dtext(). `pixels` keeps its historical
   meaning (the canvas as the blit code sees it); the header sits at
   pixels_base, immediately before it. */
static unsigned char *pixels_base;	/* the malloc'd block: header + canvas */
unsigned char * pixels;
/* Allocated capacity of `pixels` in bytes. Used to clamp every f65 blit so
   the kernel can never read past the buffer (an OOB read there is a hard
   page fault in ring 0 that terminates the app). */
size_t pixels_bytes = 0;
unsigned previous_mouse_position, previous_mouse_buttons;
/* Edge-detect state for the scroll wheel: armed = ready to emit one scroll for
   the current nonzero fn37.7 run; cleared on emit, re-armed when it reads 0. */
static int scroll_armed = 1;
static int nsk_lmb_held;   /* left mouse button currently held (dragging) */

int kolibri_get_button_id(void)
{
	uint16_t __ret;
	__asm__ __volatile__ (
		"int $0x40"
		:"=a"(__ret)
		:"0"(17));

	if ((__ret & 0xFF) == 0) {
		return (__ret >> 8) & 0xFF;
	}
	else {
		return -1;
	}
}

/* Cycles the main thread spent INSIDE the kernel's wait (fn 10 / fn 23),
 * by rdtsc, and how many of each. Read by the F12 profiler next to the
 * kernel's own per-slot charge (fn 9 +0, the same rdtsc): if the kernel
 * bills this slot for the time it spent waiting, the wait is not a sleep,
 * and the guest never reaches IDLE's hlt -- which is what the emulator's
 * host thread at 57% of a core beside a "54s idle of 55s" dump looked
 * like on 2026-09-02. Neither figure alone could say. */
unsigned long long kolibri_wait_cyc;
unsigned kolibri_wait_n10, kolibri_wait_n23;

static inline unsigned long long kolibri_rdtsc(void)
{
	unsigned lo, hi;
	__asm__ __volatile__ ("rdtsc" : "=a"(lo), "=d"(hi));
	return ((unsigned long long) hi << 32) | lo;
}

int kolibri_wait_for_event(void)
{
	uint32_t __ret;
	unsigned long long t0 = kolibri_rdtsc();
	__asm__ __volatile__ ("int $0x40":"=a"(__ret):"0"(10));
	kolibri_wait_cyc += kolibri_rdtsc() - t0;
	kolibri_wait_n10++;
	return __ret;
}

int kolibri_get_pressed_key(void)
{
	uint16_t __ret;
	__asm__ __volatile__ ("int $0x40":"=a"(__ret):"0"(2));

	if (!(__ret & 0xFF)) {
		return (__ret >> 8) & 0xFF;
	}
	else {
		return 0;
	}
}

/* Top-left position of the window on first creation. The frontend sets these
 * (from the screen work area) so NetSurf opens maximised; default 0,0. */
int kolibri_win_x = 0;
int kolibri_win_y = 0;

void kolibri_define_window(uint16_t x1, uint16_t y1, uint16_t xsize,
		uint16_t ysize, uint32_t body_color, uint32_t grab_color,
		uint32_t frame_color)
{
	uint32_t a, b;
	a = (x1 << 16) | xsize;
	b = (y1 << 16) | ysize;

	__asm__ __volatile__ ("int $0x40"
		::"a"(0),
		"b"(a),
		"c"(b),
		"d"(body_color),
		"S"(grab_color),
		"D"(frame_color));
}

void kolibri_window_redraw(int status)
{
	__asm__ __volatile__ ("int $0x40"::"a"(12),"b"(status));
}

void kolibri_set_wanted_events(uint32_t ev)
{
	__asm__ __volatile__ ("int $0x40"::"a"(40),"b"(ev));
}

/* Kernel function 65: draw a w*h image of `bpp` bits at (x, y) in the client
   area. ebx = pixels, ecx = w:h, edx = x:y, esi = bpp, edi = palette,
   ebp = row padding (0 = rows are contiguous).

   This used to be a chain of separate asm statements bracketed by pusha/popa.
   That is only safe while the compiler needs no scratch of its own between
   them: pusha moves esp by 32 without the compiler knowing, so any value it
   reloads from an esp-relative stack slot afterwards reads 32 bytes off. With
   x always the literal 0 the argument setup was trivial enough that it never
   happened; the first call site passing a computed x (the sub-rectangle blit)
   made the compiler spill, and f65 started drawing from garbage -- visibly, the
   throbber stopped animating.

   One asm block instead. Every input is materialised before it, while esp is
   still where the compiler thinks it is, and the only register the block itself
   disturbs is ebp, which it saves and restores. */
inline void f65_32bpp(unsigned x, unsigned y, unsigned w, unsigned h, char *d)
{
	__asm__ __volatile__ (
		"pushl %%ebp\n\t"
		"xorl %%ebp, %%ebp\n\t"
		"int $0x40\n\t"
		"popl %%ebp"
		:
		: "a"(65), "b"(d), "c"((w << 16) | h), "d"((x << 16) | y),
		  "S"(32), "D"(0)
		: "memory", "cc");
}

/* Same as f65_32bpp but with a non-zero row padding in ebp: the source rows are
   `pad` bytes apart beyond the w pixels drawn. Needed when a blit is narrower
   than the framebuffer stride (window shrunk below the canvas). */
inline void f65_32bpp_pad(unsigned x, unsigned y, unsigned w, unsigned h,
		char *d, unsigned pad)
{
	/* Every general register is already an f65 argument, so `pad` has to
	   reach ebp through memory. Push it FIRST: the operand is addressed
	   with the esp the compiler knows about, and only then does the block
	   start moving the stack. */
	__asm__ __volatile__ (
		"pushl %5\n\t"
		"pushl %%ebp\n\t"
		"movl 4(%%esp), %%ebp\n\t"
		"int $0x40\n\t"
		"popl %%ebp\n\t"
		"addl $4, %%esp"
		:
		: "a"(65), "b"(d), "c"((w << 16) | h), "d"((x << 16) | y),
		  "S"(32), "rm"(pad), "D"(0)
		: "memory", "cc");
}

unsigned kolibri_mouse_get_relative(void)
{
	unsigned error;
	__asm__ __volatile__ ("int $0x40":"=a"(error):"a"(37), "b"(1));
	return error;
}


unsigned kolibri_mouse_get_buttonpress(void)
{
	unsigned error;
	__asm__ __volatile__ ("int $0x40":"=a"(error):"a"(37), "b"(2));
	return error;
}

/* fn 37.3, BTN_DOWN: bits 0-4 buttons currently held; bits 8-12 press edges
 * and bits 16-20 release edges, RECOMPUTED PER HARDWARE PACKET (set_mouse_data
 * overwrites the word with the raw state, then the kernel's press/release
 * handlers set the edge bits). So the edges describe the LAST packet only --
 * but that is exactly what a state poll can never give: a press+release that
 * both happened while this process was busy leaves fn 37.2 unchanged, while
 * the release packet's edge bit is still here to prove the click happened. */
unsigned kolibri_mouse_get_buttons_ext(void)
{
	unsigned error;
	__asm__ __volatile__ ("int $0x40":"=a"(error):"a"(37), "b"(3));
	return error;
}

/* ---- mouse button sampler thread ----------------------------------------
 *
 * The main thread runs page JavaScript synchronously, and mspaintmeme.com's
 * pointerdown handler alone costs 210ms -- while it runs, the rest of a fast
 * double-click (release, press, release) arrives, the kernel's ONE BTN_DOWN
 * word merges it all into "state returned to 0", and no amount of edge
 * reading can recover how many clicks that was. The information must be
 * captured while it exists, and only another thread has the time to do it.
 *
 * This thread samples fn 37.3's STATE bits every 10ms tick into a small ring
 * of transitions. 10ms cannot miss a human press (~80ms hold), and pure
 * state sampling cannot double-count the way the sticky edge bits would.
 * The MAIN thread never reads the mouse buttons any more -- it drains the
 * ring whenever the kernel wakes it (every packet raises the process's mouse
 * event flag, so a wake is guaranteed; the flag just cannot say how many
 * transitions there were, which is exactly what the ring preserves).
 *
 * Single producer (this thread), single consumer (the surface input): a
 * lock-free power-of-two ring is enough. The thread never touches the
 * window, the log, or libc state.
 */
#define MBTN_RING 64
static volatile unsigned char mbtn_ring[MBTN_RING]; /* bit0-4 state snapshot */
static volatile unsigned mbtn_tick[MBTN_RING];	   /* fn 26.9 when sampled  */
static volatile unsigned mbtn_w, mbtn_r;

/* How long the last delivered button transition sat in the ring, in ms: the
   sampler's own latency plus however long this thread took to come back for
   it. Read by the frontend, which has the context to say what was waiting. */
unsigned nsk_btn_lag_ms;
static volatile int msampler_up;
static unsigned msampler_tid;
static unsigned msampler_owner_pid;
static volatile unsigned msampler_owner_slot;	/* window slot of the main thread */
static unsigned char msampler_stack[16384]
	__attribute__((aligned(16)));

/* The sampler also DECIDES the double-click, because only it sees the true
 * input timeline: by the time the main thread processes the first click, the
 * second one's press is typically already behind a 150-250ms page handler
 * plus a repaint, and any wall-clock window the main thread applies measures
 * its own processing, not the user's fingers. The press sample carries a
 * "this press is a double" bit (kernel ticks, fn 26.9, 500ms) that the
 * frontend trusts outright. */
#define MBTN_DBL 0x80

static unsigned kolibri_self_pid(void)
{
	static unsigned char buf[1024];
	unsigned r;
	__asm__ __volatile__ ("int $0x40"
		: "=a"(r) : "a"(9), "b"(buf), "c"(-1));
	(void) r;
	return *(unsigned *)(buf + 30);
}

static void kolibri_mouse_sampler(void)
{
	unsigned prev = kolibri_mouse_get_buttons_ext() & 0x1f;
	unsigned last_press_tick = 0;
	unsigned watchdog = 0;

	for (;;) {
		unsigned st = kolibri_mouse_get_buttons_ext() & 0x1f;
		unsigned active;

		/* fn 37.3 is the GLOBAL button state: it changes for clicks in
		 * whatever window lies on top of ours, and the fn 40 inactive
		 * filter cannot help -- it only stops the kernel's mouse EVENT,
		 * while this ring is drained on any wake (redraw, timer). So
		 * while our window is not the active one, only let go of
		 * buttons that were pressed in it (a drag must still end) and
		 * ignore new presses. A click that activates us is not lost:
		 * prev never took it, so the first tick after activation sees
		 * it as a fresh press. */
		__asm__ __volatile__ ("int $0x40" : "=a"(active)
				      : "a"(18), "b"(7));
		if (active != msampler_owner_slot)
			st &= prev;

		if (st != prev) {
			unsigned char entry = (unsigned char) st;
			unsigned t;

			__asm__ __volatile__ ("int $0x40"
				: "=a"(t) : "a"(26), "b"(9));

			if ((st & 0x01) && !(prev & 0x01)) {
				if (last_press_tick != 0 &&
				    t - last_press_tick <= 50)
					entry |= MBTN_DBL;
				last_press_tick = t;
			}
			if (mbtn_w - mbtn_r < MBTN_RING) {
				mbtn_ring[mbtn_w % MBTN_RING] = entry;
				mbtn_tick[mbtn_w % MBTN_RING] = t;
				__asm__ __volatile__ ("" ::: "memory");
				mbtn_w++;
			}
			prev = st;
		}
		/* fn 5: sleep 1 tick (10ms) */
		__asm__ __volatile__ ("int $0x40" :: "a"(5), "b"(1));

		if (++watchdog >= 50) {
			unsigned slot;

			watchdog = 0;
			__asm__ __volatile__ ("int $0x40" : "=a"(slot)
				: "a"(18), "b"(21), "c"(msampler_owner_pid));
			if (slot == 0)
				__asm__ __volatile__ ("int $0x40" :: "a"(-1));
			msampler_owner_slot = slot;
		}
	}
}

/* Read by the frontend when it turns the matching button-up into a click:
 * set as the flagged press is DELIVERED, consumed by that click. */
int kolibri_lmb_press_was_double;

static void kolibri_mouse_sampler_stop(void)
{
	if (msampler_tid == 0)
		return;
	__asm__ __volatile__ ("int $0x40"
		:: "a"(18), "b"(18), "c"(msampler_tid));
	msampler_tid = 0;
}

static void kolibri_mouse_sampler_start(void)
{
	unsigned active_slot, tid;

	if (msampler_up)
		return;
	msampler_up = 1;
	msampler_owner_pid = kolibri_self_pid();
	__asm__ __volatile__ ("int $0x40" : "=a"(msampler_owner_slot)
			      : "a"(18), "b"(21), "c"(msampler_owner_pid));

	/* Creating a thread moves keyboard focus to it (see the port's other
	 * fn 51 users); remember the active window and put it back. */
	__asm__ __volatile__ ("int $0x40" : "=a"(active_slot)
			      : "a"(18), "b"(7));
	__asm__ __volatile__ ("int $0x40" : "=a"(tid)
			      : "a"(51), "b"(1),
				"c"(kolibri_mouse_sampler),
				"d"(msampler_stack + sizeof(msampler_stack) - 16));
	__asm__ __volatile__ ("int $0x40" :: "a"(18), "b"(3),
			      "c"(active_slot));
	msampler_tid = tid;
	atexit(kolibri_mouse_sampler_stop);
}

unsigned kolibri_mouse_get_scrolldata(void)
{
	unsigned error;
	__asm__ __volatile__ ("int $0x40":"=a"(error):"a"(37), "b"(7));
	return error;
}

/* timeout is in 1/100 seconds */
unsigned kolibri_wait_for_event_with_timeout(int timeout)
{
	unsigned event;
	unsigned long long t0 = kolibri_rdtsc();
	__asm__ __volatile__ ("int $0x40":"=a"(event):"a"(23), "b"(timeout));
	kolibri_wait_cyc += kolibri_rdtsc() - t0;
	kolibri_wait_n23++;
	return event;
}

unsigned kolibri_scancodes(void)
{
	unsigned error;
	__asm__ __volatile__ ("int $0x40":"=a"(error):"a"(66), "b"(1), "c"(1));
	return error;
}

/*
 * Blit accounting, read by the F12 profiler (weakly, so this still links without
 * one). Declared here because the recording happens at the two f65 call sites
 * below, which is the only place the REAL pushed rectangle is known.
 *
 * That distinction cost a wrong conclusion once already: a box at least
 * BLIT_NARROW_NUM/BLIT_NARROW_DEN of the window wide is promoted to full-width
 * rows, so what reaches f65 is width * rows, not the requested box area.
 * Accounting for the requested area instead under-reported every promoted box by
 * up to a third, which made a change that cut requested area look like it should
 * have cut time -- while measured time went up.
 */
unsigned int kolibri_blit_packed;        /* boxes packed row-by-row */
unsigned int kolibri_blit_wide;         /* boxes promoted to full-width rows */
unsigned long long kolibri_blit_pixels; /* pixels actually handed to f65 */
unsigned long long kolibri_blit_w_sum;  /* pushed widths, for an average */
unsigned long long kolibri_blit_h_sum;  /* pushed heights, for an average */

/* \a packed distinguishes the row-by-row copy path from the direct one: the
 * former adds a full copy of the rectangle before the syscall, so cost per pixel
 * is not comparable between the two. */
static void blit_acct(int w, int h, int packed)
{
	kolibri_blit_pixels += (unsigned long long)w * (unsigned long long)h;
	kolibri_blit_w_sum += (unsigned long long)w;
	kolibri_blit_h_sum += (unsigned long long)h;

	if (packed)
		kolibri_blit_packed++;
	else
		kolibri_blit_wide++;
}

/* Size of the window's client area, refreshed by every
   kolibri_get_client_size() call. Read by paint_uncovered(). */
static int client_w, client_h;

/* Window furniture: outer box size minus client area size, measured from the
   kernel's own numbers by kolibri_get_client_size(). FURN_UNKNOWN = not
   measured yet. A borderless window measures -1: fn 0 takes the size less
   one and the client area is the whole window. */
#define FURN_UNKNOWN (-100)
static int furniture_w = FURN_UNKNOWN, furniture_h = FURN_UNKNOWN;

/* Set by the frontend before the window opens: no skin, no frame, the
   client area is the whole window; the kernel moves it by the top 21 px
   (kolibri_set_caption_holes) and resizes it by the borders (fn 0 Y=0);
   the frontend draws its own close button. */
int kolibri_borderless = 0;

void kolibri_fb_redraw(nsfb_t *nsfb);

/* Blit the framebuffer to the window, clamping the height so f65 never reads
   past the allocated pixel buffer. If nsfb->width/height ever exceed what
   `pixels` holds (e.g. a transient state during a resize reflow), a full-size
   f65 would read unmapped memory -> ring-0 page fault -> the app is killed.
   Clamping trades a few unpainted rows for not crashing. */
/* Clamp a blit extent to the current client area.
 *
 * While the user drags a border inwards the window shrinks immediately but the
 * canvas still has the OLD, larger size until the resize event has been through
 * gui_resize()/reflow. f65 is clipped to the WINDOW, not to the client area, so
 * those extra columns/rows are painted over the frame -- the layout debris that
 * sits on the border until the next redraw. Clipping here costs nothing and
 * removes the transient entirely. */
static int blit_clip_w(int w)
{
	return (client_w > 0 && w > client_w) ? client_w : w;
}

static int blit_clip_h(int h)
{
	return (client_h > 0 && h > client_h) ? client_h : h;
}

/* Blit [x, x+w) x [y, y+h) out of the framebuffer, whose rows are `stride`
   pixels wide. Rows shorter than the stride go out with the difference as f65's
   row padding, so no repacking is needed. */
static void stamp_frame(nsfb_t *nsfb);

static void blit_strided(int x, int y, int w, int h, int stride,
		unsigned char *src)
{
	if (w <= 0 || h <= 0)
		return;

	blit_acct(w, h, 0);
	if (w == stride)
		f65_32bpp(x, y, w, h, (char *)src);
	else
		f65_32bpp_pad(x, y, w, h, (char *)src,
			(unsigned)(stride - w) * 4);
}

static void kolibri_safe_blit(nsfb_t *nsfb)
{
	int stride = (int)nsfb->width;
	int w = stride;
	int h = (int)nsfb->height;

	if (pixels == NULL || w <= 0 || h <= 0)
		return;
	stamp_frame(nsfb);

	if (pixels_bytes > 1) {
		int max_h = (int)((pixels_bytes - 1) / ((size_t)stride * 4));
		if (h > max_h)
			h = max_h;
	}

	w = blit_clip_w(w);
	h = blit_clip_h(h);

	blit_strided(0, 0, w, h, stride, pixels + 1);
}

/* Blit only the rows [y0, y1) of the framebuffer. Because our pixel buffer is
   full-width, a horizontal strip is contiguous, so f65 can draw it directly
   from pixels + row-offset. This avoids re-blitting the whole 800x600 window
   on every small update (status bar, a single image, a reflowed paragraph),
   which is the dominant cost during page loads. */
static void kolibri_safe_blit_rows(nsfb_t *nsfb, int y0, int y1)
{
	int w = (int)nsfb->width;
	int fh = (int)nsfb->height;

	if (pixels == NULL || w <= 0 || fh <= 0)
		return;
	stamp_frame(nsfb);

	if (y0 < 0)
		y0 = 0;
	if (y1 > fh)
		y1 = fh;

	/* never let f65 read past the allocated buffer */
	if (pixels_bytes > 1) {
		int max_h = (int)((pixels_bytes - 1) / ((size_t)w * 4));
		if (y1 > max_h)
			y1 = max_h;
	}

	y1 = blit_clip_h(y1);

	if (y1 <= y0)
		return;

	blit_strided(0, y0, blit_clip_w(w), y1 - y0, w,
		     pixels + 1 + (size_t)y0 * w * 4);
}

/* Scratch for packing a narrow sub-rectangle into the contiguous buffer f65
   requires. Grown on demand and kept; the sizes involved are toolbar icons and
   status text, i.e. tens of KB at most. */
static unsigned char *blit_pack;
static size_t blit_pack_bytes;

/* Supplied by the frontend's profiler (kolibrios/kolibri_prof.c). Weak so
   libnsfb still links where there is no profiler; both are no-ops then. */
extern uint64_t nsk_prof_blit_begin(void) __attribute__((weak));
extern void nsk_prof_blit_end(uint64_t t0) __attribute__((weak));

/* Below this fraction of the window width, packing a sub-rectangle and blitting
   just that beats blitting the full-width strip it sits in. Packing costs one
   memcpy per row; the full-width blit costs the kernel the whole strip. The
   throbber is the case that matters: a 22x22 icon used to push an 800x22 band
   ten times a second. */
#define BLIT_NARROW_NUM 3
#define BLIT_NARROW_DEN 4

/* Blit the rectangle [x0,x1) x [y0,y1). Full-width (or near enough) goes
   straight out of the framebuffer; anything narrower is packed first. */
static void kolibri_safe_blit_box(nsfb_t *nsfb, int x0, int y0, int x1, int y1)
{
	int w = (int)nsfb->width;
	int fh = (int)nsfb->height;
	size_t need;
	int y;

	if (pixels == NULL || w <= 0 || fh <= 0)
		return;
	stamp_frame(nsfb);

	if (x0 < 0)
		x0 = 0;
	if (y0 < 0)
		y0 = 0;
	if (x1 > w)
		x1 = w;
	if (y1 > fh)
		y1 = fh;

	/* never let f65 read past the allocated buffer */
	if (pixels_bytes > 1) {
		int max_h = (int)((pixels_bytes - 1) / ((size_t)w * 4));
		if (y1 > max_h)
			y1 = max_h;
	}

	/* Clip to the live client area as well: mid-resize the canvas is still
	   the pre-shrink size and anything past the client edge lands on the
	   window frame. */
	x1 = blit_clip_w(x1);
	y1 = blit_clip_h(y1);

	if (x1 <= x0 || y1 <= y0)
		return;

	if ((x1 - x0) * BLIT_NARROW_DEN >= w * BLIT_NARROW_NUM) {
		kolibri_safe_blit_rows(nsfb, y0, y1);
		return;
	}

	need = (size_t)(x1 - x0) * (y1 - y0) * 4;
	if (need > blit_pack_bytes) {
		unsigned char *grown = realloc(blit_pack, need);
		if (grown == NULL) {
			/* No scratch: the full-width path is slower but
			   always correct. */
			kolibri_safe_blit_rows(nsfb, y0, y1);
			return;
		}
		blit_pack = grown;
		blit_pack_bytes = need;
	}

	for (y = y0; y < y1; y++) {
		memcpy(blit_pack + (size_t)(y - y0) * (x1 - x0) * 4,
		       pixels + 1 + ((size_t)y * w + x0) * 4,
		       (size_t)(x1 - x0) * 4);
	}

	blit_acct(x1 - x0, y1 - y0, 1);
	f65_32bpp(x0, y0, x1 - x0, y1 - y0, (char *)blit_pack);
}

/*
 * Per-frame blit batching.
 *
 * Every fbtk widget ends its redraw callback with its own nsfb_update(), so a
 * single frame used to issue one f65 per widget -- measured at 157 syscalls
 * against 29 actual page rasterisations, costing as much as the whole raster.
 * Between begin/end the boxes are collected instead, and flushed as a handful
 * of blits at the end of the frame.
 *
 * The boxes are kept separate rather than unioned: a toolbar update plus a
 * status-bar update are at opposite ends of the window, and their union is the
 * entire window. When the list is full the two boxes whose merge adds the least
 * area are merged, which is the standard R-tree choice and behaves well for the
 * clustered updates a widget tree produces.
 *
 * Slot count: 6 fills up often (90 of 286 frames in one measurement), and once
 * full every further box forces a merge, which is where the inflation warned
 * about above comes from. Raising it to 16 -- enough for every widget in the
 * tree to be dirty at once, at 16 bytes a slot -- does remove that: the capped
 * counter goes to zero.
 *
 * What it does NOT do is save time, and the reason only became clear once the
 * blit counters were fixed to record the rectangle f65 actually receives rather
 * than the one the widget asked for. The expensive blits are the WIDE ones,
 * promoted to full window width and pushed without packing, and the slot count
 * has no effect on those: during a scroll, copy() in plot/generic.c pushes a
 * destination box that is already nearly the whole viewport. Slots only govern
 * the area lost to merging distant boxes, which is not where the pixels are.
 *
 * So this is an open A/B rather than a settled number -- change it and compare
 * "blit px" and "blit to window" on the SAME local fixture, since the two
 * network runs first used for the comparison differed far more between
 * themselves than the setting did. The runs measured so far, and why none of
 * them settles it, are logged in blit-profiling.md at the top of the tree.
 */
#define BLIT_BATCH_MAX 16

static int batch_depth;
static int batch_n;
static nsfb_bbox_t batch_box[BLIT_BATCH_MAX];

/*
 * Blit accounting, read by the F12 profiler (weakly, so this still links
 * without one).
 *
 * The profiler's blit count alone is misleading: it counts BOXES, and a frame
 * emits one per repainted widget, so it runs several times ahead of the page
 * raster count without anything being wrong. What actually decides the cost is
 * kolibri_blit_pixels -- f65 is priced per pixel (see the note in batch_add) --
 * and whether frames are flushing the window over and over.
 */
unsigned int kolibri_blit_frames;       /* flushes that pushed at least one box */
unsigned int kolibri_blit_boxes;        /* box requests, == the profiler's n */
unsigned int kolibri_blit_capped;       /* flushes that ran out of box slots */

static long box_area(const nsfb_bbox_t *b)
{
	return (long)(b->x1 - b->x0) * (b->y1 - b->y0);
}

static void box_merge(nsfb_bbox_t *dst, const nsfb_bbox_t *src)
{
	if (src->x0 < dst->x0) dst->x0 = src->x0;
	if (src->y0 < dst->y0) dst->y0 = src->y0;
	if (src->x1 > dst->x1) dst->x1 = src->x1;
	if (src->y1 > dst->y1) dst->y1 = src->y1;
}

static void batch_add(const nsfb_bbox_t *box)
{
	nsfb_bbox_t merged;
	long best = -1;
	int besti = 0, bestj = 1;
	int i, j;

	if (box->x1 <= box->x0 || box->y1 <= box->y0)
		return;

	/* Boxes are NOT merged while slots remain, even when the union would be
	 * barely larger. Tried and measured: merging cut a scrolling frame from
	 * 640 blits to 286, and total blit time moved 3% -- the per-blit cost
	 * rose by exactly the factor the count fell. f65 is priced per pixel,
	 * not per call, so fewer-but-bigger blits buy nothing and only risk
	 * pushing pixels that did not change. */
	if (batch_n < BLIT_BATCH_MAX) {
		batch_box[batch_n++] = *box;
		return;
	}

	kolibri_blit_capped++;

	/* Full: add to whichever existing box grows least by taking it. */
	for (i = 0; i < batch_n; i++) {
		long grow;

		merged = batch_box[i];
		box_merge(&merged, box);
		grow = box_area(&merged) - box_area(&batch_box[i]);

		if (best < 0 || grow < best) {
			best = grow;
			besti = i;
			bestj = -1;
		}
	}

	/* ...unless merging two existing boxes and keeping this one separate is
	 * cheaper still. */
	for (i = 0; i < batch_n; i++) {
		for (j = i + 1; j < batch_n; j++) {
			long grow;

			merged = batch_box[i];
			box_merge(&merged, &batch_box[j]);
			grow = box_area(&merged) - box_area(&batch_box[i]) -
					box_area(&batch_box[j]);

			if (grow < best) {
				best = grow;
				besti = i;
				bestj = j;
			}
		}
	}

	if (bestj < 0) {
		box_merge(&batch_box[besti], box);
	} else {
		box_merge(&batch_box[besti], &batch_box[bestj]);
		batch_box[bestj] = *box;
	}
}

void kolibri_updates_begin(void)
{
	batch_depth++;
}

void kolibri_updates_end(nsfb_t *nsfb)
{
	int i;

	if (batch_depth > 0)
		batch_depth--;
	if (batch_depth > 0)
		return;

	if (batch_n > 0)
		kolibri_blit_frames++;

	for (i = 0; i < batch_n; i++) {
		uint64_t t0 = (nsk_prof_blit_begin != NULL) ?
				nsk_prof_blit_begin() : 0;

		kolibri_safe_blit_box(nsfb, batch_box[i].x0, batch_box[i].y0,
				      batch_box[i].x1, batch_box[i].y1);

		if (nsk_prof_blit_end != NULL)
			nsk_prof_blit_end(t0);

		kolibri_blit_boxes++;
	}

	batch_n = 0;
}

void kolibri_redraw(nsfb_t *nsfb)
{
	kolibri_safe_blit(nsfb);
}

unsigned kolibri_skin_get_height(void)
{
	unsigned error;
	__asm__ __volatile__ ("int $0x40":"=a"(error):"a"(48), "b"(4));
	return error;
}

/* Draw an ASCIIZ string with the kernel bitmap font straight into the canvas.
 *
 * fn 4 with ecx bit 27 set redirects its output to a user buffer -- the
 * {width, height, pixels} block kept at pixels_base -- so the glyph lands in
 * the framebuffer like any plotter output and takes part in the normal widget
 * redraw/blit cycle. Only the glyph pixels are written: no background.
 *
 * `colour` is KERNEL order (0x00RRGGBB), same as the canvas pixels that f65
 * blits verbatim; the kernel supplies the FF alpha itself (font.inc ors
 * 0xFF000000 in buffer mode). Callers holding a libnsfb colour must swap
 * R and B first.
 *
 * font: 0x80 = 6x9, 0x90 = 8x16, as in fn 4's own encoding. */
void kolibri_canvas_dtext(int x, int y, unsigned int font, uint32_t colour,
			  const char *text)
{
	uint32_t ecx;

	if (pixels_base == NULL || text == NULL)
		return;

	ecx = ((uint32_t)font << 24) | (1u << 27) | (colour & 0x00FFFFFFu);

	__asm__ __volatile__ ("int $0x40"
			      :
			      : "a"(4),
				"b"(((uint32_t)x << 16) | (uint32_t)(y & 0xFFFF)),
				"c"(ecx), "d"(text), "S"(0), "D"(pixels_base)
			      : "memory", "cc");
}

/* Current window client-area size, via fn 9 (thread/process info, slot -1 =
   self). The 1024-byte info block is static to keep it off NetSurf's stack.
   Offsets are from the ColibriOS SDK packed process-info struct:
   client area width at +62, client area height at +66. */
void kolibri_get_client_size(int *w, int *h)
{
	static unsigned char info[1024];
	__asm__ __volatile__ ("int $0x40"::"a"(9), "b"(info), "c"(-1));
	*w = *(int *)(info + 62);
	*h = *(int *)(info + 66);

	/* Rolled up (+70 bit 2, right click on the caption): no size to
	   adopt or snap back, the callers skip a 0x0. */
	if (info[70] & 4) {
		*w = *h = 0;
		return;
	}

	/* Same info block: box.width at +42, box.height at +46. The difference
	   between the outer box and the client area is the window furniture
	   (borders + caption); measuring it beats hard-coding the skin
	   constants, which differ between kernels and skins. */
	{
		int bw = *(int *)(info + 42);
		int bh = *(int *)(info + 46);
		int lo = kolibri_borderless ? -2 : 1;

		if (*w > 1 && *h > 1 && bw - *w >= lo && bh - *h >= lo &&
		    bw - *w < 64 && bh - *h < 128) {
			furniture_w = bw - *w;
			furniture_h = bh - *h;
		}
	}

	/* cache for paint_uncovered() */
	if (*w > 1 && *h > 1 && *w <= 8192 && *h <= 8192) {
		client_w = *w;
		client_h = *h;
	}
}

unsigned kolibri_area(char *data)
{
	unsigned error;
	__asm__ __volatile__ ("int $0x40":"=a"(error):"a"(9), "b"(data),
		"c"(0xffffffff));
	return error;
}


/* Height of a skinned window's bottom border, in pixels (kernel
   gui/skincode.inc). The client area is the outer height less the caption and
   this. */
#define KOLIBRI_BORDER_BOTTOM 5

/* Window furniture (outer size - client size), for callers that must size the
 * window before it exists (the frontend's "fill the work area" start-up path).
 * Returns the measured values once the window has been created, the skin
 * constants before that. */
void kolibri_window_furniture(int *w, int *h)
{
	if (w != NULL)
		*w = (furniture_w != FURN_UNKNOWN) ? furniture_w :
			kolibri_borderless ? -1 : 9;
	if (h != NULL)
		*h = (furniture_h != FURN_UNKNOWN) ? furniture_h :
			kolibri_borderless ? -1 :
			(int)kolibri_skin_get_height() + KOLIBRI_BORDER_BOTTOM;
}

/* Borderless: the kernel takes the top 21 px as the caption (drag with its
   own image, right click = roll up). It looks for a button under the press
   first, so invisible f8 buttons over the tabs and the window buttons keep
   those clicks ours. f12.1 drops them: defined again on every redraw. */
#define CAPTION_HOLE_ID 0x50	/* fn 17 sees 0x50: not 1, no quit */
#define CAPTION_HOLES_MAX 4
static short caption_holes[CAPTION_HOLES_MAX][4];
static int caption_nholes;

static void caption_holes_define(void)
{
	int i;

	__asm__ __volatile__ ("int $0x40"
			      :: "a"(8), "d"(0x80000000u | CAPTION_HOLE_ID));
	for (i = 0; i < caption_nholes; i++) {
		const short *r = caption_holes[i];

		if (r[2] <= 0 || r[3] <= 0)
			continue;
		/* bit 30: not drawn, bit 29: no frame on press */
		__asm__ __volatile__ ("int $0x40"
			:: "a"(8),
			   "b"(((uint32_t)(uint16_t)r[0] << 16) | (uint16_t)r[2]),
			   "c"(((uint32_t)(uint16_t)r[1] << 16) | (uint16_t)r[3]),
			   "d"(0x60000000u | CAPTION_HOLE_ID), "S"(0));
	}
}

/* Rects {x, y, w, h} of the caption the kernel must not drag by. Call from
   the thread that owns the window: buttons belong to their thread. */
void kolibri_set_caption_holes(const short (*r)[4], int n)
{
	if (n > CAPTION_HOLES_MAX)
		n = CAPTION_HOLES_MAX;
	if (n == caption_nholes &&
	    memcmp(caption_holes, r, (size_t)n * sizeof(*r)) == 0)
		return;
	memcpy(caption_holes, r, (size_t)n * sizeof(*r));
	caption_nholes = n;
	if (kolibri_borderless)
		caption_holes_define();
}

/* System colours (fn 48.3), kernel order. Re-read on every redraw event, so
   a skin change -- which repaints every window -- takes effect at once; the
   frontend reads kolibri_syscolours_changed to recolour its own widgets. */
static uint32_t sys_tbl[10];
static int sys_tbl_read;
int kolibri_syscolours_changed;

static void read_syscolours(void)
{
	uint32_t tbl[10] = { 0 };
	uint32_t sub = 3;

	__asm__ __volatile__ ("int $0x40"
			      : "+b"(sub)
			      : "a"(48), "c"(tbl), "d"(sizeof(tbl))
			      : "memory");
	if (!sys_tbl_read || memcmp(tbl, sys_tbl, sizeof(tbl)) != 0) {
		memcpy(sys_tbl, tbl, sizeof(tbl));
		if (sys_tbl_read)
			kolibri_syscolours_changed = 1;
		sys_tbl_read = 1;
	}
}

/* Window frame colour: the chrome's border tone (fn 48.3 work_graph)
   darkened a little, kernel order. */
static uint32_t frame_colour(void)
{
	uint32_t c = 0, l;
	int sh;

	if (!sys_tbl_read)
		read_syscolours();
	l = sys_tbl[9];
	/* the line tone, a little darker (80%) */
	for (sh = 0; sh < 24; sh += 8)
		c |= (((l >> sh) & 0xFFu) * 4 / 5) << sh;
	return c;
}

static void f13_bar(int x, int y, int w, int h, uint32_t colour);

/* 1px frame round a borderless window, drawn over the canvas edge. */
static void draw_frame(void)
{
	uint32_t c;

	if (!kolibri_borderless || client_w <= 2 || client_h <= 2)
		return;
	c = frame_colour();
	f13_bar(0, 0, client_w, 1, c);
	f13_bar(0, client_h - 1, client_w, 1, c);
	f13_bar(0, 1, 1, client_h - 2, c);
	f13_bar(client_w - 1, 1, 1, client_h - 2, c);
}

/* Write the frame into the canvas itself, so every blit carries it: drawn
   with fn 13 after the blit it flickered on each repaint of an edge. Canvas
   pixels are [A,B,G,R] (f65 reads from +1), i.e. kernel colour << 8. */
static void stamp_frame(nsfb_t *nsfb)
{
	uint32_t px;
	int w, h, x, y;
	unsigned char *p;

	if (!kolibri_borderless || nsfb->ptr == NULL)
		return;
	w = (int)nsfb->width;
	h = (int)nsfb->height;
	if (client_w > 0 && client_w < w)
		w = client_w;
	if (client_h > 0 && client_h < h)
		h = client_h;
	if (w <= 2 || h <= 2)
		return;
	px = (frame_colour() << 8) | 0xFFu;	/* byte0: alpha, as the plotter */
	p = nsfb->ptr;
	for (x = 0; x < w; x++) {
		((uint32_t *)p)[x] = px;
		((uint32_t *)(p + (size_t)(h - 1) * nsfb->linelen))[x] = px;
	}
	for (y = 1; y < h - 1; y++) {
		uint32_t *row = (uint32_t *)(p + (size_t)y * nsfb->linelen);

		row[0] = px;
		row[w - 1] = px;
	}
}

/* Kernel fn 13: fill a rectangle of the client area. */
static void f13_bar(int x, int y, int w, int h, uint32_t colour)
{
	if (w <= 0 || h <= 0)
		return;

	__asm__ __volatile__ ("int $0x40"
			      :: "a"(13),
				 "b"(((uint32_t)x << 16) | (uint32_t)w),
				 "c"(((uint32_t)y << 16) | (uint32_t)h),
				 "d"(colour));
}

/* Paint whatever part of the client area the canvas does not cover.
 *
 * The window style asks the kernel NOT to fill the work area (flag C=1, so
 * opening does not flash), and the client area can come out a few pixels
 * larger than the canvas NetSurf was laid out for. Those rows keep whatever
 * happened to be on screen -- the white strip along the bottom edge right
 * after the window opens. Fill them with the skin's work colour. */
static void paint_uncovered(nsfb_t *nsfb)
{
	uint32_t work_colour;
	int w = (int)nsfb->width;
	int h = (int)nsfb->height;

	if (client_w <= 0 || client_h <= 0)
		return;
	if (client_w <= w && client_h <= h)
		return;

	if (!sys_tbl_read)
		read_syscolours();
	work_colour = sys_tbl[5];		/* work area, 0x00RRGGBB */

	if (client_h > h)
		f13_bar(0, h, client_w, client_h - h, work_colour);
	if (client_w > w)
		f13_bar(w, 0, client_w - w, (h < client_h) ? h : client_h,
			work_colour);
}

void kolibri_fb_redraw(nsfb_t *nsfb)
{
	read_syscolours();
	kolibri_window_redraw(1);
	/* edx = 0x73FFFFFF. Low style nibble Y=3 -> skinned *sizeable* window
	   (Y=4 would be fixed-size), so the user can drag the borders. High
	   flag nibble X=7 = DCBA: A=1 caption, B=1 primitives relative to the
	   client area, C=1 don't let the OS fill the work area (we paint the
	   whole client area ourselves with f65, so this avoids a flash and
	   avoids the OS smearing the work area when the window is inactive).
	   NOTE: ColibriOS honours the passed position/size only on the FIRST
	   fn 0 call; later calls keep whatever size the user set. */
	/* Outer size = canvas + furniture: 9 px of side borders, the skin
	   caption, and KOLIBRI_BORDER_BOTTOM for the bottom border. Without
	   that last term the client area comes out shorter than the canvas and
	   the bottom rows -- the status bar -- are drawn over the border. */
	int furn_w, furn_h;

	kolibri_window_furniture(&furn_w, &furn_h);
	kolibri_define_window(kolibri_win_x, kolibri_win_y,
		nsfb->width + furn_w, nsfb->height + furn_h,
		/* borderless: Y=0 (nothing drawn, the kernel resizes it),
		   B and C as above */
		kolibri_borderless ? 0x60FFFFFF : 0x73FFFFFF,
		/* movable: the kernel takes the top 21 px of a Y=0
		   window, our tab strip, as its caption; see
		   kolibri_set_caption_holes() */
		0x800000FF,
		"NetSurf 5.4 Harmondale");
	if (kolibri_borderless)
		caption_holes_define();

	/* The window exists only after the fn 0 above, so on the very first
	   redraw this is the earliest the client area can be measured -- and
	   that is exactly the frame whose uncovered strip was showing white.
	   The measurement also fills in furniture_w/h; if the guess above was
	   wrong the client area does not match the canvas, so correct the outer
	   size once via fn 67 (-1 keeps the position). This runs at most once:
	   afterwards the furniture is known exactly, so the client area comes
	   out equal to the canvas and nothing is resized again. */
	{
		static int sized = 0;
		int cw, ch;

		kolibri_get_client_size(&cw, &ch);

		if (!sized && furniture_h != FURN_UNKNOWN) {
			extern void nsk_log(const char *);
			char b[128];

			sized = 1;
			sprintf(b, "WINFURN measured w=%d h=%d (guess %d/%d) "
				"client=%dx%d canvas=%dx%d\n",
				furniture_w, furniture_h, furn_w, furn_h,
				cw, ch, (int)nsfb->width, (int)nsfb->height);
			nsk_log(b);

			if (cw > 1 && (cw != (int)nsfb->width ||
			    ch != (int)nsfb->height)) {
				int nw = (int)nsfb->width + furniture_w;
				int nh = (int)nsfb->height + furniture_h;

				__asm__ __volatile__ ("int $0x40"
					:: "a"(67), "b"(-1), "c"(-1),
					   "d"(nw), "S"(nh));
				kolibri_get_client_size(&cw, &ch);
			}
		}
	}

	/* Here put image pixels! it's 32bpp (clamped to the buffer capacity) */
	kolibri_safe_blit(nsfb);
	paint_uncovered(nsfb);
	draw_frame();
	kolibri_window_redraw(2);

	/* fn 0 above reset the window cursor to the default arrow; restore the
	 * shape the core last requested (e.g. the link hand). Defined in the
	 * frontend (kolibri_cursors.c). */
	{
		extern void kolibri_reapply_cursor(void);
		kolibri_reapply_cursor();
	}
}

static int kolibri_surface_set_geometry(nsfb_t *nsfb, int width, int height,
		enum nsfb_format_e format)
{
	/* We add one more byte to balance XBGR to BGRX for ColibriOS. */
	/* *4 because we only support 32bpp */
	int bytes = width * height * 4 + 1;
	int _i;

	if (width <= 0 || height <= 0)
		return -1;

	/* Re-geometry (window resize): the surface is already initialised, so
	   grow/shrink the pixel buffer in place and update the surface rather
	   than failing. This is what framebuffer_resize()->gui_resize() needs
	   to reflow the page when the ColibriOS window is resized. */
	if (nsfb->surface_priv != NULL) {
		char *newpix = (char *)realloc(pixels_base, bytes + 8);
		if (newpix == NULL)
			return -1;
		pixels_base = (unsigned char *)newpix;
		((uint32_t *)pixels_base)[0] = (uint32_t)width;
		((uint32_t *)pixels_base)[1] = (uint32_t)height;
		pixels = pixels_base + 8;
		pixels_bytes = (size_t) bytes;
		for (_i = 0; _i < bytes; _i++)
			pixels[_i] = (char) 0xFF;
		nsfb->width = width;
		nsfb->height = height;
		if (format != NSFB_FMT_ANY)
			nsfb->format = format;
		nsfb->surface_priv = pixels;
		nsfb->ptr = pixels;
		nsfb->linelen = (width * nsfb->bpp) / 8;
		return 0;
	}

	nsfb->width = width;
	nsfb->height = height;
	nsfb->format = format;

	pixels_base = (unsigned char *)malloc(bytes + 8);
	pixels = NULL;
	if (pixels_base != NULL) {
		((uint32_t *)pixels_base)[0] = (uint32_t)width;
		((uint32_t *)pixels_base)[1] = (uint32_t)height;
		pixels = pixels_base + 8;
	}
	pixels_bytes = (pixels != NULL) ? (size_t) bytes : 0;

	/* Clear to white so the content area doesn't flash uninitialised
	   garbage (black/blue) before NetSurf paints the page. */
	if (pixels != NULL) {
		for (_i = 0; _i < bytes; _i++)
			pixels[_i] = (char) 0xFF;
	}

	/* select default sw plotters for format */
	/* Fail if plotter selection fails */
	if (select_plotters(nsfb) == false) {
		return -1;
	}

	return 0;
}

static int kolibri_surface_initialise(nsfb_t *nsfb)
{
	enum nsfb_format_e fmt;

	kolibri_scancodes();

	previous_mouse_position = 0;
	previous_mouse_buttons = 0;

	debug_board_write_str("Colibri Initialise in libnsfb.\n");

	if (nsfb->surface_priv != NULL) {
		debug_board_write_str("Surface already "
			"has private surface\n. Abort\n");

		return -1;
	}

	nsfb->surface_priv = pixels;
	nsfb->ptr = pixels;
	nsfb->linelen = (nsfb->width * nsfb->bpp) / 8;

	debug_board_write_str("Redraw\n");
	kolibri_redraw(nsfb);

	/* This is for setting flags for MCALL 40 for events read by a window */
	kolibri_set_wanted_events(EVENT_REDRAW |
		EVENT_KEY |
		EVENT_BUTTON |
		EVENT_MOUSE_CHANGE |
		EVENT_INACTIVE_NO_CURSOR |
		EVENT_INACTIVE_NO_MOUSE |
		EVENT_NETWORK);

	return 0;
}

static int kolibri_surface_finalise(nsfb_t *nsfb)
{
	nsfb = nsfb;
	exit(1);

	return 0;
}

int key_is_up(int scancode)
{
	return (scancode & 0x80) >> 7;
}

/* Scancode of the key behind the last KEY_DOWN/KEY_UP event, or 0 for the
 * extended (0xE0-prefixed) keys.
 *
 * The keyboard runs in scancode mode (fn66.1) because the browser needs key
 * releases and the raw modifier/arrow/F-keys, but that mode also bypasses the
 * kernel's layout translation -- scan2key() below can therefore only ever name
 * a LATIN key, whatever language the taskbar has selected. The frontend uses
 * this scancode to ask the kernel (fn26.2) what character the CURRENT layout
 * puts on that key. */
int kolibri_last_scancode = 0;

int scan2key(int scan)
{

	int keycode = scan & 0x0FF7F;

	/* MAIN KB - NUMS */
	if (keycode == 0x02) return NSFB_KEY_1;
	if (keycode == 0x03) return NSFB_KEY_2;
	if (keycode == 0x04) return NSFB_KEY_3;
	if (keycode == 0x05) return NSFB_KEY_4;
	if (keycode == 0x06) return NSFB_KEY_5;
	if (keycode == 0x07) return NSFB_KEY_6;
	if (keycode == 0x08) return NSFB_KEY_7;
	if (keycode == 0x09) return NSFB_KEY_8;
	if (keycode == 0x0A) return NSFB_KEY_9;
	if (keycode == 0x0B) return NSFB_KEY_0;

	if (keycode == 0x10) return NSFB_KEY_q;
	if (keycode == 0x11) return NSFB_KEY_w;
	if (keycode == 0x12) return NSFB_KEY_e;
	if (keycode == 0x13) return NSFB_KEY_r;
	if (keycode == 0x14) return NSFB_KEY_t;
	if (keycode == 0x15) return NSFB_KEY_y;
	if (keycode == 0x16) return NSFB_KEY_u;
	if (keycode == 0x17) return NSFB_KEY_i;
	if (keycode == 0x18) return NSFB_KEY_o;
	if (keycode == 0x19) return NSFB_KEY_p;
	if (keycode == 0x1A) return NSFB_KEY_LEFTBRACKET;
	if (keycode == 0x1B) return NSFB_KEY_RIGHTBRACKET;

	if (keycode == 0x1E) return NSFB_KEY_a;
	if (keycode == 0x1F) return NSFB_KEY_s;
	if (keycode == 0x20) return NSFB_KEY_d;
	if (keycode == 0x21) return NSFB_KEY_f;
	if (keycode == 0x22) return NSFB_KEY_g;
	if (keycode == 0x23) return NSFB_KEY_h;
	if (keycode == 0x24) return NSFB_KEY_j;
	if (keycode == 0x25) return NSFB_KEY_k;
	if (keycode == 0x26) return NSFB_KEY_l;

	if (keycode == 0x2C) return NSFB_KEY_z;
	if (keycode == 0x2D) return NSFB_KEY_x;
	if (keycode == 0x2E) return NSFB_KEY_c;
	if (keycode == 0x2F) return NSFB_KEY_v;
	if (keycode == 0x30) return NSFB_KEY_b;
	if (keycode == 0x31) return NSFB_KEY_n;
	if (keycode == 0x32) return NSFB_KEY_m;

	if (keycode == 0x29) return NSFB_KEY_BACKQUOTE; /* ` key, Shift = ~ */
	if (keycode == 0x0F) return NSFB_KEY_TAB; /* cycle through form fields */
	if (keycode == 0x27) return NSFB_KEY_SEMICOLON;
	if (keycode == 0x28) return NSFB_KEY_QUOTE; /* ' key, Shift = " */
	if (keycode == 0x2B) return NSFB_KEY_BACKSLASH;
	if (keycode == 0x33) return NSFB_KEY_COMMA;
	if (keycode == 0x34) return NSFB_KEY_PERIOD;
	if (keycode == 0x35) return NSFB_KEY_SLASH;
	if (keycode == 0x0C) return NSFB_KEY_MINUS;
	if (keycode == 0x0D) return NSFB_KEY_EQUALS;

	if (keycode == 0x0E) return NSFB_KEY_BACKSPACE;
	if (keycode == 0xE053) return NSFB_KEY_DELETE;
	if (keycode == 0x2A) return NSFB_KEY_LSHIFT;
	if (keycode == 0x36) return NSFB_KEY_RSHIFT;

	if (keycode == 0x1C) return NSFB_KEY_RETURN;

	if (keycode == 0xE04B) return NSFB_KEY_LEFT;
	if (keycode == 0xE04D) return NSFB_KEY_RIGHT;
	if (keycode == 0xE048) return NSFB_KEY_UP;
	if (keycode == 0xE050) return NSFB_KEY_DOWN;

	if (keycode == 0x3B) return NSFB_KEY_F1; /* toggle smooth image scaling */
	if (keycode == 0x3C) return NSFB_KEY_F2; /* master log on/off */
	if (keycode == 0x3D) return NSFB_KEY_F3;
	if (keycode == 0x3E) return NSFB_KEY_F4;
	if (keycode == 0x3F) return NSFB_KEY_F5;
	if (keycode == 0x40) return NSFB_KEY_F6; /* focus the address bar */
	if (keycode == 0x41) return NSFB_KEY_F7; /* toggle box debug outlines */
	if (keycode == 0x42) return NSFB_KEY_F8; /* full box dump to boxdump.txt */
	if (keycode == 0x43) return NSFB_KEY_F9; /* dump box widths to nsdbg */
	if (keycode == 0x44) return NSFB_KEY_F10; /* save full-page screenshot */
	if (keycode == 0x57) return NSFB_KEY_F11; /* toggle redraw tracing */
	if (keycode == 0x58) return NSFB_KEY_F12; /* toggle the zone profiler */

	if (keycode == 0x39) return NSFB_KEY_SPACE;
	if (keycode == 0x01) return NSFB_KEY_ESCAPE;

	if (keycode == 0x38) return NSFB_KEY_LALT;
	if (keycode == 0x1D) return NSFB_KEY_LCTRL;
	if (keycode == 0xE038) return NSFB_KEY_RALT;
	if (keycode == 0xE01D) return NSFB_KEY_RCTRL;


	if (keycode == 0xE047) return NSFB_KEY_HOME;
	if (keycode == 0xE04F) return NSFB_KEY_END;
	if (keycode == 0xE049) return NSFB_KEY_PAGEUP;
	if (keycode == 0xE051) return NSFB_KEY_PAGEDOWN;

	return NSFB_KEY_UNKNOWN;

}

/* TODO: Useful for future implementation */
int ispowerkey(int scancode)
{
	return (scancode & 0xE000) >> 15;
}

/* One kernel mouse event can carry several things at once (a move plus a
 * button change plus a wheel notch), and a busy main loop can pile a whole
 * missed click into the edge bits -- but this function returns ONE
 * nsfb_event per call. Park the surplus here; popped before waiting. */
#define NSK_EVQ_MAX 8
static nsfb_event_t nsk_evq[NSK_EVQ_MAX];
static int nsk_evq_head, nsk_evq_count;

static void nsk_evq_push(const nsfb_event_t *ev)
{
	if (nsk_evq_count >= NSK_EVQ_MAX)
		return;                    /* drop rather than overwrite */
	nsk_evq[(nsk_evq_head + nsk_evq_count) % NSK_EVQ_MAX] = *ev;
	nsk_evq_count++;
}

/* Buttons currently held, as delivered. The kernel wakes this process for a
   button PRESS but not for the matching RELEASE, so once a button is down the
   only way to see it come back up is to look -- see the wait below. */
static unsigned nsk_btn_mask;

static void nsk_evq_push_button(int keycode, int down)
{
	nsfb_event_t ev;

	ev.type = down ? NSFB_EVENT_KEY_DOWN : NSFB_EVENT_KEY_UP;
	ev.value.keycode = keycode;
	nsk_evq_push(&ev);
	if (down)
		nsk_btn_mask |= 1u << (keycode - NSFB_KEY_MOUSE_1);
	else
		nsk_btn_mask &= ~(1u << (keycode - NSFB_KEY_MOUSE_1));
	if (keycode == NSFB_KEY_MOUSE_1)
		nsk_lmb_held = down;
}

static bool kolibri_surface_input(nsfb_t *nsfb, nsfb_event_t *event,
		int timeout)
{
	int got_event;
	static int scanfull = 0;
	char event_num[20];

	nsfb = nsfb; /* unused */

	if (!msampler_up)
		kolibri_mouse_sampler_start();

	/* Turn the sampler's state transitions into button events. Done at
	 * entry so anything captured while the last turn ran JS is delivered
	 * before we sleep.
	 *
	 * The CURRENT position goes first: these buttons can overtake MOVE
	 * events still waiting in the kernel (fbtk routes a click by its own
	 * tracked position, and a click delivered against a stale mid-flight
	 * position landed on whatever was under the pointer three moves ago
	 * -- the desktop instead of the icon). The pointer does not move
	 * within a click, so its position NOW is its position when the
	 * sampled press happened. */
	if (mbtn_r != mbtn_w) {
		unsigned z = kolibri_mouse_get_relative();

		if (previous_mouse_position != z) {
			nsfb_event_t mv;
			mv.type = NSFB_EVENT_MOVE_ABSOLUTE;
			mv.value.vector.x = (z & 0xffff0000) >> 16;
			mv.value.vector.y = z & 0xffff;
			mv.value.vector.z = 0;
			nsk_evq_push(&mv);
			previous_mouse_position = z;
		}
	}
	while (mbtn_r != mbtn_w) {
		static const struct { unsigned m; int key; } sbtns[] = {
			{ EVENT_REDRAW,            NSFB_KEY_MOUSE_1 },
			{ EVENT_KEY,               NSFB_KEY_MOUSE_3 },
			{ EVENT_BUTTON,            NSFB_KEY_MOUSE_2 },
			{ EVENT_END_REQUEST,       NSFB_KEY_MOUSE_4 },
			{ EVENT_DESKTOP_BACK_DRAW, NSFB_KEY_MOUSE_5 },
		};
		unsigned raw = mbtn_ring[mbtn_r % MBTN_RING];
		unsigned when = mbtn_tick[mbtn_r % MBTN_RING];
		unsigned st = raw & 0x1f;
		unsigned i;
		unsigned now_t;

		__asm__ __volatile__ ("" ::: "memory");
		mbtn_r++;

		__asm__ __volatile__ ("int $0x40"
			: "=a"(now_t) : "a"(26), "b"(9));
		nsk_btn_lag_ms = (now_t - when) * 10;

		for (i = 0; i < sizeof(sbtns) / sizeof(sbtns[0]); i++) {
			int cur = (st & sbtns[i].m) != 0;
			int was = (previous_mouse_buttons & sbtns[i].m) != 0;

			if (cur != was) {
				/* Set AND cleared on every LMB press: the
				 * frontend consumes it only when the release
				 * becomes a click in the page, so a double
				 * press on the URL bar or a tab used to leave
				 * it set and promote the next single page
				 * click to a double. */
				if (sbtns[i].key == NSFB_KEY_MOUSE_1 && cur)
					kolibri_lmb_press_was_double =
						(raw & MBTN_DBL) ? 1 : 0;
				nsk_evq_push_button(sbtns[i].key, cur);
			}
		}
		previous_mouse_buttons = st;
	}

	if (nsk_evq_count > 0) {
		*event = nsk_evq[nsk_evq_head];
		nsk_evq_head = (nsk_evq_head + 1) % NSK_EVQ_MAX;
		nsk_evq_count--;
		return true;
	}

	/* While the left button is held (a drag, e.g. of a scrollbar thumb),
	   the OS stops delivering mouse events once the cursor leaves the
	   window, which freezes the drag. Cap the wait so we wake often and
	   poll the cursor ourselves (fn 37.1 reports the position even outside
	   the window), letting the drag continue past the window borders. */
	/* Milliseconds in, centiseconds out (fn 23's unit), rounded UP.
	 *
	 * Truncating instead turned every wait shorter than 10ms into ebx=0,
	 * which the kernel documents as returning immediately -- so the loop
	 * busy-spun through the whole interval instead of sleeping through it.
	 * The scheduler asks for 10ms (the fetcher poll), and a moment later
	 * reports "9ms to go": 9/10 == 0, no sleep, round and round. The main
	 * loop was running ~280k times per profiling run where sleeping would
	 * have made it a few thousand. A zero timeout still means zero (the
	 * caller has a redraw pending and wants no wait at all). */
	/* The sampler ticks every 10ms, but the kernel wakes this thread the
	   instant the packet lands -- a few milliseconds BEFORE the sampler
	   has looked at it. That wake finds the ring still empty (the branch
	   above reports only position and wheel, and a click moves neither),
	   so we arrive here and, with nothing scheduled, sleep indefinitely.
	   The transition reaches the ring a moment later with nobody left to
	   deliver it, and the button only surfaces when some LATER packet
	   wakes us again -- which is why a right-click with the mouse held
	   still produced its menu only once the pointer moved. A left-button
	   drag was already immune (nsk_lmb_held caps the wait below), and an
	   ordinary left click gets away with it because a hand jogs the
	   pointer as it clicks.

	   The kernel's live button word is the tell: while it differs from
	   the state the ring has delivered, a transition is still in flight,
	   so wait no longer than one sampler tick. */
	if (((kolibri_mouse_get_buttons_ext() ^ previous_mouse_buttons) & 0x1f)
	    && (timeout < 0 || timeout > 10))
		timeout = 10;

	/* Any button held: poll. Measured on a right-click, 2026-09-01, the
	   press was delivered in 0-10ms and the release took 1.4-2.1 SECONDS
	   -- it arrived only when some unrelated timer happened to wake the
	   loop. The cap above cannot help here: while the button is down the
	   live word equals the state already delivered, so nothing looks in
	   flight and we sleep indefinitely on a wake that never comes. The
	   left button was accidentally immune because this branch already
	   polled for it, to keep a scrollbar drag alive outside the window.
	   Polling costs 50 wakes a second and only while a finger is down. */
	if (nsk_lmb_held || nsk_btn_mask != 0) {
		int t = (timeout < 0 || timeout > 20) ? 20 : timeout;
		got_event = kolibri_wait_for_event_with_timeout((t + 9) / 10);
	} else if (timeout >= 0) {
		got_event = kolibri_wait_for_event_with_timeout(
				(timeout + 9) / 10);
	} else {
		got_event = kolibri_wait_for_event();
	}

	if (got_event == 0) {
		/* Timed out while dragging. */
		if (nsk_lmb_held) {
			/* First, detect a button release that happened OUTSIDE
			   the window: the OS never delivered the KEY_UP, so poll
			   the live global button state (fn 37.2, bit 0 = left).
			   If it is no longer held, synthesise the KEY_UP now so
			   the drag/grab ends instead of resuming when the cursor
			   re-enters the window. */
			unsigned btn = kolibri_mouse_get_buttonpress();
			if ((btn & EVENT_REDRAW) == 0) {
				nsk_lmb_held = 0;
				previous_mouse_buttons = btn;
				event->type = NSFB_EVENT_KEY_UP;
				event->value.keycode = NSFB_KEY_MOUSE_1;
				return true;
			}
			/* Still held: synthesise a move from the polled cursor
			   position (16-bit coords sign-extended so dragging
			   above/left of the window scrolls the right way). */
			{
				unsigned z = kolibri_mouse_get_relative();
				if (z != previous_mouse_position) {
					event->type = NSFB_EVENT_MOVE_ABSOLUTE;
					event->value.vector.x = (short)((z >> 16) & 0xffff);
					event->value.vector.y = (short)(z & 0xffff);
					event->value.vector.z = 0;
					previous_mouse_position = z;
					return true;
				}
			}
		}
		return false;
	}

	/* sprintf(event_num, "got_event = %d\n", got_event); */
	/* debug_board_write_str(event_num); */

	event->type = NSFB_EVENT_NONE;

	/* redraw event */
	if (got_event == 1) {
		/* Redraw (the first call also creates the window via fn 0). */
		static int last_cw = -1, last_ch = -1;
		int cw = 0, ch = 0;

		kolibri_fb_redraw(nsfb);

		/* The window is a sizeable skin, so the user may have dragged
		   its borders. If the client area changed and no longer matches
		   the size NetSurf is laid out for, report a resize; fbtk_event()
		   turns NSFB_EVENT_RESIZE into gui_resize(), which reflows the
		   page. Tracking last_cw/last_ch (the raw queried size, not the
		   possibly-clamped nsfb size) prevents a feedback loop when the
		   requested size is clamped to the frontend minimum. */
		kolibri_get_client_size(&cw, &ch);

		/* Enforce a minimum OUTER window size of 640x480: if the user
		   dragged a border below that, snap the window back via fn 67
		   (new size only; -1 keeps the position). The snap-back itself
		   triggers another redraw event, after which the size is legal
		   again, so this cannot loop. */
		if (cw > 1 && ch > 1) {
			int fw, fh, outer_w, outer_h;

			kolibri_window_furniture(&fw, &fh);
			outer_w = cw + fw;
			outer_h = ch + fh;
			if (outer_w < 640 || outer_h < 480) {
				int nw = outer_w < 640 ? 640 : outer_w;
				int nh = outer_h < 480 ? 480 : outer_h;
				__asm__ __volatile__ ("int $0x40"
					:: "a"(67), "b"(-1), "c"(-1),
					   "d"(nw), "S"(nh));
				kolibri_get_client_size(&cw, &ch);
			}
		}
		{
			/* Diagnose 'garbage overflowing borders': a mismatch
			   between the real client area and NetSurf's canvas
			   (nsfb) means f65 blits the wrong extent. Log on change. */
			static int pcw = -2, pch = -2, pnw = -2, pnh = -2;
			if (cw != pcw || ch != pch ||
			    (int)nsfb->width != pnw || (int)nsfb->height != pnh) {
				char b[96];
				sprintf(b, "RDRW client=%dx%d nsfb=%dx%d\n",
					cw, ch, (int)nsfb->width, (int)nsfb->height);
				debug_board_write_str(b);
				pcw = cw; pch = ch;
				pnw = nsfb->width; pnh = nsfb->height;
			}
		}
		/* Ignore bogus/absurd sizes (e.g. a transient 0 while the window
		   is minimised) so we never reallocate to a pathological extent. */
		if (cw > 1 && ch > 1 && cw <= 8192 && ch <= 8192) {
			if (last_cw == -1) {
				/* First redraw: adopt the real client size as the
				   baseline but do NOT reflow. The initial nsfb (e.g.
				   800x600) can be a few px taller than the client
				   (800x596); f65 is clipped to the window by the OS so
				   the tiny overflow is harmless. Calling gui_resize()
				   here — while the home page is still loading — is what
				   intermittently crashed the app on start-up. */
				last_cw = cw;
				last_ch = ch;
			} else if (cw != last_cw || ch != last_ch) {
				/* Genuine user resize: report it so the page reflows. */
				last_cw = cw;
				last_ch = ch;
				event->type = NSFB_EVENT_RESIZE;
				event->value.resize.w = cw;
				event->value.resize.h = ch;
				return true;
			}
		}
	}
	/* keypress event */
	if (got_event == 2) {
		int scanz = kolibri_get_pressed_key();

		if (scanz == 0xE0) {
			scanfull = 0xE000;
			return true;
		} else {
			scanfull = scanfull + scanz;
	}

	if (key_is_up(scanfull) == 1) {
		event->type = NSFB_EVENT_KEY_UP;
	} else {
		event->type = NSFB_EVENT_KEY_DOWN;
	}

	event->value.keycode = scan2key(scanfull);
	kolibri_last_scancode = (scanfull & 0xE000) ? 0 : (scanfull & 0x7F);

	scanfull = 0;

	return true;
	}

	/* button press event */
	if (got_event == 3) {
		/* Window close button. This used to call the surface finalise
		 * directly, which is exit(1) -- the process died right here, so
		 * the frontend's shutdown chain (netsurf_exit -> gui_quit ->
		 * urldb_save_cookies, and webstorage's flush) never ran and
		 * nothing persistent was ever written on a normal quit. Report
		 * it as a control event instead: the frontend's event loop
		 * leaves on QUIT and finalises in order, ending in nsfb_free()
		 * -> this surface's finalise, which still exits the process. */
		if (kolibri_get_button_id() == 1) {
			event->type = NSFB_EVENT_CONTROL;
			event->value.controlcode = NSFB_CONTROL_QUIT;
		}
		return true;
	}

	/* mouse event */
	if (got_event == 6) {
		unsigned z = kolibri_mouse_get_relative();
		unsigned ext = kolibri_mouse_get_buttons_ext();
		unsigned b = ext & 0x1f;
		int s = kolibri_mouse_get_scrolldata();
		/* fn37.7 returns a one-shot scroll delta. Real mouse drivers reset
		   it to 0 once read, so a second read yields 0 — there is no storm
		   and every notch should scroll (like other ColibriOS apps that just
		   read the wheel on each mouse event). The QEMU usb-tablet, however,
		   keeps returning the same nonzero value; polled repeatedly (mouse
		   events fire continuously while a page streams) that would storm
		   scroll events. So probe: if the delta clears on read, emit it; if
		   it sticks, fall back to edge-detect (emit once per nonzero run,
		   re-arm on a zero read) so the stale value can't storm. */
		int s_fresh;
		if (s != 0) {
			if (kolibri_mouse_get_scrolldata() == 0)
				s_fresh = 1;            /* clears on read: real HW */
			else
				s_fresh = scroll_armed; /* sticky: QEMU usb-tablet */
		} else {
			s_fresh = 0;
			scroll_armed = 1;
		}

		/* Buttons are owned by the sampler thread now (drained at
		 * function entry): its 10ms state samples survive any busy
		 * stretch of this thread, where the kernel's single BTN_DOWN
		 * word merges a whole missed click into nothing. Here only
		 * the position and the wheel remain. */
		if (previous_mouse_position != z) {
			nsfb_event_t mv;
			mv.type = NSFB_EVENT_MOVE_ABSOLUTE;
			mv.value.vector.x = (z & 0xffff0000) >> 16;
			mv.value.vector.y = z & 0xffff;
			mv.value.vector.z = 0;
			nsk_evq_push(&mv);
			previous_mouse_position = z;
		}
		(void) b;

		if (s_fresh) {
			short int vert = s & 0xffff;
			short int hori = s >> 16;

			/* consume this nonzero run; re-armed when fn37.7 reads 0 */
			scroll_armed = 0;

			if (vert != 0) {
				nsfb_event_t sc;
				sc.type = NSFB_EVENT_KEY_DOWN;
				sc.value.keycode = (vert > 0) ?
					NSFB_KEY_MOUSE_5 : NSFB_KEY_MOUSE_4;
				nsk_evq_push(&sc);
			}
			else {
				/* TODO: Handle Horizontal scroll here */
			}
		}

		if (nsk_evq_count > 0) {
			*event = nsk_evq[nsk_evq_head];
			nsk_evq_head = (nsk_evq_head + 1) % NSK_EVQ_MAX;
			nsk_evq_count--;
			return true;
		}
		return false;
	}

	/* A redraw that changed nothing, a window button other than close,
	 * an IPC doorbell (event 7: the two-process browser's page process
	 * rings the window process to say a damage rectangle is waiting) --
	 * nothing to hand up. This used to fall off the end of the function
	 * with whatever happened to be in eax. */
	return false;
}

static int kolibri_surface_claim(nsfb_t *nsfb, nsfb_bbox_t *box)
{
	/* TODO: Convert to full function from stub  */

	/*
	if ((cursor != NULL) &&
		(cursor->plotted == true) &&
		(nsfb_plot_bbox_intersect(box, &cursor->loc))) {
		nsfb_cursor_clear(nsfb, cursor);
	}
	*/

	return 0;
}

static int kolibri_surface_cursor(nsfb_t *nsfb, struct nsfb_cursor_s *cursor)
{
	/* Convert to full function from stub  */
	return true;
}

static int kolibri_surface_update(nsfb_t *nsfb, nsfb_bbox_t *box)
{
	uint64_t t0;

	/* Inside a frame the boxes are collected and flushed together; see the
	   batching note above. */
	if (batch_depth > 0) {
		if (box != NULL) {
			batch_add(box);
		} else {
			nsfb_bbox_t all = { 0, 0, (int)nsfb->width,
					    (int)nsfb->height };
			batch_add(&all);
		}
		return 0;
	}

	t0 = (nsk_prof_blit_begin != NULL) ? nsk_prof_blit_begin() : 0;

	/* Only push the changed part to the screen, not the whole window. */
	if (box != NULL)
		kolibri_safe_blit_box(nsfb, box->x0, box->y0, box->x1, box->y1);
	else
		kolibri_safe_blit(nsfb);

	if (nsk_prof_blit_end != NULL)
		nsk_prof_blit_end(t0);

	/* Unbatched, so this box is a frame of its own. Area is recorded down in
	 * blit_acct(), where the promoted-to-full-width case is visible. */
	kolibri_blit_frames++;
	kolibri_blit_boxes++;
	return 0;
}

const nsfb_surface_rtns_t kolibri_rtns = {
	.initialise = kolibri_surface_initialise,
	.finalise = kolibri_surface_finalise,
	.input = kolibri_surface_input,
	.claim = kolibri_surface_claim,
	.update = kolibri_surface_update,
	.cursor = kolibri_surface_cursor,
	.geometry = kolibri_surface_set_geometry,
};

NSFB_SURFACE_DEF(kolibri, NSFB_SURFACE_KOLIBRI, &kolibri_rtns)
