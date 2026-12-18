/*
 * ColibriOS autotest: full-page PNG screenshot of a browser window.
 */

#ifndef NETSURF_KOLIBRIOS_SCREENSHOT_H
#define NETSURF_KOLIBRIOS_SCREENSHOT_H

struct browser_window;

/**
 * Render the browser window's current page into an off-screen RAM surface
 * and write it to `path` as a PNG. The whole laid-out document is captured
 * (clamped to a maximum width/height so the render buffer stays allocatable).
 *
 * \param bw    the browser window whose content to capture
 * \param path  destination file path for the PNG
 * \return NSERROR_OK on success
 */
nserror nsk_screenshot_save(struct browser_window *bw, const char *path);

/**
 * Write the on-screen canvas -- the whole window, exactly as it stands -- to
 * `path` as a PNG. Nothing is re-rendered, so this captures what a fresh
 * render of the document cannot: the caret and the chrome widgets, which are
 * plotted after the page, and stale pixels an incomplete repaint left behind.
 *
 * \param path  destination file path for the PNG
 * \return NSERROR_OK on success
 */
nserror nsk_window_dump(const char *path);

#endif
