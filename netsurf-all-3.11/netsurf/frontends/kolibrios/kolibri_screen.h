#ifndef KOLIBRI_SCREEN_H
#define KOLIBRI_SCREEN_H

/* Physical display metrics, in device pixels.
 *
 * This is what the CSSOM-View Screen interface reports, so it deliberately
 * describes the DISPLAY and not the browser window: scripts use the two
 * together (a lightbox sizes itself to window.innerHeight but decides whether
 * to open at all from screen.width), and reporting the window for both makes
 * that comparison meaningless.
 */
struct nsk_screen {
	int width;		/**< whole screen */
	int height;
	int avail_width;	/**< screen minus the taskbar */
	int avail_height;
	int colour_depth;	/**< bits per pixel */
};

/**
 * Read the current display metrics.
 *
 * Cheap enough to call per property access, which is what the binding does:
 * the user can change resolution under a running browser and scripts that
 * re-read screen.width expect to see it.
 */
void nsk_screen_metrics(struct nsk_screen *out);

#endif /* KOLIBRI_SCREEN_H */
