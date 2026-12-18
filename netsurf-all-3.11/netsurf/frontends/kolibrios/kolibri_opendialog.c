/*
 * OpenDialog (system file picker) wrapper for the ColibriOS frontend.
 *
 * proc_lib.obj follows the standard ColibriOS shared-library ABI: fn68.19
 * maps the COFF and returns its export table; the library's lib_init entry
 * must then be called with the host's memory allocators passed in
 * eax/ebx/ecx/edx (the dll.inc convention), each of which is a stdcall
 * function.  OpenDialog_init/OpenDialog_start themselves are stdcall taking
 * a pointer to the open_dialog block below, whose layout is fixed by the
 * library (see programs/develop/libraries/proc_lib in the ColibriOS tree).
 */

#include <string.h>
#include <stdlib.h>
#include <stdbool.h>

#include <libnsfb.h>

#include "kolibrios/framebuffer.h"
#include "kolibrios/kolibri_debug.h"
#include "kolibrios/kolibri_opendialog.h"

#define OD_PATH_MAX 4096

struct kolibri_dll_export {
	const char *name;
	void *fn;
};

typedef void (__attribute__((stdcall)) *od_proc)(void *dialog);

struct open_dialog {
	unsigned int type;		/* 0 open, 1 save, 2 select dir */
	char *procinfo;			/* 1024-byte scratch for fn9 */
	char *com_area_name;		/* shared-memory name for opendial */
	unsigned int com_area;		/* filled by the library */
	char *opendir_path;		/* scratch: dir the dialog browses */
	char *dir_default_path;		/* dir to start in */
	char *start_path;		/* path to the opendial binary */
	void (*draw_window)(void);	/* parent redraw callback */
	unsigned int status;		/* out: 0 cancel, 1 open, 2 save */
	char *openfile_path;		/* out: selected path */
	char *filename_area;		/* scratch: filename component */
	void *filter_area;		/* extension filter block */
	unsigned short x_size;
	unsigned short x_start;
	unsigned short y_size;
	unsigned short y_start;
} __attribute__((packed));

/* dll.inc-convention allocators handed to lib_init; all stdcall. */

static void * __attribute__((stdcall)) od_mem_alloc(unsigned int size)
{
	void *p;
	__asm__ __volatile__("int $0x40"
			     : "=a"(p) : "a"(68), "b"(12), "c"(size)
			     : "memory");
	return p;
}

static void __attribute__((stdcall)) od_mem_free(void *ptr)
{
	__asm__ __volatile__("int $0x40"
			     : : "a"(68), "b"(13), "c"(ptr)
			     : "memory");
}

static void * __attribute__((stdcall)) od_mem_realloc(void *ptr,
						      unsigned int size)
{
	void *p;
	__asm__ __volatile__("int $0x40"
			     : "=a"(p) : "a"(68), "b"(20), "c"(size), "d"(ptr)
			     : "memory");
	return p;
}

/* proc_lib never chain-loads another library, so a stub is enough. */
static int __attribute__((stdcall)) od_dll_load(void *import_table)
{
	(void)import_table;
	return 0;
}

/* OpenDialog_start runs its own event loop for our thread and dispatches the
 * OS redraw events to this callback.  The fbtk main loop is blocked meanwhile,
 * so without repainting here the browser window stays stale (and shows garbage
 * once the dialog is dragged over it).  Re-blit the existing screen surface --
 * no widget/core code runs, so this is safe to call re-entrantly. */
static void od_draw_window(void)
{
	framebuffer_repaint_screen();
}

static od_proc opendialog_init;
static od_proc opendialog_start;
static int od_load_state;	/* 0 not tried, 1 ok, -1 failed */

static struct kolibri_dll_export *kolibri_load_dll(const char *path)
{
	struct kolibri_dll_export *exports;
	__asm__ __volatile__("int $0x40"
			     : "=a"(exports) : "a"(68), "b"(19), "c"(path)
			     : "memory");
	return exports;
}

static void *kolibri_dll_getproc(struct kolibri_dll_export *exports,
				 const char *name)
{
	for (; exports->name != NULL; exports++)
		if (strcmp(exports->name, name) == 0)
			return exports->fn;
	return NULL;
}

static int od_ensure_loaded(void)
{
	struct kolibri_dll_export *exports;
	void *lib_init;

	if (od_load_state != 0)
		return od_load_state;
	od_load_state = -1;

	exports = kolibri_load_dll("/sys/lib/proc_lib.obj");
	if (exports == NULL) {
		debug_board_force_str("NS: opendialog: /sys/lib/proc_lib.obj not found\n");
		return od_load_state;
	}

	lib_init = kolibri_dll_getproc(exports, "lib_init");
	if (lib_init != NULL) {
		/* dll.inc convention: allocators in eax/ebx/ecx/edx. */
		unsigned int s0, s1, s2, s3;
		/* ebx/ecx/edx are inputs the callee is free to trash, so they
		 * have to be outputs too -- otherwise gcc keeps assuming they
		 * still hold the allocator addresses after the call. */
		__asm__ __volatile__("call *%[init]"
				     : "=a"(s0), "=b"(s1), "=c"(s2), "=d"(s3)
				     : [init]"m"(lib_init),
				       "0"(od_mem_alloc), "1"(od_mem_free),
				       "2"(od_mem_realloc), "3"(od_dll_load)
				     : "esi", "edi", "memory", "cc");
		(void)s0; (void)s1; (void)s2; (void)s3;
	}

	opendialog_init = kolibri_dll_getproc(exports, "OpenDialog_init");
	opendialog_start = kolibri_dll_getproc(exports, "OpenDialog_start");
	if (opendialog_init == NULL || opendialog_start == NULL) {
		debug_board_force_str("NS: opendialog: OpenDialog_* exports missing\n");
		return od_load_state;
	}

	od_load_state = 1;
	return od_load_state;
}

const char *kolibri_open_dialog(enum kolibri_od_mode mode)
{
	/* One static instance: the dialog is modal, and OpenDialog_init keeps
	 * pointers into these buffers between init and start. */
	static char procinfo[1024];
	static char opendir_path[OD_PATH_MAX];
	static char openfile_path[OD_PATH_MAX];
	static char filename_area[256];
	static char com_area_name[] = "FFFFFFFF_open_dialog";
	/* No extension filter.  size MUST be 0: proc_lib treats any non-zero
	 * size as "a filter is present" and raises the flag at com_area+4096,
	 * after which opendial's delete_unsupported_BDFE() matches every entry
	 * against an empty extension list and deletes the whole listing.  The
	 * resulting zero-entry directory makes sort_directory() underflow its
	 * file count to -1 and hand that to box_lib's sort_dir, which shreds
	 * opendial's heap -- the next 68.13 then page-faults inside the kernel's
	 * user_free().  The block itself must still exist and be readable. */
	static struct { unsigned int size; char end; }
		__attribute__((packed)) filter = { 0, 0 };
	static char dir_default[] = "/sys";
	static char start_path[] = "/sys/File managers/opendial";
	static struct open_dialog od;
	static int od_inited;

	if (od_ensure_loaded() != 1)
		return NULL;

	if (!od_inited) {
		memset(&od, 0, sizeof(od));
		od.procinfo = procinfo;
		od.com_area_name = com_area_name;
		od.opendir_path = opendir_path;
		od.dir_default_path = dir_default;
		od.start_path = start_path;
		od.draw_window = od_draw_window;
		od.openfile_path = openfile_path;
		od.filename_area = filename_area;
		od.filter_area = &filter;
		od.x_size = 420;
		od.x_start = 200;
		od.y_size = 320;
		od.y_start = 120;
		opendialog_init(&od);
		od_inited = 1;
	}

	od.type = (unsigned int)mode;
	od.status = 0;
	opendialog_start(&od);

	/* status: 1 = open confirmed, 2 = save confirmed, 0 = cancelled */
	if (od.status == 0 || openfile_path[0] == '\0')
		return NULL;
	return openfile_path;
}
