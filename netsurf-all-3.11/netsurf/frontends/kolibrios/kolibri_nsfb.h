#ifndef KOLIBRI_NSFB_H
#define KOLIBRI_NSFB_H

/* What the frontend reaches directly in libnsfb: the ColibriOS surface
 * (libnsfb/src/surface/kolibri.c) and surface registration. Not in any
 * installed libnsfb header. */

#include <stdint.h>
#include <libnsfb.h>

struct nsfb_surface_rtns_s;
void _nsfb_register_surface(const enum nsfb_type_e type,
			    const struct nsfb_surface_rtns_s *rtns,
			    const char *name);
extern const struct nsfb_surface_rtns_s ram_rtns;
extern const struct nsfb_surface_rtns_s extmem_rtns;
extern const struct nsfb_surface_rtns_s kolibri_rtns;

extern int kolibri_win_x, kolibri_win_y;
extern int kolibri_borderless;
extern int kolibri_last_scancode;
extern int kolibri_lmb_press_was_double;
extern int kolibri_syscolours_changed;
/* How long the last button transition sat between being sampled and
 * being delivered. */
extern unsigned nsk_btn_lag_ms;

void kolibri_set_wanted_events(uint32_t ev);
void kolibri_updates_begin(void);
void kolibri_updates_end(nsfb_t *nsfb);
void kolibri_fb_redraw(nsfb_t *nsfb);
void kolibri_window_furniture(int *w, int *h);
void kolibri_set_caption_holes(const short (*r)[4], int n);
void kolibri_canvas_dtext(int x, int y, unsigned int font, uint32_t colour,
			  const char *text);

#endif
