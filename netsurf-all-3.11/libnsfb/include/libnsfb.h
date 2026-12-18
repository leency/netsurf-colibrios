/*
 * Copyright 2009 Vincent Sanders <vince@simtec.co.uk>
 *
 * This file is part of libnsfb, http://www.netsurf-browser.org/
 * Licenced under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 *
 * This is the exported interface for the libnsfb graphics library. 
 */

#ifndef _LIBNSFB_H
#define _LIBNSFB_H 1

#include <stdint.h>

typedef struct nsfb_palette_s nsfb_palette_t;
typedef struct nsfb_cursor_s nsfb_cursor_t;
typedef struct nsfb_s nsfb_t;
typedef struct nsfb_event_s nsfb_event_t;

/** co-ordinate for plotting operations */
typedef struct nsfb_point_s {
    int x;
    int y;
} nsfb_point_t;

/** bounding box for plotting operations */
typedef struct nsfb_bbox_s {
    int x0;
    int y0;
    int x1;
    int y1;
} nsfb_bbox_t;

/** The type of framebuffer surface. */
enum nsfb_type_e {
    NSFB_SURFACE_NONE = 0, /**< No surface */
    NSFB_SURFACE_SDL, /**< SDL surface */
    NSFB_SURFACE_X, /**< X windows surface */
    NSFB_SURFACE_WL, /**< Wayland surface */
    NSFB_SURFACE_VNC, /**< VNC surface */
    NSFB_SURFACE_LINUX, /**< Linux framebuffer surface */
    NSFB_SURFACE_ABLE, /**< ABLE framebuffer surface */
    NSFB_SURFACE_RAM, /**< RAM surface */
    NSFB_SURFACE_KOLIBRI, /**< ColibriOS window surface [32 bpp] */
    NSFB_SURFACE_EXTMEM, /**< Caller-owned memory, caller-supplied input/update */
    NSFB_SURFACE_COUNT, /**< The number of surface kinds */
};

/** Hooks for the EXTMEM surface: a framebuffer whose pixels, input and
 * update notification all belong to the caller. NetSurf's ColibriOS
 * frontend uses it for the page process of a two-process browser: the
 * pixels are a shared-memory area, input is a ring filled by the window
 * process, and an update is a damage rectangle posted back to it.
 * Set with nsfb_extmem_set_ops() BEFORE nsfb_set_geometry(). */
struct nsfb_extmem_ops {
    /** The pixel area: base pointer, row stride in bytes and the largest
     * geometry it can hold. 32bpp only. */
    uint8_t *(*frame)(int *stride, int *max_w, int *max_h);
    /** The surface geometry changed (after a resize was accepted). */
    void (*geometry)(int width, int height);
    /** Same contract as a surface's input routine: fill *event and return
     * true, or return false after at most timeout ms (-1 = forever). */
    bool (*input)(struct nsfb_event_s *event, int timeout);
    /** A box of the frame was plotted and is ready to be shown. */
    void (*update)(const nsfb_bbox_t *box);
};

void nsfb_extmem_set_ops(const struct nsfb_extmem_ops *ops);

enum nsfb_format_e {
    NSFB_FMT_ANY = 0, /* No specific format - use surface default */
    NSFB_FMT_XBGR8888, /* 32bpp Blue Green Red */
    NSFB_FMT_XRGB8888, /* 32bpp Red Green Blue */
    NSFB_FMT_ABGR8888, /* 32bpp Alpha Blue Green Red */
    NSFB_FMT_ARGB8888, /* 32bpp Alpha Red Green Blue */
    NSFB_FMT_RGB888, /* 24 bpp Alpha Red Green Blue */
    NSFB_FMT_ARGB1555, /* 16 bpp 555 */ 
    NSFB_FMT_RGB565, /* 16 bpp 565 */ 
    NSFB_FMT_I8, /* 8bpp indexed */
    NSFB_FMT_I4, /* 4bpp indexed */
    NSFB_FMT_I1, /* black and white */
};

/** Callback for surface enumeration
 *
 * @param The context you gave for the enumeration
 * @param The name of a surface registered with libnsfb
 * @param The type of that surface for use with ::nsfb_new
 */
typedef void (*surface_enumeration_cb)(void *, const char *, enum nsfb_type_e);

/** Enumerate surface types registered with libnsfb
 *
 * @param cb The callback to call with each surface
 * @param context The context to pass to the enumeration callback
 */
void nsfb_enumerate_surface_types(surface_enumeration_cb cb, void *context);

/** Select frontend type from a name.
 * 
 * @param name The name to select a frontend.
 * @return The surface type or NSFB_SURFACE_NONE if frontend with specified 
 *         name was not available
 */
enum nsfb_type_e nsfb_type_from_name(const char *name);

/** Create a nsfb context.
 *
 * This creates a framebuffer surface context.
 *
 * @param surface_type The type of surface to create a context for.
 */
nsfb_t *nsfb_new(const enum nsfb_type_e surface_type);

/** Initialise selected surface context.
 *
 * @param nsfb The context returned from ::nsfb_init
 */
int nsfb_init(nsfb_t *nsfb);

/** Free nsfb context.
 *
 * This shuts down and releases all resources associated with an nsfb context.
 *
 * @param nsfb The context returned from ::nsfb_new to free
 */
int nsfb_free(nsfb_t *nsfb);

/** Claim an area of screen to be redrawn.
 *
 * Informs the nsfb library that an area of screen will be directly
 * updated by the user program. This is neccisarry so the library can
 * ensure the soft cursor plotting is correctly handled. After the
 * update has been perfomed ::nsfb_update should be called.
 *
 * @param box The bounding box of the area which might be altered.
 */
int nsfb_claim(nsfb_t *nsfb, nsfb_bbox_t *box);

/** Update an area of screen which has been redrawn.
 *
 * Informs the nsfb library that an area of screen has been directly
 * updated by the user program. Some surfaces only show the update on
 * notification. The area updated does not neccisarrily have to
 * corelate with a previous ::nsfb_claim bounding box, however if the
 * redrawn area is larger than the claimed area pointer plotting
 * artifacts may occour.
 *
 * @param box The bounding box of the area which has been altered.
 */
int nsfb_update(nsfb_t *nsfb, nsfb_bbox_t *box);

/** Obtain the geometry of a nsfb context.
 *
 * @param width a variable to store the framebuffer width in or NULL
 * @param height a variable to store the framebuffer height in or NULL
 * @param format a variable to store the framebuffer format in or NULL
 */
int nsfb_get_geometry(nsfb_t *nsfb, int *width, int *height, enum nsfb_format_e *format);

/** Alter the geometry of a surface
 *
 * @param nsfb The context to alter.
 * @param width The new display width.
 * @param height The new display height.
 * @param format The desired surface format.
 */
int nsfb_set_geometry(nsfb_t *nsfb, int width, int height, enum nsfb_format_e format);

/** Set parameters a surface
 *
 * Some surface types can take additional parameters for
 * attributes. For example the linux surface uses this to allow the
 * setting of a different output device
 *
 * @param nsfb The surface to alter.
 * @param parameters The parameters for the surface.
 */
int nsfb_set_parameters(nsfb_t *nsfb, const char *parameters);

/** Obtain the buffer memory base and stride. 
 *
 * @param nsfb The context to read.
 */
int nsfb_get_buffer(nsfb_t *nsfb, uint8_t **ptr, int *linelen);

/** Dump the surface to fd in PPM format  
 */
bool nsfb_dump(nsfb_t *nsfb, int fd);


#endif

/*
 * Local variables:
 *  c-basic-offset: 4
 *  tab-width: 8
 * End:
 */
