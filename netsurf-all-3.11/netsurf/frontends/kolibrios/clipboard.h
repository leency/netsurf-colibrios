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

#ifndef NETSURF_FB_CLIPBOARD_H
#define NETSURF_FB_CLIPBOARD_H

extern struct gui_clipboard_table *framebuffer_clipboard_table;

/* The ColibriOS system clipboard (fn 54), shared with core textareas and
 * page selections. The get()-returned buffer is NOT NUL-terminated: always
 * use the returned length. */
char *kolibri_clipboard_get_text(size_t *length);
void kolibri_clipboard_set_text(const char *buffer, size_t length);

#endif
