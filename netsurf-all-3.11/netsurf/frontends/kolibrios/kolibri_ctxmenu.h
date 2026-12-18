/*
 * Right-click context menu for the ColibriOS frontend.
 *
 * A popup built from plain fbtk widgets, laid out over the page area of the
 * window it was opened in. Its contents depend on what the core reports under
 * the pointer (link / image / selection).
 */

#ifndef NETSURF_KOLIBRI_CTXMENU_H
#define NETSURF_KOLIBRI_CTXMENU_H

#include <stdbool.h>

struct gui_window;

/**
 * Open the context menu for a point in a window's page area.
 *
 * \param gw  window the click happened in
 * \param wx  x of the click, relative to the browser widget
 * \param wy  y of the click, relative to the browser widget
 * \param docx  x of the click in document co-ordinates
 * \param docy  y of the click in document co-ordinates
 */
void kolibri_ctxmenu_open(struct gui_window *gw,
			  int wx, int wy, int docx, int docy);

/** Is the menu currently on screen? */
bool kolibri_ctxmenu_visible(void);

/** Tear the menu down (no action taken) and repair the page under it. */
void kolibri_ctxmenu_close(void);

/** Close the menu if it belongs to \a gw. Called when a window goes away. */
void kolibri_ctxmenu_close_for(struct gui_window *gw);

/** Timestamp the right-button press, so the menu can report how much of the
 * delay the user sees was spent before the build even started. */
void kolibri_ctxmenu_mark_press(void);

/** Called once after the frame that paints a freshly built menu; logs the
 * paint cost and the end-to-end press-to-on-screen time. No-op otherwise. */
void kolibri_ctxmenu_note_painted(void);

/** The page painted  x0, y0 -  x1, y1 (relative to the browser
 * widget) of  gw: repaint the menu if that went over it. */
void kolibri_ctxmenu_page_painted(struct gui_window *gw,
				  int x0, int y0, int x1, int y1);

/** Is an item waiting to run? */
bool kolibri_ctxmenu_pending(void);

/**
 * Run the item the user picked.
 *
 * Called from the main event loop, i.e. outside fbtk's click dispatch: the
 * item's own widget is destroyed here, and the actions navigate or spawn tabs.
 */
void kolibri_ctxmenu_run_pending(void);

#endif /* NETSURF_KOLIBRI_CTXMENU_H */
