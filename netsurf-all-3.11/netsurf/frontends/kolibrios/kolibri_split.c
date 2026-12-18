/*
 * Two-process browser: shared memory, rings, the worker's EXTMEM surface
 * hooks, and the shell -- its window loop and its chrome. See
 * kolibri_split.h for the design.
 */

#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <libnsfb.h>
#include <libnsfb_event.h>
#include <libnsfb_plot.h>

#include "utils/utils.h"
#include "utils/nsoption.h"
#include "utils/errors.h"
#include "netsurf/mouse.h"
#include "netsurf/plot_style.h"

#include "kolibrios/gui.h"
#include "kolibrios/fbtk.h"
#include "kolibrios/font.h"
#include "kolibrios/image_data.h"
#include "kolibrios/framebuffer.h"
#include "kolibrios/kolibri_screen.h"
#include "kolibrios/kolibri_cursors.h"
#include "kolibrios/kolibri_syscolors.h"
#include "kolibrios/kolibri_kostext.h"
#include "kolibrios/kolibri_chrome.h"
#include "kolibrios/kolibri_split.h"
#include "kolibrios/kolibri_time.h"

struct nsfb_surface_rtns_s;
extern void _nsfb_register_surface(int type,
		const struct nsfb_surface_rtns_s *rtns, const char *name);
extern const struct nsfb_surface_rtns_s extmem_rtns;
extern void nsk_log(const char *str);
extern int kolibri_win_x, kolibri_win_y;	/* libnsfb kolibri.c */
extern int kolibri_last_scancode;		/* libnsfb kolibri.c */
extern int kolibri_lmb_press_was_double;	/* libnsfb kolibri.c */
extern void kolibri_set_wanted_events(uint32_t ev);	/* libnsfb kolibri.c */
extern void kolibri_updates_begin(void);
extern void kolibri_updates_end(nsfb_t *nsfb);
extern void kolibri_canvas_dtext(int x, int y, unsigned int font,
				 uint32_t colour, const char *text);

int nsk_split_role = NSK_SPLIT_SINGLE;
struct nsk_split_hdr *nsk_split = NULL;

static char nsk_split_name[NSK_SPLIT_NAME_MAX];

/* fn60 receive buffer: +0 lock, +4 bytes used (8 = empty), then messages.
 * Only the doorbell ever lands here, and it is never read. */
static uint32_t nsk_split_ipc_buf[32];

/* Chrome geometry shared with gui.c's own strip. */
#define SPLIT_TABBAR_H		21	/* gui.c NSK_TABBAR_HEIGHT for the worker */
#define SPLIT_TAB_MAXW		250
#define SPLIT_TAB_MINW		48
#define SPLIT_TAB_CLOSE_BOX	14
#define SPLIT_TAB_CLOSE_GAP	3
#define SPLIT_TAB_CLOSE_W	(SPLIT_TAB_CLOSE_BOX + SPLIT_TAB_CLOSE_GAP + 4)
#define SPLIT_NEWTAB_W		26
#define SPLIT_WINBTN_W		26	/* min / max / close, right of the strip */
#define SPLIT_RESTORE_H		582	/* restore when opened at full size */
#define SPLIT_EDGE		5	/* kernel's resize zone (window.RESIZE_SIZE) */
#define SPLIT_TOOLBAR_PAD	4
/* gui.c's NSK_TOOLBAR_EXTRA: its toolbar is fb_toolbar_size + this. */
#define SPLIT_TOOLBAR_EXTRA	6
#define SPLIT_TAB_FONT_SMALLER	3
#define SPLIT_URL_FONT_SMALLER	2

/* ------------------------------------------------------------------ */
/* Kernel                                                              */
/* ------------------------------------------------------------------ */

#define KEV_REDRAW		(1u << 0)
#define KEV_KEY			(1u << 1)
#define KEV_BUTTON		(1u << 2)
#define KEV_MOUSE		(1u << 5)
#define KEV_IPC			(1u << 6)
#define KEV_NETWORK		(1u << 7)
#define KEV_INACTIVE_NO_CURSOR	(1u << 30)
#define KEV_INACTIVE_NO_MOUSE	(1u << 31)

static void sys_board(const char *s)
{
	while (*s != '\0') {
		__asm__ __volatile__ ("int $0x40" : : "a"(63), "b"(1),
				      "c"((uint32_t) (unsigned char) *s)
				      : "memory");
		s++;
	}
}

static uint32_t sys_self_pid(void)
{
	static unsigned char info[1024] __attribute__((aligned(4)));

	__asm__ __volatile__ ("int $0x40" : : "a"(9), "b"(info), "c"(-1)
			      : "memory");
	return *(uint32_t *) (info + 30);
}

/* Slot of a PID, 0 when there is no such thread. */
static uint32_t sys_slot_of_pid(uint32_t pid)
{
	uint32_t slot;

	__asm__ __volatile__ ("int $0x40" : "=a"(slot)
			      : "a"(18), "b"(21), "c"(pid) : "memory");
	return slot;
}

static void sys_kill_pid(uint32_t pid)
{
	uint32_t r;

	__asm__ __volatile__ ("int $0x40" : "=a"(r)
			      : "a"(18), "b"(18), "c"(pid) : "memory");
}


static void sys_sleep_cs(uint32_t cs)
{
	__asm__ __volatile__ ("int $0x40" : : "a"(5), "b"(cs) : "memory");
}

/* fn68.1: give the rest of the time slice to the next thread. */
static void sys_yield(void)
{
	uint32_t r;

	__asm__ __volatile__ ("int $0x40" : "=a"(r) : "a"(68), "b"(1)
			      : "memory");
}

static void sys_set_event_mask(uint32_t mask)
{
	__asm__ __volatile__ ("int $0x40" : : "a"(40), "b"(mask) : "memory");
}

/* fn23: wait up to cs centiseconds; the event code, 0 on timeout. */
static uint32_t sys_wait_event_cs(uint32_t cs)
{
	uint32_t ev;

	__asm__ __volatile__ ("int $0x40" : "=a"(ev) : "a"(23), "b"(cs)
			      : "memory");
	return ev;
}

static void *sys_shm_open(const char *name, uint32_t mode, uint32_t size,
			  uint32_t *err)
{
	void *p;
	uint32_t e;

	__asm__ __volatile__ ("int $0x40" : "=a"(p), "=d"(e)
			      : "a"(68), "b"(22), "c"(name), "d"(size),
				"S"(mode) : "memory");
	if (err != NULL)
		*err = e;
	return p;
}

#define SHM_OPEN	0x00u
#define SHM_CREATE	0x08u
#define SHM_WRITE	0x01u

static void sys_ipc_setup(void)
{
	nsk_split_ipc_buf[0] = 0;
	nsk_split_ipc_buf[1] = 8;
	__asm__ __volatile__ ("int $0x40" : : "a"(60), "b"(1),
			      "c"(nsk_split_ipc_buf),
			      "d"(sizeof(nsk_split_ipc_buf)) : "memory");
}

static void sys_ipc_reset(void)
{
	nsk_split_ipc_buf[1] = 8;
}

/* The doorbell: one dword to `pid`. A refusal (no buffer yet, buffer full,
 * process gone) is fine -- the receiver either is not listening yet or is
 * already awake with work queued. */
static void sys_ipc_ring(uint32_t pid)
{
	static const uint32_t bell = 1;
	uint32_t r;

	if (pid == 0)
		return;
	__asm__ __volatile__ ("int $0x40" : "=a"(r)
			      : "a"(60), "b"(2), "c"(pid), "d"(&bell),
				"S"(sizeof(bell)) : "memory");
}

#define barrier() __asm__ __volatile__ ("" : : : "memory")
#ifndef UNUSED
#define UNUSED(x) ((void) (x))
#endif

/* ------------------------------------------------------------------ */
/* Rings                                                               */
/* ------------------------------------------------------------------ */

static bool in_push(struct nsk_split_hdr *h, const struct nsk_split_in_ev *e)
{
	uint32_t head = h->in_head;

	if (head - h->in_tail >= NSK_SPLIT_IN_RING)
		return false;
	h->in[head % NSK_SPLIT_IN_RING] = *e;
	barrier();
	h->in_head = head + 1;
	return true;
}

static bool in_pop(struct nsk_split_hdr *h, struct nsk_split_in_ev *e)
{
	uint32_t tail = h->in_tail;

	if (tail == h->in_head)
		return false;
	barrier();
	*e = h->in[tail % NSK_SPLIT_IN_RING];
	barrier();
	h->in_tail = tail + 1;
	return true;
}

static bool out_push(struct nsk_split_hdr *h, int type, int a, int b,
		     int c, int d)
{
	uint32_t head = h->out_head;
	struct nsk_split_out_msg *m;

	if (head - h->out_tail >= NSK_SPLIT_OUT_RING)
		return false;
	m = &h->out[head % NSK_SPLIT_OUT_RING];
	m->type = type;
	m->a = a;
	m->b = b;
	m->c = c;
	m->d = d;
	barrier();
	h->out_head = head + 1;
	return true;
}

static bool out_pop(struct nsk_split_hdr *h, struct nsk_split_out_msg *m)
{
	uint32_t tail = h->out_tail;

	if (tail == h->out_head)
		return false;
	barrier();
	*m = h->out[tail % NSK_SPLIT_OUT_RING];
	barrier();
	h->out_tail = tail + 1;
	return true;
}

static bool cmd_push(struct nsk_split_hdr *h, int type, int a)
{
	uint32_t head = h->cmd_head;

	if (head - h->cmd_tail >= NSK_SPLIT_CMD_RING)
		return false;
	h->cmd[head % NSK_SPLIT_CMD_RING].type = type;
	h->cmd[head % NSK_SPLIT_CMD_RING].a = a;
	barrier();
	h->cmd_head = head + 1;
	return true;
}

/* ------------------------------------------------------------------ */
/* Worker                                                              */
/* ------------------------------------------------------------------ */

static int w_slot;		/* the frame slot being painted */
static uint32_t w_slots_used;	/* bitmask */

int nsk_split_parse_args(int *argc, char **argv)
{
	const char *a1;
	int i;

	if (*argc < 3)
		return nsk_split_role;
	a1 = argv[1];
	while (*a1 != '\0' && (unsigned char) *a1 <= ' ')
		a1++;
	if (strcmp(a1, "--worker") != 0)
		return nsk_split_role;

	strncpy(nsk_split_name, argv[2], sizeof(nsk_split_name) - 1);
	nsk_split_name[sizeof(nsk_split_name) - 1] = '\0';

	{
		uint32_t err = 0, heap;
		struct nsk_split_hdr *h;

		/* fn68.22 wants the process heap up (fn68.11); main() does it
		 * later for malloc, and a second call is harmless. */
		__asm__ __volatile__ ("int $0x40" : "=a"(heap)
				      : "a"(68), "b"(11) : "memory");
		h = sys_shm_open(nsk_split_name, SHM_OPEN | SHM_WRITE, 0,
				 &err);
		if (h == NULL || h->magic != NSK_SPLIT_MAGIC ||
		    h->version != NSK_SPLIT_VERSION) {
			char b[96];

			snprintf(b, sizeof(b),
				 "NS SPLIT: worker cannot open %s (%p err=%u)\n",
				 nsk_split_name, (void *) h, err);
			sys_board(b);
			/* Nothing to show anything on: give up. */
			__asm__ __volatile__ ("int $0x40" : : "a"(-1));
		}
		nsk_split = h;
		h->worker_pid = sys_self_pid();
	}

	/* Strip "--worker <name>". */
	for (i = 3; i < *argc; i++)
		argv[i - 2] = argv[i];
	*argc -= 2;
	argv[*argc] = NULL;

	nsk_split_role = NSK_SPLIT_WORKER;
	return nsk_split_role;
}

static uint8_t *slot_base(struct nsk_split_hdr *h, int slot)
{
	if (slot < 0 || slot >= NSK_SPLIT_SLOTS)
		slot = NSK_SPLIT_SLOTS - 1;
	return (uint8_t *) h + h->frame_off + (uint32_t) slot * h->slot_bytes;
}

static uint8_t *w_frame(int *stride, int *max_w, int *max_h)
{
	struct nsk_split_hdr *h = nsk_split;

	if (h == NULL)
		return NULL;
	*stride = h->stride;
	*max_w = h->max_w;
	*max_h = h->max_h;
	return slot_base(h, w_slot);
}

static void w_geometry(int width, int height)
{
	nsk_split->frame_w = width;
	nsk_split->frame_h = height;
}

static void w_deliver(const struct nsk_split_in_ev *e, nsfb_event_t *ev)
{
	*ev = e->ev;
	kolibri_last_scancode = e->scancode;
	if (ev->type == NSFB_EVENT_KEY_DOWN &&
	    ev->value.keycode == NSFB_KEY_MOUSE_1)
		kolibri_lmb_press_was_double = e->lmb_double;
}

static bool w_input(nsfb_event_t *ev, int timeout)
{
	struct nsk_split_hdr *h = nsk_split;
	struct nsk_split_in_ev e;
	uint32_t cs, code;

	if (in_pop(h, &e)) {
		w_deliver(&e, ev);
		return true;
	}
	/* A command is as good as an event: let the loop come round. */
	if (h->cmd_head != h->cmd_tail || h->scroll_dy != 0)
		return false;
	if (timeout == 0)
		return false;

	/* Centiseconds, rounded up: a wait below 10ms is 1cs, not "return
	 * at once" (the kolibri surface learnt that the hard way). Forever
	 * is capped at a second so the liveness counter keeps moving. */
	if (timeout < 0)
		cs = 100;
	else
		cs = ((uint32_t) timeout + 9) / 10;
	if (cs == 0)
		cs = 1;

	h->worker_idle = 1;
	code = sys_wait_event_cs(cs);
	h->worker_idle = 0;
	if (code == 7)
		sys_ipc_reset();

	if (in_pop(h, &e)) {
		w_deliver(&e, ev);
		return true;
	}
	return false;
}

/* Ring the shell if what was just queued may be the only thing it has left
 * to read -- decided AFTER the write. Deciding from "was the ring empty
 * before" lost the doorbell whenever the shell drained the ring in between:
 * it went to wait 500ms on an empty ring, and the damage sat there. The
 * fence pairs with the one in the shell's loop before it picks its wait. */
static void w_ring_after_push(struct nsk_split_hdr *h)
{
	__sync_synchronize();
	if (h->out_overflow || h->out_head - h->out_tail <= 1)
		sys_ipc_ring(h->shell_pid);
}

/* Damage stops going in with this few slots left: overflow (a whole-frame
 * blit) stands in for it, and the room is kept for the messages nothing
 * else replaces -- a FOCUS_URL refused by a ring full of damage rectangles
 * was simply gone, and the address bar never took the focus. */
#define W_OUT_CTRL_RESERVE 16

static void w_update(const nsfb_bbox_t *box)
{
	struct nsk_split_hdr *h = nsk_split;

	if (h->out_head - h->out_tail >=
			NSK_SPLIT_OUT_RING - W_OUT_CTRL_RESERVE ||
	    !out_push(h, NSK_SPLIT_MSG_DAMAGE | (w_slot << 8), box->x0,
		      box->y0, box->x1, box->y1))
		h->out_overflow = 1;
	w_ring_after_push(h);
}

static const struct nsfb_extmem_ops w_ops = {
	.frame = w_frame,
	.geometry = w_geometry,
	.input = w_input,
	.update = w_update,
};

void nsk_split_worker_register_surface(void)
{
	_nsfb_register_surface(NSFB_SURFACE_EXTMEM, &extmem_rtns, "extmem");
	nsfb_extmem_set_ops(&w_ops);

	/* No window: only the doorbell and the sockets can wake us. */
	sys_set_event_mask(KEV_IPC | KEV_NETWORK);
	sys_ipc_setup();
}

static int w_paint_depth;

void nsk_split_paint_begin(void)
{
	struct nsk_split_hdr *h = nsk_split;
	uint32_t t0;

	if (nsk_split_role != NSK_SPLIT_WORKER || h == NULL)
		return;
	if (w_paint_depth++ > 0)
		return;
	h->worker_painting = 1;
	__sync_synchronize();
	/* A copy is a few ms of memcpy. A shell that died holding the
	 * flag must not stop us for good. */
	t0 = nsk_ticks_cs();
	while (h->shell_reading && nsk_ticks_cs() - t0 < 20)
		sys_yield();
}

void nsk_split_paint_end(void)
{
	struct nsk_split_hdr *h = nsk_split;

	if (nsk_split_role != NSK_SPLIT_WORKER || h == NULL)
		return;
	if (w_paint_depth == 0 || --w_paint_depth > 0)
		return;
	__sync_synchronize();
	h->worker_painting = 0;
	__sync_synchronize();
	/* The shell found us mid-paint and is waiting: let it copy now. */
	if (__sync_lock_test_and_set(&h->shell_deferred, 0)) {
		sys_ipc_ring(h->shell_pid);
		sys_yield();
	}
}

void nsk_split_worker_turn(void)
{
	struct nsk_split_hdr *h = nsk_split;

	if (h == NULL)
		return;
	h->worker_turns++;
	/* An abort that nobody consumed belongs to a busy stretch that is
	 * over; it must not kill the next script to start. */
	h->abort_req = 0;
}

int nsk_split_abort_pending(void)
{
	struct nsk_split_hdr *h = nsk_split;

	if (h == NULL || h->abort_req == 0)
		return 0;
	h->abort_req = 0;
	nsk_log("SPLITABORT script stopped from the window\n");
	return 1;
}

static void w_post(int type, int a)
{
	struct nsk_split_hdr *h = nsk_split;

	if (h == NULL)
		return;
	if (!out_push(h, type, a, 0, 0, 0))
		h->out_overflow = 1;
	w_ring_after_push(h);
}

void nsk_split_set_cursor(int shape)
{
	w_post(NSK_SPLIT_MSG_CURSOR, shape);
}

void nsk_split_focus_url(void)
{
	if (nsk_split_role == NSK_SPLIT_WORKER)
		w_post(NSK_SPLIT_MSG_FOCUS_URL, 0);
}

void nsk_split_note_url(const char *url)
{
	struct nsk_split_hdr *h = nsk_split;

	if (h == NULL || url == NULL)
		return;
	strncpy(h->last_url, url, sizeof(h->last_url) - 1);
	h->last_url[sizeof(h->last_url) - 1] = '\0';
}

static uint32_t w_scroll_seq_taken;

int nsk_split_take_scroll(void)
{
	struct nsk_split_hdr *hd = nsk_split;
	int d;

	if (hd == NULL)
		return 0;
	w_scroll_seq_taken = hd->scroll_seq;
	barrier();
	d = __sync_lock_test_and_set(&hd->scroll_dy, 0);
	return d;
}

void nsk_split_publish_pins(const struct nsk_split_pin *pins, int n)
{
	struct nsk_split_hdr *hd = nsk_split;
	int i;

	if (hd == NULL)
		return;
	if (n > NSK_SPLIT_PINS_MAX)
		n = NSK_SPLIT_PINS_MAX;
	if (n == 0 && hd->pin_count == 0)
		return;
	hd->pins_gen++;
	barrier();
	for (i = 0; i < n; i++)
		hd->pins[i] = pins[i];
	hd->pin_count = n;
	barrier();
	hd->pins_gen++;
}

void nsk_split_publish_view(int x, int y, int w, int h, int scroll_y,
			    int doc_h)
{
	struct nsk_split_hdr *hd = nsk_split;

	if (hd == NULL)
		return;
	hd->view_x = x;
	hd->view_y = y;
	hd->view_w = w;
	hd->view_h = h;
	hd->view_scroll_y = scroll_y;
	hd->view_doc_h = doc_h;
	barrier();
	hd->scroll_ack = w_scroll_seq_taken;
}

int nsk_split_alloc_slot(void)
{
	int i;

	if (nsk_split == NULL)
		return -1;
	for (i = 0; i < NSK_SPLIT_SLOTS - 1; i++) {
		if ((w_slots_used & (1u << i)) == 0) {
			w_slots_used |= 1u << i;
			return i;
		}
	}
	return -1;
}

void nsk_split_free_slot(int slot)
{
	if (slot >= 0 && slot < NSK_SPLIT_SLOTS - 1)
		w_slots_used &= ~(1u << slot);
}

void nsk_split_select_slot(int slot)
{
	struct nsk_split_hdr *h = nsk_split;
	nsfb_t *nsfb;

	if (h == NULL)
		return;
	if (slot < 0 || slot >= NSK_SPLIT_SLOTS)
		slot = NSK_SPLIT_SLOTS - 1;
	if (slot == w_slot)
		return;
	w_slot = slot;
	/* Same geometry, new base: the surface re-reads the frame. */
	nsfb = framebuffer_screen_surface();
	if (nsfb != NULL && h->frame_w > 0 && h->frame_h > 0)
		framebuffer_resize(nsfb, h->frame_w, h->frame_h, 32);
}

static struct nsk_split_tab w_tabs_shadow[NSK_SPLIT_TABS_MAX];
static int w_tabs_count_shadow = -1, w_active_shadow, w_slot_shadow,
	   w_chrome_shadow;

void nsk_split_publish_tabs(int count, const struct nsk_split_tab *tabs,
			    int active_id, int active_slot, int chrome_h)
{
	struct nsk_split_hdr *h = nsk_split;

	if (h == NULL)
		return;
	if (count > NSK_SPLIT_TABS_MAX)
		count = NSK_SPLIT_TABS_MAX;
	/* Outside the dedupe below: toggling JS changes nothing about the
	 * tabs, and the shell's icon still has to follow it. */
	h->js_enabled = nsoption_bool(enable_js) ? 1 : 0;
	if (count == w_tabs_count_shadow && active_id == w_active_shadow &&
	    active_slot == w_slot_shadow && chrome_h == w_chrome_shadow &&
	    memcmp(tabs, w_tabs_shadow, (size_t) count * sizeof(*tabs)) == 0)
		return;

	memcpy(w_tabs_shadow, tabs, (size_t) count * sizeof(*tabs));
	w_tabs_count_shadow = count;
	w_active_shadow = active_id;
	w_slot_shadow = active_slot;
	w_chrome_shadow = chrome_h;

	memcpy(h->tabs, tabs, (size_t) count * sizeof(*tabs));
	h->tab_count = count;
	h->active_id = active_id;
	h->active_slot = active_slot;
	h->chrome_h = chrome_h;
	barrier();
	h->tabs_gen++;
	w_post(NSK_SPLIT_MSG_TABS, 0);
}

bool nsk_split_pop_cmd(int *type, int *a, char *url)
{
	struct nsk_split_hdr *h = nsk_split;
	struct nsk_split_cmd c;

	uint32_t tail;

	if (h == NULL)
		return false;
	/* The consumer end of the command ring. A NAVIGATE's address is
	 * copied BEFORE the slot is released: the shell writes cmd_url again
	 * only once it sees the command consumed (sh_nav_try()), and
	 * releasing first let a second Enter rewrite the address mid-copy. */
	tail = h->cmd_tail;
	if (tail == h->cmd_head)
		return false;
	barrier();
	c = h->cmd[tail % NSK_SPLIT_CMD_RING];
	barrier();
	*type = c.type;
	*a = c.a;
	if (c.type == NSK_SPLIT_CMD_NAVIGATE) {
		memcpy(url, h->cmd_url, NSK_SPLIT_URL_MAX);
		url[NSK_SPLIT_URL_MAX - 1] = '\0';
	} else {
		url[0] = '\0';
	}
	barrier();
	h->cmd_tail = tail + 1;
	return true;
}

void nsk_split_worker_exiting(void)
{
	if (nsk_split != NULL)
		nsk_split->worker_exit_clean = 1;
}

/* ------------------------------------------------------------------ */
/* Shell                                                               */
/* ------------------------------------------------------------------ */

static nsfb_t *sh_nsfb;
static const char *sh_exe;
static uint32_t sh_worker_pid;
static bool sh_worker_dead;
static bool sh_nav_inflight;	/* see sh_nav_try() */
static uint32_t sh_last_turns, sh_turns_changed_cs;
static int sh_ptr_x, sh_ptr_y;
static bool sh_ptr_in_chrome;
/* Pointer on the border the kernel resizes by (its arrow is up), and the
 * shape the page last asked for, put back when the pointer leaves it. */
static bool sh_edge;
/* A left press there: the kernel's, so it and its release are not ours. */
static bool sh_edge_press;
static int sh_page_ptr;
/* Mouse buttons whose press went to the page: their release goes there
 * too, wherever the pointer is by then, or the page keeps a drag alive. */
static uint32_t sh_page_buttons;

/* Scroll the shell applied on its own, not yet reflected by the worker. */
static int sh_pending_scroll;

/* Damage the worker's paint kept us from copying: retried on the doorbell
 * its paint_end rings, or after a short wait. */
static bool sh_frame_waiting;
static bool sh_blit_all_pending;

/* The page shown changes: whatever the wheel scrolled on the old one and the
 * worker has not taken yet goes with it. scroll_dy belongs to no tab, and
 * the worker applies it to whichever tab is active when it comes round --
 * after it has run the TAB_SWITCH -- so five notches on a busy tab A
 * scrolled tab B by 500px. The old tab's frame in its slot was never
 * shifted by them, so dropping them leaves it where it is. */
static void sh_drop_scroll(void)
{
	sh_pending_scroll = 0;
	if (nsk_split != NULL)
		(void) __sync_lock_test_and_set(&nsk_split->scroll_dy, 0);
}

/* Chrome. */
/* gui.c: the Ctrl/Shift state the address bar reads back. */
void nsk_key_modifier_note(int keycode, bool down);
void nsk_key_modifier_state(bool *ctrl, bool *shift);

/* Window-wide shortcuts (gui.c nsk_global_input()): the worker handles them,
 * even while the address bar here holds the keys. */
static bool sh_window_key(int keycode)
{
	bool ctrl, shift;

	if (keycode >= NSFB_KEY_F1 && keycode <= NSFB_KEY_F12)
		return true;
	nsk_key_modifier_state(&ctrl, &shift);
	if (!ctrl)
		return false;
	switch (keycode) {
	case NSFB_KEY_t:
	case NSFB_KEY_w:
	case NSFB_KEY_n:
	case NSFB_KEY_f:
	case NSFB_KEY_TAB:
	case NSFB_KEY_MINUS:
	case NSFB_KEY_EQUALS:
	case NSFB_KEY_0:
		return true;
	default:
		return false;
	}
}

static fbtk_widget_t *sh_root, *sh_tabbar, *sh_toolbar;
/* toolbar top rule opened under the active tab, work row below it */
static fbtk_widget_t *sh_tab_gap, *sh_tab_lit, *sh_tb_lit_left;
static int sh_tb_lit_left_y = 1;	/* 0 under an active first tab */
static fbtk_widget_t *sh_tb_rule_bottom, *sh_tb_rule_top, *sh_tb_lit_top;
static fbtk_widget_t *sh_back, *sh_fwd, *sh_reload, *sh_url, *sh_dl, *sh_js,
		     *sh_burger;
#define SH_TAB_WIDGETS_MAX (NSK_SPLIT_TABS_MAX * 8 + 16)
static fbtk_widget_t *sh_tab_widgets[SH_TAB_WIDGETS_MAX];
static int sh_tab_nwidgets;
static int sh_chrome_h;		/* our guess until the worker has said */
static uint32_t sh_tabs_gen_seen;
static struct nsk_split_tab sh_tabs[NSK_SPLIT_TABS_MAX];
static int sh_tab_count, sh_active_id, sh_shown_slot;
/* A tab the user picked in the strip that the worker has not yet made
 * active: shown and highlighted here meanwhile. 0 = none. */
static int sh_override_id;
/* Tabs closed from the strip that the worker has not dropped yet, hidden
 * here meanwhile: the strip and the frame answer the click at once, not
 * after the worker has torn the page down or come back from a script.
 * seq is the command ring position just past the close; once the worker
 * has read it (taken), turns is its turn count then, and a tab still in
 * its list two turns later was refused -- it shows again. */
#define SH_CLOSING_MAX 8
static struct {
	int id;
	uint32_t seq, turns;
	bool taken;
} sh_closing[SH_CLOSING_MAX];
static int sh_closing_n;
/* The worker's tab list as it last published it; sh_tabs is this minus
 * sh_closing. */
static struct nsk_split_tab sh_wtabs[NSK_SPLIT_TABS_MAX];
static int sh_wtab_count;

/* Restart parameters must outlive kolibri_launch(); keep them static. */
static char sh_params[NSK_SPLIT_URL_MAX + 80];

static bool sh_cmd(int type, int a)
{
	struct nsk_split_hdr *h = nsk_split;
	bool ok;

	if (sh_worker_dead)
		return false;
	ok = cmd_push(h, type, a);
	sys_ipc_ring(h->worker_pid);
	return ok;
}

static bool sh_spawn(const char *tail)
{
	struct nsk_split_hdr *h = nsk_split;
	int pid;

	h->in_head = h->in_tail = 0;
	h->out_head = h->out_tail = 0;
	h->cmd_head = h->cmd_tail = 0;
	sh_nav_inflight = false;
	h->out_overflow = 0;
	h->worker_turns = 0;
	h->worker_idle = 0;
	h->abort_req = 0;
	h->worker_exit_clean = 0;
	h->worker_pid = 0;
	h->worker_painting = 0;
	h->shell_reading = 0;
	h->shell_deferred = 0;
	sh_frame_waiting = false;
	h->frame_w = h->frame_h = 0;
	h->scroll_dy = 0;
	h->scroll_seq = h->scroll_ack = 0;
	h->pins_gen = 0;
	h->pin_count = 0;
	h->view_w = h->view_h = 0;
	barrier();

	snprintf(sh_params, sizeof(sh_params), "--worker %s%s%s",
		 nsk_split_name, (tail != NULL && *tail != '\0') ? " " : "",
		 (tail != NULL) ? tail : "");
	pid = kolibri_launch(sh_exe, sh_params);
	{
		char b[160];

		snprintf(b, sizeof(b), "NS SPLIT: spawn [%s] -> %d\n",
			 sh_params, pid);
		sys_board(b);
	}
	if (pid <= 0)
		return false;
	sh_worker_pid = (uint32_t) pid;
	sh_worker_dead = false;
	sh_last_turns = 0;
	sh_turns_changed_cs = nsk_ticks_cs();
	sh_pending_scroll = 0;
	sh_shown_slot = 0;
	sh_override_id = 0;
	sh_closing_n = 0;
	return true;
}

static bool sh_worker_alive(void)
{
	return sys_slot_of_pid(sh_worker_pid) != 0;
}

/* Copy one damaged box of the shown slot out of the shared frame into the
 * window surface and queue its blit. Rows under the shell's chrome are
 * the worker's own chrome and stay hidden. */
static void sh_blit_box(int x0, int y0, int x1, int y1)
{
	struct nsk_split_hdr *h = nsk_split;
	uint8_t *dst;
	int dst_linelen;
	const uint8_t *src = slot_base(h, sh_shown_slot);
	int w = h->frame_w, hh = h->frame_h;
	int sw, sh_, y;
	nsfb_bbox_t box;

	if (nsfb_get_buffer(sh_nsfb, &dst, &dst_linelen) != 0)
		return;
	nsfb_get_geometry(sh_nsfb, &sw, &sh_, NULL);

	if (w > sw)
		w = sw;
	if (hh > sh_)
		hh = sh_;
	if (x0 < 0)
		x0 = 0;
	if (y0 < sh_chrome_h)
		y0 = sh_chrome_h;
	if (x1 > w)
		x1 = w;
	if (y1 > hh)
		y1 = hh;
	if (x0 >= x1 || y0 >= y1)
		return;

	for (y = y0; y < y1; y++)
		memcpy(dst + y * dst_linelen + x0 * 4,
		       src + y * h->stride + x0 * 4,
		       (size_t) (x1 - x0) * 4);

	box.x0 = x0;
	box.y0 = y0;
	box.x1 = x1;
	box.y1 = y1;
	nsfb_update(sh_nsfb, &box);
}

/* The slot is ours to read unless the worker is drawing into it. */
static bool sh_frame_take(void)
{
	struct nsk_split_hdr *h = nsk_split;

	h->shell_reading = 1;
	__sync_synchronize();
	if (h->worker_painting == 0) {
		sh_frame_waiting = false;
		return true;
	}
	h->shell_reading = 0;
	h->shell_deferred = 1;
	__sync_synchronize();
	sh_frame_waiting = true;
	return false;
}

static void sh_frame_give(void)
{
	__sync_synchronize();
	nsk_split->shell_reading = 0;
}

static void sh_blit_slot_all(void)
{
	struct nsk_split_hdr *h = nsk_split;

	if (!sh_frame_take()) {
		sh_blit_all_pending = true;
		return;
	}
	kolibri_updates_begin();
	sh_blit_box(0, 0, h->frame_w, h->frame_h);
	sh_frame_give();
	kolibri_updates_end(sh_nsfb);
}

/* Paint the "page process died" notice over the top of the page. */
static void sh_notice(const char *line1, const char *line2)
{
	nsfb_bbox_t box;
	int w, h;

	nsfb_get_geometry(sh_nsfb, &w, &h, NULL);
	box.x0 = 0;
	box.y0 = sh_chrome_h;
	box.x1 = w;
	box.y1 = sh_chrome_h + 44;
	nsfb_plot_rectangle_fill(sh_nsfb, &box, 0xFF3030C0);
	kolibri_canvas_dtext(8, sh_chrome_h + 6, 0x90, 0xFFFFFF, line1);
	kolibri_canvas_dtext(8, sh_chrome_h + 24, 0x90, 0xFFFFFF, line2);
	nsfb_update(sh_nsfb, &box);
}

/* Pointer moves stop going in with this few slots left, so a busy worker's
 * ring always has room for the presses, releases and keys that follow. */
#define SH_IN_MOVE_RESERVE 64

/* The newest move held back by that rule, sent ahead of the next event
 * that does go in -- a release must reach the worker at the position the
 * pointer really had. */
static bool sh_move_held;
static struct nsk_split_in_ev sh_move_last;

static void sh_send(const nsfb_event_t *ev)
{
	struct nsk_split_hdr *h = nsk_split;
	struct nsk_split_in_ev e;
	uint32_t used;

	if (sh_worker_dead)
		return;
	e.ev = *ev;
	e.scancode = kolibri_last_scancode;
	e.lmb_double = kolibri_lmb_press_was_double;

	/* Every move used to take a slot and the ring holds 512: a drag held
	 * a few seconds over a busy page filled it, in_push() refused, and
	 * the result was not checked -- the button release was dropped while
	 * sh_page_buttons had already cleared it, and the worker kept the
	 * drag (or the selection) going until the next click. Moves are
	 * absolute, so all but the latest can go. */
	used = h->in_head - h->in_tail;
	if (ev->type == NSFB_EVENT_MOVE_ABSOLUTE &&
	    used >= NSK_SPLIT_IN_RING - SH_IN_MOVE_RESERVE) {
		sh_move_last = e;
		sh_move_held = true;
		return;
	}
	if (sh_move_held && ev->type != NSFB_EVENT_MOVE_ABSOLUTE) {
		if (in_push(h, &sh_move_last))
			sh_move_held = false;
	} else if (ev->type == NSFB_EVENT_MOVE_ABSOLUTE) {
		sh_move_held = false;
	}
	if (!in_push(h, &e))
		nsk_log("SPLIT input ring full, event dropped\n");

	/* Ring after the write, always. Deciding from "was it empty before"
	 * lost the doorbell when the worker emptied the ring in between: it
	 * went to sleep on an empty ring and this event waited for its
	 * one-second timeout. The IPC buffer is reset on every wake, so an
	 * extra ring costs nothing. */
	sys_ipc_ring(h->worker_pid);
}

/* Has the worker gone `cs` centiseconds without a main-loop turn? */
static bool sh_worker_busy_for(uint32_t cs)
{
	struct nsk_split_hdr *h = nsk_split;
	uint32_t turns = h->worker_turns;
	uint32_t now = nsk_ticks_cs();

	if (turns != sh_last_turns) {
		sh_last_turns = turns;
		sh_turns_changed_cs = now;
		return false;
	}
	if (h->worker_idle)
		return false;
	return now - sh_turns_changed_cs >= cs;
}

static bool sh_worker_busy(void)
{
	return sh_worker_busy_for(40);	/* 400ms without a turn */
}

static bool sh_in_view(int x, int y)
{
	struct nsk_split_hdr *h = nsk_split;

	if (h->view_w <= 0 || h->view_h <= 0)
		return false;
	return x >= h->view_x && x < h->view_x + h->view_w &&
	       y >= h->view_y && y < h->view_y + h->view_h;
}

/* The areas the worker says stay on the viewport, clipped to the view,
 * and their pixels across a shift. */
struct sh_pin {
	int x0, x1;
	int oy0, oy1;	/* rows it is on now */
	int ny0;	/* row its top goes to */
	size_t off;	/* its pixels in sh_pin_buf */
};
static uint8_t *sh_pin_buf;
static size_t sh_pin_buf_size;

/* How far below its pinned place a pin is drawn at document scroll S. */
static int sh_pin_ride(const struct nsk_split_pin *p, int s)
{
	if (s < p->smin)
		return p->smin - s;
	if (s > p->smax)
		return p->smax - s;
	return 0;
}

/* The pins that do not simply move with the page between scroll CUR and
 * NS, with their pixels saved off the window surface. The list is the
 * worker's to rewrite at any time: read under its generation count. */
static int sh_pins_save(struct sh_pin *out, int cur, int ns,
			const uint8_t *fb, int linelen,
			int x0, int y0, int x1, int y1)
{
	struct nsk_split_hdr *h = nsk_split;
	struct nsk_split_pin pins[NSK_SPLIT_PINS_MAX];
	uint32_t gen;
	size_t need = 0;
	int count, i, n = 0, tries = 0, y;

	do {
		gen = h->pins_gen;
		barrier();
		count = h->pin_count;
		if (count < 0 || count > NSK_SPLIT_PINS_MAX)
			count = 0;
		for (i = 0; i < count; i++)
			pins[i] = h->pins[i];
		barrier();
	} while (((gen & 1) || gen != h->pins_gen) && ++tries < 8);
	if (tries >= 8)
		return 0;

	for (i = 0; i < count; i++) {
		const struct nsk_split_pin *p = &pins[i];
		int oride = sh_pin_ride(p, cur), nride = sh_pin_ride(p, ns);
		struct sh_pin *sp = &out[n];

		/* Moves exactly as the page does: the shift carries it. */
		if (nride - oride == cur - ns)
			continue;
		sp->x0 = (p->x0 > x0) ? p->x0 : x0;
		sp->x1 = (p->x1 < x1) ? p->x1 : x1;
		sp->oy0 = p->y0 + oride;
		sp->oy1 = p->y1 + oride;
		sp->ny0 = p->y0 + nride;
		if (sp->oy0 < y0) {
			/* The rows above the view are not there to keep. */
			sp->ny0 += y0 - sp->oy0;
			sp->oy0 = y0;
		}
		if (sp->oy1 > y1)
			sp->oy1 = y1;
		if (sp->x1 <= sp->x0 || sp->oy1 <= sp->oy0)
			continue;
		sp->off = need;
		need += (size_t) (sp->x1 - sp->x0) * 4 *
			(size_t) (sp->oy1 - sp->oy0);
		n++;
	}
	if (n == 0)
		return 0;
	if (need > sh_pin_buf_size) {
		uint8_t *nb = realloc(sh_pin_buf, need);

		if (nb == NULL)
			return 0;
		sh_pin_buf = nb;
		sh_pin_buf_size = need;
	}
	for (i = 0; i < n; i++) {
		const struct sh_pin *sp = &out[i];
		size_t rb = (size_t) (sp->x1 - sp->x0) * 4;

		for (y = sp->oy0; y < sp->oy1; y++)
			memcpy(sh_pin_buf + sp->off + (size_t) (y - sp->oy0) * rb,
			       fb + y * linelen + sp->x0 * 4, rb);
	}
	return n;
}

/* After the page's pixels moved up by D: the copies of the pins that went
 * with them hid what is really there, so blank those, then put every pin
 * back where it belongs. */
static void sh_pins_restore(const struct sh_pin *pins, int n, int d,
			    uint8_t *fb, int linelen, int y0, int y1)
{
	int i, y;

	for (i = 0; i < n; i++) {
		const struct sh_pin *sp = &pins[i];
		size_t rb = (size_t) (sp->x1 - sp->x0) * 4;
		int a = sp->oy0 - d, b = sp->oy1 - d;

		if (a < y0)
			a = y0;
		if (b > y1)
			b = y1;
		for (y = a; y < b; y++)
			memset(fb + y * linelen + sp->x0 * 4, 0xFF, rb);
	}
	for (i = 0; i < n; i++) {
		const struct sh_pin *sp = &pins[i];
		size_t rb = (size_t) (sp->x1 - sp->x0) * 4;
		int rows = sp->oy1 - sp->oy0, r;

		for (r = 0; r < rows; r++) {
			y = sp->ny0 + r;
			if (y < y0 || y >= y1)
				continue;
			memcpy(fb + y * linelen + sp->x0 * 4,
			       sh_pin_buf + sp->off + (size_t) r * rb, rb);
		}
	}
}

/* The wheel turned over the page while the worker is away: move the
 * pixels we already have by `step` (positive = the page moves up), within
 * the document's extent, and blit. The worker gets the distance, not the
 * event, and scrolls for real when it returns. What the page pins to the
 * viewport -- fixed boxes, stuck sticky ones -- stays where it is; what
 * was under it is not ours to know and comes up blank until then, like
 * the rows scrolled in from outside the view. */
static void sh_scroll_view(int step)
{
	struct nsk_split_hdr *h = nsk_split;
	uint8_t *dst;
	int linelen, sw, sh_;
	int x0 = h->view_x, y0 = h->view_y;
	int x1 = x0 + h->view_w, y1 = y0 + h->view_h;
	int cur = h->view_scroll_y + sh_pending_scroll;
	int maxs = h->view_doc_h - h->view_h;
	int ns, d, y, rowbytes, npins;
	struct sh_pin pins[NSK_SPLIT_PINS_MAX];
	nsfb_bbox_t box;

	if (maxs < 0)
		maxs = 0;
	ns = cur + step;
	if (ns < 0)
		ns = 0;
	if (ns > maxs)
		ns = maxs;
	d = ns - cur;
	if (d == 0)
		return;

	if (nsfb_get_buffer(sh_nsfb, &dst, &linelen) != 0)
		return;
	nsfb_get_geometry(sh_nsfb, &sw, &sh_, NULL);
	if (x0 < 0)
		x0 = 0;
	if (y0 < sh_chrome_h)
		y0 = sh_chrome_h;
	if (x1 > sw)
		x1 = sw;
	if (y1 > sh_)
		y1 = sh_;
	if (x1 <= x0 || y1 <= y0)
		return;
	rowbytes = (x1 - x0) * 4;
	npins = sh_pins_save(pins, cur, ns, dst, linelen, x0, y0, x1, y1);

	if (d > 0 && d < y1 - y0) {
		/* Page moves up: row y takes row y+d, top to bottom. */
		for (y = y0; y < y1 - d; y++)
			memcpy(dst + y * linelen + x0 * 4,
			       dst + (y + d) * linelen + x0 * 4, rowbytes);
		for (y = y1 - d; y < y1; y++)
			memset(dst + y * linelen + x0 * 4, 0xFF, rowbytes);
	} else if (d < 0 && -d < y1 - y0) {
		for (y = y1 - 1; y >= y0 - d; y--)
			memcpy(dst + y * linelen + x0 * 4,
			       dst + (y + d) * linelen + x0 * 4, rowbytes);
		for (y = y0; y < y0 - d; y++)
			memset(dst + y * linelen + x0 * 4, 0xFF, rowbytes);
	} else {
		for (y = y0; y < y1; y++)
			memset(dst + y * linelen + x0 * 4, 0xFF, rowbytes);
	}
	sh_pins_restore(pins, npins, d, dst, linelen, y0, y1);
	sh_pending_scroll += d;
	__sync_fetch_and_add(&h->scroll_dy, d);
	h->scroll_seq++;
	sys_ipc_ring(h->worker_pid);

	box.x0 = x0;
	box.y0 = y0;
	box.x1 = x1;
	box.y1 = y1;
	nsfb_update(sh_nsfb, &box);
}

/* ---- chrome ------------------------------------------------------- */

static bool sh_is_click(fbtk_callback_info *cbi, int button)
{
	return cbi->event->type == NSFB_EVENT_KEY_UP &&
	       cbi->event->value.keycode == button;
}

static void sh_reflect(void);

static void sh_url_unfocus(void)
{
	if (sh_root != NULL)
		fbtk_set_focus(sh_root);
}

/* The address for NAVIGATE travels in the one shared cmd_url, not in the
 * command. Two Enters while the worker was busy queued two NAVIGATEs that
 * both read the second address -- the first page never opened, the second
 * loaded twice -- and a write landing during the worker's copy handed it a
 * spliced address. So cmd_url is written only while no NAVIGATE is waiting;
 * a newer address waits here, and replaces any older one still waiting. */
static char sh_nav_next[NSK_SPLIT_URL_MAX];
static bool sh_nav_have;	/* sh_nav_next holds an address to send */
static bool sh_nav_inflight;	/* a NAVIGATE sits at cmd index sh_nav_at */
static uint32_t sh_nav_at;

static void sh_nav_try(void)
{
	struct nsk_split_hdr *h = nsk_split;

	if (!sh_nav_have || sh_worker_dead)
		return;
	if (sh_nav_inflight && (int32_t) (h->cmd_tail - sh_nav_at) <= 0)
		return;
	memcpy(h->cmd_url, sh_nav_next, sizeof(h->cmd_url));
	barrier();
	sh_nav_at = h->cmd_head;
	if (sh_cmd(NSK_SPLIT_CMD_NAVIGATE, 0)) {
		sh_nav_inflight = true;
		sh_nav_have = false;
	}
}

static int sh_url_enter(void *pw, char *text)
{
	UNUSED(pw);
	while (*text == ' ' || *text == '\t')
		text++;
	if (*text != '\0') {
		strncpy(sh_nav_next, text, sizeof(sh_nav_next) - 1);
		sh_nav_next[sizeof(sh_nav_next) - 1] = '\0';
		sh_nav_have = true;
		sh_nav_try();
	}
	sh_url_unfocus();
	sh_cmd(NSK_SPLIT_CMD_FOCUS_PAGE, 0);
	return 0;
}

static int sh_url_escape(void *pw, char *text)
{
	UNUSED(pw);
	UNUSED(text);
	sh_url_unfocus();
	sh_cmd(NSK_SPLIT_CMD_FOCUS_PAGE, 0);
	/* Back to what the tab shows. */
	sh_reflect();
	return 0;
}

static int sh_back_click(fbtk_widget_t *w, fbtk_callback_info *cbi)
{
	UNUSED(w);
	if (sh_is_click(cbi, NSFB_KEY_MOUSE_1))
		sh_cmd(NSK_SPLIT_CMD_BACK, 0);
	return 1;
}

static int sh_fwd_click(fbtk_widget_t *w, fbtk_callback_info *cbi)
{
	UNUSED(w);
	if (sh_is_click(cbi, NSFB_KEY_MOUSE_1))
		sh_cmd(NSK_SPLIT_CMD_FORWARD, 0);
	return 1;
}

static int sh_reload_click(fbtk_widget_t *w, fbtk_callback_info *cbi)
{
	UNUSED(w);
	if (sh_is_click(cbi, NSFB_KEY_MOUSE_1)) {
		/* Away in a script: Stop means now. */
		if (sh_worker_busy()) {
			nsk_split->abort_req = 1;
			sys_board("NS SPLIT: abort requested\n");
		}
		sh_cmd(NSK_SPLIT_CMD_RELOAD_STOP, 0);
	}
	return 1;
}

static int sh_dl_click(fbtk_widget_t *w, fbtk_callback_info *cbi)
{
	UNUSED(w);
	if (sh_is_click(cbi, NSFB_KEY_MOUSE_1))
		sh_cmd(NSK_SPLIT_CMD_DOWNLOADS, 0);
	return 1;
}

static int sh_js_click(fbtk_widget_t *w, fbtk_callback_info *cbi)
{
	UNUSED(w);
	if (sh_is_click(cbi, NSFB_KEY_MOUSE_1))
		sh_cmd(NSK_SPLIT_CMD_JS_TOGGLE, 0);
	return 1;
}

static int sh_burger_click(fbtk_widget_t *w, fbtk_callback_info *cbi)
{
	UNUSED(w);
	if (sh_is_click(cbi, NSFB_KEY_MOUSE_1))
		sh_cmd(NSK_SPLIT_CMD_HAMBURGER, 0);
	return 1;
}

static void sh_filter_tabs(void);

/* Close tab id. The worker does it when it next comes round -- after the
 * script it may be in, and the teardown of the page takes a while of its
 * own -- so the strip and the frame do not wait for it: the tab goes from
 * the strip now, and if it was the one on screen, the neighbour the worker
 * will pick (tab_neighbor() in gui.c: left, else right) is shown from its
 * last frame, the way a tab switch is. */
static void sh_close_tab(int id)
{
	struct nsk_split_hdr *h = nsk_split;
	int i, at = -1, nb = 0;
	int want = (sh_override_id != 0) ? sh_override_id : sh_active_id;

	if (!sh_cmd(NSK_SPLIT_CMD_TAB_CLOSE, id))
		return;
	/* The worker keeps the last tab open, and so do we. */
	if (sh_tab_count < 2 || sh_closing_n >= SH_CLOSING_MAX)
		return;
	for (i = 0; i < sh_tab_count; i++)
		if (sh_tabs[i].id == id)
			at = i;
	if (at < 0)
		return;
	if (id == want)
		nb = sh_tabs[at > 0 ? at - 1 : at + 1].id;

	sh_closing[sh_closing_n].id = id;
	sh_closing[sh_closing_n].seq = h->cmd_head;
	sh_closing[sh_closing_n].turns = 0;
	sh_closing[sh_closing_n].taken = false;
	sh_closing_n++;
	sh_filter_tabs();

	if (nb != 0) {
		/* Same pick as the worker's, but say so: an override the
		 * worker never matches would stay up for good. */
		sh_cmd(NSK_SPLIT_CMD_TAB_SWITCH, nb);
		sh_override_id = nb;
		for (i = 0; i < sh_tab_count; i++) {
			if (sh_tabs[i].id == nb &&
			    sh_tabs[i].slot != sh_shown_slot) {
				sh_shown_slot = sh_tabs[i].slot;
				sh_drop_scroll();
				sh_blit_slot_all();
			}
		}
	}
	sh_reflect();
}

static int sh_tab_click(fbtk_widget_t *w, fbtk_callback_info *cbi)
{
	int id = (int) (intptr_t) cbi->context;
	int i;

	UNUSED(w);
	if (cbi->event->type != NSFB_EVENT_KEY_UP)
		return 0;
	if (cbi->event->value.keycode == NSFB_KEY_MOUSE_2) {
		sh_close_tab(id);
		return 1;
	}
	if (cbi->event->value.keycode != NSFB_KEY_MOUSE_1)
		return 0;
	/* Show that tab's last frame at once; the worker follows. */
	for (i = 0; i < sh_tab_count; i++) {
		if (sh_tabs[i].id == id) {
			sh_override_id = id;
			if (sh_tabs[i].slot != sh_shown_slot) {
				sh_shown_slot = sh_tabs[i].slot;
				sh_drop_scroll();
				sh_blit_slot_all();
			}
			sh_reflect();
			break;
		}
	}
	sh_cmd(NSK_SPLIT_CMD_TAB_SWITCH, id);
	return 1;
}

static int sh_tab_close_click(fbtk_widget_t *w, fbtk_callback_info *cbi)
{
	int id = (int) (intptr_t) cbi->context;

	UNUSED(w);
	if (cbi->event->type != NSFB_EVENT_KEY_UP)
		return 0;
	if (cbi->event->value.keycode == NSFB_KEY_MOUSE_1 ||
	    cbi->event->value.keycode == NSFB_KEY_MOUSE_2)
		sh_close_tab(id);
	return 1;
}

static int sh_newtab_click(fbtk_widget_t *w, fbtk_callback_info *cbi)
{
	UNUSED(w);
	if (sh_is_click(cbi, NSFB_KEY_MOUSE_1))
		sh_cmd(NSK_SPLIT_CMD_TAB_NEW, 0);
	return 1;
}

static int sh_ptr_default(fbtk_widget_t *w, fbtk_callback_info *cbi)
{
	UNUSED(w);
	UNUSED(cbi);
	kolibri_gui_set_pointer(0 /* GUI_POINTER_DEFAULT */);
	return 0;
}

/* Window box (fn 9), the screen work area (fn 48.5) and the kernel's
 * maximised flag (fn 9 +70 bit 0). Sizes as fn 67 takes them (width - 1). */
static bool sh_win_state(int *box, int *wa)
{
	static unsigned char info[1024];
	uint32_t r, a, b;

	__asm__ __volatile__ ("int $0x40" : "=a"(r)
			      : "a"(9), "b"(info), "c"(-1) : "memory");
	box[0] = *(int *)(info + 34);
	box[1] = *(int *)(info + 38);
	box[2] = *(int *)(info + 42);
	box[3] = *(int *)(info + 46);
	__asm__ __volatile__ ("int $0x40" : "=a"(a), "=b"(b)
			      : "a"(48), "b"(5) : "memory");
	wa[0] = (int)(a >> 16);
	wa[1] = (int)(b >> 16);
	wa[2] = (int)(a & 0xffff) - wa[0];
	wa[3] = (int)(b & 0xffff) - wa[1];
	return info[70] & 1;
}

static bool sh_fills_wa(const int *box, const int *wa)
{
	return box[0] == wa[0] && box[1] == wa[1] &&
	       box[2] == wa[2] && box[3] == wa[3];
}

static bool sh_kernel_maxed(void)
{
	int box[4], wa[4];

	return sh_win_state(box, wa);
}

/* Maximised by the kernel, or opened at the work area's size. */
static bool sh_is_maxed(void)
{
	int box[4], wa[4];

	return sh_win_state(box, wa) || sh_fills_wa(box, wa);
}

static void sh_set_box(int x, int y, int w, int h)
{
	uint32_t r;

	__asm__ __volatile__ ("int $0x40" : "=a"(r)
			      : "a"(67), "b"(x), "c"(y), "d"(w), "S"(h)
			      : "memory");
}

/* Maximise or restore, as a double click on the caption (f18.22.5, our
 * PID). The window opens at the work area's size but not maximised, so
 * the kernel would restore it to that same box: shrink it here instead.
 * A kernel without f18.22.5 leaves the window as is: fn 67 then. The
 * kernel's redraw that follows reports the new size. */
static void sh_toggle_max(void)
{
	int box[4], wa[4], w, h;
	uint32_t r;

	if (!sh_win_state(box, wa) && sh_fills_wa(box, wa)) {
		w = wa[2] * 3 / 4;
		h = SPLIT_RESTORE_H - 1;
		if (w < 639)
			w = 639;
		if (h > wa[3])
			h = wa[3];
		sh_set_box(wa[0] + (wa[2] - w) / 2,
			   wa[1] + (wa[3] - h) / 2, w, h);
		return;
	}
	__asm__ __volatile__ ("int $0x40" : "=a"(r)
			      : "a"(18), "b"(22), "c"(5), "d"(sys_self_pid())
			      : "memory");
	if (!sh_win_state(box, wa) && !sh_fills_wa(box, wa))
		sh_set_box(wa[0], wa[1], wa[2], wa[3]);
}

/* Strip background right of the tabs: dark with 30% of the line tone. */
/* a + (b - a) * t / 10, per channel, opaque. */
static colour sh_mix(colour a, colour b, int t)
{
	colour r = 0xFF000000u;
	int sh;

	for (sh = 0; sh < 24; sh += 8) {
		int ca = (a >> sh) & 0xFF, cb = (b >> sh) & 0xFF;

		r |= (colour)((ca * (10 - t) + cb * t + 5) / 10) << sh;
	}
	return r;
}

static colour sh_strip_bg(void)
{
	return sh_mix(nsk_col.dark, nsk_col.line, 3);
}

/* Close glyph: 0xFA of the 6x10 system font is a symmetric cross. */
#define SH_CLOSE_GLYPH "\xfa"
#define SH_CLOSE_HOVER_BG 0xFF7E76EBu	/* soft red #EB767E, 0xFFBBGGRR */

/* Hover look of one chrome button. The widgets are rebuilt by
 * sh_rebuild_tabs(), which empties the pool. */
struct sh_hover {
	fbtk_widget_t *bg[2];	/* painted in the face colour */
	fbtk_widget_t *glyph;	/* carries the symbol, or NULL */
	const char *sym;
	colour bg_n, bg_h, fg_n, fg_h;
};

#define SH_HOVER_MAX (NSK_SPLIT_TABS_MAX + 4)
static struct sh_hover sh_hovers[SH_HOVER_MAX];
static int sh_nhovers;
static struct sh_hover *sh_hover;	/* the one lit now */

static void sh_hover_paint(struct sh_hover *hv, bool on)
{
	int i;

	for (i = 0; i < 2; i++)
		if (hv->bg[i] != NULL)
			fbtk_set_fill_colour(hv->bg[i], on ? hv->bg_h : hv->bg_n);
	if (hv->glyph != NULL)
		fbtk_set_fill_glyph(hv->glyph, NSK_KOSTEXT_FONT_SMALL_X2,
				    on ? hv->fg_h : hv->fg_n, 0, hv->sym);
	/* the face alone would paint over the maximise icon's parts */
	fbtk_request_redraw(sh_tabbar);
}

static void sh_hover_set(struct sh_hover *hv)
{
	if (hv == sh_hover)
		return;
	if (sh_hover != NULL)
		sh_hover_paint(sh_hover, false);
	sh_hover = hv;
	if (hv != NULL)
		sh_hover_paint(hv, true);
}

static int sh_hover_enter(fbtk_widget_t *w, fbtk_callback_info *cbi)
{
	UNUSED(w);
	kolibri_gui_set_pointer(0 /* GUI_POINTER_DEFAULT */);
	sh_hover_set(cbi->context);
	return 0;
}

static int sh_hover_leave(fbtk_widget_t *w, fbtk_callback_info *cbi)
{
	UNUSED(w);
	if (sh_hover == cbi->context)
		sh_hover_set(NULL);
	return 0;
}

static struct sh_hover *sh_hover_new(colour bg_n, colour bg_h,
				     colour fg_n, colour fg_h)
{
	struct sh_hover *hv;

	if (sh_nhovers >= SH_HOVER_MAX)
		return NULL;
	hv = &sh_hovers[sh_nhovers++];
	memset(hv, 0, sizeof(*hv));
	hv->bg_n = bg_n;
	hv->bg_h = bg_h;
	hv->fg_n = fg_n;
	hv->fg_h = fg_h;
	return hv;
}

/* Hover handlers on one widget of a button. */
static void sh_hover_attach(fbtk_widget_t *b, struct sh_hover *hv)
{
	if (hv == NULL)
		return;
	fbtk_set_handler(b, FBTK_CBT_POINTERENTER, sh_hover_enter, hv);
	fbtk_set_handler(b, FBTK_CBT_POINTERLEAVE, sh_hover_leave, hv);
}

static bool sh_window_active(void);

/* The kernel sends no mouse event once the pointer is outside the window,
 * so a button left through the window edge would stay lit: check here. */
static void sh_hover_check_outside(void)
{
	uint32_t pos;
	int x, y, w = 0, h = 0;

	if (sh_hover == NULL)
		return;
	__asm__ __volatile__ ("int $0x40" : "=a"(pos) : "a"(37), "b"(1));
	x = (int16_t)(pos >> 16);
	y = (int16_t)(pos & 0xFFFF);
	nsfb_get_geometry(sh_nsfb, &w, &h, NULL);
	if (x < 0 || y < 0 || x >= w || y >= h || !sh_window_active()) {
		sh_hover_set(NULL);
		fbtk_redraw(sh_root);
	}
}

/* Tabs, '+' and the window buttons: the kernel must not drag by them. */
static void sh_caption_holes(int tabs_end, int width)
{
	extern void kolibri_set_caption_holes(const short (*r)[4], int n);
	short r[2][4];
	int n = 0, bx = width - 3 * SPLIT_WINBTN_W;

	if (tabs_end > 0) {
		r[n][0] = 0; r[n][1] = 0;
		r[n][2] = tabs_end; r[n][3] = SPLIT_TABBAR_H;
		n++;
	}
	r[n][0] = bx; r[n][1] = 0;
	r[n][2] = width - bx; r[n][3] = SPLIT_TABBAR_H;
	n++;
	kolibri_set_caption_holes((const short (*)[4])r, n);
}

static void sh_quit(void);

static int sh_winclose_click(fbtk_widget_t *w, fbtk_callback_info *cbi)
{
	UNUSED(w);
	if (sh_is_click(cbi, NSFB_KEY_MOUSE_1))
		sh_quit();
	return 0;
}

static int sh_winmin_click(fbtk_widget_t *w, fbtk_callback_info *cbi)
{
	UNUSED(w);
	if (sh_is_click(cbi, NSFB_KEY_MOUSE_1))
		__asm__ __volatile__ ("int $0x40" : : "a"(18), "b"(10));
	return 0;
}

static int sh_winmax_click(fbtk_widget_t *w, fbtk_callback_info *cbi)
{
	UNUSED(w);
	if (sh_is_click(cbi, NSFB_KEY_MOUSE_1))
		sh_toggle_max();
	return 0;
}

/* One piece of a window button: clicks and hover on it count as the
 * button's. */
static fbtk_widget_t *sh_winbtn_part(int x, int y, int w, int h, colour c,
				     fbtk_callback handler,
				     struct sh_hover *hv)
{
	fbtk_widget_t *b = fbtk_create_fill(sh_tabbar, x, y, w, h, c);

	fbtk_set_handler(b, FBTK_CBT_CLICK, handler, NULL);
	fbtk_set_handler(b, FBTK_CBT_POINTERENTER, sh_ptr_default, NULL);
	sh_hover_attach(b, hv);
	sh_tab_widgets[sh_tab_nwidgets++] = b;
	return b;
}

static struct sh_hover *sh_add_winbtn(int x, const char *glyph,
				      fbtk_callback handler, bool close)
{
	colour bg = sh_strip_bg();
	struct sh_hover *hv;
	fbtk_widget_t *b;

	hv = sh_hover_new(bg, close ? SH_CLOSE_HOVER_BG :
				  sh_mix(bg, nsk_col.work_text, 2),
			  nsk_col.work_text,
			  close ? 0xFFFFFFFFu : nsk_col.work_text);
	b = sh_winbtn_part(x + 2, 2, SPLIT_WINBTN_W - 4, SPLIT_TABBAR_H - 4,
			   bg, handler, hv);
	if (hv != NULL)
		hv->bg[0] = b;
	if (glyph != NULL) {
		fbtk_set_fill_glyph(b, NSK_KOSTEXT_FONT_SMALL_X2,
				    nsk_col.work_text, 0, glyph);
		fbtk_set_fill_glyph_ink(b, true);
		if (hv != NULL) {
			hv->glyph = b;
			hv->sym = glyph;
		}
	}
	return hv;
}

/* Window outline, caption row 2px thick, as the maximise icon draws it. */
static void sh_winbtn_frame(int x, int y, int w, int h,
			    fbtk_callback handler, struct sh_hover *hv)
{
	colour c = nsk_col.work_text;

	sh_winbtn_part(x, y, w, 2, c, handler, hv);
	sh_winbtn_part(x, y + h - 1, w, 1, c, handler, hv);
	sh_winbtn_part(x, y, 1, h, c, handler, hv);
	sh_winbtn_part(x + w - 1, y, 1, h, c, handler, hv);
}

/* Maximise: one window. Restore: two, the front one over the back. */
static void sh_add_maxbtn(int x)
{
	int ix = x + (SPLIT_WINBTN_W - 10) / 2;
	int iy = (SPLIT_TABBAR_H - 9) / 2;
	struct sh_hover *hv;
	fbtk_widget_t *cover;

	hv = sh_add_winbtn(x, NULL, sh_winmax_click, false);
	if (!sh_is_maxed()) {
		sh_winbtn_frame(ix, iy, 10, 9, sh_winmax_click, hv);
		return;
	}
	sh_winbtn_frame(ix + 2, iy - 1, 8, 7, sh_winmax_click, hv);
	cover = sh_winbtn_part(ix, iy + 2, 8, 7, sh_strip_bg(),
			       sh_winmax_click, hv);
	if (hv != NULL)
		hv->bg[1] = cover;
	sh_winbtn_frame(ix, iy + 2, 8, 7, sh_winmax_click, hv);
}

/* Dark row under the window frame, from x to the right end of
 * the strip -- the tabs carry their own. */
static void sh_strip_lit(int x)
{
	int w = fbtk_get_width(sh_tabbar) - x;

	if (w > 0)
		sh_tab_widgets[sh_tab_nwidgets++] =
			fbtk_create_fill(sh_tabbar, x, 1, w, 1, nsk_col.dark);
}

static void sh_layout_toolbar(void);

static void sh_rebuild_tabs(void)
{
	int i, n, tab_w, avail, xx, width;

	if (sh_tabbar == NULL)
		return;
	for (i = 0; i < sh_tab_nwidgets; i++)
		if (sh_tab_widgets[i] != NULL)
			fbtk_destroy_widget(sh_tab_widgets[i]);
	sh_tab_nwidgets = 0;
	sh_hover = NULL;
	sh_nhovers = 0;

	n = sh_tab_count;
	width = fbtk_get_width(sh_tabbar);
	sh_add_winbtn(width - SPLIT_WINBTN_W, SH_CLOSE_GLYPH,
		      sh_winclose_click, true);
	sh_add_maxbtn(width - 2 * SPLIT_WINBTN_W);
	sh_add_winbtn(width - 3 * SPLIT_WINBTN_W, "_", sh_winmin_click,
		      false);
	width -= 3 * SPLIT_WINBTN_W;
	if (n < 1) {
		sh_strip_lit(0);
		sh_caption_holes(0, fbtk_get_width(sh_tabbar));
		fbtk_request_redraw(sh_tabbar);
		return;
	}
	avail = width - SPLIT_NEWTAB_W;
	if (avail < n)
		avail = n;
	tab_w = avail / n;
	if (tab_w > SPLIT_TAB_MAXW)
		tab_w = SPLIT_TAB_MAXW;
	if (tab_w < SPLIT_TAB_MINW)
		tab_w = SPLIT_TAB_MINW;

	for (i = 0; i < n && sh_tab_nwidgets <= SH_TAB_WIDGETS_MAX - 9; i++) {
		const struct nsk_split_tab *t = &sh_tabs[i];
		bool active = (t->id == (sh_override_id != 0 ?
					 sh_override_id : sh_active_id));
		colour bg = active ? nsk_col.work : nsk_col.dark;
		colour lit = active ? nsk_col.light : nsk_col.work;
		void *ctx = (void *) (intptr_t) t->id;
		fbtk_widget_t *body, *closeb;
		char label[NSK_SPLIT_TITLE_MAX + 4];
		int cbx, cby, gap_w;

		snprintf(label, sizeof(label), "%s%s",
			 t->loading ? "* " : "",
			 t->title[0] != '\0' ? t->title : "New tab");
		xx = i * tab_w;
		/* repaint the toolbar only when the gap moved: this runs on
		 * every title/loading change. The last tab owns its right
		 * border column, so the rule stays under it. */
		gap_w = tab_w - (i == n - 1 ? 2 : 1);
		if (active && sh_tb_lit_left != NULL &&
		    sh_tb_lit_left_y != (i == 0 ? 0 : 1)) {
			sh_tb_lit_left_y = (i == 0 ? 0 : 1);
			sh_layout_toolbar();
			fbtk_request_redraw(sh_toolbar);
		}
		if (active && sh_tab_gap != NULL &&
		    (fbtk_set_pos_and_size(sh_tab_gap, xx + 1, 0, gap_w, 1) |
		     fbtk_set_pos_and_size(sh_tab_lit, xx + 1, 1, gap_w, 1)))
			fbtk_request_redraw(sh_toolbar);
		sh_tab_widgets[sh_tab_nwidgets++] =
			fbtk_create_fill(sh_tabbar, xx, 0, 1, SPLIT_TABBAR_H,
					 nsk_col.line);
		body = fbtk_create_text(sh_tabbar, xx + 1, 0,
					tab_w - 1 - SPLIT_TAB_CLOSE_W,
					SPLIT_TABBAR_H, bg, nsk_col.work_text,
					false);
		fbtk_set_text_offset_y(body, 1);
		fbtk_set_text_font_pt_adjust(body, SPLIT_TAB_FONT_SMALLER);
		fbtk_set_text_center(body, true);
		fbtk_set_text(body, label);
		fbtk_set_handler(body, FBTK_CBT_CLICK, sh_tab_click, ctx);
		fbtk_set_handler(body, FBTK_CBT_POINTERENTER, sh_ptr_default,
				 NULL);
		sh_tab_widgets[sh_tab_nwidgets++] = body;
		sh_tab_widgets[sh_tab_nwidgets++] =
			fbtk_create_fill(sh_tabbar, xx + tab_w - SPLIT_TAB_CLOSE_W,
					 0, SPLIT_TAB_CLOSE_W, SPLIT_TABBAR_H,
					 bg);
		cbx = xx + tab_w - SPLIT_TAB_CLOSE_BOX - SPLIT_TAB_CLOSE_GAP;
		/* centred under the 2px frame + lit row, level with the '+' */
		cby = (SPLIT_TABBAR_H - SPLIT_TAB_CLOSE_BOX) / 2 + 1;
		closeb = fbtk_create_fill(sh_tabbar, cbx, cby,
					  SPLIT_TAB_CLOSE_BOX,
					  SPLIT_TAB_CLOSE_BOX, bg);
		fbtk_set_fill_glyph(closeb, NSK_KOSTEXT_FONT_SMALL_X2,
				    nsk_col.line, 0, SH_CLOSE_GLYPH);
		fbtk_set_fill_glyph_ink(closeb, true);
		fbtk_set_fill_glyph_offset(closeb, 0, 0);
		fbtk_set_handler(closeb, FBTK_CBT_CLICK, sh_tab_close_click,
				 ctx);
		fbtk_set_handler(closeb, FBTK_CBT_POINTERENTER, sh_ptr_default,
				 NULL);
		{
			struct sh_hover *hv = sh_hover_new(bg, nsk_col.light,
				nsk_col.line, nsk_col.line);

			if (hv != NULL) {
				hv->bg[0] = closeb;
				hv->glyph = closeb;
				hv->sym = SH_CLOSE_GLYPH;
			}
			sh_hover_attach(closeb, hv);
		}
		sh_tab_widgets[sh_tab_nwidgets++] = closeb;
		/* lit top and left edges, under the window's 1px frame */
		sh_tab_widgets[sh_tab_nwidgets++] =
			fbtk_create_fill(sh_tabbar, xx + 1, 1, tab_w - 1, 1,
					 lit);
		sh_tab_widgets[sh_tab_nwidgets++] =
			fbtk_create_fill(sh_tabbar, xx + 1, 2, 1,
					 SPLIT_TABBAR_H - 2, lit);
		if (i == n - 1)
			sh_tab_widgets[sh_tab_nwidgets++] =
				fbtk_create_fill(sh_tabbar, xx + tab_w - 1, 0,
						 1, SPLIT_TABBAR_H,
						 nsk_col.line);
	}
	xx = n * tab_w;
	sh_strip_lit(xx);
	if (xx + SPLIT_NEWTAB_W <= width &&
	    sh_tab_nwidgets < SH_TAB_WIDGETS_MAX) {
		fbtk_widget_t *plus;

		/* 2px of air on the left, above (lit row + 1, under the
		 * frame) and below */
		plus = fbtk_create_fill(sh_tabbar, xx + 2, 3,
					SPLIT_NEWTAB_W - 5, SPLIT_TABBAR_H - 5,
					FB_BUTTON_COLOUR);
		fbtk_set_fill_glyph(plus, NSK_KOSTEXT_FONT_LARGE,
				    FB_BUTTON_TEXT, 0, "+");
		fbtk_set_fill_glyph_offset(plus, -1, 0);
		fbtk_set_handler(plus, FBTK_CBT_CLICK, sh_newtab_click, NULL);
		fbtk_set_handler(plus, FBTK_CBT_POINTERENTER, sh_ptr_default,
				 NULL);
		sh_tab_widgets[sh_tab_nwidgets++] = plus;
		xx += SPLIT_NEWTAB_W;
	}
	sh_caption_holes(xx, fbtk_get_width(sh_tabbar));
	fbtk_request_redraw(sh_tabbar);
}

/* Place the toolbar's widgets for the current width. */
static void sh_layout_toolbar(void)
{
	int w = fbtk_get_width(sh_toolbar);
	int h = fbtk_get_height(sh_toolbar);
	int pad = SPLIT_TOOLBAR_PAD;
	int x = pad, xr = w - pad;
	/* buttons and the address bar centred; the bar has 2px more air
	 * above and below than the buttons */
	int bh = h - 2 * pad - 2, by = (h - bh) / 2;
	int uh = bh - 2, uy = (h - uh) / 2;

	fbtk_set_pos_and_size(sh_tb_lit_left, 1, sh_tb_lit_left_y, 1,
			      h - 1 - sh_tb_lit_left_y);
	fbtk_set_pos_and_size(sh_tb_rule_bottom, 0, h - 1, 0, 1);

	fbtk_set_pos_and_size(sh_back, x, by, left_arrow.width, bh);
	x += left_arrow.width + pad;
	fbtk_set_pos_and_size(sh_fwd, x, by, right_arrow.width, bh);
	x += right_arrow.width + pad;
	fbtk_set_pos_and_size(sh_reload, x, by, reload.width, bh);
	x += reload.width + pad;

	xr -= NSK_HAMBURGER_W;
	fbtk_set_pos_and_size(sh_burger, xr, by, NSK_HAMBURGER_W, bh);
	xr -= pad + dl.width;
	fbtk_set_pos_and_size(sh_dl, xr, by, dl.width, bh);
	xr -= pad + js.width;
	fbtk_set_pos_and_size(sh_js, xr, by, js.width, bh);
	xr -= pad;

	if (xr - x < 40)
		xr = x + 40;
	fbtk_set_pos_and_size(sh_url, x, uy, xr - x, uh);
}

static void sh_build_chrome(void)
{
	int w, h;

	nsfb_get_geometry(sh_nsfb, &w, &h, NULL);

	sh_root = fbtk_init(sh_nsfb);
	if (sh_root == NULL)
		return;
	fbtk_set_pos_and_size(sh_root, 0, 0, w, sh_chrome_h);

	sh_tabbar = fbtk_create_window(sh_root, 0, 0, 0, SPLIT_TABBAR_H,
				       sh_strip_bg());
	fbtk_set_mapping(sh_tabbar, true);
	fbtk_set_handler(sh_tabbar, FBTK_CBT_POINTERENTER, sh_ptr_default,
			 NULL);

	sh_toolbar = fbtk_create_window(sh_root, 0, SPLIT_TABBAR_H, 0,
					sh_chrome_h - SPLIT_TABBAR_H,
					FB_FRAME_COLOUR);
	fbtk_set_mapping(sh_toolbar, true);
	sh_tb_rule_top = fbtk_create_fill(sh_toolbar, 0, 0, 0, 1, nsk_col.line);
	sh_tb_rule_bottom = fbtk_create_fill(sh_toolbar, 0,
					     sh_chrome_h - SPLIT_TABBAR_H - 1,
					     0, 1, nsk_col.line);
	/* placed by sh_rebuild_tabs(); 1px until then (0 = full width) */
	/* lit top and left edges inside the rule and the window frame;
	 * under the active tab sh_tab_lit, created after, covers the top */
	sh_tb_lit_top = fbtk_create_fill(sh_toolbar, 0, 1, 0, 1, nsk_col.light);
	sh_tab_gap = fbtk_create_fill(sh_toolbar, 0, 0, 1, 1, nsk_col.work);
	sh_tab_lit = fbtk_create_fill(sh_toolbar, 0, 1, 1, 1, nsk_col.work);
	/* over the gap: continues the active first tab's left edge */
	sh_tb_lit_left = fbtk_create_fill(sh_toolbar, 1, 1, 1, 1,
					  nsk_col.light);

	sh_back = fbtk_create_button(sh_toolbar, 0, 0, 1, 1, FB_FRAME_COLOUR,
				     &left_arrow_g, sh_back_click, NULL);
	sh_fwd = fbtk_create_button(sh_toolbar, 0, 0, 1, 1, FB_FRAME_COLOUR,
				    &right_arrow_g, sh_fwd_click, NULL);
	sh_reload = fbtk_create_button(sh_toolbar, 0, 0, 1, 1, FB_FRAME_COLOUR,
				       &reload, sh_reload_click, NULL);
	sh_js = fbtk_create_button(sh_toolbar, 0, 0, 1, 1, FB_FRAME_COLOUR,
				   nsk_split->js_enabled ? &js : &js_g,
				   sh_js_click, NULL);
	sh_dl = fbtk_create_button(sh_toolbar, 0, 0, 1, 1, FB_FRAME_COLOUR,
				   &dl, sh_dl_click, NULL);
	sh_burger = nsk_hamburger_create(sh_toolbar, 0, 0, NSK_HAMBURGER_W, 1,
					 sh_burger_click, NULL);
	sh_url = fbtk_create_writable_text(sh_toolbar, 0, 0, 40, 1,
					   FB_FIELD_COLOUR, FB_FIELD_TEXT,
					   true, sh_url_enter, NULL);
	fbtk_set_text_font_pt_adjust(sh_url, SPLIT_URL_FONT_SMALLER);
	fbtk_set_text_escape(sh_url, sh_url_escape);

	sh_layout_toolbar();
	fbtk_set_focus(sh_root);
	sh_tabs_gen_seen = 0;	/* force a strip build */
	fbtk_request_redraw(sh_root);
}

static void sh_relayout_chrome(void)
{
	int w, h;

	if (sh_root == NULL)
		return;
	nsfb_get_geometry(sh_nsfb, &w, &h, NULL);
	fbtk_set_pos_and_size(sh_root, 0, 0, w, sh_chrome_h);
	fbtk_set_pos_and_size(sh_tabbar, 0, 0, 0, SPLIT_TABBAR_H);
	fbtk_set_pos_and_size(sh_toolbar, 0, SPLIT_TABBAR_H, 0,
			      sh_chrome_h - SPLIT_TABBAR_H);
	sh_layout_toolbar();
	sh_rebuild_tabs();
	fbtk_request_redraw(sh_root);
}

static bool sh_url_has_focus(void)
{
	return sh_root != NULL && sh_url != NULL &&
	       fbtk_get_focus(sh_root) == sh_url;
}

static bool sh_is_closing(int id)
{
	int i;

	for (i = 0; i < sh_closing_n; i++)
		if (sh_closing[i].id == id)
			return true;
	return false;
}

/* sh_tabs = the worker's list minus the tabs closed here. */
static void sh_filter_tabs(void)
{
	int i;

	sh_tab_count = 0;
	for (i = 0; i < sh_wtab_count; i++)
		if (!sh_is_closing(sh_wtabs[i].id))
			sh_tabs[sh_tab_count++] = sh_wtabs[i];
}

/* Forget the closes the worker has carried out, or has refused (it keeps
 * the last tab; a page may have closed the other one meanwhile). True when
 * one went, so the strip is due a rebuild. */
static bool sh_closing_update(void)
{
	struct nsk_split_hdr *h = nsk_split;
	bool changed = false;
	int i = 0, j;

	while (i < sh_closing_n) {
		bool present = false, drop;

		for (j = 0; j < sh_wtab_count; j++)
			if (sh_wtabs[j].id == sh_closing[i].id)
				present = true;
		drop = !present;
		if (!drop && !sh_closing[i].taken &&
		    (int32_t) (h->cmd_tail - sh_closing[i].seq) >= 0) {
			sh_closing[i].taken = true;
			sh_closing[i].turns = h->worker_turns;
		} else if (!drop && sh_closing[i].taken &&
			   h->worker_turns - sh_closing[i].turns >= 2) {
			drop = true;
		}
		if (drop) {
			sh_closing[i] = sh_closing[--sh_closing_n];
			changed = true;
		} else {
			i++;
		}
	}
	return changed;
}

/* The worker published new tab state: take it, and reflect it. */
static void sh_sync_tabs(void)
{
	struct nsk_split_hdr *h = nsk_split;
	uint32_t gen = h->tabs_gen;
	static int32_t js_seen = -1;
	bool fresh;
	int i;

	/* Toggling JS leaves the tabs alone, so it never bumps tabs_gen:
	 * check it before the early return or the icon would only catch up
	 * on the next unrelated tab change. */
	if (h->js_enabled != js_seen) {
		js_seen = h->js_enabled;
		if (sh_root != NULL)
			sh_reflect();
	}

	fresh = (gen != sh_tabs_gen_seen);
	if (fresh) {
		sh_tabs_gen_seen = gen;

		sh_wtab_count = h->tab_count;
		if (sh_wtab_count > NSK_SPLIT_TABS_MAX)
			sh_wtab_count = NSK_SPLIT_TABS_MAX;
		memcpy(sh_wtabs, h->tabs,
		       (size_t) sh_wtab_count * sizeof(sh_wtabs[0]));
		sh_active_id = h->active_id;
	}
	/* Every turn, not only on a new list: a refused close shows up as
	 * nothing changing at all. */
	if (sh_closing_update())
		fresh = true;
	if (!fresh)
		return;
	sh_filter_tabs();

	if (h->chrome_h > SPLIT_TABBAR_H && h->chrome_h != sh_chrome_h) {
		sh_chrome_h = h->chrome_h;
		if (sh_root == NULL)
			sh_build_chrome();
		else
			sh_relayout_chrome();
	}
	if (sh_root == NULL)
		return;

	/* The worker caught up with the tab we picked, or the tab went
	 * away: its choice counts again. */
	if (sh_override_id != 0) {
		bool still = false;

		for (i = 0; i < sh_tab_count; i++)
			if (sh_tabs[i].id == sh_override_id)
				still = true;
		if (!still || h->active_id == sh_override_id)
			sh_override_id = 0;
	}

	/* The worker's choice of tab is the one that counts once it has
	 * come round; show its frame if we were showing another. */
	if (sh_override_id == 0 && h->active_slot >= 0 &&
	    h->active_slot != sh_shown_slot) {
		sh_shown_slot = h->active_slot;
		sh_drop_scroll();
		sh_blit_slot_all();
	}

	sh_reflect();
}

/* Whose address the bar holds, and the text we last put there -- anything
 * else in it is the user's typing. */
static int sh_url_owner;
static char sh_url_shown[NSK_SPLIT_URL_MAX];

/* Put tab t's address in the bar.
 *
 * There is one bar for all the tabs, and it used to be left alone whenever
 * it had focus, so that a reflect would not wipe what the user was typing.
 * But [+] focuses it (FOCUS_URL) before the new tab reaches us: the bar got
 * focus holding the OLD tab's address, and the new tab's own never went in
 * -- a fresh tab showed the previous tab's URL, and so did any switch made
 * while the bar was focused. Typing belongs to the tab it was typed on, so
 * a change of tab always rewrites the bar; within one tab, only text the
 * user has not touched is replaced. */
static void sh_url_show(const struct nsk_split_tab *t)
{
	const char *cur = fbtk_get_text(sh_url);
	bool focused = sh_url_has_focus();
	bool edited;

	if (cur == NULL)
		cur = "";
	edited = focused && strcmp(cur, sh_url_shown) != 0;

	if (t->id == sh_url_owner) {
		if (edited)
			return;		/* the user is typing: theirs */
		strncpy(sh_url_shown, t->url, sizeof(sh_url_shown) - 1);
		if (strcmp(cur, t->url) == 0)
			return;
		fbtk_set_text(sh_url, t->url);
		/* Untouched and focused (a new tab's home page reporting its
		 * address late): keep it selected, ready to be typed over. */
		if (focused)
			fbtk_writable_text_focus(sh_url);
		return;
	}

	sh_url_owner = t->id;
	strncpy(sh_url_shown, t->url, sizeof(sh_url_shown) - 1);
	fbtk_set_text(sh_url, t->url);
	if (focused) {
		if (edited)
			sh_url_unfocus();	/* typed for the tab we left */
		else
			fbtk_writable_text_focus(sh_url);
	}
}

/* Put the effective active tab's state on the strip and the toolbar. */
static void sh_reflect(void)
{
	const struct nsk_split_tab *act = NULL;
	int want = (sh_override_id != 0) ? sh_override_id : sh_active_id;
	int i;

	if (sh_root == NULL)
		return;
	for (i = 0; i < sh_tab_count; i++)
		if (sh_tabs[i].id == want)
			act = &sh_tabs[i];

	sh_rebuild_tabs();
	fbtk_set_bitmap(sh_js, nsk_split->js_enabled ? &js : &js_g);
	if (act != NULL) {
		fbtk_set_bitmap(sh_back, act->back_ok ? &left_arrow :
						       &left_arrow_g);
		fbtk_set_bitmap(sh_fwd, act->fwd_ok ? &right_arrow :
						     &right_arrow_g);
		fbtk_set_bitmap(sh_reload, act->loading ? &stop_image : &reload);
		sh_url_show(act);
	}
}

static void sh_drain(void)
{
	struct nsk_split_hdr *h = nsk_split;
	struct nsk_split_out_msg m;
	int n = 0;

	if (h->out_head == h->out_tail && h->out_overflow == 0 &&
	    !sh_blit_all_pending)
		return;
	if (!sh_frame_take())
		return;

	/* The worker has painted with every scroll we asked for: what it
	 * sends now is at the position we show. */
	if (h->scroll_ack == h->scroll_seq)
		sh_pending_scroll = 0;

	kolibri_updates_begin();
	if (sh_blit_all_pending) {
		sh_blit_all_pending = false;
		sh_blit_box(0, 0, h->frame_w, h->frame_h);
	}
	if (h->out_overflow) {
		h->out_overflow = 0;
		barrier();
		/* Drop the damage queued: the whole frame goes anyway.
		 * Everything else still means what it says. */
		while (out_pop(h, &m)) {
			if ((m.type & 0xff) == NSK_SPLIT_MSG_CURSOR) {
				sh_page_ptr = m.a;
				if (!sh_ptr_in_chrome && !sh_edge)
					kolibri_gui_set_pointer(m.a);
			}
			else if ((m.type & 0xff) == NSK_SPLIT_MSG_FOCUS_URL &&
				 sh_url != NULL)
				fbtk_writable_text_focus(sh_url);
		}
		sh_blit_box(0, 0, h->frame_w, h->frame_h);
	}
	while (out_pop(h, &m)) {
		switch (m.type & 0xff) {
		case NSK_SPLIT_MSG_DAMAGE:
			if ((m.type >> 8) == sh_shown_slot) {
				sh_blit_box(m.a, m.b, m.c, m.d);
				n++;
			}
			break;
		case NSK_SPLIT_MSG_CURSOR:
			sh_page_ptr = m.a;
			if (!sh_ptr_in_chrome && !sh_edge)
				kolibri_gui_set_pointer(m.a);
			break;
		case NSK_SPLIT_MSG_FOCUS_URL:
			if (sh_url != NULL)
				fbtk_writable_text_focus(sh_url);
			break;
		case NSK_SPLIT_MSG_TABS:
			break;	/* picked up by sh_sync_tabs() */
		default:
			break;
		}
		/* A frame's worth at a time; the rest waits for the next
		 * turn so input keeps flowing between them. */
		if (n >= 256)
			break;
	}
	sh_frame_give();
	kolibri_updates_end(sh_nsfb);
}

static void sh_quit(void)
{
	nsfb_event_t ev;
	int i;

	if (!sh_worker_dead && sh_worker_alive()) {
		ev.type = NSFB_EVENT_CONTROL;
		ev.value.controlcode = NSFB_CONTROL_QUIT;
		sh_send(&ev);
		/* Cookies, localStorage and the caches are flushed on the
		 * way out; give that a few seconds before pulling the plug. */
		for (i = 0; i < 300; i++) {
			if (!sh_worker_alive())
				break;
			sys_sleep_cs(1);
		}
		if (sh_worker_alive())
			sys_kill_pid(sh_worker_pid);
	}
	sys_board("NS SPLIT: shell exit\n");
	__asm__ __volatile__ ("int $0x40" : : "a"(-1));
}

/* Is a point on the border the kernel resizes a Y=0 window by: left, right
 * and bottom, below the 21 px caption? */
static bool sh_edge_at(int x, int y)
{
	int w, h;

	nsfb_get_geometry(sh_nsfb, &w, &h, NULL);
	return y >= SPLIT_TABBAR_H &&
	       (x < SPLIT_EDGE || x >= w - SPLIT_EDGE || y >= h - SPLIT_EDGE);
}

/* Is our window the active one? (fn 18.7 = slot of the active window) */
static bool sh_window_active(void)
{
	static uint32_t own;
	uint32_t act;

	if (own == 0)
		own = sys_slot_of_pid(sys_self_pid());
	__asm__ __volatile__ ("int $0x40" : "=a"(act)
			      : "a"(18), "b"(7) : "memory");
	return act == own;
}

/* The kernel's arrow on the border: the page's shape back once off it. */
static void sh_edge_pointer(void)
{
	bool e = sh_edge_at(sh_ptr_x, sh_ptr_y);

	if (!e && sh_edge)
		kolibri_gui_set_pointer(sh_ptr_in_chrome ?
					GUI_POINTER_DEFAULT : sh_page_ptr);
	sh_edge = e;
}

/* The surface re-reads the system palette on every redraw event (a skin
 * change repaints every window): recolour the chrome, each widget by the
 * role it was created with, and tell the page process, whose status bar
 * and scrollbars use the palette too. The tab strip is rebuilt anyway. */
static void sh_check_syscolours(void)
{
	extern int kolibri_syscolours_changed;
	struct nsk_syscolours old;

	if (!kolibri_syscolours_changed)
		return;
	kolibri_syscolours_changed = 0;
	if (!nsk_syscolours_refresh(&old) || sh_root == NULL)
		return;

	fbtk_set_bg(sh_tabbar, sh_strip_bg());
	fbtk_set_bg(sh_toolbar, FB_FRAME_COLOUR);
	fbtk_set_bg(sh_tb_rule_top, nsk_col.line);
	fbtk_set_bg(sh_tb_rule_bottom, nsk_col.line);
	fbtk_set_bg(sh_tb_lit_top, nsk_col.light);
	fbtk_set_bg(sh_tb_lit_left, nsk_col.light);
	fbtk_set_bg(sh_tab_gap, nsk_col.work);
	fbtk_set_bg(sh_tab_lit, nsk_col.work);
	fbtk_set_bg(sh_back, FB_FRAME_COLOUR);
	fbtk_set_bg(sh_fwd, FB_FRAME_COLOUR);
	fbtk_set_bg(sh_reload, FB_FRAME_COLOUR);
	fbtk_set_bg(sh_js, FB_FRAME_COLOUR);
	fbtk_set_bg(sh_dl, FB_FRAME_COLOUR);
	fbtk_set_bg(sh_url, FB_FIELD_COLOUR);
	fbtk_set_fg(sh_url, FB_FIELD_TEXT);
	sh_rebuild_tabs();
	fbtk_request_redraw(sh_root);
	sh_cmd(NSK_SPLIT_CMD_SYSCOLORS, 0);
}

/* Pointer moves: fbtk tracks them for the chrome; the worker gets those
 * over the page, plus one at the chrome's edge when the pointer leaves
 * the page so its hover state ends. */
static void sh_pointer_moved(nsfb_event_t *ev)
{
	bool in_chrome = (sh_root != NULL && sh_ptr_y < sh_chrome_h);

	if (sh_root != NULL)
		fbtk_warp_pointer(sh_root, sh_ptr_x, sh_ptr_y, false);
	if (!in_chrome) {
		sh_send(ev);
	} else if (!sh_ptr_in_chrome) {
		nsfb_event_t edge = *ev;

		edge.value.vector.y = sh_chrome_h;
		sh_send(&edge);
		kolibri_gui_set_pointer(0 /* GUI_POINTER_DEFAULT */);
	}
	sh_ptr_in_chrome = in_chrome;
}

int nsk_split_shell_main(const char *exe_path, const char *params,
			 int win_x, int win_y, int client_w, int client_h)
{
	struct nsk_split_hdr *h;
	struct nsk_screen scr;
	uint32_t size, err = 0;
	int max_w, max_h;
	uint32_t last_check_cs = 0;

	if (exe_path == NULL || exe_path[0] != '/')
		return -1;
	sh_exe = exe_path;

	nsk_screen_metrics(&scr);
	max_w = scr.width;
	max_h = scr.height;
	if (max_w < client_w)
		max_w = client_w;
	if (max_h < client_h)
		max_h = client_h;
	if (max_w < 640)
		max_w = 640;
	if (max_h < 480)
		max_h = 480;

	size = (uint32_t) sizeof(struct nsk_split_hdr);
	size = (size + 4095u) & ~4095u;
	{
		uint32_t frame_off = size;
		uint32_t slot_bytes = (uint32_t) max_w * (uint32_t) max_h * 4u;

		size += slot_bytes * NSK_SPLIT_SLOTS;
		snprintf(nsk_split_name, sizeof(nsk_split_name), "NSK%08X",
			 sys_self_pid());
		h = sys_shm_open(nsk_split_name, SHM_CREATE | SHM_WRITE, size,
				 &err);
		if (h == NULL || err != 0) {
			char b[96];

			snprintf(b, sizeof(b),
				 "NS SPLIT: shm create failed err=%u size=%u\n",
				 err, size);
			sys_board(b);
			return -1;
		}
		memset(h, 0, sizeof(*h));
		h->magic = NSK_SPLIT_MAGIC;
		h->version = NSK_SPLIT_VERSION;
		h->size = size;
		h->max_w = max_w;
		h->max_h = max_h;
		h->stride = max_w * 4;
		h->frame_off = frame_off;
		h->slot_bytes = slot_bytes;
		h->client_w = client_w;
		h->client_h = client_h;
		h->shell_pid = sys_self_pid();
		/* Until the worker's first turn the toolbar shows JS as
		 * the options have it, not greyed out. */
		h->js_enabled = nsoption_bool(enable_js) ? 1 : 0;
		/* White until the first paint arrives, like the window. */
		memset((uint8_t *) h + frame_off, 0xFF,
		       (size_t) slot_bytes * NSK_SPLIT_SLOTS);
	}
	nsk_split = h;
	nsk_split_role = NSK_SPLIT_SHELL;

	/* The worker first, so a failure to launch leaves no window
	 * behind. It waits for nothing: the header is complete. */
	if (!sh_spawn(params)) {
		nsk_split = NULL;
		nsk_split_role = NSK_SPLIT_SINGLE;
		__asm__ __volatile__ ("int $0x40" : : "a"(68), "b"(23),
				      "c"(nsk_split_name) : "memory");
		return -1;
	}

	kolibri_win_x = win_x;
	kolibri_win_y = win_y;
	sh_nsfb = framebuffer_initialise("kolibri", client_w, client_h, 32);
	if (sh_nsfb == NULL) {
		sys_board("NS SPLIT: window surface failed\n");
		sys_kill_pid(sh_worker_pid);
		__asm__ __volatile__ ("int $0x40" : : "a"(-1));
	}
	if (fb_font_init() == false) {
		sys_board("NS SPLIT: fonts failed\n");
		sys_kill_pid(sh_worker_pid);
		__asm__ __volatile__ ("int $0x40" : : "a"(-1));
	}
	/* The chrome now, not when the worker first publishes: that is
	 * after netsurf_init, the fonts, the cookies and the first
	 * navigation -- seconds from a flash drive, with an all-white
	 * window meanwhile. Same height as gui.c builds; if the worker's
	 * differs, sh_sync_tabs() relays it out. The strip stays empty
	 * until the worker's tab list arrives. */
	sh_chrome_h = SPLIT_TABBAR_H + nsoption_int(fb_toolbar_size) +
		      SPLIT_TOOLBAR_EXTRA;
	sh_build_chrome();
	if (sh_root != NULL)
		fbtk_redraw(sh_root);

	kolibri_set_wanted_events(KEV_REDRAW | KEV_KEY | KEV_BUTTON |
				  KEV_MOUSE | KEV_IPC |
				  KEV_INACTIVE_NO_CURSOR |
				  KEV_INACTIVE_NO_MOUSE);
	sys_ipc_setup();
	sys_board("NS SPLIT: shell loop\n");

	for (;;) {
		nsfb_event_t ev;
		uint32_t now;

		ev.type = NSFB_EVENT_NONE;
		{
			int wait = sh_worker_dead ? 200 : 500;
			bool got;

			/* hover lit: look for the pointer leaving soon */
			if (sh_hover != NULL)
				wait = 100;

			/* Damage left over from a capped drain, or a
			 * doorbell that could not be delivered: no waiting.
			 * The fence orders the drain's out_tail store before
			 * this read of out_head (w_ring_after_push()). */
			__sync_synchronize();
			if (!sh_worker_dead &&
			    (h->out_head != h->out_tail || h->out_overflow ||
			     sh_blit_all_pending))
				wait = sh_frame_waiting ? 10 : 0;
			if (!sh_worker_dead && h->tabs_gen != sh_tabs_gen_seen)
				wait = 0;
			got = nsfb_event(sh_nsfb, &ev, wait);
			sh_check_syscolours();
			sh_hover_check_outside();

			/* Whatever woke us, a doorbell may be sitting in the
			 * IPC buffer; empty it so it cannot fill up. */
			sys_ipc_reset();
			if (!got)
				ev.type = NSFB_EVENT_NONE;
		}
		if (ev.type != NSFB_EVENT_NONE) {
			switch (ev.type) {
			case NSFB_EVENT_CONTROL:
				if (ev.value.controlcode == NSFB_CONTROL_QUIT)
					sh_quit();
				break;

			case NSFB_EVENT_RESIZE: {
				int w = ev.value.resize.w;
				int hh = ev.value.resize.h;

				if (w > h->max_w)
					w = h->max_w;
				if (hh > h->max_h)
					hh = h->max_h;
				if (w < 300)
					w = 300;
				if (hh < 200)
					hh = 200;
				framebuffer_resize(sh_nsfb, w, hh, 32);
				h->client_w = w;
				h->client_h = hh;
				ev.value.resize.w = w;
				ev.value.resize.h = hh;
				sh_send(&ev);
				sh_relayout_chrome();
				break;
			}

			case NSFB_EVENT_MOVE_ABSOLUTE:
				sh_ptr_x = ev.value.vector.x;
				sh_ptr_y = ev.value.vector.y;
				sh_pointer_moved(&ev);
				sh_edge_pointer();
				break;

			case NSFB_EVENT_KEY_DOWN:
			case NSFB_EVENT_KEY_UP: {
				bool mouse = ev.value.keycode >= NSFB_KEY_MOUSE_1 &&
					     ev.value.keycode <= NSFB_KEY_MOUSE_5;
				bool wheel = ev.value.keycode == NSFB_KEY_MOUSE_4 ||
					     ev.value.keycode == NSFB_KEY_MOUSE_5;

				/* The shell has no browser widget, so the
				 * global input handler that normally tracks
				 * Ctrl/Shift is never registered here. The
				 * address bar reads that state back and would
				 * otherwise see no modifier ever held. */
				if (!mouse) {
					nsk_key_modifier_note(ev.value.keycode,
						ev.type == NSFB_EVENT_KEY_DOWN);
				}

				/* The kernel resizes the window by its border
				 * (fn 0 Y=0): that press is not the page's. */
				if (ev.value.keycode == NSFB_KEY_MOUSE_1 &&
				    ev.type == NSFB_EVENT_KEY_DOWN) {
					unsigned pos;

					/* where the pointer is now, not at the
					 * last move we were told about */
					__asm__ __volatile__ ("int $0x40"
						: "=a"(pos) : "a"(37), "b"(1));
					sh_edge_press =
						sh_edge_at((short)(pos >> 16),
							   (short)(pos & 0xffff)) &&
						!sh_kernel_maxed();
					if (sh_edge_press)
						break;
				} else if (ev.value.keycode == NSFB_KEY_MOUSE_1 &&
					   sh_edge_press) {
					sh_edge_press = false;
					break;
				}

				if (sh_worker_dead) {
					if (ev.type == NSFB_EVENT_KEY_DOWN &&
					    (ev.value.keycode == NSFB_KEY_RETURN ||
					     ev.value.keycode == NSFB_KEY_MOUSE_1)) {
						sh_notice("Restarting the page process...",
							  "");
						if (!sh_spawn(h->last_url))
							sh_notice("Restart failed.",
								  "Close the window and start NetSurf again.");
					}
					break;
				}

				/* Mouse over the chrome: the chrome's -- except
				 * the release of a press the page got. */
				if (mouse && !wheel && sh_root != NULL &&
				    sh_ptr_y < sh_chrome_h) {
					uint32_t bit = 1u << (ev.value.keycode -
							      NSFB_KEY_MOUSE_1);

					if (ev.type == NSFB_EVENT_KEY_UP &&
					    (sh_page_buttons & bit)) {
						sh_page_buttons &= ~bit;
						sh_send(&ev);
						break;
					}
					fbtk_click(sh_root, &ev);
					break;
				}
				if (mouse && !wheel) {
					uint32_t bit = 1u << (ev.value.keycode -
							      NSFB_KEY_MOUSE_1);

					if (ev.type == NSFB_EVENT_KEY_DOWN)
						sh_page_buttons |= bit;
					else
						sh_page_buttons &= ~bit;
				}
				if (mouse && wheel && sh_root != NULL &&
				    sh_ptr_y < sh_chrome_h)
					break;

				/* A press on the page takes the keys back
				 * from the address bar. */
				if (mouse && !wheel &&
				    ev.type == NSFB_EVENT_KEY_DOWN &&
				    sh_url_has_focus()) {
					sh_url_unfocus();
					sh_reflect();
				}

				/* Keys while the address bar is being
				 * edited belong to it. */
				if (!mouse && sh_url_has_focus()) {
					int kc = ev.value.keycode;

					if (sh_window_key(kc)) {
						sh_send(&ev);
						break;
					}
					fbtk_input(sh_root, &ev);
					/* The worker tracks Ctrl/Shift for its
					 * shortcuts too. */
					if (kc == NSFB_KEY_LCTRL ||
					    kc == NSFB_KEY_RCTRL ||
					    kc == NSFB_KEY_LSHIFT ||
					    kc == NSFB_KEY_RSHIFT)
						sh_send(&ev);
					break;
				}

				if (ev.type == NSFB_EVENT_KEY_DOWN) {
					/* The wheel over a page the worker
					 * is not scrolling right now: scroll
					 * it here, and hand the worker the
					 * distance instead of the event.
					 * Once we are shifting, keep the
					 * wheel on this path until the
					 * worker has caught up. */
					if (wheel &&
					    sh_in_view(sh_ptr_x, sh_ptr_y) &&
					    (sh_worker_busy_for(15) ||
					     h->scroll_ack != h->scroll_seq)) {
						sh_scroll_view(
							ev.value.keycode == NSFB_KEY_MOUSE_5 ?
							100 : -100);
						break;
					}
					/* Escape while the worker is away
					 * in a script: stop it. */
					if (ev.value.keycode == NSFB_KEY_ESCAPE &&
					    sh_worker_busy()) {
						h->abort_req = 1;
						sys_board("NS SPLIT: abort requested\n");
					}
				}
				sh_send(&ev);
				break;
			}

			default:
				sh_send(&ev);
				break;
			}
		}

		if (!sh_worker_dead) {
			sh_nav_try();
			sh_drain();
			sh_sync_tabs();
		}
		if (sh_root != NULL)
			fbtk_redraw(sh_root);

		now = nsk_ticks_cs();
		if (!sh_worker_dead && now - last_check_cs >= 30) {
			last_check_cs = now;
			if (!sh_worker_alive()) {
				if (h->worker_exit_clean) {
					sys_board("NS SPLIT: worker left\n");
					sh_quit();
				}
				sh_worker_dead = true;
				sys_board("NS SPLIT: worker died\n");
				sh_notice("The page process has stopped working.",
					  "Press Enter or click to restart it; "
					  "close the window to quit.");
			}
		}
	}
}
