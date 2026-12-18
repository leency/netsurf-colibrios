/*
 * This file is part of libnsfb, http://www.netsurf-browser.org/
 * Licenced under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 *
 * External-memory surface: the pixels live in memory the caller owns (a
 * shared-memory area, in NetSurf's two-process ColibriOS build), input
 * events come from a caller-supplied routine and every update is reported
 * to the caller instead of being blitted anywhere. The surface itself
 * never talks to a display. See nsfb_extmem_ops in libnsfb.h.
 */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "libnsfb.h"
#include "libnsfb_plot.h"
#include "libnsfb_event.h"

#include "nsfb.h"
#include "surface.h"
#include "plot.h"

#define UNUSED(x) ((x) = (x))

static const struct nsfb_extmem_ops *extmem_ops;

void nsfb_extmem_set_ops(const struct nsfb_extmem_ops *ops)
{
    extmem_ops = ops;
}

static int extmem_defaults(nsfb_t *nsfb)
{
    nsfb->width = 0;
    nsfb->height = 0;
    nsfb->format = NSFB_FMT_XBGR8888;

    select_plotters(nsfb);

    return 0;
}

static int
extmem_set_geometry(nsfb_t *nsfb, int width, int height,
                    enum nsfb_format_e format)
{
    uint8_t *base;
    int stride = 0, max_w = 0, max_h = 0;

    if (extmem_ops == NULL || extmem_ops->frame == NULL)
        return -1;

    base = extmem_ops->frame(&stride, &max_w, &max_h);
    if (base == NULL || stride <= 0)
        return -1;

    if (width > 0)
        nsfb->width = width;
    if (height > 0)
        nsfb->height = height;
    if (format != NSFB_FMT_ANY)
        nsfb->format = format;

    /* The area is fixed; a geometry beyond it is clamped, never grown.
     * The caller learns the accepted size from the geometry hook. */
    if (nsfb->width > max_w)
        nsfb->width = max_w;
    if (nsfb->height > max_h)
        nsfb->height = max_h;
    if (nsfb->width <= 0 || nsfb->height <= 0)
        return -1;

    if (select_plotters(nsfb) == false)
        return -1;

    nsfb->ptr = base;
    nsfb->linelen = stride;

    if (extmem_ops->geometry != NULL)
        extmem_ops->geometry(nsfb->width, nsfb->height);

    return 0;
}

static int extmem_initialise(nsfb_t *nsfb)
{
    if (nsfb->ptr == NULL)
        return -1;
    return 0;
}

static int extmem_finalise(nsfb_t *nsfb)
{
    /* Not ours to free. */
    nsfb->ptr = NULL;
    return 0;
}

static bool extmem_input(nsfb_t *nsfb, nsfb_event_t *event, int timeout)
{
    UNUSED(nsfb);
    if (extmem_ops == NULL || extmem_ops->input == NULL)
        return false;
    return extmem_ops->input(event, timeout);
}

static int extmem_claim(nsfb_t *nsfb, nsfb_bbox_t *box)
{
    UNUSED(nsfb);
    UNUSED(box);
    return 0;
}

static int extmem_cursor(nsfb_t *nsfb, struct nsfb_cursor_s *cursor)
{
    UNUSED(nsfb);
    UNUSED(cursor);
    return true;
}

static int extmem_update(nsfb_t *nsfb, nsfb_bbox_t *box)
{
    nsfb_bbox_t all;

    if (extmem_ops == NULL || extmem_ops->update == NULL)
        return 0;

    if (box == NULL) {
        all.x0 = 0;
        all.y0 = 0;
        all.x1 = nsfb->width;
        all.y1 = nsfb->height;
        box = &all;
    }
    extmem_ops->update(box);
    return 0;
}

const nsfb_surface_rtns_t extmem_rtns = {
    .defaults = extmem_defaults,
    .initialise = extmem_initialise,
    .finalise = extmem_finalise,
    .input = extmem_input,
    .claim = extmem_claim,
    .update = extmem_update,
    .cursor = extmem_cursor,
    .geometry = extmem_set_geometry,
};

NSFB_SURFACE_DEF(extmem, NSFB_SURFACE_EXTMEM, &extmem_rtns)

/*
 * Local variables:
 *  c-basic-offset: 4
 *  tab-width: 8
 * End:
 */
