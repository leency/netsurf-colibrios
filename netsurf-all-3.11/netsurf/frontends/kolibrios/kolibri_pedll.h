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
 * Run-time loader for PE DLLs whose imports THIS executable satisfies.
 *
 * ColibriOS has two library formats and neither fits a plug-in for a static
 * application. fn68.19 loads COFF .obj only, and its relocation walk reads a
 * 16-bit count per section and leaves an unresolved symbol at address 0
 * without failing the load (kernel core/dll.inc). PE .dll files are loaded by
 * libc.dll's own loader, which exists only in processes running on libc.dll
 * -- this browser links newlib statically.
 *
 * So the browser loads its DLLs itself: map the sections, apply the base
 * relocations, and bind every import through a callback that answers from the
 * browser's own symbols. The DLL then shares this process's heap, errno and
 * allocator wrappers instead of carrying a second C library.
 *
 * Nothing here is ever unloaded: a module stays mapped for the life of the
 * process once loaded.
 */

#ifndef NETSURF_KOLIBRIOS_PEDLL_H
#define NETSURF_KOLIBRIOS_PEDLL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct nsk_pedll;

/**
 * Supply the address of one import.
 *
 * \param dll   Name of the DLL the module expects it from
 * \param name  Symbol name, without the C leading underscore
 * \return Address, or NULL if the executable does not provide it
 */
typedef void *(*nsk_pedll_resolve_fn)(const char *dll, const char *name);

/**
 * Load, relocate and bind a PE DLL.
 *
 * Every import must resolve: one that does not fails the load, naming the
 * symbol, rather than leaving a call to address 0 behind.
 *
 * \param path     ColibriOS path of the file (kpack'ed files are unpacked)
 * \param resolve  Import resolver
 * \param why      Receives the reason on failure
 * \param why_len  Size of \a why
 * \return Module, or NULL
 */
struct nsk_pedll *nsk_pedll_load(const char *path,
		nsk_pedll_resolve_fn resolve, char *why, size_t why_len);

/** Address of an exported symbol, or NULL. */
void *nsk_pedll_sym(const struct nsk_pedll *dll, const char *name);

/** Where the image was mapped and how large it is, for the log: a fault
 * inside the module is symbolised against its map by subtracting this. */
uintptr_t nsk_pedll_base(const struct nsk_pedll *dll);
uint32_t nsk_pedll_size(const struct nsk_pedll *dll);

/** Number of imports that were bound. */
unsigned nsk_pedll_imports(const struct nsk_pedll *dll);

/**
 * <exe dir>/lib/<name>, where the on-demand modules live.
 *
 * \return false if there is no resource path to find it from, or \a len is
 *         too small
 */
bool nsk_pedll_libpath(const char *name, char *buf, size_t len);

#endif
