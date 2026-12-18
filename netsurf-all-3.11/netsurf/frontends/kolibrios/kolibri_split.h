/*
 * Two-process browser for ColibriOS: a window process (the "shell") and a
 * page process (the "worker").
 *
 * The shell owns the ColibriOS window, the mouse and keyboard, the cursor,
 * and -- since stage two -- the chrome: the tab strip and the toolbar with
 * the address bar are fbtk widgets in the shell, painted over the top
 * rows of whatever the worker sends. It runs no NetSurf core at all. The
 * worker is the whole existing browser, its own (now invisible) chrome
 * included, with one difference: its framebuffer surface is a
 * shared-memory area (libnsfb's EXTMEM surface) instead of a window, its
 * input comes from a ring the shell fills, and every rectangle it paints
 * is reported to the shell as damage to blit.
 *
 * Each tab paints into its own frame slot, so the shell can switch tabs
 * on its own: it shows the last frame that tab painted at once and tells
 * the worker, which catches up when it next comes round. Toolbar buttons
 * and the address bar are commands to the worker the same way; the state
 * they show (titles, URLs, loading, back/forward) is what the worker
 * publishes after every turn.
 *
 * What that buys: the window and its chrome stay alive while the page
 * process is inside a long script, parse or layout. Tabs switch, the
 * wheel scrolls (the shell shifts the pixels it has and hands the worker
 * the distance), a click on Stop or Escape aborts the running script at
 * once through the interrupt handler. A page process that faults takes the
 * page with it, not the window; the shell offers a restart. Interaction
 * with the page itself -- clicks, typing into it -- still waits for the
 * worker.
 *
 * Transport: one fn68.22 area holding a header, single-producer
 * single-consumer rings and the frame slots. fn60 carries one dword as a
 * doorbell so the sleeping side wakes up on fn23 instead of polling.
 * Everything else is plain memory.
 */

#ifndef KOLIBRI_SPLIT_H
#define KOLIBRI_SPLIT_H

#include <stdint.h>
#include <stdbool.h>

#include <libnsfb.h>
#include <libnsfb_event.h>

enum nsk_split_role {
	NSK_SPLIT_SINGLE = 0,	/* one process, as before */
	NSK_SPLIT_SHELL = 1,	/* the window process */
	NSK_SPLIT_WORKER = 2,	/* the page process */
};

#define NSK_SPLIT_MAGIC		0x4C505353u	/* "SSPL" */
#define NSK_SPLIT_VERSION	5u
#define NSK_SPLIT_IN_RING	512
#define NSK_SPLIT_OUT_RING	2048
#define NSK_SPLIT_CMD_RING	64
#define NSK_SPLIT_NAME_MAX	32
#define NSK_SPLIT_URL_MAX	512
#define NSK_SPLIT_TITLE_MAX	96
#define NSK_SPLIT_SLOTS		4	/* frame slots; tabs beyond share the last */
#define NSK_SPLIT_TABS_MAX	16	/* tabs the shell strip can show */

enum nsk_split_msg_type {
	NSK_SPLIT_MSG_DAMAGE = 1,	/* a, b, c, d = x0, y0, x1, y1; slot in type >> 8 */
	NSK_SPLIT_MSG_CURSOR = 2,	/* a = gui_pointer_shape */
	NSK_SPLIT_MSG_TABS = 3,		/* tab state changed: see tabs_gen */
	NSK_SPLIT_MSG_FOCUS_URL = 4,	/* the page asks for the address bar */
};

/* Shell -> worker commands. `a` is a tab id where one is needed. */
enum nsk_split_cmd_type {
	NSK_SPLIT_CMD_NONE = 0,
	NSK_SPLIT_CMD_TAB_SWITCH,
	NSK_SPLIT_CMD_TAB_CLOSE,
	NSK_SPLIT_CMD_TAB_NEW,
	NSK_SPLIT_CMD_BACK,
	NSK_SPLIT_CMD_FORWARD,
	NSK_SPLIT_CMD_RELOAD_STOP,
	NSK_SPLIT_CMD_NAVIGATE,		/* cmd_url */
	NSK_SPLIT_CMD_HAMBURGER,
	NSK_SPLIT_CMD_DOWNLOADS,
	NSK_SPLIT_CMD_FOCUS_PAGE,	/* the address bar let go of the keys */
	NSK_SPLIT_CMD_JS_TOGGLE,	/* the JS on/off button in the toolbar */
	NSK_SPLIT_CMD_SYSCOLORS,	/* the skin changed: re-read the palette */
};

/* Shell -> worker: one libnsfb event plus the two side channels the
 * ColibriOS surface exports as globals (kolibri_last_scancode for the
 * national keyboard layout, kolibri_lmb_press_was_double for the
 * sampler's double-click verdict). */
struct nsk_split_in_ev {
	nsfb_event_t ev;
	int32_t scancode;
	int32_t lmb_double;
};

/* Worker -> shell. */
struct nsk_split_out_msg {
	int32_t type;
	int32_t a, b, c, d;
};

struct nsk_split_cmd {
	int32_t type;
	int32_t a;
};

/* One tab as the worker reports it. `id` names it in commands (the
 * worker's own handle, opaque here); `slot` is the frame it paints. */
struct nsk_split_tab {
	int32_t id;
	int32_t slot;
	int32_t loading;
	int32_t back_ok, fwd_ok;
	char title[NSK_SPLIT_TITLE_MAX];
	char url[NSK_SPLIT_URL_MAX];
};

#define NSK_SPLIT_PINS_MAX	16

/* See nsk_split_hdr.pins. */
struct nsk_split_pin {
	int32_t x0, y0, x1, y1;
	int32_t smin, smax;
};

struct nsk_split_hdr {
	uint32_t magic;
	uint32_t version;
	uint32_t size;			/* whole area, bytes */

	/* The frames: fixed capacity, chosen by the shell from the screen
	 * size so a window resize never has to move them. slot_bytes apart
	 * from frame_off. */
	int32_t max_w, max_h;
	int32_t stride;			/* bytes per row */
	uint32_t frame_off;		/* from the area base */
	uint32_t slot_bytes;

	volatile int32_t client_w, client_h;	/* shell: window client size */
	volatile int32_t frame_w, frame_h;	/* worker: surface geometry */

	/* Rings. head is written by the producer only, tail by the consumer
	 * only; both count up forever and are reduced modulo the size. */
	volatile uint32_t in_head, in_tail;
	volatile uint32_t out_head, out_tail;
	volatile uint32_t out_overflow;	/* damage was dropped: blit it all */
	volatile uint32_t cmd_head, cmd_tail;

	/* Liveness and control. */
	volatile uint32_t worker_turns;	/* main loop turns */
	volatile uint32_t worker_idle;	/* 1 while waiting for input */
	volatile uint32_t abort_req;	/* shell asks: stop the script */
	volatile uint32_t worker_exit_clean;
	volatile uint32_t worker_pid;
	volatile uint32_t shell_pid;

	/* Frame handoff. The worker paints straight into the slot; a copy
	 * taken mid-paint shows the page background without what goes on
	 * top of it. Each side raises its flag, fences, reads the other's
	 * (Dekker); the shell backs off, the worker waits out a copy. */
	volatile uint32_t worker_painting;
	volatile uint32_t shell_reading;
	volatile uint32_t shell_deferred;	/* ring the shell at paint end */

	/* The page viewport as last painted: where the browser widget is in
	 * the window, how far down the document it shows and how tall the
	 * document is. The shell scrolls this area itself while the worker
	 * is away, shifting the pixels it already has; the worker catches
	 * up when it comes back and repaints. */
	volatile int32_t view_x, view_y, view_w, view_h;
	volatile int32_t view_scroll_y, view_doc_h;

	/* Scroll the shell applied to its pixels and the worker still has to
	 * apply to the page: the shell adds to scroll_dy (atomically) and
	 * bumps scroll_seq; the worker exchanges scroll_dy for 0 before it
	 * paints, scrolls by it, and writes the seq it saw to scroll_ack
	 * after the paint. Wheel events the shell handled this way are not
	 * forwarded, so nothing is scrolled twice. */
	volatile int32_t scroll_dy;
	volatile uint32_t scroll_seq, scroll_ack;

	/* What must NOT move when the shell shifts the pixels: fixed boxes
	 * and sticky ones stuck to the viewport, as the last paint left
	 * them. Frame coordinates; each is held in place while the document
	 * scroll is within smin..smax and rides with the page outside it.
	 * pins_gen is odd while the worker rewrites the list. */
	volatile uint32_t pins_gen;
	volatile int32_t pin_count;
	struct nsk_split_pin pins[NSK_SPLIT_PINS_MAX];

	/* Tab state, worker -> shell. chrome_h is how many rows at the top
	 * of the worker's frame its own strip and toolbar take; the shell
	 * paints its chrome there and shows the frame below it. Rewritten
	 * whole by the worker and stamped with tabs_gen; the shell copies it
	 * under a gen check. */
	volatile uint32_t tabs_gen;
	volatile int32_t chrome_h;
	volatile int32_t tab_count;
	volatile int32_t active_id;
	volatile int32_t active_slot;
	struct nsk_split_tab tabs[NSK_SPLIT_TABS_MAX];

	/* Is JavaScript on? The option lives in the worker (it owns
	 * nsoptions and the settings file), but the button that toggles it
	 * is on the shell's toolbar and has to show the right icon.
	 * Written on every publish, outside the tab dedupe. */
	volatile int32_t js_enabled;

	/* The current tab's URL, for a restart after a crash. */
	char last_url[NSK_SPLIT_URL_MAX];

	/* NAVIGATE payload. */
	char cmd_url[NSK_SPLIT_URL_MAX];

	struct nsk_split_in_ev in[NSK_SPLIT_IN_RING];
	struct nsk_split_out_msg out[NSK_SPLIT_OUT_RING];
	struct nsk_split_cmd cmd[NSK_SPLIT_CMD_RING];
};

extern int nsk_split_role;
extern struct nsk_split_hdr *nsk_split;

/* Both sides */

/* Recognise "--worker <name>" at argv[1], attach to the area and strip
 * the two arguments. Returns the role. */
int nsk_split_parse_args(int *argc, char **argv);

/* Shell side. Creates the area, spawns the worker, runs the window loop
 * and exits the process when the window closes. Returns only on failure
 * to set up (-1), with nothing created, so the caller can carry on as a
 * single process. `params` is the launch parameter tail to hand the
 * worker (may be NULL). */
int nsk_split_shell_main(const char *exe_path, const char *params,
			 int win_x, int win_y, int client_w, int client_h);

/* Worker side */

/* Register the EXTMEM surface with libnsfb and point it at the area. Call
 * before framebuffer_initialise("extmem", ...). */
void nsk_split_worker_register_surface(void);

/* Once per main-loop turn: liveness for the shell, stale-abort reset. */
void nsk_split_worker_turn(void);

/* Around every paint into the frame slot (fbtk_redraw). The shell copies
 * only between paints; no-ops outside the worker. */
void nsk_split_paint_begin(void);
void nsk_split_paint_end(void);

/* From the script interrupt handler: 1 if the shell asked for the running
 * script to stop (consumes the request). */
int nsk_split_abort_pending(void);

/* The core asked for a pointer shape: forward it to the window. */
void nsk_split_set_cursor(int shape);

/* The current tab navigated. */
void nsk_split_note_url(const char *url);

/* After a frame: the active tab's viewport and scroll state, and that the
 * scroll requests taken so far are painted. */
void nsk_split_publish_view(int x, int y, int w, int h, int scroll_y,
			    int doc_h);

/* Before nsk_split_publish_view(): the areas of that frame that stay on the
 * viewport when the page scrolls. */
void nsk_split_publish_pins(const struct nsk_split_pin *pins, int n);

/* Before a paint: the scroll the shell applied on its own, in pixels
 * (positive = down); 0 when there is none. */
int nsk_split_take_scroll(void);

/* Frame slots: one per tab while they last. alloc returns -1 when none
 * is free (the tab then paints into the shared last slot). */
int nsk_split_alloc_slot(void);
void nsk_split_free_slot(int slot);
/* The tab now on screen paints into this slot from here on. Repoints the
 * surface; the caller repaints everything. */
void nsk_split_select_slot(int slot);

/* Tab state for the shell's strip; publishes only when something
 * changed. */
void nsk_split_publish_tabs(int count, const struct nsk_split_tab *tabs,
			    int active_id, int active_slot, int chrome_h);

/* The next command from the shell, if any. `url` receives the NAVIGATE
 * payload (size NSK_SPLIT_URL_MAX). */
bool nsk_split_pop_cmd(int *type, int *a, char *url);

/* The page (or a shortcut) wants the address bar: it lives in the shell. */
void nsk_split_focus_url(void);

/* The main loop has left: a subsequent death is a normal exit. */
void nsk_split_worker_exiting(void);

#endif /* KOLIBRI_SPLIT_H */
