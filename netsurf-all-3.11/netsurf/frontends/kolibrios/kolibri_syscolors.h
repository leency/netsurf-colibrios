#ifndef KOLIBRI_SYSCOLORS_H
#define KOLIBRI_SYSCOLORS_H

#include <stdbool.h>
#include <stdint.h>

/* The browser chrome (tab strip, toolbar, status bar, scrollbars, find bar)
 * used to be painted in hardcoded greys, which looked wrong under any skin
 * but the default light one. Everything here comes from the system colour
 * table instead (kernel fn 48.3), converted to the byte order libnsfb wants.
 *
 * Field names follow the C-- `sc` struct every ColibriOS app uses
 * (programs/cmm/lib/system.h), so a colour choice here can be compared with
 * WebView's directly. The table entries are used as they are -- no shading,
 * no blending: the skin already carries a light and a dark tone.
 *
 * Colours are 0xAABBGGRR (libnsfb order), always fully opaque -- NOT the
 * 0x00RRGGBB the kernel hands out.
 */
struct nsk_syscolours {
	uint32_t nonset1;	/**< entry 0, unused by the system */
	uint32_t taskbar;	/**< taskbar */
	uint32_t dark;		/**< the skin's dark tone */
	uint32_t light;		/**< the skin's light tone */
	uint32_t title;		/**< window title text */
	uint32_t work;		/**< work area == our chrome background */
	uint32_t button;	/**< button face */
	uint32_t button_text;
	uint32_t work_text;	/**< text on the work area */
	uint32_t line;		/**< borders and separators */

	/* Derived, not a table entry: the skin's light tone pushed towards
	 * white -- hard against white under a light skin, a third of the way
	 * there under a dark one. Same recipe as C--'s
	 * MixColors(sc.light, 0xFFFFFF, skin_is_dark()*155 + 20). */
	uint32_t lightest;
};

/** Current palette. Valid (light-skin defaults) before init, so widgets
 * created early never read zeroes. */
extern struct nsk_syscolours nsk_col;

/**
 * Re-read the system colour table.
 *
 * Call once at startup, and again on a colour-change notification if we ever
 * grow one -- it is a pure read, so calling it repeatedly is harmless.
 */
void nsk_syscolours_init(void);

struct nsk_syscolours;

/** Re-read the palette; *old gets the previous one. True if it changed. */
bool nsk_syscolours_refresh(struct nsk_syscolours *old);


/**
 * Is the current skin a dark one?
 *
 * Brightness of the work colour, the same test the C-- applications make.
 */
bool nsk_skin_is_dark(void);

#endif /* KOLIBRI_SYSCOLORS_H */
