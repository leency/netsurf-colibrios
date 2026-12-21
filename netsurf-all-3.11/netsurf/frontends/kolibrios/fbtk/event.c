/*
 * Copyright 2010 Vincent Sanders <vince@simtec.co.uk>
 *
 * Framebuffer windowing toolkit event processing.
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

#include <sys/types.h>
#include <stdint.h>
#include <string.h>
#include <stdbool.h>

#include <libnsfb.h>
#include <libnsfb_plot.h>
#include <libnsfb_plot_util.h>
#include <libnsfb_event.h>
#include <libnsfb_cursor.h>

#include <stdio.h>

#include "utils/utils.h"
#include "utils/log.h"
#include "netsurf/browser_window.h"
#include "netsurf/keypress.h"

#include "kolibrios/gui.h"
#include "kolibrios/fbtk.h"
#include "kolibrios/image_data.h"

#include "widget.h"
#include "kolibrios/kolibri_nsfb.h"

static fbtk_global_input_fn global_input_cb;
static void *global_input_ctx;

/* exported function documented in fbtk.h */
void
fbtk_set_global_input(fbtk_global_input_fn cb, void *context)
{
	global_input_cb = cb;
	global_input_ctx = context;
}

/* exported function documented in fbtk.h */
void
fbtk_input(fbtk_widget_t *root, nsfb_event_t *event)
{
	fbtk_widget_t *input;

	root = fbtk_get_root_widget(root);

	/* Offered before focus is consulted, so a key that must work
	 * everywhere is not swallowed by whatever happens to be focused. */
	if (global_input_cb != NULL && global_input_cb(global_input_ctx, event))
		return;

	/* obtain widget with input focus */
	input = root->u.root.input;
	if (input == NULL) {
		NSLOG(netsurf, INFO, "No widget has input focus.");
		return; /* no widget with input */
	}

	fbtk_post_callback(input, FBTK_CBT_INPUT, event);
}

/* exported function documented in fbtk.h */
void
fbtk_click(fbtk_widget_t *widget, nsfb_event_t *event)
{
	fbtk_widget_t *root;
	fbtk_widget_t *clicked;
	nsfb_bbox_t cloc;
	int x, y;

	/* ensure we have the root widget */
	root = fbtk_get_root_widget(widget);

	nsfb_cursor_loc_get(root->u.root.fb, &cloc);

	if (root->u.root.grabbed != NULL) {
		/* A widget has grabbed the pointer for a drag: every button
		 * event -- above all the release that ends the drag -- must go
		 * to it, whatever the cursor happens to sit on. Otherwise the
		 * button-up lands on a neighbouring widget and the dragging
		 * widget is left believing the button is still held, so later
		 * clicks anywhere keep being treated as part of the drag. */
		clicked = root->u.root.grabbed;
	} else {
		clicked = fbtk_get_widget_at(root, cloc.x0, cloc.y0);
	}

	if (clicked == NULL)
		return;

	/* Keyboard focus follows a button PRESS, not a wheel notch or a
	 * release: rolling the wheel over the URL bar used to pull focus
	 * off the page form being typed into. */
	if (fbtk_get_handler(clicked, FBTK_CBT_INPUT) != NULL &&
	    event->type == NSFB_EVENT_KEY_DOWN &&
	    event->value.keycode <= NSFB_KEY_MOUSE_3) {
		fbtk_set_focus(clicked);
	}

	x = fbtk_get_absx(clicked);
	y = fbtk_get_absy(clicked);

	NSLOG(netsurf, DEEPDEBUG, "clicked %p at %d,%d", clicked, x, y);

	/* post the click */
	fbtk_post_callback(clicked, FBTK_CBT_CLICK, event, cloc.x0 - x, cloc.y0 - y);
}

/* exported function documented in fbtk.h */
bool
fbtk_tgrab_pointer(fbtk_widget_t *widget)
{
	fbtk_widget_t *root;

	/* ensure we have the root widget */
	root = fbtk_get_root_widget(widget);

	if (root->u.root.grabbed == widget) {
		/* release pointer grab */
		root->u.root.grabbed = NULL;
		return true;
	} else if (root->u.root.grabbed == NULL) {
		/* set pointer grab */
		root->u.root.grabbed = widget;
		return true;
	}
	/* pointer was already grabbed */
	return false;
}

/* exported function documented in fbtk.h */
void
fbtk_warp_pointer(fbtk_widget_t *widget, int x, int y, bool relative)
{
	fbtk_widget_t *root;
	fbtk_widget_t *moved;
	nsfb_bbox_t cloc;

	/* ensure we have the root widget */
	root = fbtk_get_root_widget(widget);

	if (relative) {
		nsfb_cursor_loc_get(root->u.root.fb, &cloc);
		cloc.x0 += x;
		cloc.y0 += y;
	} else {
		cloc.x0 = x;
		cloc.y0 = y;
	}

	/* ensure cursor location lies within the root widget */
	if (cloc.x0 < root->x)
		cloc.x0 = root->x;
	if (cloc.x0 >= (root->x + root->width))
		cloc.x0 = (root->x + root->width) - 1;
	if (cloc.y0 < root->y)
		cloc.y0 = root->y;
	if (cloc.y0 >= (root->y + root->height))
		cloc.y0 = (root->y + root->height) - 1;

	if (root->u.root.grabbed == NULL) {
		/* update the pointer cursor */
		nsfb_cursor_loc_set(root->u.root.fb, &cloc);

		moved = fbtk_get_widget_at(root, cloc.x0, cloc.y0);

		x = fbtk_get_absx(moved);
		y = fbtk_get_absy(moved);

		/* post enter and leaving messages */
		if (moved != root->u.root.prev) {
			fbtk_post_callback(root->u.root.prev, FBTK_CBT_POINTERLEAVE);
			root->u.root.prev = moved;
			fbtk_post_callback(root->u.root.prev, FBTK_CBT_POINTERENTER);
		}
	} else {
		/* pointer movement has been grabbed by a widget */
		moved = root->u.root.grabbed;

		/* ensure pointer remains within widget boundary */
		x = fbtk_get_absx(moved);
		y = fbtk_get_absy(moved);

		if (cloc.x0 < x)
			cloc.x0 = x;
		if (cloc.y0 < y)
			cloc.y0 = y;
		/* the widget spans [x, x+width-1]: clamping to x+width would
		 * park the cursor on the *next* widget (fbtk_get_widget_at
		 * uses a half-open range), which is how a drag past the right
		 * or bottom edge of the browser area ended up delivering its
		 * button-up to the scrollbar next door. */
		if (cloc.x0 > (x + moved->width - 1))
			cloc.x0 = (x + moved->width - 1);
		if (cloc.y0 > (y + moved->height - 1))
			cloc.y0 = (y + moved->height - 1);

		/* update the pointer cursor */
		nsfb_cursor_loc_set(root->u.root.fb, &cloc);
	}

	/* post the movement */
	fbtk_post_callback(moved, FBTK_CBT_POINTERMOVE, cloc.x0 - x, cloc.y0 - y);

}

/* exported function documented in fbtk.h */
bool
fbtk_event(fbtk_widget_t *root, nsfb_event_t *event, int timeout)
{
	nsfb_bbox_t cloc;
	bool unused = false; /* is the event available */
	bool move_pointer = false; /* whether pointer move events occured */

	/* ensure we have the root widget */
	root = fbtk_get_root_widget(root);

	do {
		if (nsfb_event(root->u.root.fb, event, timeout) == false) {
			if (move_pointer)
				fbtk_warp_pointer(root, cloc.x0, cloc.y0,
						false);
			return false;
		}

		if (move_pointer && event->type != NSFB_EVENT_MOVE_RELATIVE &&
				event->type != NSFB_EVENT_MOVE_ABSOLUTE) {
			/* Flush the movements */
			fbtk_warp_pointer(root, cloc.x0, cloc.y0, false);

		} else if (!move_pointer &&
				event->type == NSFB_EVENT_MOVE_RELATIVE) {
			/* Get current pointer coords */
			nsfb_cursor_loc_get(root->u.root.fb, &cloc);
		}

		switch (event->type) {
		case NSFB_EVENT_KEY_DOWN:
		case NSFB_EVENT_KEY_UP:
			if ((event->value.keycode >= NSFB_KEY_MOUSE_1) &&
			    (event->value.keycode <= NSFB_KEY_MOUSE_5)) {
				fbtk_click(root, event);
			} else {
				fbtk_input(root, event);
			}
			break;

		case NSFB_EVENT_CONTROL:
			unused = true;
			break;

		case NSFB_EVENT_MOVE_RELATIVE:
			/* Consecutive move events are consolidated into a
			 * single pointer warp */
			move_pointer = true;
			cloc.x0 += event->value.vector.x;
			cloc.y0 += event->value.vector.y;
			timeout = 0;
			break;

		case NSFB_EVENT_MOVE_ABSOLUTE:
			/* Consecutive move events are consolidated into a
			 * single pointer warp */
			move_pointer = true;
			cloc.x0 = event->value.vector.x;
			cloc.y0 = event->value.vector.y;
			timeout = 0;
			break;

		case NSFB_EVENT_RESIZE:
			/* Try to resize framebuffer */
			gui_resize(root,
					event->value.resize.w,
					event->value.resize.h);
			break;

		default:
			break;
		}
	} while (event->type == NSFB_EVENT_MOVE_RELATIVE ||
			event->type == NSFB_EVENT_MOVE_ABSOLUTE);
	return unused;
}

static int keymap[] = {
	/* 0    1    2    3    4    5    6    7    8    9               */
	-1,  -1,  -1,  -1,  -1,  -1,  -1,  -1,   8,   9, /*   0 -   9 */
	-1,  -1,  -1,  13,  -1,  -1,  -1,  -1,  -1,  -1, /*  10 -  19 */
	-1,  -1,  -1,  -1,  -1,  -1,  -1,  27,  -1,  -1, /*  20 -  29 */
	-1,  -1, ' ', '!', '"', '#', '$',  -1, '&','\'', /*  30 -  39 */
	'(', ')', '*', '+', ',', '-', '.', '/', '0', '1', /*  40 -  49 */
	'2', '3', '4', '5', '6', '7', '8', '9', ':', ';', /*  50 -  59 */
	'<', '=', '>', '?', '@',  -1,  -1,  -1,  -1,  -1, /*  60 -  69 */
	-1,  -1,  -1,  -1,  -1,  -1,  -1,  -1,  -1,  -1, /*  70 -  79 */
	-1,  -1,  -1,  -1,  -1,  -1,  -1,  -1,  -1,  -1, /*  80 -  89 */
	-1, '[','\\', ']', '~', '_', '`', 'a', 'b', 'c', /*  90 -  99 */
	'd', 'e', 'f', 'g', 'h', 'i', 'j', 'k', 'l', 'm', /* 100 - 109 */
	'n', 'o', 'p', 'q', 'r', 's', 't', 'u', 'v', 'w', /* 110 - 119 */
	'x', 'y', 'z',  -1,  -1,  -1,  -1,  -1,  -1,  -1, /* 120 - 129 */
};

static int sh_keymap[] = {
	/* 0    1    2    3    4    5    6    7    8    9               */
	-1,  -1,  -1,  -1,  -1,  -1,  -1,  -1,   8,   9, /*   0 -   9 */
	-1,  -1,  -1,  13,  -1,  -1,  -1,  -1,  -1,  -1, /*  10 -  19 */
	-1,  -1,  -1,  -1,  -1,  -1,  -1,  27,  -1,  -1, /*  20 -  29 */
	-1,  -1, ' ', '!', '"', '~', '$',  -1, '&', '"', /*  30 -  39 */
	'(', ')', '*', '+', '<', '_', '>', '?', ')', '!', /*  40 -  49 */
	'@', '#', '$', '%', '^', '&', '*', '(', ';', ':', /*  50 -  59 */
	'<', '+', '>', '?', '@',  -1,  -1,  -1,  -1,  -1, /*  60 -  69 */
	-1,  -1,  -1,  -1,  -1,  -1,  -1,  -1,  -1,  -1, /*  70 -  79 */
	-1,  -1,  -1,  -1,  -1,  -1,  -1,  -1,  -1,  -1, /*  80 -  89 */
	-1, '{', '|', '}', '~', '_', '~', 'A', 'B', 'C', /*  90 -  99 */
	'D', 'E', 'F', 'G', 'H', 'I', 'J', 'K', 'L', 'M', /* 100 - 109 */
	'N', 'O', 'P', 'Q', 'R', 'S', 'T', 'U', 'V', 'W', /* 110 - 119 */
	'X', 'Y', 'Z',  -1,  -1,  -1,  -1,  -1,  -1,  -1, /* 120 - 129 */
};


/* Map a CP866 (DOS Cyrillic) byte to Unicode. The kernel's keyboard layout
 * tables are CP866, and iconv on ColibriOS has no table for it. */
static int nsk_cp866_to_ucs4(unsigned char c)
{
	if (c < 0x80) return c;
	if (c <= 0x9F) return 0x0410 + (c - 0x80);	/* А..Я */
	if (c >= 0xA0 && c <= 0xAF) return 0x0430 + (c - 0xA0); /* а..п */
	if (c >= 0xE0 && c <= 0xEF) return 0x0440 + (c - 0xE0); /* р..я */
	if (c == 0xF0) return 0x0401;			/* Ё */
	if (c == 0xF1) return 0x0451;			/* ё */
	/* The rest of CP866's top row: the Ukrainian and Belarusian letters
	 * the system's UA/BY layouts put on keys, and a few signs. Without
	 * them those keys typed nothing. */
	switch (c) {
	case 0xF2: return 0x0404;			/* Є */
	case 0xF3: return 0x0454;			/* є */
	case 0xF4: return 0x0407;			/* Ї */
	case 0xF5: return 0x0457;			/* ї */
	case 0xF6: return 0x040E;			/* Ў */
	case 0xF7: return 0x045E;			/* ў */
	case 0xF8: return 0x00B0;			/* ° */
	case 0xF9: return 0x2219;			/* ∙ */
	case 0xFA: return 0x00B7;			/* · */
	case 0xFB: return 0x221A;			/* √ */
	case 0xFC: return 0x2116;			/* № */
	case 0xFD: return 0x00A4;			/* ¤ */
	case 0xFE: return 0x25A0;			/* ■ */
	default: break;
	}
	return -1;					/* box-drawing etc */
}

/* The character the CURRENTLY SELECTED system layout puts on the key that just
 * fired, or -1 if it is a plain ASCII one.
 *
 * NetSurf puts the keyboard in scancode mode (libnsfb's kolibri_scancodes()),
 * which is what gives it key releases and the raw modifiers -- but the kernel
 * only applies the layout in ASCII mode, so the scancode->NSFB_KEY_ table in
 * libnsfb names Latin keys no matter which language the taskbar shows. Asking
 * fn26.2 for the live layout table is how Cedit and the rest of the system get
 * their national characters, so do the same here.
 *
 * Only non-ASCII results are honoured by the caller: everything Latin keeps
 * going through the static keymaps above, so no shortcut or punctuation
 * behaviour changes. */
static int nsk_layout_ucs4(fbtk_modifier_type mods)
{
	static unsigned char table[128];
	unsigned shifted;
	int scan = kolibri_last_scancode;

	if (scan <= 0 || scan >= 128)
		return -1;

	/* 1 = normal, 2 = shift. The tables are reloaded per keypress: the
	 * taskbar swaps them (fn21.2) the instant the language is switched. */
	shifted = (mods & (FBTK_MOD_LSHIFT | FBTK_MOD_RSHIFT)) ? 2 : 1;

	__asm__ __volatile__ ("int $0x40"
			      :
			      : "a"(26), "b"(2), "c"(shifted), "d"(table)
			      : "memory");

	return nsk_cp866_to_ucs4(table[scan]);
}


/* exported function documented in fbtk.h */
int
fbtk_keycode_to_ucs4(int code, fbtk_modifier_type mods)
{
	int ucs4 = -1;

	/* A national layout only ever adds characters ASCII cannot express;
	 * anything else is left to the tables below. */
	if ((mods & ~(FBTK_MOD_LSHIFT | FBTK_MOD_RSHIFT)) == 0) {
		int nat = nsk_layout_ucs4(mods);
		if (nat >= 0x80)
			return nat;
	}

	if (mods & FBTK_MOD_LSHIFT || mods & FBTK_MOD_RSHIFT) {
		if ((code >= 0) && (code < (int) NOF_ELEMENTS(sh_keymap)))
			ucs4 = sh_keymap[code];

	} else if (mods == FBTK_MOD_CLEAR) {
		if ((code >= 0) && (code < (int) NOF_ELEMENTS(keymap)))
			ucs4 = keymap[code];

	} else if (mods & FBTK_MOD_LCTRL || mods & FBTK_MOD_RCTRL) {
		switch (code) {
		case NSFB_KEY_a:
			ucs4 = NS_KEY_SELECT_ALL;
			break;

		case NSFB_KEY_c:
			ucs4 = NS_KEY_COPY_SELECTION;
			break;

		case NSFB_KEY_u:
			ucs4 = NS_KEY_DELETE_LINE;
			break;

		case NSFB_KEY_v:
			ucs4 = NS_KEY_PASTE;
			break;

		case NSFB_KEY_x:
			ucs4 = NS_KEY_CUT_SELECTION;
			break;

		case NSFB_KEY_z:
			ucs4 = NS_KEY_CLEAR_SELECTION;
			break;
		default:
			/* Every other Ctrl+<printable> used to answer -1 and
			 * never reached the page: Ctrl+S, Ctrl+B, Ctrl+/ in
			 * Monaco (tests/vscode) were simply dropped, since the
			 * DOM keydown that would carry them (key="s",
			 * ctrlKey=true) was never built. Hand the plain
			 * character over; html_keypress() declines the
			 * default insert while Ctrl is held, so a page that
			 * does not bind the chord loses nothing. */
			if (code >= 0 && code < (int) NOF_ELEMENTS(keymap) &&
			    keymap[code] >= 0x20 && keymap[code] < 0x7f) {
				ucs4 = keymap[code];
			}
			break;
		}
	}
	return ucs4;
}

/*
 * Local Variables:
 * c-basic-offset:8
 * End:
 */
