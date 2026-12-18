/*
 * Copyright 2009 Vincent Sanders <vince@simtec.co.uk>
 * Copyright 2010 Michael Drake <tlsa@netsurf-browser.org>
 *
 * This file is part of libnsfb, http://www.netsurf-browser.org/
 * Licenced under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 */

#include "common.c"

static bool fill(nsfb_t *nsfb, nsfb_bbox_t *rect, nsfb_colour_t c)
{
        int w;
        uint32_t *pvid;
        uint32_t ent;
        uint32_t llen;
        uint32_t width;
        uint32_t height;
        uint32_t alpha = c & 0xFF000000;

        if (!nsfb_plot_clip_ctx(nsfb, rect))
                return true; /* fill lies outside current clipping region */

        /* Translucent fill: blend the colour over the existing pixels, the
         * same way the glyph and bitmap plotters do. The top byte is straight
         * alpha (0xFF = opaque), BUT 0x00 is treated as opaque too: fill
         * historically ignored this byte, so legacy callers pass colours with
         * a zero top byte and expect an opaque fill. A caller wanting a no-op
         * simply skips the call for a fully transparent colour. */
        if (alpha != 0xFF000000 && alpha != 0) {
                width = rect->x1 - rect->x0;
                height = rect->y1 - rect->y0;
                llen = (nsfb->linelen >> 2) - width;
                pvid = get_xy_loc(nsfb, rect->x0, rect->y0);

                while (height-- > 0) {
                        w = width;
                        while (w-- > 0) {
                                *pvid = colour_to_pixel(nsfb,
                                        nsfb_plot_ablend(c,
                                        pixel_to_colour(nsfb, *pvid)));
                                pvid++;
                        }
                        pvid += llen;
                }

                return true;
        }

        ent = colour_to_pixel(nsfb, c);
        width = rect->x1 - rect->x0;
        height = rect->y1 - rect->y0;
        llen = (nsfb->linelen >> 2) - width;

        pvid = get_xy_loc(nsfb, rect->x0, rect->y0);

        while (height-- > 0) {
                w = width;
                while (w >= 16) {
                       *pvid++ = ent; *pvid++ = ent;
                       *pvid++ = ent; *pvid++ = ent;
                       *pvid++ = ent; *pvid++ = ent;
                       *pvid++ = ent; *pvid++ = ent;
                       *pvid++ = ent; *pvid++ = ent;
                       *pvid++ = ent; *pvid++ = ent;
                       *pvid++ = ent; *pvid++ = ent;
                       *pvid++ = ent; *pvid++ = ent;
                       w-=16;
                }
                while (w >= 4) {
                       *pvid++ = ent; *pvid++ = ent;
                       *pvid++ = ent; *pvid++ = ent;
                       w-=4;
                }
                while (w > 0) {
                       *pvid++ = ent;
                       w--;
                }
                pvid += llen;
        }

        return true;
}

/*
 * Local Variables:
 * c-basic-offset:8
 * End:
 */
