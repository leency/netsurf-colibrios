/*
 * System file-picker for the ColibriOS frontend.
 *
 * Wraps the stock OpenDialog component: /sys/lib/proc_lib.obj is loaded at
 * runtime (fn68.19) and its OpenDialog_init/OpenDialog_start entry points
 * spawn /sys/File managers/opendial as a child process.  The call blocks
 * until the dialog closes, which is the behaviour we want for a modal
 * <input type=file> picker.
 */

#ifndef KOLIBRI_OPENDIALOG_H
#define KOLIBRI_OPENDIALOG_H

enum kolibri_od_mode {
	KOLIBRI_OD_OPEN = 0,
	KOLIBRI_OD_SAVE = 1,
	KOLIBRI_OD_SELECT_DIR = 2,
};

/*
 * Show the system file dialog.  Returns the selected path (a pointer to a
 * static buffer, valid until the next call) or NULL on cancel / if
 * proc_lib.obj or opendial are missing.
 */
const char *kolibri_open_dialog(enum kolibri_od_mode mode);

#endif
