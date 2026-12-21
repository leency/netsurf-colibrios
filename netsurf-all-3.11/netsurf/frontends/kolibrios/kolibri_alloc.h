/*
 * Heap guard for the ColibriOS frontend -- see kolibri_alloc.c.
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

#ifndef KOLIBRI_ALLOC_H
#define KOLIBRI_ALLOC_H

/**
 * Walk every live and quarantined block and verify its red zones.
 *
 * Cheap to call from anywhere -- it takes no locks the allocator does not
 * already take, and it allocates nothing. Drop a call next to whatever you
 * suspect to bracket the damage: the sweep names the block that was smashed
 * and the code that allocated it, so two sweeps that disagree pin the culprit
 * to the code between them.
 *
 * \param where  short tag printed with the findings (e.g. "after-layout")
 * \return number of damaged blocks found (0 when the heap is clean, and
 *         always 0 when the guard is compiled out)
 */
unsigned int nsk_heap_guard_check_all(const char *where);

/** Sweep automatically once per this many allocations; 0 disables the
 * automatic sweep and leaves only the checks done at free() time. */
extern unsigned int nsk_heap_guard_sweep_every;

/** Damaged blocks seen so far, over the life of the process. */
extern unsigned int nsk_heap_guard_errors;

extern size_t nsk_dl_inuse;
int nsk_heap_guard_query(void *ptr, uint32_t *seq, uint32_t *site,
	uint32_t *free_site);
void nsk_heap_top_sites(const char *where);
extern volatile int nsk_lowmem_pending;

#endif /* KOLIBRI_ALLOC_H */
