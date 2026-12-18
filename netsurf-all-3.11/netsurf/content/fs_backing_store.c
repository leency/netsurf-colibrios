/*
 * Copyright 2014 Vincent Sanders <vince@netsurf-browser.org>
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
 * Low-level resource cache persistent storage implementation.
 *
 * file based backing store.
 *
 * \todo Consider improving eviction sorting to include objects size
 *         and remaining lifetime and other cost metrics.
 *
 * \todo Implement mmap retrieval where supported.
 *
 * \todo Implement static retrieval for metadata objects as their heap
 *         lifetime is typically very short, though this may be obsoleted
 *         by a small object storage strategy.
 *
 */

#include <unistd.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <fcntl.h>
#include <errno.h>
#include <time.h>
#include <stdlib.h>
#include <nsutils/unistd.h>

#include "netsurf/inttypes.h"
#include "utils/filepath.h"
#include "utils/file.h"
#include "utils/nsurl.h"
#include "utils/log.h"
#include "utils/messages.h"
#include "utils/hashmap.h"
#include "desktop/gui_internal.h"
#include "netsurf/misc.h"

#include "content/backing_store.h"

/* ColibriOS: wall clock for the BSEVICT diagnostic below. */
#include <nsutils/time.h>

#ifndef O_BINARY
#define O_BINARY 0
#endif

#if defined(_KOLIBRIOS)
#include <sys/ksys.h>
#include "kolibrios/kolibri_thread.h"
#include "kolibrios/kolibri_time.h"

/* fn 70.2 with data: create (or rewrite) a file holding buf in the one
 * call. The SDK's _ksys_file_create() passes no data, which is why the
 * writers below used to need a 70.3 after it. */
static ksys_file_status_t
bs_file_create_data(const char *path, const void *buf, uint32_t size)
{
	ksys_file_t f;

	f.func_num = KSYS_FILE_CREATE;
	f.offset64 = 0;
	f.data_size = size;
	f.data = (void *) buf;
	f.zero = 0;
	f.path_ptr = (char *) path;
	return _ksys_file(&f);
}

/* Replace a control file (the entries index, the block use maps) with
 * buf in place. Through newlib the O_TRUNC open was an fn 70.5, an
 * fn 70.4 to zero length -- freeing every cluster of the old index in
 * the FAT so the write could allocate them all again -- and then the
 * 70.3, three directory walks and three disk_syncs every maintenance
 * run. Now: one 70.3 over the old bytes (a 70.2 with data when the file
 * does not exist yet), plus a 70.4 only when the new contents are
 * shorter. The shrink comes FIRST, so a crash between the two leaves a
 * shorter prefix of the old index -- whole old records, then a torn
 * one, which read_entries() tolerates -- and never old records after
 * the new ones. *disc is the size on disc, (size_t)-1 when unknown. */
static bool
bs_write_whole(const char *path, const void *buf, size_t size, size_t *disc)
{
	ksys_file_status_t st;

	if (size == 0) {
		if (_ksys_file_set_size(path, 0) != 0 &&
		    bs_file_create_data(path, "", 0).status != 0) {
			return false;
		}
		*disc = 0;
		return true;
	}
	if (*disc == (size_t) -1 || *disc > size) {
		/* fails harmlessly when the file does not exist */
		_ksys_file_set_size(path, size);
	}
	st = _ksys_file_write(path, 0, size, buf);
	if (st.status == KSYS_FS_ERR_5) {	/* file not found */
		st = bs_file_create_data(path, buf, size);
	}
	if (st.status != 0 || st.rw_bytes != size) {
		*disc = (size_t) -1;
		return false;
	}
	*disc = size;
	return true;
}
#endif

/** Backing store file format version */
#if defined(_KOLIBRIOS)
/* 203: objects live at d/<xx>/<ident> instead of five directory levels
 * deep (see store_fname). A 202 cache is on the old layout; the version
 * mismatch makes initialise() remove it and start fresh. */
#define CONTROL_VERSION 203
#else
#define CONTROL_VERSION 202
#endif

/**
 * Number of milliseconds after a update before control data
 * maintenance is performed
 */
#define CONTROL_MAINT_TIME 10000

/** Filename of serialised entries */
#define ENTRIES_FNAME "entries"

/** Filename of block file index */
#define BLOCKS_FNAME "blocks"

/** log2 block data address length (64k) */
#define BLOCK_ADDR_LEN 16

/** log2 number of entries per block file(1024) */
#define BLOCK_ENTRY_COUNT 10

/** log2 number of data block files */
#define BLOCK_FILE_COUNT (BLOCK_ADDR_LEN - BLOCK_ENTRY_COUNT)

/** log2 size of data blocks (8k) */
#define BLOCK_DATA_SIZE 13

/** log2 size of metadata blocks (8k) */
#define BLOCK_META_SIZE 13

/** length in bytes of a block files use map */
#define BLOCK_USE_MAP_SIZE (1 << (BLOCK_ENTRY_COUNT - 3))

/**
 * The type used as a binary identifier for each entry derived from
 * the URL. A larger identifier will have fewer collisions but
 * requires proportionately more storage.
 */
typedef uint32_t entry_ident_t;

/**
 * The type used to store block file index values. If this is changed
 * it will affect the entry storage/alignment and BLOCK_ADDR_LEN must
 * also be updated.
 */
typedef uint16_t block_index_t;


/**
 * Entry element index values.
 */
enum store_entry_elem_idx {
	ENTRY_ELEM_DATA = 0, /**< entry element is data */
	ENTRY_ELEM_META = 1,  /**< entry element is metadata */
	ENTRY_ELEM_COUNT = 2, /**< count of elements on an entry */
};

/**
 * flags that indicate what additional information is contained within
 * an entry element.
 */
enum store_entry_elem_flags {
	/** store not managing any allocation on entry */
	ENTRY_ELEM_FLAG_NONE = 0,
	/** entry data allocation is on heap */
	ENTRY_ELEM_FLAG_HEAP = 0x1,
	/** entry data allocation is mmaped */
	ENTRY_ELEM_FLAG_MMAP = 0x2,
	/** entry data allocation is in small object pool */
	ENTRY_ELEM_FLAG_SMALL = 0x4,
};


enum store_entry_flags {
	/** entry is normal */
	ENTRY_FLAGS_NONE = 0,
	/** entry has been invalidated but something still holding a reference */
	ENTRY_FLAGS_INVALID = 1,
};

/**
 * Backing store entry element.
 *
 * An element keeps data about:
 *  - the current memory allocation
 *  - the number of outstanding references to the memory
 *  - the size of the element data
 *  - flags controlling how the memory and element are handled
 *
 * @note Order is important to avoid excessive structure packing overhead.
 */
struct store_entry_element {
	uint8_t* data; /**< data allocated */
	uint32_t size; /**< size of entry element on disc */
	block_index_t block; /**< small object data block */
	uint8_t ref; /**< element data reference count */
	uint8_t flags; /**< entry flags */
};

/**
 * Backing store object index entry.
 *
 * An entry in the backing store contains two elements for the actual
 * data and the metadata. The two elements are treated identically for
 * storage lifetime but as a collective whole for expiration and
 * indexing.
 *
 * @note Order is important to avoid excessive structure packing overhead.
 */
struct store_entry {
	nsurl *url; /**< The URL for this entry */
	int64_t last_used; /**< UNIX time the entry was last used */
	uint16_t use_count; /**< number of times this entry has been accessed */
	uint8_t flags; /**< entry flags */
	/** Entry element (data or meta) specific information */
	struct store_entry_element elem[ENTRY_ELEM_COUNT];
};

/**
 * Small block file.
 */
struct block_file {
	/** file descriptor of the block file */
	int fd;
	/** map of used and unused entries within the block file */
	uint8_t use_map[BLOCK_USE_MAP_SIZE];
};

/**
 * log2 of block size.
 */
static const unsigned int log2_block_size[ENTRY_ELEM_COUNT] = {
	BLOCK_DATA_SIZE, /**< Data block size */
	BLOCK_META_SIZE  /**< Metadata block size */
};

/**
 * Parameters controlling the backing store.
 */
struct store_state {
	/* store config */
	char *path; /**< The path to the backing store */
	size_t limit; /**< The backing store upper bound target size */
	size_t hysteresis; /**< The hysteresis around the target size */

	/**
	 * The cache object hash
	 */
	hashmap_t *entries;

	/** flag indicating if the entries have been made persistent
	 * since they were last changed.
	 */
	bool entries_dirty;
	size_t entries_written; /**< entries in the last index write */
	size_t entries_bytes; /**< bytes in the last index write */
#if defined(_KOLIBRIOS)
	/** bytes the index file holds on disc; (size_t)-1 when unknown */
	size_t entries_disc;
	/** bytes the blocks file holds on disc; (size_t)-1 when unknown */
	size_t blocks_disc;
	/** leaf directories (d/XX, m/XX) known to exist this session */
	uint64_t leaf_ok[ENTRY_ELEM_COUNT];
#endif

	/** small block indexes */
	struct block_file blocks[ENTRY_ELEM_COUNT][BLOCK_FILE_COUNT];

	/** flag indicating if the block file use maps have been made
	 * persistent since they were last changed.
	 */
	bool blocks_dirty;

	/** flag indicating if a block file has been opened for update
	 * since maintenance was previously done.
	 */
	bool blocks_opened;


	/* stats */
	uint64_t total_alloc; /**< total size of all allocated storage. */

	size_t hit_count; /**< number of cache hits */
	uint64_t hit_size; /**< size of storage served */
	size_t miss_count; /**< number of cache misses */

};

/**
 * Global storage state.
 *
 * @todo Investigate if there is a way to have a context rather than
 * use a global.
 */
struct store_state *storestate;

/* Entries hashmap parameters
 *
 * Our hashmap has nsurl keys and store_entry values
 */

static bool
entries_hashmap_key_eq(void *key1, void *key2)
{
	return nsurl_compare((nsurl *)key1, (nsurl *)key2, NSURL_COMPLETE);
}

static void *
entries_hashmap_value_alloc(void *key)
{
	struct store_entry *ent = calloc(1, sizeof(struct store_entry));
	if (ent != NULL) {
		ent->url = nsurl_ref(key);
	}
	return ent;
}

static void
entries_hashmap_value_destroy(void *value)
{
	struct store_entry *ent = value;
	/** \todo Do we need to do any disk cleanup here?  if so, meep! */
	nsurl_unref(ent->url);
	free(ent);
}

static hashmap_parameters_t entries_hashmap_parameters = {
	.key_clone = (hashmap_key_clone_t)nsurl_ref,
	.key_destroy = (hashmap_key_destroy_t)nsurl_unref,
	.key_hash = (hashmap_key_hash_t)nsurl_hash,
	.key_eq = entries_hashmap_key_eq,
	.value_alloc = entries_hashmap_value_alloc,
	.value_destroy = entries_hashmap_value_destroy,
};

/**
 * Generate a filename for an object.
 *
 * this generates the filename for an object on disc. It is necessary
 * for this to generate a filename which conforms to the limitations
 * of all the filesystems the cache can be placed upon.
 *
 * From http://en.wikipedia.org/wiki/Comparison_of_file_systems#Limits
 * the relevant subset is:
 *  - path elements no longer than 8 characters
 *  - acceptable characters are A-Z, 0-9
 *  - short total path lengths (255 or less)
 *  - no more than 77 entries per directory (6bits worth)
 *
 * The short total path lengths mean the encoding must represent as
 * much data as possible in the least number of characters.
 *
 * To achieve all these goals we use RFC4648 base32 encoding which
 * packs 5bits into each character of the filename. To represent a 32
 * bit ident this requires a total path length of between 17 and 22
 * bytes (including directory separators) BA/BB/BC/BD/BE/ABCDEFG
 *
 * @note Version 1.00 of the cache implementation used base64 to
 * encode this, however that did not meet the requirement for only
 * using uppercase characters.
 *
 * @note Versions prior to 1.30 only packed 5 bits per directory level
 * A/B/C/D/E/F/ABCDEFG which only required 19 characters to represent
 * but resulted in requiring an extra level of directory which is less
 * desirable than the three extra characters using six bits.
 *
 * @param state The store state to use.
 * @param ident The identifier to use.
 * @param elem_idx The element index.
 * @return The filename string or NULL on allocation error.
 */
static char *
store_fname(struct store_state *state,
	    entry_ident_t ident,
	    int elem_idx)
{
	char *fname = NULL;
	uint8_t b32u_i[8]; /* base32 encoded ident */
	const uint8_t *b32u_d[6]; /* base32 ident as separate components */

	/* directories used to separate elements */
	const char *base_dir_table[] = {
		"d", "m", "dblk", "mblk"
	};

	/* RFC4648 base32 encoding table (six bits) */
	const uint8_t encoding_table[64][3] = {
		{ 'A',   0, 0 }, { 'B',   0, 0 }, /*  0 */
		{ 'C',   0, 0 }, { 'D',   0, 0 }, /*  2 */
		{ 'E',   0, 0 }, { 'F',   0, 0 }, /*  4 */
		{ 'G',   0, 0 }, { 'H',   0, 0 }, /*  6 */
		{ 'I',   0, 0 }, { 'J',   0, 0 }, /*  8 */
		{ 'K',   0, 0 }, { 'L',   0, 0 }, /* 10 */
		{ 'M',   0, 0 }, { 'N',   0, 0 }, /* 12 */
		{ 'O',   0, 0 }, { 'P',   0, 0 }, /* 14 */
		{ 'Q',   0, 0 }, { 'R',   0, 0 }, /* 16 */
		{ 'S',   0, 0 }, { 'T',   0, 0 }, /* 18 */
		{ 'U',   0, 0 }, { 'V',   0, 0 }, /* 20 */
		{ 'W',   0, 0 }, { 'X',   0, 0 }, /* 22 */
		{ 'Y',   0, 0 }, { 'Z',   0, 0 }, /* 24 */
		{ '2',   0, 0 }, { '3',   0, 0 }, /* 26 */
		{ '4',   0, 0 }, { '5',   0, 0 }, /* 28 */
		{ '6',   0, 0 }, { '7',   0, 0 }, /* 30 */
		{ 'B', 'A', 0 }, { 'B', 'B', 0 }, /* 32 */
		{ 'B', 'C', 0 }, { 'B', 'D', 0 }, /* 34 */
		{ 'B', 'E', 0 }, { 'B', 'F', 0 }, /* 36 */
		{ 'B', 'G', 0 }, { 'B', 'H', 0 }, /* 38 */
		{ 'B', 'I', 0 }, { 'B', 'J', 0 }, /* 40 */
		{ 'B', 'K', 0 }, { 'B', 'L', 0 }, /* 42 */
		{ 'B', 'M', 0 }, { 'B', 'N', 0 }, /* 44 */
		{ 'B', 'O', 0 }, { 'B', 'P', 0 }, /* 46 */
		{ 'B', 'Q', 0 }, { 'B', 'R', 0 }, /* 48 */
		{ 'B', 'S', 0 }, { 'B', 'T', 0 }, /* 50 */
		{ 'B', 'U', 0 }, { 'B', 'V', 0 }, /* 52 */
		{ 'B', 'W', 0 }, { 'B', 'X', 0 }, /* 54 */
		{ 'B', 'Y', 0 }, { 'B', 'Z', 0 }, /* 56 */
		{ 'B', '2', 0 }, { 'B', '3', 0 }, /* 58 */
		{ 'B', '4', 0 }, { 'B', '5', 0 }, /* 60 */
		{ 'B', '6', 0 }, { 'B', '7', 0 }  /* 62 */
	};

	/* base32 encode ident */
	b32u_i[0] = encoding_table[(ident      ) & 0x1f][0];
	b32u_i[1] = encoding_table[(ident >>  5) & 0x1f][0];
	b32u_i[2] = encoding_table[(ident >> 10) & 0x1f][0];
	b32u_i[3] = encoding_table[(ident >> 15) & 0x1f][0];
	b32u_i[4] = encoding_table[(ident >> 20) & 0x1f][0];
	b32u_i[5] = encoding_table[(ident >> 25) & 0x1f][0];
	b32u_i[6] = encoding_table[(ident >> 30) & 0x1f][0];
	b32u_i[7] = 0; /* null terminate ident string */

	/* base32 encode directory separators */
	b32u_d[0] = (uint8_t*)base_dir_table[elem_idx];
	b32u_d[1] = &encoding_table[(ident      ) & 0x3f][0];
	b32u_d[2] = &encoding_table[(ident >>  6) & 0x3f][0];
	b32u_d[3] = &encoding_table[(ident >> 12) & 0x3f][0];
	b32u_d[4] = &encoding_table[(ident >> 18) & 0x3f][0];
	b32u_d[5] = &encoding_table[(ident >> 24) & 0x3f][0];

	switch (elem_idx) {
	case ENTRY_ELEM_DATA:
	case ENTRY_ELEM_META:
#if defined(_KOLIBRIOS)
		/* One directory level, 64-way fan-out. The stock five levels
		 * cost a stat+mkdir pair per level on every new object (up to
		 * eleven fn 70 calls before the data is even opened), five
		 * directory lookups on every read, and a whole 8 KB FAT16
		 * cluster per directory: 112 cached objects (4.2 MB) needed
		 * 498 directories, as much disc as the data. The ident is
		 * seven base32 characters, an 8.3 name with no LFN entry, so
		 * even ten thousand objects put about 150 entries -- one
		 * cluster -- in a leaf directory. */
		netsurf_mkpath(&fname, NULL, 4,
			       state->path, b32u_d[0], b32u_d[1], b32u_i);
#else
		netsurf_mkpath(&fname, NULL, 8,
			       state->path, b32u_d[0], b32u_d[1], b32u_d[2],
			       b32u_d[3], b32u_d[4], b32u_d[5], b32u_i);
#endif
		break;

	case (ENTRY_ELEM_COUNT + ENTRY_ELEM_META):
	case (ENTRY_ELEM_COUNT + ENTRY_ELEM_DATA):
		netsurf_mkpath(&fname, NULL, 3,
			       state->path, b32u_d[0], b32u_d[1]);
		break;

	default:
		assert("bad element index" == NULL);
		break;
	}

	return fname;
}

static void control_maintenance(void *s);
#if defined(_KOLIBRIOS)
static void bs_drain(struct store_state *state);
#endif

/**
 * invalidate an element of an entry
 *
 * @param state The store state to use.
 * @param bse The entry to invalidate.
 * @param elem_idx The element index to invalidate.
 * @return NSERROR_OK on success or error code on failure.
 */
static nserror
invalidate_element(struct store_state *state,
		   struct store_entry *bse,
		   int elem_idx)
{
	if (bse->elem[elem_idx].block != 0) {
		block_index_t bf;
		block_index_t bi;

		/* block file block resides in */
		bf = (bse->elem[elem_idx].block >> BLOCK_ENTRY_COUNT) &
			((1 << BLOCK_FILE_COUNT) - 1);

		/* block index in file */
		bi = bse->elem[elem_idx].block & ((1U << BLOCK_ENTRY_COUNT) -1);

		/* clear bit in use map */
		state->blocks[elem_idx][bf].use_map[bi >> 3] &= ~(1U << (bi & 7));
	} else {
		char *fname;

		/* unlink the file from disc */
		fname = store_fname(state, nsurl_hash(bse->url), elem_idx);
		if (fname == NULL) {
			return NSERROR_NOMEM;
		}
		unlink(fname);
		free(fname);
	}

	state->total_alloc -= bse->elem[elem_idx].size;

	return NSERROR_OK;
}

/**
 * Remove the entry and files associated with an identifier.
 *
 * @param state The store state to use.
 * @param bse The entry to invalidate.
 * @return NSERROR_OK on success or error code on failure.
 */
static nserror
invalidate_entry(struct store_state *state, struct store_entry *bse)
{
	nserror ret;

	/* mark entry as invalid */
	bse->flags |= ENTRY_FLAGS_INVALID;

	/* check if the entry has storage already allocated */
	if (((bse->elem[ENTRY_ELEM_DATA].flags &
	     (ENTRY_ELEM_FLAG_HEAP | ENTRY_ELEM_FLAG_MMAP)) != 0) ||
	    ((bse->elem[ENTRY_ELEM_META].flags &
	      (ENTRY_ELEM_FLAG_HEAP | ENTRY_ELEM_FLAG_MMAP)) != 0)) {
		/*
		 * This entry cannot be immediately removed as it has
		 * associated allocation so wait for allocation release.
		 */
		NSLOG(netsurf, DEBUG,
		      "invalidating entry with referenced allocation");
		return NSERROR_OK;
	}

	NSLOG(netsurf, VERBOSE, "Removing entry for %s", nsurl_access(bse->url));

	ret = invalidate_element(state, bse, ENTRY_ELEM_META);
	if (ret != NSERROR_OK) {
		NSLOG(netsurf, ERROR, "Error invalidating metadata element");
	}

	ret = invalidate_element(state, bse, ENTRY_ELEM_DATA);
	if (ret != NSERROR_OK) {
		NSLOG(netsurf, ERROR, "Error invalidating data element");
	}

	/* As our final act we remove bse from the cache */
	hashmap_remove(state->entries, bse->url);
	/* From now, bse is invalid memory */

	/* The on-disc entries index no longer matches; previously this
	 * was masked by read hits dirtying the index, now it must be
	 * flagged here or evicted entries linger in the serialised
	 * index across a restart. */
	state->entries_dirty = true;
	guit->misc->schedule(CONTROL_MAINT_TIME, control_maintenance, state);

	return NSERROR_OK;
}


/**
 * Quick sort comparison.
 */
static int compar(const void *va, const void *vb)
{
	const struct store_entry *a = *(const struct store_entry **)va;
	const struct store_entry *b = *(const struct store_entry **)vb;

	/* consider the allocation flags - if an entry has an
	 * allocation it is considered more valuable as it cannot be
	 * freed.
	 */
	if ((a->elem[ENTRY_ELEM_DATA].flags == ENTRY_ELEM_FLAG_NONE) &&
	    (b->elem[ENTRY_ELEM_DATA].flags != ENTRY_ELEM_FLAG_NONE)) {
		return -1;
	} else if ((a->elem[ENTRY_ELEM_DATA].flags != ENTRY_ELEM_FLAG_NONE) &&
		   (b->elem[ENTRY_ELEM_DATA].flags == ENTRY_ELEM_FLAG_NONE)) {
		return 1;
	}

	if ((a->elem[ENTRY_ELEM_META].flags == ENTRY_ELEM_FLAG_NONE) &&
	    (b->elem[ENTRY_ELEM_META].flags != ENTRY_ELEM_FLAG_NONE)) {
		return -1;
	} else if ((a->elem[ENTRY_ELEM_META].flags != ENTRY_ELEM_FLAG_NONE) &&
		   (b->elem[ENTRY_ELEM_META].flags == ENTRY_ELEM_FLAG_NONE)) {
		return 1;
	}

	if (a->use_count < b->use_count) {
		return -1;
	} else if (a->use_count > b->use_count) {
		return 1;
	}
	/* use count is the same - now consider last use time */

	if (a->last_used < b->last_used) {
		return -1;
	} else if (a->last_used > b->last_used) {
		return 1;
	}

	/* they are the same */
	return 0;
}

typedef struct {
	struct store_entry **elist;
	size_t ent_count;
} eviction_state_t;

/**
 * Iterator for gathering entries to compute eviction order
 */
static bool
entry_eviction_iterator_cb(void *key, void *value, void *ctx)
{
	eviction_state_t *estate = ctx;
	struct store_entry *ent = value;
	estate->elist[estate->ent_count++] = ent;
	return false;
}

/**
 * Evict entries from backing store as per configuration.
 *
 * Entries are evicted to ensure the cache remains within the
 * configured limits on size and number of entries.
 *
 * The approach is to check if the cache limits have been exceeded and
 * if so build and sort list of entries to evict. The list is sorted
 * by use count and then by age, so oldest object with least number of uses
 * get evicted first.
 *
 * @param state The store state to use.
 * @return NSERROR_OK on success or error code on failure.
 */
static nserror store_evict(struct store_state *state)
{
	size_t ent = 0;
	size_t removed = 0; /* size of removed entries */
	nserror ret = NSERROR_OK;
	size_t old_count;
	eviction_state_t estate;

	/* check if the cache has exceeded configured limit */
	if (state->total_alloc < state->limit) {
		/* cache within limits */
		return NSERROR_OK;
	}

	NSLOG(netsurf, INFO,
	      "Evicting entries to reduce %"PRIu64" by %"PRIsizet,
	      state->total_alloc,
	      state->hysteresis);

	{
		uint64_t bs_t0 = 0;

		nsu_getmonotonic_ms(&bs_t0);

	/* allocate storage for the list */
	old_count = hashmap_count(state->entries);
	estate.ent_count = 0;
	estate.elist = malloc(sizeof(struct state_entry*) * old_count);
	if (estate.elist == NULL) {
		return NSERROR_NOMEM;
	}

	if (hashmap_iterate(state->entries, entry_eviction_iterator_cb, &estate)) {
		NSLOG(netsurf, WARNING, "Unexpected termination of eviction iterator");
		free(estate.elist);
		return NSERROR_UNKNOWN;
	}

	if (old_count != estate.ent_count) {
		NSLOG(netsurf, WARNING, "Incorrect entry count after eviction iterator");
		free(estate.elist);
		return NSERROR_UNKNOWN;
	}

	qsort(estate.elist, estate.ent_count, sizeof(struct state_entry*), compar);

	/* evict entries in listed order */
	removed = 0;
	for (ent = 0; ent < estate.ent_count; ent++) {
		struct store_entry *bse = estate.elist[ent];

		removed += bse->elem[ENTRY_ELEM_DATA].size;
		removed += bse->elem[ENTRY_ELEM_META].size;

		ret = invalidate_entry(state, bse);
		if (ret != NSERROR_OK) {
			break;
		}

		if (removed > state->hysteresis) {
			break;
		}
	}

	free(estate.elist);

	NSLOG(netsurf, INFO,
	      "removed %"PRIsizet" in %"PRIsizet" entries, %"PRIu64" remaining in %"PRIsizet" entries",
	      removed, ent, state->total_alloc, old_count - ent);

	/* ColibriOS: eviction runs INSIDE set_store_entry(), i.e. inside
	 * every store, and each invalidated entry is synchronous FAT16
	 * unlinks -- prime suspect for the 60-second llcache_persist
	 * callbacks. Report any run that cost real time. */
	{
		uint64_t bs_t1 = 0;

		nsu_getmonotonic_ms(&bs_t1);
		if (bs_t1 - bs_t0 > 100) {
			extern void nsk_log(const char *);
			char b[160];

			snprintf(b, sizeof(b),
				 "BSEVICT ms=%u removed=%uK ents=%u "
				 "left=%uM\n",
				 (unsigned) (bs_t1 - bs_t0),
				 (unsigned) (removed >> 10),
				 (unsigned) ent,
				 (unsigned) (state->total_alloc >> 20));
			nsk_log(b);
		}
	}
	}

	return ret;
}

/**
 * Serialised size of a single store entry.
 *
 * To serialise a single store entry for now we write out a 32bit int
 * which is the length of the url, then that many bytes of the url.
 * Then we write out the full store entry struct as-is, which includes
 * a useless nsurl pointer. read_entries() expects exactly this.
 */
static size_t entry_serialised_size(const struct store_entry *ent)
{
	return sizeof(uint32_t) + strlen(nsurl_access(ent->url)) + sizeof(*ent);
}

typedef struct {
	uint8_t *buf;	/**< NULL on the sizing pass */
	size_t pos;	/**< bytes needed, then bytes filled */
	size_t written;	/**< entries seen */
} write_entry_iteration_state;

/**
 * Callback for iterating the entries hashmap: size, then fill.
 */
static bool
write_entry_iterator(void *key, void *value, void *ctx)
{
	/* We ignore the key */
	struct store_entry *ent = value;
	write_entry_iteration_state *state = ctx;

	state->written++;
	if (state->buf != NULL) {
		uint32_t len = strlen(nsurl_access(ent->url));
		uint8_t *p = state->buf + state->pos;

		memcpy(p, &len, sizeof(len));
		p += sizeof(len);
		memcpy(p, nsurl_access(ent->url), len);
		p += len;
		memcpy(p, ent, sizeof(*ent));
	}
	state->pos += entry_serialised_size(ent);
	return false;
}

/**
 * Write filesystem entries to file.
 *
 * Serialise entry index out to storage.
 *
 * ColibriOS: the index is built in memory and handed to the kernel in
 * ONE write(). It used to be three write() calls per entry (length,
 * URL, struct), and each write() here is fn 70.3 by path: a directory
 * lookup, a walk down the cluster chain and a directory-entry update,
 * to deliver as little as 4 bytes. A 290-entry index was 870 syscalls
 * per rewrite, every CONTROL_MAINT_TIME while browsing, and the count
 * grows with the cache. Same bytes on disc as before, so read_entries()
 * is untouched.
 *
 * @param state The backing store state to serialise.
 * @return NSERROR_OK on success or error code on failure.
 */

static nserror write_entries(struct store_state *state)
{
	char *tname = NULL; /* temporary file name for atomic replace */
	char *fname = NULL; /* target filename */
	write_entry_iteration_state weistate;
	nserror ret;
	ssize_t wr = 0;
	int fd;

	memset(&weistate, 0, sizeof(weistate));

	if (state->entries_dirty == false) {
		return NSERROR_OK;
	}

	/* sizing pass */
	if (hashmap_iterate(state->entries, write_entry_iterator, &weistate)) {
		return NSERROR_SAVE_FAILED;
	}
	if (weistate.pos > 0) {
		weistate.buf = malloc(weistate.pos);
		if (weistate.buf == NULL) {
			return NSERROR_NOMEM;
		}
		weistate.pos = 0;
		weistate.written = 0;
		if (hashmap_iterate(state->entries, write_entry_iterator,
				    &weistate)) {
			free(weistate.buf);
			return NSERROR_SAVE_FAILED;
		}
	}

#if defined(_KOLIBRIOS)
	/* In place: newlib rename() is a copy loop and fn 70.10 corrupted the
	 * cache directory (2026-09-03); a torn index costs a cache miss. One
	 * raw write over the old bytes, see bs_write_whole(). */
	ret = netsurf_mkpath(&tname, NULL, 2, state->path, ENTRIES_FNAME);
	if (ret != NSERROR_OK) {
		free(weistate.buf);
		return ret;
	}
	if (!bs_write_whole(tname, weistate.buf, weistate.pos,
			    &state->entries_disc)) {
		free(weistate.buf);
		free(tname);
		return NSERROR_SAVE_FAILED;
	}
	free(weistate.buf);
	free(tname);
	(void) fd; (void) wr; (void) fname;
#else
	ret = netsurf_mkpath(&tname, NULL, 2, state->path, "t"ENTRIES_FNAME);
	if (ret != NSERROR_OK) {
		free(weistate.buf);
		return ret;
	}

	fd = open(tname, O_RDWR | O_CREAT | O_TRUNC | O_BINARY,
		  S_IRUSR | S_IWUSR);
	if (fd == -1) {
		free(weistate.buf);
		free(tname);
		return NSERROR_SAVE_FAILED;
	}

	if (weistate.pos > 0) {
		wr = write(fd, weistate.buf, weistate.pos);
	}
	close(fd);
	free(weistate.buf);

	if (wr != (ssize_t) weistate.pos) {
		unlink(tname);
		free(tname);
		return NSERROR_SAVE_FAILED;
	}

	ret = netsurf_mkpath(&fname, NULL, 2, state->path, ENTRIES_FNAME);
	if (ret != NSERROR_OK) {
		unlink(tname);
		free(tname);
		return ret;
	}

	(void)remove(fname);
	if (rename(tname, fname) != 0) {
		unlink(tname);
		free(tname);
		free(fname);
		return NSERROR_SAVE_FAILED;
	}
	free(tname);
	free(fname);
#endif /* _KOLIBRIOS */

	NSLOG(netsurf, INFO, "Wrote out %"PRIsizet" entries", weistate.written);

	state->entries_written = weistate.written;
	state->entries_bytes = weistate.pos;
	state->entries_dirty = false;

	return NSERROR_OK;
}

/**
 * Write block file use map to file.
 *
 * Serialise block file use map out to storage.
 *
 * \param state The backing store state to serialise.
 * \return NSERROR_OK on success or error code on failure.
 */
static nserror write_blocks(struct store_state *state)
{
	int fd;
	char *tname = NULL; /* temporary file name for atomic replace */
	char *fname = NULL; /* target filename */
	size_t blocks_size;
	size_t written = 0;
	size_t wr;
	nserror ret;
	int bfidx; /* block file index */
	int elem_idx;

	if (state->blocks_dirty == false) {
		/* blocks use maps have not been updated since last write */
		return NSERROR_OK;
	}

#if defined(_KOLIBRIOS)
	/* In place: newlib rename() is a copy loop and fn 70.10 corrupted the
	 * cache directory (2026-09-03); a torn index costs a cache miss. The
	 * file's size never changes, so this is one raw write over the old
	 * bytes (bs_write_whole), where the O_TRUNC open below was a stat, a
	 * truncate and the write, each with its own disk_sync. */
	ret = netsurf_mkpath(&tname, NULL, 2, state->path, BLOCKS_FNAME);
#else
	ret = netsurf_mkpath(&tname, NULL, 2, state->path, "t"BLOCKS_FNAME);
#endif
	if (ret != NSERROR_OK) {
		return ret;
	}

	blocks_size = (BLOCK_FILE_COUNT * ENTRY_ELEM_COUNT) * BLOCK_USE_MAP_SIZE;
	{
		uint8_t blocks_buf[(BLOCK_FILE_COUNT * ENTRY_ELEM_COUNT) *
				   BLOCK_USE_MAP_SIZE];
		uint8_t *p = blocks_buf;

		for (elem_idx = 0; elem_idx < ENTRY_ELEM_COUNT; elem_idx++) {
			for (bfidx = 0; bfidx < BLOCK_FILE_COUNT; bfidx++) {
				memcpy(p,
				       &state->blocks[elem_idx][bfidx].use_map[0],
				       BLOCK_USE_MAP_SIZE);
				p += BLOCK_USE_MAP_SIZE;
			}
		}
#if defined(_KOLIBRIOS)
		if (bs_write_whole(tname, blocks_buf, blocks_size,
				   &state->blocks_disc)) {
			written = blocks_size;
		}
		(void) fd; (void) wr;
#else
		fd = open(tname, O_RDWR | O_CREAT | O_TRUNC | O_BINARY,
			  S_IRUSR | S_IWUSR);
		if (fd == -1) {
			free(tname);
			return NSERROR_SAVE_FAILED;
		}
		wr = write(fd, blocks_buf, blocks_size);
		if (wr != blocks_size) {
			NSLOG(netsurf, DEBUG, "writing block use index failed");
		} else {
			written = wr;
		}
		close(fd);
#endif
	}

	/* check all data was written */
	if (written != blocks_size) {
		unlink(tname);
		free(tname);
		return NSERROR_SAVE_FAILED;
	}

	ret = netsurf_mkpath(&fname, NULL, 2, state->path, BLOCKS_FNAME);
	if (ret != NSERROR_OK) {
		unlink(tname);
		free(tname);
		return ret;
	}

	/* remove() call is to handle non-POSIX rename() implementations */
#if !defined(_KOLIBRIOS)
	(void)remove(fname);
	if (rename(tname, fname) != 0) {
		unlink(tname);
		free(tname);
		free(fname);
		return NSERROR_SAVE_FAILED;
	}
#endif

	free(tname);
	free(fname);
	state->blocks_dirty = false;

	return NSERROR_OK;
}

/**
 * Ensures block files are of the correct extent
 *
 * block files have their extent set to their maximum size to ensure
 * subsequent reads and writes do not need to extend the file and are
 * therefore faster.
 *
 * \param state The backing store state to set block extent for.
 * \return NSERROR_OK on success or error code on failure.
 */
static nserror set_block_extents(struct store_state *state)
{
#if defined(_KOLIBRIOS)
	/* FAT has no sparse files: extending a block file to its full
	 * extent (8 MiB, up to 128 files) makes the driver really
	 * allocate the clusters, turning this "free" optimisation into
	 * a huge synchronous write cost. Skipping it is safe because
	 * block allocation is dense - alloc_block() always takes the
	 * lowest free bit, so a write offset never lands beyond the
	 * current end of file and the files simply grow as written. */
	state->blocks_opened = false;
	return NSERROR_OK;
#else
	int bfidx; /* block file index */
	int elem_idx;
	int ftr;

	if (state->blocks_opened == false) {
		/* no blocks have been opened since last write */
		return NSERROR_OK;
	}

	NSLOG(netsurf, DEBUG, "Starting");
	for (elem_idx = 0; elem_idx < ENTRY_ELEM_COUNT; elem_idx++) {
		for (bfidx = 0; bfidx < BLOCK_FILE_COUNT; bfidx++) {
			if (state->blocks[elem_idx][bfidx].fd != -1) {
				/* ensure block file is correct extent */
				ftr = ftruncate(state->blocks[elem_idx][bfidx].fd, 1U << (log2_block_size[elem_idx] + BLOCK_ENTRY_COUNT));
				if (ftr == -1) {
					NSLOG(netsurf, ERROR,
					      "Truncate failed errno:%d",
					      errno);
				}
			}
		}
	}
	NSLOG(netsurf, DEBUG, "Complete");

	state->blocks_opened = false;

	return NSERROR_OK;
#endif /* _KOLIBRIOS */
}

/**
 * maintenance of control structures.
 *
 * callback scheduled when control data has been update. Currently
 * this is for when the entries table is dirty and requires
 * serialising.
 *
 * \param s store state to maintain.
 */
static void control_maintenance(void *s)
{
	struct store_state *state = s;
	bool dirty = state->entries_dirty || state->blocks_dirty;
	uint64_t t0 = 0, t1 = 0;

	nsu_getmonotonic_ms(&t0);
	write_entries(state);
	write_blocks(state);
	set_block_extents(state);
	nsu_getmonotonic_ms(&t1);

	/* ColibriOS: one line per index rewrite (at most one per
	 * CONTROL_MAINT_TIME), so the cost of the rewrite is read straight
	 * off the log rather than inferred from SCHEDTOP. */
	if (dirty) {
		extern void nsk_log(const char *);
		extern int nsk_log_enabled;
		char b[120];

		if (nsk_log_enabled) {
			snprintf(b, sizeof(b),
				 "BSMAINT entries=%u bytes=%u ms=%u\n",
				 (unsigned) state->entries_written,
				 (unsigned) state->entries_bytes,
				 (unsigned) (t1 - t0));
			nsk_log(b);
		}
	}
}


/**
 * Lookup a backing store entry in the entry table from a url.
 *
 * This finds the store entry associated with the given
 * key. Additionally if an entry is found it updates the usage data
 * about the entry.
 *
 * @param state The store state to use.
 * @param url The value used as the unique key to search entries for.
 * @param bse Pointer used to return value.
 * @return NSERROR_OK and bse updated on success or NSERROR_NOT_FOUND
 *         if no entry corresponds to the url.
 */
static nserror
get_store_entry(struct store_state *state, nsurl *url, struct store_entry **bse)
{
	struct store_entry *ent;

	ent = hashmap_lookup(state->entries, url);

	if (ent == NULL) {
		return NSERROR_NOT_FOUND;
	}

	*bse = ent;

	ent->last_used = time(NULL);
	ent->use_count++;

	/* Usage stats only: mark the index dirty but do not schedule a
	 * maintenance run for a mere read hit. Scheduling here meant a
	 * page served mostly from cache rewrote the entire entries file
	 * every CONTROL_MAINT_TIME - hundreds of KiB of synchronous FAT
	 * writes just to bump last_used/use_count. The stats are picked
	 * up by the next write-scheduled maintenance or by finalise()
	 * at exit. */
	state->entries_dirty = true;

	return NSERROR_OK;
}

/**
 * Find next available small block.
 */
static block_index_t alloc_block(struct store_state *state, int elem_idx)
{
	int bf;
	int idx;
	int bit;
	uint8_t *map;

	for (bf = 0; bf < BLOCK_FILE_COUNT; bf++) {
		map = &state->blocks[elem_idx][bf].use_map[0];

		for (idx = 0; idx < BLOCK_USE_MAP_SIZE; idx++) {
			if (*(map + idx) != 0xff) {
				/* located an unused block */
				for (bit = 0; bit < 8;bit++) {
					if (((*(map + idx)) & (1U << bit)) == 0) {
						/* mark block as used */
						*(map + idx) |= 1U << bit;
						state->blocks_dirty = true;
						return (((bf * BLOCK_USE_MAP_SIZE) + idx) * 8) + bit;
					}
				}
			}
		}
	}

	return 0;
}

/**
 * Set a backing store entry in the entry table from a url.
 *
 * This creates a backing store entry in the entry table for a url.
 *
 * @param state The store state to use.
 * @param url The value used as the unique key to search entries for.
 * @param elem_idx The index of the entry element to use.
 * @param data The data to store
 * @param datalen The length of data in \a data
 * @param bse Pointer used to return value.
 * @return NSERROR_OK and \a bse updated on success or NSERROR_NOT_FOUND
 *         if no entry corresponds to the url.
 */
static nserror
set_store_entry(struct store_state *state,
		nsurl *url,
		int elem_idx,
		uint8_t *data,
		const size_t datalen,
		struct store_entry **bse)
{
	struct store_entry *se;
	nserror ret;
	struct store_entry_element *elem;

	NSLOG(netsurf, DEBUG, "url:%s", nsurl_access(url));

	/* evict entries as required and ensure there is at least one
	 * new entry available.
	 */
	ret = store_evict(state);
	if (ret != NSERROR_OK) {
		return ret;
	}

	se = hashmap_lookup(state->entries, url);
	if (se == NULL) {
		se = hashmap_insert(state->entries, url);
	}
	if (se == NULL) {
		return NSERROR_NOMEM;
	}

	/* the entry element */
	elem = &se->elem[elem_idx];

	/* check if the element has storage already allocated */
	if ((elem->flags & (ENTRY_ELEM_FLAG_HEAP | ENTRY_ELEM_FLAG_MMAP)) != 0) {
		/* this entry cannot be removed as it has associated
		 * allocation.
		 */
		NSLOG(netsurf, ERROR,
		      "attempt to overwrite entry with in use data");
		return NSERROR_PERMISSION;
	}

	/* set the common entry data */
	se->use_count = 1;
	se->last_used = time(NULL);

	/* store the data in the element */
	elem->flags |= ENTRY_ELEM_FLAG_HEAP;
	elem->data = data;
	elem->ref = 1;

	/* account for size of entry element */
	state->total_alloc -= elem->size;
	elem->size = datalen;
	state->total_alloc += elem->size;

	/* Small block storage.
	 *
	 * An element re-stored at a larger size must LOSE its block: the
	 * stock code left elem->block set when the new data outgrew the
	 * slot, so the entry kept a block index it no longer fitted and
	 * the write ran past its 8 KB slot into the neighbouring entries'
	 * blocks (and the read back with it). Release the block instead;
	 * the element then gets its own file, as an oversized element
	 * always should.
	 *
	 * When the element still fits, its existing block is REUSED. The
	 * stock code allocated a fresh one on every re-store without ever
	 * clearing the old bit, leaking a block out of the 65536 each
	 * time -- and the leaked bits keep the block files growing.
	 */
	if ((elem->block != 0) &&
	    (elem->size > (1U << log2_block_size[elem_idx]))) {
		block_index_t bf = (elem->block >> BLOCK_ENTRY_COUNT) &
			((1 << BLOCK_FILE_COUNT) - 1);
		block_index_t bi = elem->block &
			((1U << BLOCK_ENTRY_COUNT) - 1);

		state->blocks[elem_idx][bf].use_map[bi >> 3] &=
			~(1U << (bi & 7));
		state->blocks_dirty = true;
		elem->block = 0;
	}
	if ((elem->block == 0) &&
	    (elem->size <= (1U << log2_block_size[elem_idx]))) {
		elem->block = alloc_block(state, elem_idx);
	}

	/* ensure control maintenance scheduled. */
	state->entries_dirty = true;
	guit->misc->schedule(CONTROL_MAINT_TIME, control_maintenance, state);

	*bse = se;

	return NSERROR_OK;
}


/**
 * Open a file using a store ident.
 *
 * @param state The store state to use.
 * @param ident The identifier to open file for.
 * @param elem_idx The element within the store entry to open. The
 *                 value should be be one of the values in the
 *                 store_entry_elem_idx enum. Additionally it may have
 *                 ENTRY_ELEM_COUNT added to it to indicate block file
 *                 names.
 * @param openflags The flags used with the open call.
 * @return An fd from the open call or -1 on error.
 */
static int
store_open(struct store_state *state,
	   entry_ident_t ident,
	   int elem_idx,
	   int openflags)
{
	char *fname;
	nserror ret;
	int fd;

	fname = store_fname(state, ident, elem_idx);
	if (fname == NULL) {
		NSLOG(netsurf, ERROR, "filename error");
		return -1;
	}

	/* ensure all path elements to file exist if creating file */
	if (openflags & O_CREAT) {
		ret = netsurf_mkdir_all(fname);
		if (ret != NSERROR_OK) {
			NSLOG(netsurf, WARNING,
			      "file path \"%s\" could not be created", fname);
			free(fname);
			return -1;
		}
	}

	NSLOG(netsurf, DEBUG, "opening %s", fname);
	fd = open(fname, openflags, S_IRUSR | S_IWUSR);

	free(fname);

	return fd;
}


/**
 * Unlink entries file
 *
 * @param state The backing store state.
 * @return NSERROR_OK on success or error code on failure.
 */
static nserror
unlink_entries(struct store_state *state)
{
	char *fname = NULL;
	nserror ret;

	ret = netsurf_mkpath(&fname, NULL, 2, state->path, ENTRIES_FNAME);
	if (ret != NSERROR_OK) {
		return ret;
	}

	unlink(fname);

	free(fname);
	return NSERROR_OK;
}

/**
 * Read description entries into memory.
 *
 * @param state The backing store state to put the loaded entries in.
 * @return NSERROR_OK on success or error code on faliure.
 */
#if defined(_KOLIBRIOS)
/* One fn 68.27 for the whole index: the kernel stats the file, reads it
 * in a single pass and maps those pages into our space (no copy for an
 * unpacked file); 68.13 gives them back. The stock loop below is three
 * read() calls per entry, and each read() through newlib is an fn 70.0
 * by path -- a directory walk and a cluster-chain walk -- so a 150-entry
 * index cost 450 of them at every start, growing with the cache.
 *
 * The index is written in place now (write_entries), so a crash in the
 * middle of a rewrite can leave a torn tail. Every whole record before
 * the tear is kept; the stock code failed the entire store instead. */
static nserror
read_entries(struct store_state *state)
{
	char *fname = NULL;
	nserror ret;
	ksys_ufile_t uf;
	const uint8_t *p, *end;
	size_t read_entries = 0;
	uint64_t t0 = 0, t1 = 0;

	ret = netsurf_mkpath(&fname, NULL, 2, state->path, ENTRIES_FNAME);
	if (ret != NSERROR_OK) {
		return ret;
	}

	state->entries = hashmap_create(&entries_hashmap_parameters);
	if (state->entries == NULL) {
		free(fname);
		return NSERROR_NOMEM;
	}

	nsu_getmonotonic_ms(&t0);
	uf = _ksys_load_file(fname);
	free(fname);
	if (uf.data == NULL) {
		/* Absent (a fresh cache) or unreadable: an empty index
		 * either way, the objects on disc are simply forgotten. */
		NSLOG(netsurf, INFO, "no entries index");
		state->entries_disc = (size_t) -1;
		return NSERROR_OK;
	}
	state->entries_disc = uf.size;

	p = uf.data;
	end = p + uf.size;
	while ((size_t) (end - p) >= sizeof(uint32_t)) {
		uint32_t urllen;
		char *url;
		nsurl *nsurl;
		struct store_entry *ent;

		memcpy(&urllen, p, sizeof(urllen));
		if (urllen == 0 ||
		    (size_t) (end - p) - sizeof(urllen) <
		    (size_t) urllen + sizeof(*ent)) {
			break;	/* torn tail */
		}
		url = malloc(urllen + 1);
		if (url == NULL) {
			_ksys_free(uf.data);
			return NSERROR_NOMEM;
		}
		memcpy(url, p + sizeof(urllen), urllen);
		url[urllen] = '\0';
		ret = nsurl_create(url, &nsurl);
		free(url);
		if (ret != NSERROR_OK) {
			break;	/* not a URL: the rest is not an index */
		}
		/* The entry owns a ref of nsurl from here on */
		ent = hashmap_insert(state->entries, nsurl);
		if (ent == NULL) {
			nsurl_unref(nsurl);
			_ksys_free(uf.data);
			return NSERROR_NOMEM;
		}
		memcpy(ent, p + sizeof(urllen) + urllen, sizeof(*ent));
		ent->url = nsurl;	/* the copy on disc carries a dead pointer */
		nsurl_unref(nsurl);
		p += sizeof(urllen) + urllen + sizeof(*ent);
		read_entries++;
		/* Note the size allocation */
		state->total_alloc += ent->elem[ENTRY_ELEM_DATA].size;
		state->total_alloc += ent->elem[ENTRY_ELEM_META].size;
		/* And ensure we don't pretend to have this in memory yet */
		ent->elem[ENTRY_ELEM_DATA].flags &=
			~(ENTRY_ELEM_FLAG_HEAP | ENTRY_ELEM_FLAG_MMAP);
		ent->elem[ENTRY_ELEM_META].flags &=
			~(ENTRY_ELEM_FLAG_HEAP | ENTRY_ELEM_FLAG_MMAP);
	}
	nsu_getmonotonic_ms(&t1);
	{
		extern void nsk_log(const char *);
		extern int nsk_log_enabled;
		char b[120];

		if (nsk_log_enabled || p != end) {
			snprintf(b, sizeof(b),
				 "BSINDEX entries=%u bytes=%u ms=%u torn=%u\n",
				 (unsigned) read_entries, (unsigned) uf.size,
				 (unsigned) (t1 - t0), (unsigned) (end - p));
			nsk_log(b);
		}
	}
	_ksys_free(uf.data);

	NSLOG(netsurf, INFO, "Read %"PRIsizet" entries from cache", read_entries);

	return NSERROR_OK;
}
#else
static nserror
read_entries(struct store_state *state)
{
	char *fname = NULL;
	char *url;
	nsurl *nsurl;
	nserror ret;
	size_t read_entries = 0;
	struct store_entry *ent;
	int fd;

	ret = netsurf_mkpath(&fname, NULL, 2, state->path, ENTRIES_FNAME);
	if (ret != NSERROR_OK) {
		return ret;
	}

	state->entries = hashmap_create(&entries_hashmap_parameters);
	if (state->entries == NULL) {
		free(fname);
		return NSERROR_NOMEM;
	}

	fd = open(fname, O_RDWR);
	if (fd != -1) {
		uint32_t urllen;
		while (read(fd, &urllen, sizeof(urllen)) == sizeof(urllen)) {
			url = calloc(1, urllen+1);
			if (url == NULL) {
				close(fd);
				free(fname);
				return NSERROR_NOMEM;
			}
			if (read(fd, url, urllen) != (ssize_t)urllen) {
				free(url);
				close(fd);
				free(fname);
				return NSERROR_INIT_FAILED;
			}
			ret = nsurl_create(url, &nsurl);
			if (ret != NSERROR_OK) {
				free(url);
				close(fd);
				free(fname);
				return ret;
			}
			free(url);
			/* We have to be careful here about nsurl refs */
			ent = hashmap_insert(state->entries, nsurl);
			if (ent == NULL) {
				nsurl_unref(nsurl);
				close(fd);
				free(fname);
				return NSERROR_NOMEM;
			}
			/* At this point, ent actually owns a ref of nsurl */
			if (read(fd, ent, sizeof(*ent)) != sizeof(*ent)) {
				/* The read failed, so reset the ptr */
				ent->url = nsurl; /* It already had a ref */
				nsurl_unref(nsurl);
				close(fd);
				free(fname);
				return NSERROR_INIT_FAILED;
			}
			ent->url = nsurl; /* It already owns a ref */
			nsurl_unref(nsurl);
			NSLOG(netsurf, DEBUG, "Successfully read entry for %s", nsurl_access(ent->url));
			read_entries++;
			/* Note the size allocation */
			state->total_alloc += ent->elem[ENTRY_ELEM_DATA].size;
			state->total_alloc += ent->elem[ENTRY_ELEM_META].size;
			/* And ensure we don't pretend to have this in memory yet */
			ent->elem[ENTRY_ELEM_DATA].flags &= ~(ENTRY_ELEM_FLAG_HEAP | ENTRY_ELEM_FLAG_MMAP);
			ent->elem[ENTRY_ELEM_META].flags &= ~(ENTRY_ELEM_FLAG_HEAP | ENTRY_ELEM_FLAG_MMAP);

		}
		close(fd);
	}

	NSLOG(netsurf, INFO, "Read %"PRIsizet" entries from cache", read_entries);

	free(fname);
	return NSERROR_OK;
}
#endif /* _KOLIBRIOS */


/**
 * Read block file usage bitmaps.
 *
 * @param state The backing store state to put the loaded entries in.
 * @return NSERROR_OK on success or error code on failure.
 */
static nserror
read_blocks(struct store_state *state)
{
	int bfidx; /* block file index */
	int elem_idx;
	int fd;
	ssize_t rd;
	char *fname = NULL;
	nserror ret;

	ret = netsurf_mkpath(&fname, NULL, 2, state->path, BLOCKS_FNAME);
	if (ret != NSERROR_OK) {
		return ret;
	}

	NSLOG(netsurf, INFO, "Initialising block use map from %s", fname);

	fd = open(fname, O_RDWR);
	free(fname);
	if (fd != -1) {
		/* initialise block file use array */
		for (elem_idx = 0; elem_idx < ENTRY_ELEM_COUNT; elem_idx++) {
			for (bfidx = 0; bfidx < BLOCK_FILE_COUNT; bfidx++) {
				rd = read(fd,
					  &state->blocks[elem_idx][bfidx].use_map[0],
					  BLOCK_USE_MAP_SIZE);
				if (rd <= 0) {
					NSLOG(netsurf, ERROR,
					      "reading block file %d use index on file number %d failed",
					      elem_idx,
					      bfidx);
					goto rd_err;
				}
			}
		}
#if defined(_KOLIBRIOS)
		state->blocks_disc = (BLOCK_FILE_COUNT * ENTRY_ELEM_COUNT) *
			BLOCK_USE_MAP_SIZE;
#endif
	rd_err:
		close(fd);

	} else {
		NSLOG(netsurf, INFO, "Initialising block use map to defaults");
		/* ensure block 0 (invalid sentinel) is skipped */
		state->blocks[ENTRY_ELEM_DATA][0].use_map[0] = 1;
		state->blocks[ENTRY_ELEM_META][0].use_map[0] = 1;
	}

	/* initialise block file file descriptors */
	for (bfidx = 0; bfidx < BLOCK_FILE_COUNT; bfidx++) {
		state->blocks[ENTRY_ELEM_DATA][bfidx].fd = -1;
		state->blocks[ENTRY_ELEM_META][bfidx].fd = -1;
	}

	return NSERROR_OK;
}

/**
 * Write the cache tag file.
 *
 * @param state The cache state.
 * @return NSERROR_OK on success or error code on failure.
 */
static nserror
write_cache_tag(struct store_state *state)
{
	FILE *fcachetag;
	nserror ret;
	char *fname = NULL;

	ret = netsurf_mkpath(&fname, NULL, 2, state->path, "CACHEDIR.TAG");
	if (ret != NSERROR_OK) {
		return ret;
	}

	fcachetag = fopen(fname, "wb");

	free(fname);

	if (fcachetag == NULL) {
		return NSERROR_NOT_FOUND;
	}

	fprintf(fcachetag,
		"Signature: 8a477f597d28d172789f06886806bc55\n"
		"# This file is a cache directory tag created by NetSurf.\n"
		"# For information about cache directory tags, see:\n"
		"#	http://www.brynosaurus.com/cachedir/\n");

	fclose(fcachetag);

	return NSERROR_OK;
}

/**
 * Write the control file for the current state.
 *
 * @param state The state to write to the control file.
 * @return NSERROR_OK on success or error code on failure.
 */
static nserror
write_control(struct store_state *state)
{
	FILE *fcontrol;
	nserror ret;
	char *fname = NULL;

	ret = netsurf_mkpath(&fname, NULL, 2, state->path, "control");
	if (ret != NSERROR_OK) {
		return ret;
	}

	NSLOG(netsurf, INFO, "writing control file \"%s\"", fname);

	ret = netsurf_mkdir_all(fname);
	if (ret != NSERROR_OK) {
		free(fname);
		return ret;
	}

	fcontrol = fopen(fname, "wb");

	free(fname);

	if (fcontrol == NULL) {
		return NSERROR_NOT_FOUND;
	}

	fprintf(fcontrol, "%u%c", CONTROL_VERSION, 0);

	fclose(fcontrol);

	return NSERROR_OK;
}


/**
 * Read and parse the control file.
 *
 * @param state The state to read from the control file.
 * @return NSERROR_OK on success or error code on failure.
 */
#if defined(_KOLIBRIOS)
/* Raw fn 70 instead of stdio. Through newlib, fopen("rb") of the control
 * file failed at most startups (BSCTRL fopen=NULL errno=13: open() maps
 * every _ksys_file_info() failure to EACCES), and the stock code treats
 * any non-ENOENT failure as a corrupt cache and removes the whole tree --
 * 227 of 290 logged sessions started with an empty disc cache. Only a
 * file that is really absent (status 5) is "fresh", only a readable file
 * with the wrong version is "wipe"; anything else is logged with the
 * kernel's own status codes and the cache is kept. */
static nserror
read_control(struct store_state *state)
{
	extern void nsk_log(const char *);
	nserror ret;
	char *fname = NULL;
	ksys_file_info_t info;
	ksys_file_status_t rd;
	char buf[16];
	char b[320];
	char *end;
	unsigned long ver;
	int st;

	ret = netsurf_mkpath(&fname, NULL, 2, state->path, "control");
	if (ret != NSERROR_OK) {
		return ret;
	}

	st = _ksys_file_info(fname, &info);
	if (st != 0) {
		int stdir = _ksys_file_info(state->path, &info);

		snprintf(b, sizeof(b), "BSCTRL info=%d dir=%d %.250s\n",
			 st, stdir, fname);
		nsk_log(b);
		free(fname);
		/* 5 = file not found: a fresh cache. Anything else says
		 * nothing about the cache's contents: keep them. */
		return NSERROR_NOT_FOUND;
	}

	rd = _ksys_file_read(fname, 0, sizeof(buf) - 1, buf);
	if (rd.status != 0 && rd.status != KSYS_FS_ERR_EOF) {
		snprintf(b, sizeof(b), "BSCTRL read=%u bytes=%u %.250s\n",
			 rd.status, rd.rw_bytes, fname);
		nsk_log(b);
		free(fname);
		return NSERROR_NOT_FOUND;
	}
	free(fname);
	buf[rd.rw_bytes] = '\0';

	ver = strtoul(buf, &end, 10);
	if (end == buf || *end != '\0' || ver != CONTROL_VERSION) {
		snprintf(b, sizeof(b), "BSCTRL ver=%lu want=%u bytes=%u\n",
			 ver, (unsigned) CONTROL_VERSION, rd.rw_bytes);
		nsk_log(b);
		return NSERROR_INIT_FAILED;
	}

	return NSERROR_OK;
}
#else
static nserror
read_control(struct store_state *state)
{
	nserror ret;
	FILE *fcontrol;
	unsigned int ctrlversion;
	char *fname = NULL;

	ret = netsurf_mkpath(&fname, NULL, 2, state->path, "control");
	if (ret != NSERROR_OK) {
		return ret;
	}

	NSLOG(netsurf, INFO, "opening control file \"%s\"", fname);

	fcontrol = fopen(fname, "rb");

	if (fcontrol == NULL) {
		int err = errno;

		/* unable to open control file */
#if defined(_KOLIBRIOS)
		{
			extern void nsk_log(const char *);
			char b[320];

			snprintf(b, sizeof(b),
				 "BSCTRL fopen=NULL errno=%d %.250s\n",
				 err, fname);
			nsk_log(b);
		}
#endif
		free(fname);
		if (err == ENOENT) {
			return NSERROR_NOT_FOUND;
		} else {
			return NSERROR_INIT_FAILED;
		}
	}
	free(fname);

	/* read control and setup new state */

	/* first line is version */
	if (fscanf(fcontrol, "%u", &ctrlversion) != 1) {
		ctrlversion = 0;
		goto control_error;
	}

	if (ctrlversion != CONTROL_VERSION) {
		goto control_error;
	}

	{
		int tail = fgetc(fcontrol);

		if (tail != 0) {
#if defined(_KOLIBRIOS)
			extern void nsk_log(const char *);
			char b[96];

			snprintf(b, sizeof(b),
				 "BSCTRL ver=%u tail=%d\n", ctrlversion, tail);
			nsk_log(b);
#endif
			fclose(fcontrol);
			return NSERROR_INIT_FAILED;
		}
	}

	fclose(fcontrol);

	return NSERROR_OK;

control_error: /* problem with the control file */
#if defined(_KOLIBRIOS)
	{
		extern void nsk_log(const char *);
		char b[96];

		snprintf(b, sizeof(b), "BSCTRL ver=%u want=%u\n",
			 ctrlversion, (unsigned) CONTROL_VERSION);
		nsk_log(b);
	}
#endif

	fclose(fcontrol);

	return NSERROR_INIT_FAILED;
}




#endif /* _KOLIBRIOS */

/* Functions exported in the backing store table */

/**
 * Initialise the backing store.
 *
 * @param parameters to configure backing store.
 * @return NSERROR_OK on success or error code on failure.
 */
static nserror
initialise(const struct llcache_store_parameters *parameters)
{
	struct store_state *newstate;
	nserror ret;

	/* check backing store is not already initialised */
	if (storestate != NULL) {
		return NSERROR_INIT_FAILED;
	}

	/* if we are not allowed any space simply give up on init */
	if (parameters->limit == 0) {
		return NSERROR_OK;
	}

	/* if the path to the cache directory is not set do not init */
	if (parameters->path == NULL) {
		return NSERROR_OK;
	}

	/* allocate new store state and set defaults */
	newstate = calloc(1, sizeof(struct store_state));
	if (newstate == NULL) {
		return NSERROR_NOMEM;
	}

	newstate->path = strdup(parameters->path);
	newstate->limit = parameters->limit;
	newstate->hysteresis = parameters->hysteresis;
#if defined(_KOLIBRIOS)
	newstate->entries_disc = (size_t) -1;
	newstate->blocks_disc = (size_t) -1;
#endif

	/* read store control and create new if required */
	ret = read_control(newstate);
	if (ret != NSERROR_OK) {
		if (ret == NSERROR_NOT_FOUND) {
			NSLOG(netsurf, INFO, "cache control file not found, making fresh");
		} else {
			NSLOG(netsurf, ERROR, "read control failed %s",
			      messages_get_errorcode(ret));
			ret = netsurf_recursive_rm(newstate->path);
			if (ret != NSERROR_OK) {
				NSLOG(netsurf, WARNING, "Error `%s` while removing `%s`",
				      messages_get_errorcode(ret), newstate->path);
				NSLOG(netsurf, WARNING, "Unable to clean up partial cache state.");
				NSLOG(netsurf, WARNING, "Funky behaviour may ensue.");
			} else {
				NSLOG(netsurf, INFO, "Successfully removed old cache from `%s`",
				      newstate->path);
			}
		}
		ret = write_control(newstate);
		if (ret == NSERROR_OK) {
			unlink_entries(newstate);
			write_cache_tag(newstate);
		}
	}
	if (ret != NSERROR_OK) {
		/* that went well obviously */
		free(newstate->path);
		free(newstate);
		return ret;
	}

	/* read filesystem entries */
	ret = read_entries(newstate);
	if (ret != NSERROR_OK) {
		/* that went well obviously */
		free(newstate->path);
		free(newstate);
		return ret;
	}

	/* read blocks */
	ret = read_blocks(newstate);
	if (ret != NSERROR_OK) {
		/* oh dear */
		hashmap_destroy(newstate->entries);
		free(newstate->path);
		free(newstate);
		return ret;
	}

	storestate = newstate;

	NSLOG(netsurf, INFO, "FS backing store init successful");

	NSLOG(netsurf, INFO,
	      "path:%s limit:%"PRIsizet" hyst:%"PRIsizet,
	      newstate->path,
	      newstate->limit,
	      newstate->hysteresis);
	NSLOG(netsurf, INFO, "Using %"PRIu64"/%"PRIsizet,
	      newstate->total_alloc, newstate->limit);

	return NSERROR_OK;
}


/**
 * Finalise the backing store.
 *
 * \todo This will cause the backing store to leak any outstanding memory
 * allocations. This will probably best be done by a global use count.
 *
 * @return NSERROR_OK on success.
 */
static nserror
finalise(void)
{
	int bf; /* block file index */
	unsigned int op_count;

	if (storestate != NULL) {
#if defined(_KOLIBRIOS)
		bs_drain(storestate);
#endif
		guit->misc->schedule(-1, control_maintenance, storestate);
		write_entries(storestate);
		write_blocks(storestate);

		/* ensure all block files are closed */
		for (bf = 0; bf < BLOCK_FILE_COUNT; bf++) {
			if (storestate->blocks[ENTRY_ELEM_DATA][bf].fd != -1) {
				close(storestate->blocks[ENTRY_ELEM_DATA][bf].fd);
			}
			if (storestate->blocks[ENTRY_ELEM_META][bf].fd != -1) {
				close(storestate->blocks[ENTRY_ELEM_META][bf].fd);
			}
		}

		op_count = storestate->hit_count + storestate->miss_count;

		/* avoid division by zero */
		if (op_count > 0) {
			NSLOG(netsurf, INFO,
			      "Cache total/hit/miss/fail (counts) %d/%"PRIsizet"/%"PRIsizet"/%d (100%%/%"PRIsizet"%%/%"PRIsizet"%%/%d%%)",
			      op_count,
			      storestate->hit_count,
			      storestate->miss_count,
			      0,
			      (storestate->hit_count * 100) / op_count,
			      (storestate->miss_count * 100) / op_count,
			      0);
		}

		hashmap_destroy(storestate->entries);
		free(storestate->path);
		free(storestate);
		storestate = NULL;
	}
	return NSERROR_OK;
}


/**
 * Write an element of an entry to backing storage in a small block file.
 *
 * \param state The backing store state to use.
 * \param bse The entry to store
 * \param elem_idx The element index within the entry.
 * \return NSERROR_OK on success or error code.
 */
static nserror store_write_block(struct store_state *state,
			 struct store_entry *bse,
			 int elem_idx)
{
	block_index_t bf = (bse->elem[elem_idx].block >> BLOCK_ENTRY_COUNT) &
		((1 << BLOCK_FILE_COUNT) - 1); /* block file block resides in */
	block_index_t bi = bse->elem[elem_idx].block & ((1U << BLOCK_ENTRY_COUNT) -1); /* block index in file */
	ssize_t wr;
	off_t offst;

	/* ensure the block file fd is good */
	if (state->blocks[elem_idx][bf].fd == -1) {
		state->blocks[elem_idx][bf].fd = store_open(state, bf,
				elem_idx + ENTRY_ELEM_COUNT, O_CREAT | O_RDWR);
		if (state->blocks[elem_idx][bf].fd == -1) {
			NSLOG(netsurf, ERROR, "Open failed errno %d", errno);
			return NSERROR_SAVE_FAILED;
		}

		/* flag that a block file has been opened */
		state->blocks_opened = true;
	}

	offst = (unsigned int)bi << log2_block_size[elem_idx];

	wr = nsu_pwrite(state->blocks[elem_idx][bf].fd,
			bse->elem[elem_idx].data,
			bse->elem[elem_idx].size,
			offst);
	if (wr != (ssize_t)bse->elem[elem_idx].size) {
		NSLOG(netsurf, ERROR,
		      "Write failed %"PRIssizet" of %"PRId32" bytes from %p at %"PRIsizet" block %"PRIu16" errno %d",
		      wr,
		      bse->elem[elem_idx].size,
		      bse->elem[elem_idx].data,
		      (size_t)offst,
		      bse->elem[elem_idx].block,
		      errno);
		return NSERROR_SAVE_FAILED;
	}

	NSLOG(netsurf, INFO,
	      "Wrote %"PRIssizet" bytes from %p at %"PRIsizet" block %d", wr,
	      bse->elem[elem_idx].data, (size_t)offst,
	      bse->elem[elem_idx].block);

	return NSERROR_OK;
}

/**
 * Write an element of an entry to backing storage as an individual file.
 *
 * \param state The backing store state to use.
 * \param bse The entry to store
 * \param elem_idx The element index within the entry.
 * \return NSERROR_OK on success or error code.
 */
static nserror store_write_file(struct store_state *state,
			 struct store_entry *bse,
			 int elem_idx)
{
	ssize_t wr;
	int fd;
	int err;

	fd = store_open(state, nsurl_hash(bse->url), elem_idx, O_CREAT | O_WRONLY);
	if (fd < 0) {
		perror("");
		NSLOG(netsurf, ERROR, "Open failed %d errno %d", fd, errno);
		return NSERROR_SAVE_FAILED;
	}

	wr = write(fd, bse->elem[elem_idx].data, bse->elem[elem_idx].size);
	err = errno; /* close can change errno */

	close(fd);
	if (wr != (ssize_t)bse->elem[elem_idx].size) {
		NSLOG(netsurf, ERROR,
		      "Write failed %"PRIssizet" of %"PRId32" bytes from %p errno %d",
		      wr,
		      bse->elem[elem_idx].size,
		      bse->elem[elem_idx].data,
		      err);

		/** @todo Delete the file? */
		return NSERROR_SAVE_FAILED;
	}

	NSLOG(netsurf, VERBOSE, "Wrote %"PRIssizet" bytes from %p", wr,
	      bse->elem[elem_idx].data);

	return NSERROR_OK;
}

#if defined(_KOLIBRIOS)
/* ------------------------------------------------------------------ */
/* Asynchronous writeout                                               */
/*                                                                     */
/* llcache_persist() hands the store its objects five seconds after    */
/* the page stops fetching, in 100 KB slices every 100 ms, and each    */
/* slice used to block the browser thread for the FAT round trips of   */
/* every object in it (PERSIST ms=70-78 on tomshardware, 38 slices):   */
/* the page stutters under the wheel for the first seconds after it    */
/* has loaded. Now store() does only the bookkeeping -- index entry,   */
/* block allocation, eviction, directory -- and queues the bytes; an   */
/* fn 51 thread writes them with raw fn 70 calls by path, the same     */
/* shape as the JS bytecode cache's worker (qjs_prof.c).              */
/*                                                                     */
/* Ownership while a job is queued: the element keeps an extra ref on  */
/* its heap data, so llcache's release() cannot free the buffer under  */
/* the writer, fetch() of the same URL is served from that in-memory   */
/* copy, and an invalidate()/evict of the entry is deferred by the     */
/* stock "referenced allocation" rule until the reaper drops the ref.  */
/* A failed write invalidates the entry; llcache then treats the next  */
/* read as a miss and refetches, as it does for any store failure.     */
/*                                                                     */
/* The worker touches nothing of libc: no errno, no malloc, no log.    */
/* Everything is prepared on the main thread and reported by the       */
/* reaper, which runs on the main thread too. One worker at a time;    */
/* jobs queued while it runs form the next batch.                      */
/* ------------------------------------------------------------------ */

/* Per fn 70.3 call. This is also how long the worker holds the FAT
 * driver's per-partition mutex (fat.inc fat_lock): the browser thread
 * queues on it for its own file calls -- the log, the index rewrite, a
 * cache read -- so the chunk bounds that wait, not just the syscall. */
#define BS_JOB_CHUNK (64u * 1024u)
#define BS_REAP_MS 10		/* the scheduler's tick; fn 23 counts 10 ms */

struct bs_job {
	struct bs_job *next;
	char path[512];		/* block file, or the object's own file */
	uint64_t offset;
	int create;		/* own file: fn 70.2 create first */
	const uint8_t *data;	/* the element's heap data, ref held */
	uint32_t size;
	nsurl *url;		/* ref held: names the entry for the reaper */
	int elem_idx;
	int ok;			/* set by the worker */
	/* run of neighbouring blocks (bs_merge_runs): the head carries the
	 * fused bytes, the members ride on its write */
	uint8_t *staging;	/* head: run_size bytes to write at offset */
	uint32_t run_size;
	unsigned runs;		/* head: members including itself */
	int in_run;		/* member: written by the head before it */
};

static struct bs_job *bs_pending;	/* main thread's: not handed over yet */
static struct bs_job *bs_pending_tail;
static struct bs_job *bs_active;	/* the worker's while bs_worker_go */
static int bs_kick_armed;
static uint64_t bs_batch_t0;

/* One worker thread for the life of the store, created on the first
 * batch. Creating a thread puts its slot on top of the window stack
 * (alloc_thread_slot takes the lowest free slot, and in a session where
 * the browser started last that is above thread_count), and putting the
 * focus back with fn 18.3 is not free: it sets window_minimize=2 before
 * its "already active" check, so a minimised browser pops back up; and
 * it spins on mouse.active_sys_window.action, so the browser thread
 * sits inside the syscall for as long as the user is dragging a window.
 * Once per session is tolerable; once per persist slice (38 on
 * tomshardware) is not.
 *
 * The flags are the whole protocol. Main sets bs_active and raises go;
 * the worker writes, clears go and raises done; the reaper sees done.
 * Single core under QEMU and volatile stores in program order are all
 * this needs; the compiler barriers keep the order in the object code. */
static volatile int bs_worker_go;	/* main -> worker: bs_active is yours */
static volatile int bs_worker_done;	/* worker -> main: batch written */
static volatile int bs_worker_stop;	/* main -> worker: leave */
static volatile int bs_worker_gone;	/* worker -> main: left */
static int bs_worker_tid;		/* 0 never started, -1 refused */
static volatile unsigned bs_done_tick;	/* fn 26.9 when the batch finished */
static unsigned bs_start_tick;
static int bs_owner_pid;
static uint8_t bs_worker_stack[32768] __attribute__((aligned(16)));

#define bs_barrier() __asm__ __volatile__ ("" ::: "memory")

/* Bytes queued and not yet written. llcache_persist() reads it to pace
 * itself: it stops handing objects over while this is above its cap. */
size_t nsk_bs_pending_bytes;

static nserror entry_release_alloc(struct store_entry_element *elem);

/* An own file is written whole, in the one fn 70.2 that creates it
 * (bs_file_create_data): create-then-write is one directory walk and
 * one disk_sync instead of the create plus a 70.3 per BS_JOB_CHUNK
 * (five synchronous flushes for a 200 KB object). Every object that gets
 * an own file is at most llcache's persist cap (256 KB), so in practice
 * this is every one of them; anything bigger keeps the chunked path so
 * the FAT lock is not held for a multi-megabyte write. */
#define BS_CREATE_MAX (256u * 1024u)

/* Write every job of a list that is not written yet. Raw fn 70 by path
 * only: this runs on the worker thread, and on the main thread as the
 * fallback when there is no worker and at finalise.
 *
 * A run head (bs_merge_runs) carries the bytes of several neighbouring
 * blocks in one staging buffer: one 70.3 writes them all, and the
 * members ride on its result. */
static void bs_run_jobs(struct bs_job *list)
{
	struct bs_job *j;

	for (j = list; j != NULL; j = j->next) {
		size_t done = 0;
		int ok = 1;
		const uint8_t *data = j->data;
		uint32_t size = j->size;

		if (j->ok || j->in_run) {
			continue;
		}
		if (j->create && j->size <= BS_CREATE_MAX) {
			ksys_file_status_t st;

			st = bs_file_create_data(j->path, j->data, j->size);
			if (st.status != 0 || st.rw_bytes != j->size) {
				_ksys_file_delete(j->path);
				continue;
			}
			j->ok = 1;
			continue;
		}
		if (j->create && _ksys_file_create(j->path).status != 0) {
			continue;
		}
		if (j->staging != NULL) {
			data = j->staging;
			size = j->run_size;
		}
		while (done < size) {
			uint32_t n = size - done;
			ksys_file_status_t st;

			if (n > BS_JOB_CHUNK) {
				n = BS_JOB_CHUNK;
			}
			st = _ksys_file_write(j->path, j->offset + done, n,
					      data + done);
			/* fat_Write reports a full disk as a status, with
			 * the partial count in rw_bytes; the count check is
			 * for a driver that does not. */
			if (st.status != 0 || st.rw_bytes != n) {
				ok = 0;
				break;
			}
			done += n;
		}
		if (!ok) {
			if (j->create) {
				_ksys_file_delete(j->path);
			}
			continue;
		}
		j->ok = 1;
		if (j->staging != NULL) {
			struct bs_job *m;

			for (m = j->next; m != NULL && m->in_run; m = m->next) {
				m->ok = 1;
			}
		}
	}
}

/* Main thread, before a batch is handed over: order the jobs by file
 * and offset, and fuse neighbouring blocks of one block file into runs.
 *
 * alloc_block() hands out the lowest free bit, so the small objects of
 * one persist slice land in consecutive 8 KB slots of the same dblk/mblk
 * file -- and each was its own 70.3, i.e. its own directory walk and
 * disk_sync: a slice of thirty small objects was sixty synchronous
 * flushes for data and metadata. A run is written as one call from a
 * staging buffer (the worker may not malloc, so it is built here and
 * freed by the reaper): every member's bytes at its own slot, the gap
 * between an object's end and its slot's end zero-filled. A run stops
 * at BS_JOB_CHUNK so the FAT lock is held no longer than before. */
static int bs_job_cmp(const void *va, const void *vb)
{
	const struct bs_job *a = *(const struct bs_job *const *) va;
	const struct bs_job *b = *(const struct bs_job *const *) vb;
	int c = strcmp(a->path, b->path);

	if (c != 0) {
		return c;
	}
	return (a->offset < b->offset) ? -1 : (a->offset > b->offset);
}

static struct bs_job *bs_merge_runs(struct bs_job *list)
{
	struct bs_job **arr, *j;
	size_t n = 0, i;

	for (j = list; j != NULL; j = j->next) {
		n++;
	}
	if (n < 2) {
		return list;
	}
	arr = malloc(n * sizeof(*arr));
	if (arr == NULL) {
		return list;
	}
	for (j = list, i = 0; j != NULL; j = j->next) {
		arr[i++] = j;
	}
	qsort(arr, n, sizeof(*arr), bs_job_cmp);
	for (i = 0; i < n; i++) {
		arr[i]->next = (i + 1 < n) ? arr[i + 1] : NULL;
	}
	list = arr[0];

	for (i = 0; i < n; ) {
		struct bs_job *head = arr[i];
		size_t slot, k, cnt = 1;
		uint64_t end;
		uint32_t total;

		if (head->create) {
			i++;
			continue;
		}
		slot = (size_t) 1 << log2_block_size[head->elem_idx];
		/* A block job never exceeds its slot (set_store_entry drops
		 * the block when the element outgrows it). Checked anyway:
		 * the staging buffer below is sized in whole slots, so an
		 * oversized member would run off the end of it. */
		if (head->size > slot) {
			i++;
			continue;
		}
		end = head->offset + slot;
		for (k = i + 1; k < n; k++) {
			struct bs_job *m = arr[k];

			if (m->create || m->elem_idx != head->elem_idx ||
			    m->offset != end || m->size > slot ||
			    strcmp(m->path, head->path) != 0 ||
			    (end - head->offset) + m->size > BS_JOB_CHUNK) {
				break;
			}
			end += slot;
			cnt++;
		}
		if (cnt >= 2) {
			/* the last member needs no padding after it */
			total = (uint32_t) ((cnt - 1) * slot) + arr[i + cnt - 1]->size;
			head->staging = malloc(total);
			if (head->staging != NULL) {
				memset(head->staging, 0, total);
				for (k = 0; k < cnt; k++) {
					struct bs_job *m = arr[i + k];

					memcpy(head->staging + k * slot,
					       m->data, m->size);
					if (k > 0) {
						m->in_run = 1;
					}
				}
				head->run_size = total;
				head->runs = (unsigned) cnt;
			}
		}
		i += cnt;
	}
	free(arr);
	return list;
}

static void bs_worker(void)
{
	unsigned idle_ms = 0;	/* since the last batch, capped */
	unsigned check_ms = 0;	/* since the last owner check */

	/* frontends/kolibrios/kolibri_thread.c: the thread id the malloc
	 * lock needs, and a struct _reent of its own. */
	nsk_thread_init(bs_worker_stack,
			bs_worker_stack + sizeof(bs_worker_stack));

	for (;;) {
		unsigned step;

		bs_barrier();
		if (bs_worker_stop) {
			break;
		}
		if (bs_worker_go) {
			bs_run_jobs(bs_active);
			bs_done_tick = nsk_ticks_cs();
			bs_barrier();
			bs_worker_go = 0;
			bs_worker_done = 1;
			idle_ms = 0;
			continue;
		}
		/* Persist slices come 100 ms apart for a few seconds, then
		 * nothing until the next page: 10 ms while a burst is on,
		 * 100 ms once it has gone quiet. Nothing waits on the
		 * pickup latency but the disk. */
		step = (idle_ms < 1000) ? 10 : 100;
		_ksys_delay(step / 10);
		if (idle_ms < 1000) {
			idle_ms += step;
		}
		/* The owner's pid is the main thread's tid; fn 18.21 stops
		 * finding it once that thread is gone, whether or not
		 * finalise() ran. A process whose last thread is this one
		 * would otherwise keep its whole heap (the mouse sampler
		 * did exactly that). */
		check_ms += step;
		if (check_ms >= 500) {
			unsigned slot;

			check_ms = 0;
			__asm__ __volatile__ ("int $0x40" : "=a"(slot)
					      : "a"(18), "b"(21),
						"c"(bs_owner_pid));
			if (slot == 0) {
				_ksys_exit();
			}
		}
	}
	bs_barrier();
	bs_worker_gone = 1;
	_ksys_exit();
}

/* First batch: start the worker. Returns whether there is one. */
static int bs_worker_start(void)
{
	unsigned active_slot;
	ksys_thread_t ti;
	int tid;

	if (bs_worker_tid != 0) {
		return bs_worker_tid > 0;
	}
	_ksys_thread_info(&ti, -1);
	bs_owner_pid = ti.pid;
	bs_worker_go = bs_worker_done = 0;
	bs_worker_stop = bs_worker_gone = 0;
	bs_barrier();

	/* Creating a thread moves keyboard focus to it (see the mouse
	 * sampler in libnsfb): remember the active window, put it back. */
	__asm__ __volatile__ ("int $0x40" : "=a"(active_slot)
			      : "a"(18), "b"(7));
	tid = _ksys_create_thread(bs_worker,
				  bs_worker_stack + sizeof(bs_worker_stack) - 16);
	__asm__ __volatile__ ("int $0x40" :: "a"(18), "b"(3),
			      "c"(active_slot));
	{
		extern void nsk_log(const char *);
		extern int nsk_log_enabled;
		char b[96];

		if (nsk_log_enabled) {
			snprintf(b, sizeof(b),
				 "BSWORKER tid=%d owner=%d slot=%u\n",
				 tid, bs_owner_pid, active_slot);
			nsk_log(b);
		}
	}
	if (tid <= 0) {
		bs_worker_tid = -1;
		return 0;
	}
	bs_worker_tid = tid;
	return 1;
}

/* finalise: ask the worker to leave, then make sure it did. Its idle
 * step is at most 100 ms; fn 18.18 is for a thread that is somehow
 * stuck inside a file call, which the drain above has already waited
 * for. */
static void bs_worker_shutdown(void)
{
	int i;

	if (bs_worker_tid <= 0) {
		return;
	}
	bs_worker_stop = 1;
	bs_barrier();
	for (i = 0; i < 30 && !bs_worker_gone; i++) {
		_ksys_delay(1);
	}
	if (!bs_worker_gone) {
		__asm__ __volatile__ ("int $0x40" :: "a"(18), "b"(18),
				      "c"(bs_worker_tid));
	}
	bs_worker_tid = -1;
}

/* Main thread: a job is finished, drop its ref and settle the entry. */
static void bs_complete(struct store_state *state, struct bs_job *j,
			unsigned *failed)
{
	struct store_entry *bse = hashmap_lookup(state->entries, j->url);

	if (bse != NULL) {
		entry_release_alloc(&bse->elem[j->elem_idx]);
		if (!j->ok || (bse->flags & ENTRY_FLAGS_INVALID) != 0) {
			/* Failed, or invalidated while queued: finish the
			 * invalidation now that nothing holds the data. With
			 * the other element still referenced this only marks
			 * the entry; that element's completion removes it. */
			invalidate_entry(state, bse);
		}
	}
	if (!j->ok) {
		(*failed)++;
	}
	nsk_bs_pending_bytes -= j->size;
	nsurl_unref(j->url);
	free(j->staging);
	free(j);
}

/* Main thread, after the batch is written: settle the whole batch. */
static void bs_reap(struct store_state *state)
{
	struct bs_job *j, *next;
	unsigned n = 0, failed = 0, calls = 0;
	size_t bytes = 0;
	uint64_t t1 = 0;

	for (j = bs_active; j != NULL; j = next) {
		next = j->next;
		n++;
		bytes += j->size;
		if (!j->in_run) {
			calls++;	/* one write per head or lone job */
		}
		bs_complete(state, j, &failed);
	}
	bs_active = NULL;

	nsu_getmonotonic_ms(&t1);
	{
		extern void nsk_log(const char *);
		extern int nsk_log_enabled;
		char b[120];

		if (nsk_log_enabled) {
			/* disk= is the worker's own clock; ms= runs to the
			 * reap and includes whatever the main thread was
			 * busy with when the batch finished (a REBOXFULL of
			 * 2.2 s showed up here as ms=2760). */
			snprintf(b, sizeof(b),
				 "BSWRITE jobs=%u writes=%u bytes=%u disk=%u "
				 "ms=%u fail=%u\n",
				 n, calls, (unsigned) bytes,
				 (bs_done_tick - bs_start_tick) * 10u,
				 (unsigned) (t1 - bs_batch_t0), failed);
			nsk_log(b);
		}
	}
}

static void bs_reaper_cb(void *p);

static void bs_kick(struct store_state *state)
{
	if (bs_active != NULL || bs_pending == NULL) {
		return;
	}
	bs_active = bs_merge_runs(bs_pending);
	bs_pending = bs_pending_tail = NULL;
	nsu_getmonotonic_ms(&bs_batch_t0);

	if (!bs_worker_start()) {
		/* No thread to be had: write here, as before. */
		bs_start_tick = bs_done_tick = 0;
		bs_run_jobs(bs_active);
		bs_reap(state);
		return;
	}
	bs_worker_done = 0;
	bs_start_tick = nsk_ticks_cs();
	bs_done_tick = bs_start_tick;
	bs_barrier();
	bs_worker_go = 1;
	guit->misc->schedule(BS_REAP_MS, bs_reaper_cb, state);
}

static void bs_reaper_cb(void *p)
{
	struct store_state *state = p;

	bs_barrier();
	if (!bs_worker_done) {
		if (!bs_worker_gone) {
			guit->misc->schedule(BS_REAP_MS, bs_reaper_cb, state);
			return;
		}
		/* The worker left on its own (owner check misfired):
		 * finish this batch here and write in place from now on. */
		bs_run_jobs(bs_active);
		bs_worker_tid = -1;
	}
	bs_reap(state);
	bs_kick(state);
}

/* 0 ms after the first enqueue, i.e. once the persist slice that queued
 * it has returned: the whole slice goes to the worker as one batch. */
static void bs_kick_cb(void *p)
{
	bs_kick_armed = 0;
	bs_kick(p);
}

/* Queue an element for writing; on any trouble fall back to the
 * synchronous path, which is exactly what ran before. */
static nserror bs_enqueue(struct store_state *state,
			  struct store_entry *bse, int elem_idx)
{
	struct store_entry_element *elem = &bse->elem[elem_idx];
	struct bs_job *j = NULL;
	char *fname = NULL;
	uint64_t offset = 0;
	int create = 0;

	if (elem->block != 0) {
		block_index_t bf = (elem->block >> BLOCK_ENTRY_COUNT) &
			((1 << BLOCK_FILE_COUNT) - 1);
		block_index_t bi = elem->block & ((1U << BLOCK_ENTRY_COUNT) - 1);

		/* The block file is created and kept open here, on the main
		 * thread, because reads go through this fd; the worker
		 * writes into the same file by path. */
		if (state->blocks[elem_idx][bf].fd == -1) {
			state->blocks[elem_idx][bf].fd = store_open(state, bf,
					elem_idx + ENTRY_ELEM_COUNT,
					O_CREAT | O_RDWR);
			if (state->blocks[elem_idx][bf].fd == -1) {
				goto fallback;
			}
			state->blocks_opened = true;
		}
		fname = store_fname(state, bf, elem_idx + ENTRY_ELEM_COUNT);
		offset = (uint64_t) bi << log2_block_size[elem_idx];
	} else {
		/* The leaf directory (d/XX or m/XX, 64 per element) is
		 * created once and remembered: mkdir_all was an fn 70.5
		 * stat per object before, on every store. */
		unsigned leaf = nsurl_hash(bse->url) & 0x3f;
		uint64_t bit = (uint64_t) 1 << leaf;

		fname = store_fname(state, nsurl_hash(bse->url), elem_idx);
		if (fname == NULL) {
			goto fallback;
		}
		if ((state->leaf_ok[elem_idx] & bit) == 0) {
			if (netsurf_mkdir_all(fname) != NSERROR_OK) {
				goto fallback;
			}
			state->leaf_ok[elem_idx] |= bit;
		}
		create = 1;
	}
	if (fname == NULL || strlen(fname) >= sizeof(j->path)) {
		goto fallback;
	}
	j = calloc(1, sizeof(*j));
	if (j == NULL) {
		goto fallback;
	}
	strcpy(j->path, fname);
	free(fname);
	fname = NULL;

	j->offset = offset;
	j->create = create;
	j->data = elem->data;
	j->size = elem->size;
	j->url = nsurl_ref(bse->url);
	j->elem_idx = elem_idx;
	elem->ref++;	/* the queue's hold on the data */

	if (bs_pending_tail != NULL) {
		bs_pending_tail->next = j;
	} else {
		bs_pending = j;
	}
	bs_pending_tail = j;
	nsk_bs_pending_bytes += j->size;

	if (!bs_kick_armed) {
		bs_kick_armed = 1;
		guit->misc->schedule(0, bs_kick_cb, state);
	}
	return NSERROR_OK;

fallback:
	free(fname);
	free(j);
	if (elem->block != 0) {
		return store_write_block(state, bse, elem_idx);
	}
	return store_write_file(state, bse, elem_idx);
}

/* Main thread, at finalise: nothing may be left in flight when the
 * index is written and the state freed, and no thread may outlive the
 * main one. */
static void bs_drain(struct store_state *state)
{
	if (bs_kick_armed) {
		guit->misc->schedule(-1, bs_kick_cb, state);
		bs_kick_armed = 0;
	}
	if (bs_active != NULL) {
		guit->misc->schedule(-1, bs_reaper_cb, state);
		for (;;) {
			bs_barrier();
			if (bs_worker_done || bs_worker_gone) {
				break;
			}
			_ksys_delay(1);
		}
		if (!bs_worker_done) {
			bs_start_tick = bs_done_tick = 0;
			bs_run_jobs(bs_active);
		}
		bs_reap(state);
	}
	while (bs_pending != NULL) {
		bs_active = bs_merge_runs(bs_pending);
		bs_pending = bs_pending_tail = NULL;
		nsu_getmonotonic_ms(&bs_batch_t0);
		bs_start_tick = bs_done_tick = 0;
		bs_run_jobs(bs_active);
		bs_reap(state);
	}
	bs_worker_shutdown();
}
#endif /* _KOLIBRIOS */

/**
 * Place an object in the backing store.
 *
 * takes ownership of the heap block passed in.
 *
 * @param url The url is used as the unique primary key for the data.
 * @param bsflags The flags to control how the object is stored.
 * @param data The objects source data.
 * @param datalen The length of the \a data.
 * @return NSERROR_OK on success or error code on failure.
 */
static nserror
store(nsurl *url,
      enum backing_store_flags bsflags,
      uint8_t *data,
      const size_t datalen)
{
	nserror ret;
	struct store_entry *bse;
	int elem_idx;

	/* check backing store is initialised */
	if (storestate == NULL) {
		return NSERROR_INIT_FAILED;
	}

	/* calculate the entry element index */
	if ((bsflags & BACKING_STORE_META) != 0) {
		elem_idx = ENTRY_ELEM_META;
	} else {
		elem_idx = ENTRY_ELEM_DATA;
	}

	/* set the store entry up */
	ret = set_store_entry(storestate, url, elem_idx, data, datalen, &bse);
	if (ret != NSERROR_OK) {
		NSLOG(netsurf, ERROR, "store entry setting failed");
		return ret;
	}

#if defined(_KOLIBRIOS)
	ret = bs_enqueue(storestate, bse, elem_idx);
#else
	if (bse->elem[elem_idx].block != 0) {
		/* small block storage */
		ret = store_write_block(storestate, bse, elem_idx);
	} else {
		/* separate file in backing store */
		ret = store_write_file(storestate, bse, elem_idx);
	}
#endif

	return ret;
}

/**
 * release any allocation for an entry
 */
static nserror entry_release_alloc(struct store_entry_element *elem)
{
	if ((elem->flags & ENTRY_ELEM_FLAG_HEAP) != 0) {
		elem->ref--;
		if (elem->ref == 0) {
			NSLOG(netsurf, DEEPDEBUG, "freeing %p", elem->data);
			free(elem->data);
			elem->flags &= ~ENTRY_ELEM_FLAG_HEAP;
		}
	}
	return NSERROR_OK;
}


/**
 * Read an element of an entry from a small block file in the backing storage.
 *
 * \param state The backing store state to use.
 * \param bse The entry to read.
 * \param elem_idx The element index within the entry.
 * \return NSERROR_OK on success or error code.
 */
static nserror store_read_block(struct store_state *state,
			 struct store_entry *bse,
			 int elem_idx)
{
	block_index_t bf = (bse->elem[elem_idx].block >> BLOCK_ENTRY_COUNT) &
		((1 << BLOCK_FILE_COUNT) - 1); /* block file block resides in */
	block_index_t bi = bse->elem[elem_idx].block & ((1 << BLOCK_ENTRY_COUNT) -1); /* block index in file */
	ssize_t rd;
	off_t offst;

	/* ensure the block file fd is good */
	if (state->blocks[elem_idx][bf].fd == -1) {
		state->blocks[elem_idx][bf].fd = store_open(state, bf,
				elem_idx + ENTRY_ELEM_COUNT, O_CREAT | O_RDWR);
		if (state->blocks[elem_idx][bf].fd == -1) {
			NSLOG(netsurf, ERROR, "Open failed errno %d", errno);
			return NSERROR_SAVE_FAILED;
		}

		/* flag that a block file has been opened */
		state->blocks_opened = true;
	}

	offst = (unsigned int)bi << log2_block_size[elem_idx];

	rd = nsu_pread(state->blocks[elem_idx][bf].fd,
		       bse->elem[elem_idx].data,
		       bse->elem[elem_idx].size,
		       offst);
	if (rd != (ssize_t)bse->elem[elem_idx].size) {
		NSLOG(netsurf, ERROR,
		      "Failed reading %"PRIssizet" of %"PRId32" bytes into %p from %"PRIsizet" block %"PRIu16" errno %d",
		      rd,
		      bse->elem[elem_idx].size,
		      bse->elem[elem_idx].data,
		      (size_t)offst,
		      bse->elem[elem_idx].block,
		      errno);
		return NSERROR_SAVE_FAILED;
	}

	NSLOG(netsurf, DEEPDEBUG,
	      "Read %"PRIssizet" bytes into %p from %"PRIsizet" block %d", rd,
	      bse->elem[elem_idx].data, (size_t)offst,
	      bse->elem[elem_idx].block);

	return NSERROR_OK;
}

/**
 * Read an element of an entry from an individual file in the backing storage.
 *
 * \param state The backing store state to use.
 * \param bse The entry to read.
 * \param elem_idx The element index within the entry.
 * \return NSERROR_OK on success or error code.
 */
#if defined(_KOLIBRIOS)
/* One fn 70.0 by path, for the size the index already knows. Through
 * newlib this was open() -- an fn 70.5 -- then read(), then close(): two
 * kernel calls and two directory walks to fetch one element. */
static nserror store_read_file(struct store_state *state,
			 struct store_entry *bse,
			 int elem_idx)
{
	char *fname = store_fname(state, nsurl_hash(bse->url), elem_idx);
	ksys_file_status_t st;

	if (fname == NULL) {
		return NSERROR_NOMEM;
	}
	st = _ksys_file_read(fname, 0, bse->elem[elem_idx].size,
			     bse->elem[elem_idx].data);
	free(fname);
	if ((st.status != 0 && st.status != KSYS_FS_ERR_EOF) ||
	    st.rw_bytes != bse->elem[elem_idx].size) {
		NSLOG(netsurf, ERROR,
		      "read failed status %u got %u of %"PRId32,
		      st.status, st.rw_bytes, bse->elem[elem_idx].size);
		return NSERROR_NOT_FOUND;
	}

	return NSERROR_OK;
}
#else
static nserror store_read_file(struct store_state *state,
			 struct store_entry *bse,
			 int elem_idx)
{
	int fd;
	ssize_t rd; /* return from read */
	int ret = NSERROR_OK;
	size_t tot = 0; /* total size */

	/* separate file in backing store */
	fd = store_open(storestate, nsurl_hash(bse->url), elem_idx, O_RDONLY);
	if (fd < 0) {
		NSLOG(netsurf, ERROR, "Open failed %d errno %d", fd, errno);
		/** @todo should this invalidate the entry? */
		return NSERROR_NOT_FOUND;
	}

	while (tot < bse->elem[elem_idx].size) {
		rd = read(fd,
			  bse->elem[elem_idx].data + tot,
			  bse->elem[elem_idx].size - tot);
		if (rd <= 0) {
			NSLOG(netsurf, ERROR,
			      "read error returned %"PRIssizet" errno %d",
			      rd,
			      errno);
			ret = NSERROR_NOT_FOUND;
			break;
		}
		tot += rd;
	}

	close(fd);

	NSLOG(netsurf, DEEPDEBUG, "Read %"PRIsizet" bytes into %p", tot,
	      bse->elem[elem_idx].data);

	return ret;
}
#endif /* _KOLIBRIOS */

/**
 * Retrieve an object from the backing store.
 *
 * @param[in] url The url is used as the unique primary key for the data.
 * @param[in] bsflags The flags to control how the object is retrieved.
 * @param[out] data_out The objects data.
 * @param[out] datalen_out The length of the \a data retrieved.
 * @return NSERROR_OK on success or error code on failure.
 */
static nserror
fetch(nsurl *url,
      enum backing_store_flags bsflags,
      uint8_t **data_out,
      size_t *datalen_out)
{
	nserror ret;
	struct store_entry *bse;
	struct store_entry_element *elem;
	int elem_idx;

	/* check backing store is initialised */
	if (storestate == NULL) {
		return NSERROR_INIT_FAILED;
	}

	/* fetch store entry */
	ret = get_store_entry(storestate, url, &bse);
	if (ret != NSERROR_OK) {
		NSLOG(netsurf, DEBUG, "Entry for %s not found", nsurl_access(url));
		storestate->miss_count++;
		return ret;
	}
	storestate->hit_count++;

	NSLOG(netsurf, DEBUG, "retrieving cache data for url:%s",
	      nsurl_access(url));

	/* calculate the entry element index */
	if ((bsflags & BACKING_STORE_META) != 0) {
		elem_idx = ENTRY_ELEM_META;
	} else {
		elem_idx = ENTRY_ELEM_DATA;
	}
	elem = &bse->elem[elem_idx];

	/* if an allocation already exists return it */
	if ((elem->flags & ENTRY_ELEM_FLAG_HEAP) != 0) {
		/* use the existing allocation and bump the ref count. */
		elem->ref++;

		NSLOG(netsurf, DEEPDEBUG,
		      "Using existing entry (%p) allocation %p refs:%d", bse,
		      elem->data, elem->ref);

	} else {
		/* allocate from the heap */
		elem->data = malloc(elem->size);
		if (elem->data == NULL) {
			NSLOG(netsurf, ERROR,
			      "Failed to create new heap allocation");
			return NSERROR_NOMEM;
		}
		NSLOG(netsurf, DEEPDEBUG, "Created new heap allocation %p",
		      elem->data);

		/* mark the entry as having a valid heap allocation */
		elem->flags |= ENTRY_ELEM_FLAG_HEAP;
		elem->ref = 1;

		/* fill the new block */
		if (elem->block != 0) {
			ret = store_read_block(storestate, bse, elem_idx);
		} else {
			ret = store_read_file(storestate, bse, elem_idx);
		}
	}

	/* free the allocation if there is a read error */
	if (ret != NSERROR_OK) {
		entry_release_alloc(elem);
	} else {
		/* update stats and setup return pointers */
		storestate->hit_size += elem->size;

		*data_out = elem->data;
		*datalen_out = elem->size;
	}

	return ret;
}


/**
 * release a previously fetched or stored memory object.
 *
 * @param[in] url The url is used as the unique primary key to invalidate.
 * @param[in] bsflags The flags to control how the object data is released.
 * @return NSERROR_OK on success or error code on failure.
 */
static nserror release(nsurl *url, enum backing_store_flags bsflags)
{
	nserror ret;
	struct store_entry *bse;
	struct store_entry_element *elem;

	/* check backing store is initialised */
	if (storestate == NULL) {
		return NSERROR_INIT_FAILED;
	}

	ret = get_store_entry(storestate, url, &bse);
	if (ret != NSERROR_OK) {
		NSLOG(netsurf, WARNING, "entry not found");
		return ret;
	}

	/* the entry element */
	if ((bsflags & BACKING_STORE_META) != 0) {
		elem = &bse->elem[ENTRY_ELEM_META];
	} else {
		elem = &bse->elem[ENTRY_ELEM_DATA];
	}

	ret = entry_release_alloc(elem);

	/* if the entry has previously been invalidated but had
	 * allocation it must be invalidated fully now the allocation
	 * has been released.
	 */
	if ((ret == NSERROR_OK) &&
	    ((bse->flags & ENTRY_FLAGS_INVALID) != 0)) {
		ret = invalidate_entry(storestate, bse);
	}

	return ret;
}


/**
 * Invalidate a source object from the backing store.
 *
 * The entry (if present in the backing store) must no longer
 * be returned as a result to the fetch or meta operations.
 *
 * @param url The url is used as the unique primary key to invalidate.
 * @return NSERROR_OK on success or error code on failure.
 */
static nserror
invalidate(nsurl *url)
{
	nserror ret;
	struct store_entry *bse;

	/* check backing store is initialised */
	if (storestate == NULL) {
		return NSERROR_INIT_FAILED;
	}

	ret = get_store_entry(storestate, url, &bse);
	if (ret != NSERROR_OK) {
		return ret;
	}

	return invalidate_entry(storestate, bse);
}


static struct gui_llcache_table llcache_table = {
	.initialise = initialise,
	.finalise = finalise,
	.store = store,
	.fetch = fetch,
	.invalidate = invalidate,
	.release = release,
};

struct gui_llcache_table *filesystem_llcache_table = &llcache_table;
