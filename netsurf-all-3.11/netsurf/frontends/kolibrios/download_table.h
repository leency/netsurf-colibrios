/* ------------------------------ */
/* GUI DOWNLOAD table for ColibriOS.                                        */
/* In-process downloader: fetched data is streamed straight to a file under */
/* nsk_download_dir (created on demand), with progress shown in the browser  */
/* window's status bar. No external helper, no modal window.                 */
/* ------------------------------ */

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <sys/ksys.h>          /* _ksys_mkdir (fn 70.9) */
#include "utils/errors.h"      /* nserror */
#include "utils/nsurl.h"       /* nsurl_access */
#include "desktop/download.h"  /* download_context_get_filename/url/total_length */
#include "netsurf/download.h"  /* struct gui_download_table (3.11 location) */
#include "kolibrios/gui.h"     /* nsk_download_dir, nsk_notify_show */
#include "kolibrios/kolibri_prof.h"  /* nsk_size_str */
#include "kolibrios/kolibri_debug.h" /* nsk_log */

#define KOLIBRI_DL_BUFSZ (64 * 1024)

/* File name length past which the "done" notification breaks the line after
   the size instead of running the whole sentence off the notification. */
#define KOLIBRI_DL_NAME_WRAP 35

/* Implemented in kolibrios/fb/gui.c (has access to the window's status bar). */
extern void kolibri_download_status(struct gui_window *gw, const char *text);
extern void kolibri_download_status_end(struct gui_window *gw);

struct gui_download_window {
	FILE *fp;
	struct gui_window *parent;
	char *iobuf;                 /* large stdio buffer -> fewer write calls */
	unsigned long total;         /* expected size, 0 if unknown             */
	unsigned long written;
	unsigned long shown;         /* last size we updated the status with     */
	char leaf[64];
	/* Directory (up to 255) + '/' + leaf. At 256 a long download_path
	 * silently truncated the file name (or, at the limit, named the
	 * directory itself). */
	char path[256 + 1 + 255 + 1];
};

/* Return a safe leaf file name (no directory separators) for the download. */
static const char *kolibri_dl_leafname(struct download_context *ctx)
{
	const char *name = download_context_get_filename(ctx);
	const char *slash;

	if (name == NULL || name[0] == '\0')
		return "download";

	slash = strrchr(name, '/');
	if (slash != NULL && slash[1] != '\0')
		name = slash + 1;
	slash = strrchr(name, '\\');
	if (slash != NULL && slash[1] != '\0')
		name = slash + 1;

	return name;
}

static void kolibri_dl_show(struct gui_download_window *dw)
{
	char msg[160];
	char got[24], all[24];

	/* No parent check: kolibri_download_status() paints on whichever tab
	   is on screen, which is what the user wants to see anyway, and the
	   window that started the download may be gone. */
	nsk_kb_str(dw->written, got, sizeof(got));
	if (dw->total > 0) {
		nsk_kb_str(dw->total, all, sizeof(all));
		sprintf(msg, "Downloading %s: %s / %s KB", dw->leaf, got, all);
	} else {
		sprintf(msg, "Downloading %s: %s KB", dw->leaf, got);
	}
	kolibri_download_status(dw->parent, msg);
}

struct gui_download_window *kolibri_create_download_window(struct download_context *ctx, struct gui_window *parent)
{
	struct gui_download_window *dw;
	const char *leaf = kolibri_dl_leafname(ctx);

	/* Make sure the download directory exists (ignore "already exists"). */
	_ksys_mkdir(nsk_download_dir);

	dw = calloc(1, sizeof(*dw));
	if (dw == NULL)
		return NULL;

	dw->parent = parent;
	dw->total = download_context_get_total_length(ctx);
	strncpy(dw->leaf, leaf, sizeof(dw->leaf) - 1);
	if (snprintf(dw->path, sizeof(dw->path), "%s/%s", nsk_download_dir,
		     leaf) >= (int) sizeof(dw->path)) {
		free(dw);
		return NULL;	/* would not be the file the user asked for */
	}

	dw->fp = fopen(dw->path, "wb");
	if (dw->fp == NULL) {
		free(dw);
		return NULL; /* core aborts the fetch cleanly */
	}

	/* Big stdio buffer so many small FETCH_DATA chunks coalesce into few
	   actual file writes -> much faster than per-chunk syscalls. */
	dw->iobuf = malloc(KOLIBRI_DL_BUFSZ);
	if (dw->iobuf != NULL)
		setvbuf(dw->fp, dw->iobuf, _IOFBF, KOLIBRI_DL_BUFSZ);

	{ char b[160]; snprintf(b, sizeof(b),
		"DL create %s total=%lu parent=%p -> %s\n",
		dw->leaf, dw->total, (void *)parent, dw->path);
	  nsk_log(b); }

	kolibri_dl_show(dw);
	return dw;
}


nserror kolibri_download_data(struct gui_download_window *dw, const char *data, unsigned int size)
{
	if (dw == NULL || dw->fp == NULL)
		return NSERROR_INVALID;

	if (size > 0) {
		if (fwrite(data, 1, size, dw->fp) != size)
			return NSERROR_SAVE_FAILED;
		dw->written += size;

		/* Update the status bar at most once per 64 KB to avoid redrawing
		   the status widget on every chunk. */
		if (dw->written - dw->shown >= 64 * 1024) {
			dw->shown = dw->written;
			kolibri_dl_show(dw);
		}
	}
	return NSERROR_OK;
}


static void kolibri_dl_close(struct gui_download_window *dw)
{
	if (dw->fp != NULL) {
		fflush(dw->fp);
		fclose(dw->fp);
		dw->fp = NULL;
	}
	free(dw->iobuf);
	free(dw);
}


void kolibri_download_error(struct gui_download_window *dw, const char *error_msg)
{
	if (dw == NULL)
		return;
	{ char b[220]; snprintf(b, sizeof(b),
		"DL error after %lu bytes: %s\n", dw->written,
		error_msg != NULL ? error_msg : "(no message)");
	  nsk_log(b); }

	kolibri_download_status(dw->parent, "Download failed");
	kolibri_download_status_end(dw->parent);
	kolibri_dl_close(dw);
}


void kolibri_download_done(struct gui_download_window *dw)
{
	char msg[400];
	char size[24];

	if (dw == NULL)
		return;

	nsk_size_str(dw->written, size, sizeof(size));

	{ char b[160]; snprintf(b, sizeof(b), "DL done %lu bytes -> %s\n",
		dw->written, dw->path); nsk_log(b); }

	sprintf(msg, "Saved %s (%s) to %s", dw->leaf, size, nsk_download_dir);
	kolibri_download_status(dw->parent, msg);
	kolibri_download_status_end(dw->parent);

	/* Also raise a system notification -- the status bar is easy to miss,
	   and the download may well finish on a tab the user has left. The
	   "t" key makes the first line the title. @notify does not wrap, so a
	   long file name gets the destination on a line of its own. */
	snprintf(msg, sizeof(msg),
		 "NetSurf\\n%s (%s)%ssaved to %s",
		 dw->leaf, size,
		 strlen(dw->leaf) > KOLIBRI_DL_NAME_WRAP ? "\\n" : " ",
		 nsk_download_dir);
	nsk_notify_show(msg, "tD");

	kolibri_dl_close(dw);
}


static struct gui_download_table kolibri_download_table = {
  .create = kolibri_create_download_window,
  .data = kolibri_download_data,
  .error = kolibri_download_error,
  .done = kolibri_download_done
};
