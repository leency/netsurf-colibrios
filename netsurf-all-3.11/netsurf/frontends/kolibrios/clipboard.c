/*
 * Copyright 2012 Michael Drake <tlsa@netsurf-browser.org>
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

/** \file
  * nsfb internal clipboard handling
  */

#include <assert.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>

#include <sys/ksys.h>   /* ColibriOS system clipboard (fn 54) */

#include "utils/log.h"
#include "netsurf/browser_window.h"
#include "netsurf/clipboard.h"

#include "kolibrios/gui.h"
#include "kolibrios/clipboard.h"

/* ColibriOS clipboard slot layout: dword total-size (incl. this 12-byte
 * header), dword type, dword charset, then the UTF-8 data bytes. */
#define KOS_CLIP_HDR 12


static struct gui_clipboard {
	char *buffer;
	size_t buffer_len;
	size_t length;
} gui_clipboard;

/* The upper halves of the two code pages ColibriOS apps put on the
 * clipboard, as Unicode. CP866 is the system's own (what the C-- library's
 * Clipboard__CopyText stamps on every slot); CP1251 is Windows Cyrillic. */
static const uint16_t nsk_cp866_hi[128] = {
	0x0410,0x0411,0x0412,0x0413,0x0414,0x0415,0x0416,0x0417,
	0x0418,0x0419,0x041A,0x041B,0x041C,0x041D,0x041E,0x041F,
	0x0420,0x0421,0x0422,0x0423,0x0424,0x0425,0x0426,0x0427,
	0x0428,0x0429,0x042A,0x042B,0x042C,0x042D,0x042E,0x042F,
	0x0430,0x0431,0x0432,0x0433,0x0434,0x0435,0x0436,0x0437,
	0x0438,0x0439,0x043A,0x043B,0x043C,0x043D,0x043E,0x043F,
	0x2591,0x2592,0x2593,0x2502,0x2524,0x2561,0x2562,0x2556,
	0x2555,0x2563,0x2551,0x2557,0x255D,0x255C,0x255B,0x2510,
	0x2514,0x2534,0x252C,0x251C,0x2500,0x253C,0x255E,0x255F,
	0x255A,0x2554,0x2569,0x2566,0x2560,0x2550,0x256C,0x2567,
	0x2568,0x2564,0x2565,0x2559,0x2558,0x2552,0x2553,0x256B,
	0x256A,0x2518,0x250C,0x2588,0x2584,0x258C,0x2590,0x2580,
	0x0440,0x0441,0x0442,0x0443,0x0444,0x0445,0x0446,0x0447,
	0x0448,0x0449,0x044A,0x044B,0x044C,0x044D,0x044E,0x044F,
	0x0401,0x0451,0x0404,0x0454,0x0407,0x0457,0x040E,0x045E,
	0x00B0,0x2219,0x00B7,0x221A,0x2116,0x00A4,0x25A0,0x00A0,
};

static const uint16_t nsk_cp1251_hi[128] = {
	0x0402,0x0403,0x201A,0x0453,0x201E,0x2026,0x2020,0x2021,
	0x20AC,0x2030,0x0409,0x2039,0x040A,0x040C,0x040B,0x040F,
	0x0452,0x2018,0x2019,0x201C,0x201D,0x2022,0x2013,0x2014,
	0xFFFD,0x2122,0x0459,0x203A,0x045A,0x045C,0x045B,0x045F,
	0x00A0,0x040E,0x045E,0x0408,0x00A4,0x0490,0x00A6,0x00A7,
	0x0401,0x00A9,0x0404,0x00AB,0x00AC,0x00AD,0x00AE,0x0407,
	0x00B0,0x00B1,0x0406,0x0456,0x0491,0x00B5,0x00B6,0x00B7,
	0x0451,0x2116,0x0454,0x00BB,0x0458,0x0405,0x0455,0x0457,
	0x0410,0x0411,0x0412,0x0413,0x0414,0x0415,0x0416,0x0417,
	0x0418,0x0419,0x041A,0x041B,0x041C,0x041D,0x041E,0x041F,
	0x0420,0x0421,0x0422,0x0423,0x0424,0x0425,0x0426,0x0427,
	0x0428,0x0429,0x042A,0x042B,0x042C,0x042D,0x042E,0x042F,
	0x0430,0x0431,0x0432,0x0433,0x0434,0x0435,0x0436,0x0437,
	0x0438,0x0439,0x043A,0x043B,0x043C,0x043D,0x043E,0x043F,
	0x0440,0x0441,0x0442,0x0443,0x0444,0x0445,0x0446,0x0447,
	0x0448,0x0449,0x044A,0x044B,0x044C,0x044D,0x044E,0x044F,
};

/* Transcode a code-page clipboard slot to UTF-8. Unknown charset values are
 * read as CP866, the system default. Result is malloc'd; NULL on OOM. */
static char *nsk_cp_to_utf8(const unsigned char *s, size_t n, int cs,
		size_t *out_len)
{
	const uint16_t *hi = (cs == KSYS_CLIP_CP1251) ? nsk_cp1251_hi
						      : nsk_cp866_hi;
	char *out = malloc(n * 3 + 1);
	size_t i, o = 0;

	if (out == NULL)
		return NULL;
	for (i = 0; i < n; i++) {
		unsigned c = s[i];

		if (c == 0)
			break;			/* apps pad with a NUL */
		if (c >= 0x80)
			c = hi[c - 0x80];
		if (c < 0x80) {
			out[o++] = (char) c;
		} else if (c < 0x800) {
			out[o++] = (char) (0xC0 | (c >> 6));
			out[o++] = (char) (0x80 | (c & 0x3F));
		} else {
			out[o++] = (char) (0xE0 | (c >> 12));
			out[o++] = (char) (0x80 | ((c >> 6) & 0x3F));
			out[o++] = (char) (0x80 | (c & 0x3F));
		}
	}
	out[o] = '\0';
	*out_len = o;
	return out;
}


/**
 * Core asks front end for clipboard contents.
 *
 * \param  buffer  UTF-8 text, allocated by front end, ownership yeilded to core
 * \param  length  Byte length of UTF-8 text in buffer
 */
static void gui_get_clipboard(char **buffer, size_t *length)
{
	int nslots;

	*buffer = NULL;
	*length = 0;

	/* Prefer the system clipboard so paste works across ColibriOS apps. */
	nslots = _ksys_clip_num();
	if (nslots > 0) {
		char *slot = _ksys_clip_get(nslots - 1); /* most recent slot */
		/* fn 54.1 returns 1 or -1 on error, otherwise a heap pointer
		 * that must be released with _ksys_free (68.13). */
		if (slot != NULL && slot != (char *)1 && slot != (char *)-1) {
			int total = *(int *)(slot);        /* +0: slot size */
			int type  = *(int *)(slot + 4);    /* +4: data type */
			int cs    = *(int *)(slot + 8);    /* +8: charset */
			int datalen = total - KOS_CLIP_HDR;
			if (type == KSYS_CLIP_TEXT && datalen > 0 &&
			    datalen < 16 * 1024 * 1024) {
				if (cs == KSYS_CLIP_UTF8) {
					*buffer = malloc(datalen);
					if (*buffer != NULL) {
						memcpy(*buffer,
						       slot + KOS_CLIP_HDR,
						       datalen);
						*length = datalen;
					}
				} else {
					/* CP866 (the system default, what
					 * every C-- app and the editors
					 * write) or CP1251: handed to the
					 * core as UTF-8 unchanged, every
					 * byte above 0x7f was an invalid
					 * sequence and Cyrillic pasted as
					 * garbage. */
					*buffer = nsk_cp_to_utf8(
						(const unsigned char *)
							slot + KOS_CLIP_HDR,
						(size_t) datalen, cs, length);
				}
			}
			_ksys_free(slot);
			if (*buffer != NULL)
				return;
		}
	}

	/* Fall back to our own last-copied text. */
	if (gui_clipboard.length > 0 && gui_clipboard.buffer != NULL) {
		*buffer = malloc(gui_clipboard.length);
		if (*buffer != NULL) {
			memcpy(*buffer, gui_clipboard.buffer,
					gui_clipboard.length);
			*length = gui_clipboard.length;
		}
	}
}


/**
 * Core tells front end to put given text in clipboard
 *
 * \param  buffer    UTF-8 text, owned by core
 * \param  length    Byte length of UTF-8 text in buffer
 * \param  styles    Array of styles given to text runs, owned by core, or NULL
 * \param  n_styles  Number of text run styles in array
 */
static void gui_set_clipboard(const char *buffer, size_t length,
		nsclipboard_styles styles[], int n_styles)
{
	if (gui_clipboard.buffer_len < length + 1) {
		/* Make buffer big enough */
		char *new_buff;

		new_buff = realloc(gui_clipboard.buffer, length + 1);
		if (new_buff == NULL)
			return;

		gui_clipboard.buffer = new_buff;
		gui_clipboard.buffer_len = length + 1;
	}

	gui_clipboard.length = 0;

	memcpy(gui_clipboard.buffer, buffer, length);
	gui_clipboard.length = length;
	gui_clipboard.buffer[gui_clipboard.length] = '\0';

	/* Publish to the system clipboard so other ColibriOS apps (and our own
	 * URL bar) can paste what was copied here. NetSurf hands us UTF-8. */
	if (length > 0) {
		char *cb = malloc(length + KOS_CLIP_HDR);
		if (cb != NULL) {
			*(int *)(cb)     = (int)(length + KOS_CLIP_HDR);
			*(int *)(cb + 4) = KSYS_CLIP_TEXT;
			*(int *)(cb + 8) = KSYS_CLIP_UTF8;
			memcpy(cb + KOS_CLIP_HDR, buffer, length);
			/* The kernel keeps every slot ever set (1024 of them,
			 * system-wide) and refuses the next with 1: pop the
			 * oldest-on-top and retry once, rather than have other
			 * apps paste the stale slot for the rest of the
			 * session. */
			if (_ksys_clip_set((int)(length + KOS_CLIP_HDR), cb)
					!= 0) {
				_ksys_clip_pop();
				_ksys_clip_set((int)(length + KOS_CLIP_HDR), cb);
			}
			free(cb);
		}
	}
}

/* Non-static accessors so fbtk widgets (e.g. the URL bar) share the same
 * system clipboard as core textareas/page selections. */
char *kolibri_clipboard_get_text(size_t *length)
{
	char *buffer = NULL;
	size_t len = 0;
	gui_get_clipboard(&buffer, &len);
	if (length != NULL)
		*length = len;
	return buffer;
}

void kolibri_clipboard_set_text(const char *buffer, size_t length)
{
	gui_set_clipboard(buffer, length, NULL, 0);
}

static struct gui_clipboard_table clipboard_table = {
	.get = gui_get_clipboard,
	.set = gui_set_clipboard,
};

struct gui_clipboard_table *framebuffer_clipboard_table = &clipboard_table;
