/*
 * Copyright 2008 Vincent Sanders <vince@simtec.co.uk>
 *
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * NetSurf is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; version 2 of the License.
 *
 * NetSurf is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#ifndef NETSURF_FB_GUI_H
#define NETSURF_FB_GUI_H

#include <stdbool.h>
#include <stdint.h>

struct fbtk_widget_s;

typedef struct fb_cursor_s fb_cursor_t;

/* bounding box */
typedef struct nsfb_bbox_s bbox_t;

struct gui_window {
	struct browser_window *bw;

	struct fbtk_widget_s *window;
	struct fbtk_widget_s *back;
	struct fbtk_widget_s *forward;
	struct fbtk_widget_s *history;
	struct fbtk_widget_s *stop;
	struct fbtk_widget_s *reload;
	struct fbtk_widget_s *close;
	struct fbtk_widget_s *url;
	struct fbtk_widget_s *status;
	struct fbtk_widget_s *status_line;	/* 1px rule above it */
	struct fbtk_widget_s *progress;		/* load bar, right of the status */
	struct fbtk_widget_s *js_toggle;	/* JS enable/disable toolbar button */
	struct fbtk_widget_s *dl_button;	/* opens the downloads folder */
	struct fbtk_widget_s *hamburger;	/* rightmost toolbar slot */
	struct fbtk_widget_s *hscroll;
	struct fbtk_widget_s *hscroll_bg; /* fill shown when hscroll is hidden */
	struct fbtk_widget_s *vscroll;
	bool vscroll_off; /* hidden: a frameset page never scrolls itself */
	struct fbtk_widget_s *browser;
	struct fbtk_widget_s *toolbar;
	struct fbtk_widget_s *toolbar_line_top;	/* 1px rule along its top */
	struct fbtk_widget_s *toolbar_tab_gap;	/* breaks that rule under the active tab */
	struct fbtk_widget_s *toolbar_tab_lit;	/* light row below the gap */
	struct fbtk_widget_s *toolbar_line;	/* 1px rule along its bottom */
	struct fbtk_widget_s *bottom_right;
	struct fbtk_widget_s *right_edge;	/* painted 1px right margin */

	/* Set between the core's start- and stop-throbber events, i.e. for
	 * exactly the whole of a load, sub-resources included. Nothing spins
	 * any more -- the load shows in the tab strip's progress bar -- but
	 * this is still the frontend's "is this tab loading" flag. */
	bool loading;

	/* A tab opened with [+] hands over with the address bar focused and
	 * selected; the home page's own set_url() would clear that, so the
	 * selection is re-applied while this is set (see gui_window_set_url). */
	bool url_select_pending;

	char *title;			/* page title, shown on the tab */

	int split_slot;			/* frame slot in the two-process browser, -1 = shared */

	/* The last status text the core set for this tab ("Done (1.2s)").
	 * Kept because while a page loads the status bar is composed from the
	 * load's phase rather than written straight through -- see
	 * nsk_status_paint() in gui.c. */
	char status_text[128];

	struct gui_window *next;
	struct gui_window *prev;

	/* Kept after next/prev on purpose: the build does not track headers,
	 * and appending leaves every older field where stale objects expect it.
	 * Only gui.c allocates the struct or reads what follows. */

	/* The tab's name for the window process (kolibri_split.h). Never
	 * reused within a run, unlike the struct's address: a new tab calloc'd
	 * into a just-closed one's block inherited its id, and the shell kept
	 * it off the strip as the tab it had been told was closing. */
	int32_t split_id;

	/* The wedged-load report (nsk_status_tick): when the next one is due,
	 * in nsk_now_cs() units, and how many this load has had. Per tab: a
	 * load starting in another tab re-armed the shared pair and put this
	 * tab's give-up back by as long as that tab had been loading. */
	unsigned int throb_report_cs;
	unsigned int throb_reports;
};


extern struct gui_window *window_list;

/** Default download directory, used when settings.cfg sets no download_path. */
#define KOLIBRI_DL_DIR_DEFAULT "/tmp0/1/Downloads"

/**
 * Directory downloads and "save link as" write to. Defined in gui.c, set from
 * the download_path option at startup. No trailing slash.
 */
extern char nsk_download_dir[256];

/** Refresh nsk_download_dir from the download_path option. */
void nsk_apply_download_path(void);

/**
 * Re-apply the settings the frontend keeps its own copy of.
 *
 * Called after about:settings saves, so an edited download_path, JavaScript
 * switch, image smoothing, log switch or ad blocker takes effect in the
 * running windows instead of waiting for the next launch. Declared again at
 * its one call site in content/fetchers/about/settings.c, which is core code
 * with no frontend header to include.
 */
void nsk_settings_applied(void);

void gui_resize(struct fbtk_widget_s *root, int width, int height);

/**
 * Mark a rectangle of a window's page area for repaint.
 *
 * Co-ordinates are relative to the browser widget. Used by the context menu to
 * repair the page under itself when it closes.
 */
void kolibri_browser_queue_redraw(struct gui_window *gw,
                                  int x0, int y0, int x1, int y1);

/**
 * Start another ColibriOS program (fn 70.7).
 *
 * @param path Full path of the executable.
 * @param params Command line, or NULL.
 * @return The new PID, or a negative error code.
 */
int kolibri_launch(const char *path, const char *params);

/**
 * Raise a system notification through /sys/@notify.
 *
 * @param text UTF-8 message (converted to CP866 here, iconv has no CP866 on
 *             ColibriOS). Use the two-character sequence backslash-n for a
 *             line break -- a raw byte 10 truncates the text. With the "t"
 *             key the first line becomes the notification title. Long text
 *             is truncated to fit @notify's ~255-byte command line.
 * @param keys @notify key letters without the leading '-' ("I" info icon,
 *             "tD" title plus download icon, ...), or NULL for none.
 */
void nsk_notify_show(const char *text, const char *keys);

/**
 * Autotest only: has this run passed its screenshot deadline?
 *
 * Read from QuickJS's interrupt handler (nsq_interrupt_handler), which is the
 * only code that runs while one long JS callback holds the thread -- and
 * that is precisely when the main loop cannot notice the deadline itself.
 * Answering true there aborts the script so the run can capture and exit
 * instead of being killed by the supervisor.
 *
 * @return false outside autotest mode, and before the run is armed.
 */
bool nsk_test_deadline_passed(void);

bool nsk_bw_is_background(struct browser_window *bw);
int nsk_bw_timer_floor_ms(struct browser_window *bw);
extern int nsk_in_paint;
extern int nsk_barprobe_x, nsk_barprobe_y, nsk_barprobe_len,
	nsk_barprobe_drawn;
void nsk_js_alert(const char *msg);
/* The window's status bar, for the in-process downloader. */
void kolibri_download_status(struct gui_window *gw, const char *text);
void kolibri_download_status_end(struct gui_window *gw);
void nsk_key_modifier_state(bool *ctrl, bool *shift);
void nsk_key_modifier_note(int keycode, bool down);
void nsk_longnet_act(uint64_t now_ns);
int nsk_longnet_due(uint64_t now_ns);
void nsk_longrun_act(uint64_t now_ns);
int nsk_longrun_due(uint64_t now_ns);
const char *nsk_prescript_get(size_t *len);
void nsk_survey_log(const char *);

#endif /* NETSURF_FB_GUI_H */

/*
 * Local Variables:
 * c-basic-offset:8
 * End:
 */
