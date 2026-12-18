#ifndef KOLIBRI_CURSORS_H
#define KOLIBRI_CURSORS_H

/* Load res/cursors/*.png as native ColibriOS hardware cursors. Call once at
 * startup, after respaths is set. */
void kolibri_load_cursors(void);

/* Switch the window's cursor to the given gui_pointer_shape (fn 37.5). */
void kolibri_gui_set_pointer(int shape);

/* Re-assert the current cursor after a window redraw (fn 0 resets it). */
void kolibri_reapply_cursor(void);

#endif /* KOLIBRI_CURSORS_H */
