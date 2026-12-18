/*
 * Copyright 2026 NetSurf KolibriOS port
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

/**
 * \file
 * PE DLL loader (see kolibri_pedll.h).
 *
 * The mapping and relocation follow the SDK's newlib/libc/pe/loader.c, which
 * is what loads osmesa.dll and friends for applications on libc.dll. Two
 * things differ on purpose: imports are bound through a callback instead of
 * by loading further DLLs, and every offset read from the file is checked
 * against the image -- a truncated copy on the disk should fail the load,
 * not the browser.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <sys/ksys.h>

#include "kolibrios/kolibri_pedll.h"
#include "kolibrios/findfile.h"

/* ---- PE/COFF structures ------------------------------------------------ *
 *
 * As laid out by the Microsoft PE/COFF specification. There is no
 * <windows.h> here and the SDK's pe.h is private to its libc. Every field is
 * naturally aligned, so no packing is involved (which on this mingw-flavoured
 * compiler would need -mno-ms-bitfields to mean anything).
 */

struct pe_dos {
	uint16_t e_magic;
	uint8_t e_pad[58];
	uint32_t e_lfanew;
};

struct pe_file {
	uint16_t machine;
	uint16_t sections;
	uint32_t timestamp;
	uint32_t symtab;
	uint32_t symbols;
	uint16_t opt_size;
	uint16_t flags;
};

struct pe_dir {
	uint32_t rva;
	uint32_t size;
};

struct pe_opt {
	uint16_t magic;
	uint8_t linker_major;
	uint8_t linker_minor;
	uint32_t code_size;
	uint32_t data_size;
	uint32_t bss_size;
	uint32_t entry;
	uint32_t code_base;
	uint32_t data_base;
	uint32_t image_base;
	uint32_t section_align;
	uint32_t file_align;
	uint16_t os_major;
	uint16_t os_minor;
	uint16_t image_major;
	uint16_t image_minor;
	uint16_t subsys_major;
	uint16_t subsys_minor;
	uint32_t win32_version;
	uint32_t image_size;
	uint32_t headers_size;
	uint32_t checksum;
	uint16_t subsystem;
	uint16_t dll_flags;
	uint32_t stack_reserve;
	uint32_t stack_commit;
	uint32_t heap_reserve;
	uint32_t heap_commit;
	uint32_t loader_flags;
	uint32_t dir_count;
	struct pe_dir dir[16];
};

struct pe_section {
	char name[8];
	uint32_t vsize;
	uint32_t rva;
	uint32_t raw_size;
	uint32_t raw_ptr;
	uint32_t reloc_ptr;
	uint32_t lines_ptr;
	uint16_t relocs;
	uint16_t lines;
	uint32_t flags;
};

struct pe_import {
	uint32_t lookup;	/* OriginalFirstThunk */
	uint32_t timestamp;
	uint32_t forwarder;
	uint32_t name;
	uint32_t iat;		/* FirstThunk */
};

struct pe_export {
	uint32_t flags;
	uint32_t timestamp;
	uint16_t major;
	uint16_t minor;
	uint32_t name;
	uint32_t ordinal_base;
	uint32_t functions;
	uint32_t names;
	uint32_t function_rvas;
	uint32_t name_rvas;
	uint32_t name_ordinals;
};

struct pe_reloc_block {
	uint32_t rva;
	uint32_t size;
};

/* Compile-time size checks, C99 style: a negative array size stops the
 * build if a layout above is wrong. */
typedef char pe_check_dos[sizeof(struct pe_dos) == 64 ? 1 : -1];
typedef char pe_check_file[sizeof(struct pe_file) == 20 ? 1 : -1];
typedef char pe_check_opt[sizeof(struct pe_opt) == 224 ? 1 : -1];
typedef char pe_check_sec[sizeof(struct pe_section) == 40 ? 1 : -1];
typedef char pe_check_imp[sizeof(struct pe_import) == 20 ? 1 : -1];
typedef char pe_check_exp[sizeof(struct pe_export) == 40 ? 1 : -1];

#define PE_MZ           0x5a4d
#define PE_SIGNATURE    0x00004550
#define PE_I386         0x014c
#define PE_FLAG_DLL     0x2000
#define PE_OPT32        0x010b
#define PE_DIR_EXPORT   0
#define PE_DIR_IMPORT   1
#define PE_DIR_RELOC    5
#define PE_REL_ABSOLUTE 0
#define PE_REL_HIGHLOW  3
#define PE_ORDINAL_FLAG 0x80000000u

struct nsk_pedll {
	uint8_t *base;
	uint32_t size;
	const struct pe_export *exp;
	uint32_t exp_rva;
	uint32_t exp_size;
	unsigned imports;
};


/** Pointer to \a len bytes at \a rva inside the image, or NULL if any of
 * them falls outside it. */
static void *pe_at(const struct nsk_pedll *d, uint32_t rva, uint32_t len)
{
	if (rva > d->size || len > d->size - rva) {
		return NULL;
	}
	return d->base + rva;
}

/** NUL-terminated string at \a rva, or NULL if it runs off the image. */
static const char *pe_str(const struct nsk_pedll *d, uint32_t rva)
{
	const char *s = pe_at(d, rva, 1);

	if (s == NULL || memchr(s, '\0', d->size - rva) == NULL) {
		return NULL;
	}
	return s;
}


/**
 * Copy the headers and sections of \a raw into a fresh image.
 */
static bool pe_map(struct nsk_pedll *d, const uint8_t *raw, size_t raw_len,
		const struct pe_opt *opt, const struct pe_section *sec,
		unsigned nsec, char *why, size_t why_len)
{
	unsigned i;

	d->size = opt->image_size;
	d->base = _ksys_alloc(d->size);
	if (d->base == NULL) {
		snprintf(why, why_len, "no memory for a %u-byte image",
			 (unsigned) d->size);
		return false;
	}

	/* fn68.12 hands out fresh pages, but .bss is only ever the tail of a
	 * section past its raw data, and "fresh" is not a promise this file
	 * wants to rest on. */
	memset(d->base, 0, d->size);

	if (opt->headers_size > raw_len || opt->headers_size > d->size) {
		snprintf(why, why_len, "headers overrun the file");
		return false;
	}
	memcpy(d->base, raw, opt->headers_size);

	for (i = 0; i < nsec; i++) {
		uint32_t n = sec[i].raw_size;

		if (n == 0 || sec[i].raw_ptr == 0) {
			continue;
		}
		/* The raw size is rounded up to the file alignment and may
		 * exceed the section's own size; only what the image has
		 * room for is copied. */
		if (sec[i].vsize != 0 && n > sec[i].vsize) {
			n = sec[i].vsize;
		}
		if (sec[i].raw_ptr > raw_len || n > raw_len - sec[i].raw_ptr ||
				pe_at(d, sec[i].rva, n) == NULL) {
			snprintf(why, why_len, "section %.8s overruns %s",
				 sec[i].name,
				 pe_at(d, sec[i].rva, n) == NULL ?
					 "the image" : "the file");
			return false;
		}
		memcpy(d->base + sec[i].rva, raw + sec[i].raw_ptr, n);
	}

	return true;
}


/**
 * Apply the base relocations for the difference between where the image was
 * linked and where it landed.
 */
static bool pe_relocate(struct nsk_pedll *d, const struct pe_opt *opt,
		char *why, size_t why_len)
{
	uint32_t delta = (uint32_t) (uintptr_t) d->base - opt->image_base;
	uint32_t pos = opt->dir[PE_DIR_RELOC].rva;
	uint32_t end;

	if (opt->dir[PE_DIR_RELOC].size == 0) {
		if (delta != 0) {
			snprintf(why, why_len, "no relocations, and it "
				 "cannot stay at 0x%x",
				 (unsigned) opt->image_base);
			return false;
		}
		return true;
	}

	end = pos + opt->dir[PE_DIR_RELOC].size;
	if (pe_at(d, pos, end - pos) == NULL) {
		snprintf(why, why_len, "relocation table overruns the image");
		return false;
	}

	while (pos + sizeof(struct pe_reloc_block) <= end) {
		const struct pe_reloc_block *b = pe_at(d, pos, sizeof(*b));
		const uint16_t *e;
		uint32_t n, i;

		if (b->size == 0) {
			break;
		}
		if (b->size < sizeof(*b) || b->size > end - pos) {
			snprintf(why, why_len, "bad relocation block at 0x%x",
				 (unsigned) pos);
			return false;
		}

		e = (const uint16_t *) (b + 1);
		n = (b->size - sizeof(*b)) / sizeof(uint16_t);

		for (i = 0; i < n; i++) {
			unsigned type = e[i] >> 12;
			uint32_t at = b->rva + (e[i] & 0x0fff);
			uint32_t *p;

			if (type == PE_REL_ABSOLUTE) {
				continue;	/* padding */
			}
			if (type != PE_REL_HIGHLOW) {
				snprintf(why, why_len, "relocation type %u at "
					 "0x%x", type, (unsigned) at);
				return false;
			}
			p = pe_at(d, at, sizeof(*p));
			if (p == NULL) {
				snprintf(why, why_len, "relocation at 0x%x "
					 "outside the image", (unsigned) at);
				return false;
			}
			*p += delta;
		}

		pos += b->size;
	}

	return true;
}


/**
 * Fill every import address table slot through \a resolve.
 */
static bool pe_bind(struct nsk_pedll *d, const struct pe_opt *opt,
		nsk_pedll_resolve_fn resolve, char *why, size_t why_len)
{
	uint32_t pos = opt->dir[PE_DIR_IMPORT].rva;

	if (opt->dir[PE_DIR_IMPORT].size == 0) {
		return true;
	}

	for (;; pos += sizeof(struct pe_import)) {
		const struct pe_import *imp = pe_at(d, pos, sizeof(*imp));
		const char *dll;
		uint32_t lookup, slot;

		if (imp == NULL) {
			snprintf(why, why_len, "import table overruns the "
				 "image");
			return false;
		}
		if (imp->name == 0) {
			break;
		}

		dll = pe_str(d, imp->name);
		if (dll == NULL) {
			snprintf(why, why_len, "bad import library name");
			return false;
		}

		/* The lookup table is the pristine copy of the names; the
		 * IAT holds the same until it is bound. Old linkers leave
		 * the lookup table out. */
		lookup = imp->lookup != 0 ? imp->lookup : imp->iat;
		slot = imp->iat;

		for (;; lookup += 4, slot += 4) {
			const uint32_t *ent = pe_at(d, lookup, 4);
			uint32_t *iat = pe_at(d, slot, 4);
			const char *name;
			void *addr;

			if (ent == NULL || iat == NULL) {
				snprintf(why, why_len, "import thunks overrun "
					 "the image (%s)", dll);
				return false;
			}
			if (*ent == 0) {
				break;
			}
			if (*ent & PE_ORDINAL_FLAG) {
				snprintf(why, why_len, "import by ordinal %u "
					 "from %s", (unsigned) (*ent & 0xffff),
					 dll);
				return false;
			}

			/* IMAGE_IMPORT_BY_NAME: a 16-bit hint, then the name.
			 * The hint indexes an export table this executable
			 * does not have, so only the name is used -- which
			 * also means a stale module cannot bind to the wrong
			 * function by position (libc.dll's loader trusts the
			 * hint first). */
			name = pe_str(d, *ent + 2);
			if (name == NULL) {
				snprintf(why, why_len, "bad import name "
					 "(%s)", dll);
				return false;
			}

			addr = resolve(dll, name);
			if (addr == NULL) {
				snprintf(why, why_len, "unresolved import "
					 "%s!%s", dll, name);
				return false;
			}

			*iat = (uint32_t) (uintptr_t) addr;
			d->imports++;
		}
	}

	return true;
}


/* exported function documented in kolibri_pedll.h */
struct nsk_pedll *nsk_pedll_load(const char *path,
		nsk_pedll_resolve_fn resolve, char *why, size_t why_len)
{
	ksys_ufile_t uf;
	const uint8_t *raw;
	size_t raw_len;
	const struct pe_dos *dos;
	const struct pe_file *file;
	const struct pe_opt *opt;
	const struct pe_section *sec;
	struct nsk_pedll *d;
	uint32_t nt;

	why[0] = '\0';

	uf = _ksys_load_file(path);
	raw = uf.data;
	raw_len = uf.size;
	if (raw == NULL) {
		snprintf(why, why_len, "cannot read %s", path);
		return NULL;
	}

	d = calloc(1, sizeof(*d));
	if (d == NULL) {
		snprintf(why, why_len, "out of memory");
		_ksys_free((void *) raw);
		return NULL;
	}

	/* Headers. */
	dos = (const struct pe_dos *) raw;
	if (raw_len < sizeof(*dos) || dos->e_magic != PE_MZ) {
		snprintf(why, why_len, "not a PE file");
		goto fail;
	}
	nt = dos->e_lfanew;
	if (nt > raw_len || raw_len - nt < 4 + sizeof(*file) + sizeof(*opt) ||
			*(const uint32_t *) (raw + nt) != PE_SIGNATURE) {
		snprintf(why, why_len, "not a PE file");
		goto fail;
	}
	file = (const struct pe_file *) (raw + nt + 4);
	opt = (const struct pe_opt *) (file + 1);
	if (file->machine != PE_I386 || (file->flags & PE_FLAG_DLL) == 0 ||
			opt->magic != PE_OPT32 ||
			file->opt_size < sizeof(*opt)) {
		snprintf(why, why_len, "not an i386 PE DLL");
		goto fail;
	}
	/* Sections must land page-aligned: the base comes from fn68.12,
	 * which is page-aligned, and ffmpeg's tables ask for 16- and 32-byte
	 * alignment that only holds if the section offsets keep it. */
	if (opt->section_align < 4096 || opt->image_size == 0 ||
			opt->image_size > 256u * 1024 * 1024) {
		snprintf(why, why_len, "unsupported layout (align %u, "
			 "size %u)", (unsigned) opt->section_align,
			 (unsigned) opt->image_size);
		goto fail;
	}
	sec = (const struct pe_section *) ((const uint8_t *) opt +
			file->opt_size);
	if ((const uint8_t *) (sec + file->sections) > raw + raw_len) {
		snprintf(why, why_len, "section table overruns the file");
		goto fail;
	}

	if (!pe_map(d, raw, raw_len, opt, sec, file->sections, why, why_len)) {
		goto fail;
	}

	/* From here on, read the headers from the image: the file buffer is
	 * about to go. */
	_ksys_free((void *) raw);
	raw = NULL;
	opt = (const struct pe_opt *) (d->base + nt + 4 + sizeof(*file));

	if (!pe_relocate(d, opt, why, why_len) ||
			!pe_bind(d, opt, resolve, why, why_len)) {
		goto fail;
	}

	if (opt->dir[PE_DIR_EXPORT].size != 0) {
		d->exp_rva = opt->dir[PE_DIR_EXPORT].rva;
		d->exp_size = opt->dir[PE_DIR_EXPORT].size;
		d->exp = pe_at(d, d->exp_rva, sizeof(*d->exp));
	}
	if (d->exp == NULL) {
		snprintf(why, why_len, "no export table");
		goto fail;
	}

	return d;

fail:
	if (raw != NULL) {
		_ksys_free((void *) raw);
	}
	if (d->base != NULL) {
		_ksys_free(d->base);
	}
	free(d);
	return NULL;
}


/* exported function documented in kolibri_pedll.h */
void *nsk_pedll_sym(const struct nsk_pedll *d, const char *name)
{
	const struct pe_export *e;
	const uint32_t *names, *funcs;
	const uint16_t *ords;
	uint32_t i;

	if (d == NULL || d->exp == NULL) {
		return NULL;
	}
	e = d->exp;

	/* The counts are multiplied in 32 bits below: 0x80000001 names
	 * came out as a 4-byte table that pe_at() accepted, and the loop
	 * then read far past the image. No table can outgrow the image. */
	if (e->names > d->size / 4 || e->functions > d->size / 4) {
		return NULL;
	}

	names = pe_at(d, e->name_rvas, e->names * 4);
	ords = pe_at(d, e->name_ordinals, e->names * 2);
	funcs = pe_at(d, e->function_rvas, e->functions * 4);
	if (names == NULL || ords == NULL || funcs == NULL) {
		return NULL;
	}

	/* A module exports a handful of names; no need for the binary
	 * search the table's sort order would allow. */
	for (i = 0; i < e->names; i++) {
		const char *n = pe_str(d, names[i]);
		uint32_t rva;

		if (n == NULL || strcmp(n, name) != 0) {
			continue;
		}
		if (ords[i] >= e->functions) {
			return NULL;
		}
		rva = funcs[ords[i]];
		/* An address inside the export directory is a forwarder
		 * string ("OTHER.dll.name"), which nothing here can follow. */
		if (rva >= d->exp_rva && rva < d->exp_rva + d->exp_size) {
			return NULL;
		}
		return pe_at(d, rva, 1);
	}

	return NULL;
}


uintptr_t nsk_pedll_base(const struct nsk_pedll *d)
{
	return d != NULL ? (uintptr_t) d->base : 0;
}

uint32_t nsk_pedll_size(const struct nsk_pedll *d)
{
	return d != NULL ? d->size : 0;
}

unsigned nsk_pedll_imports(const struct nsk_pedll *d)
{
	return d != NULL ? d->imports : 0;
}

/* exported function documented in kolibri_pedll.h
 *
 * respaths[0] is the res/ directory next to the exe (gui.c), so lib/ is its
 * sibling: drop any trailing slash, then the last component. */
bool nsk_pedll_libpath(const char *name, char *buf, size_t len)
{
	size_t n;

	if (respaths == NULL || respaths[0] == NULL) {
		return false;
	}

	n = strlen(respaths[0]);
	if (n + sizeof("/lib/") + strlen(name) > len) {
		return false;
	}
	memcpy(buf, respaths[0], n + 1);

	while (n > 1 && buf[n - 1] == '/') {
		buf[--n] = '\0';
	}
	while (n > 0 && buf[n - 1] != '/') {
		n--;
	}
	if (n == 0) {
		return false;
	}

	strcpy(buf + n, "lib/");
	strcat(buf + n, name);

	return true;
}
