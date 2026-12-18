/*
 * Copyright 2026 NetSurf KolibriOS port
 *
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * Released under the terms of the MIT License.
 */

/**
 * \file
 * Backing store for the Web Storage API. See webstorage.h.
 */

#include <dirent.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <nsutils/time.h>

#include "utils/errors.h"
#include "utils/log.h"
#include "utils/nsurl.h"

#include "javascript/webstorage.h"
#include "kolibrios/kolibri_debug.h"
#include "netsurf/misc.h"
#include "desktop/gui_internal.h"

/** Per the spec's minimum expectation; also keeps a runaway page bounded. */
#define WEBSTORAGE_MAX_BYTES (5 * 1024 * 1024)

struct webstorage_item {
	struct webstorage_item *next;
	char *key;
	size_t keylen;
	char *value;
	size_t valuelen;
};

struct webstorage {
	struct webstorage *next;
	char *origin;		/**< scheme://host[:port] */
	bool session;
	struct webstorage_item *items;	/**< insertion order */
	size_t count;
	size_t bytes;		/**< keys plus values, for the quota */
	bool logged;		/**< WEBSTOR first-write line already emitted */
	bool dirty;		/**< changed since its file was last written */
	uint32_t hash;		/**< of origin: names the file on disk */
};

static struct webstorage *webstorage_areas;
static char *webstorage_dir;
static bool webstorage_dirty;

static unsigned webstorage_save(void);

/* Write-behind. A save rewrites the whole file of every area that changed
 * (see the persistence section for why that is per origin now; it used to
 * be one .dat for every site ever visited, 300 ms per rewrite at 692 KB,
 * and tv.apple.com did nine in a load -- JSFUNC: STORAGE.setItem calls=8
 * ms=2550). A page that writes is about to write again, so mutations only
 * mark dirty and arm one timer; the save runs once when the burst is over. webstorage_finalise() still
 * flushes synchronously on exit, so the window where a crash can lose
 * writes is the timer's, and localStorage is a cache of site preferences,
 * not the user's document. */
#define WEBSTORAGE_FLUSH_MS 1000

static bool webstorage_flush_armed;

static void webstorage_flush_cb(void *pw)
{
	(void) pw;
	webstorage_flush_armed = false;
	(void) webstorage_save();
}

static void webstorage_schedule_save(struct webstorage *area)
{
	area->dirty = true;
	webstorage_dirty = true;
	if (webstorage_flush_armed) {
		return;
	}
	if (guit == NULL || guit->misc == NULL ||
	    guit->misc->schedule == NULL) {
		/* Host harnesses have no scheduler: save synchronously,
		 * which is the old behaviour. */
		(void) webstorage_save();
		return;
	}
	webstorage_flush_armed = true;
	guit->misc->schedule(WEBSTORAGE_FLUSH_MS, webstorage_flush_cb, NULL);
}

/* ------------------------------------------------------------------ */
/* WEBSTOR tracing                                                      */
/* ------------------------------------------------------------------ */

/* Which sites actually reach the Web Storage API is not answerable from the
 * outside: a page that uses localStorage in another browser tells us nothing
 * about whether OUR script got far enough to call it. So say it in the log.
 *
 * One line per storage area on its first write (not per write -- a page does
 * hundreds, and each burst already rewrites the origin's file), plus a summary per
 * area at shutdown:
 *     grep WEBSTOR nsdbg.txt
 *
 * That covers interactive runs only: the autotest sweep turns the log off
 * (and truncates nsdbg.txt per URL anyway). The sweep answers the same
 * question through the store itself -- the profile outlives each URL's
 * process, so the profile's ws_*.dat files end up holding every origin that
 * wrote anything, one origin per record as the first token.
 *
 * Keys are arbitrary byte strings, so the sample key is truncated and anything
 * unprintable becomes '.'; values are never logged (they hold session tokens).
 */
static void
webstorage_log_key(char *out, size_t outsz, const char *key, size_t keylen)
{
	size_t i, n = keylen;

	if (n > outsz - 1) {
		n = outsz - 1;
	}
	for (i = 0; i < n; i++) {
		unsigned char c = (unsigned char) key[i];

		out[i] = (c >= 0x20 && c < 0x7f) ? (char) c : '.';
	}
	out[n] = '\0';
}

static void
webstorage_log_first(struct webstorage *area, const char *key, size_t keylen)
{
	char kbuf[49];
	char line[192];

	if (area->logged || !nsk_log_enabled) {
		return;
	}
	area->logged = true;

	webstorage_log_key(kbuf, sizeof(kbuf), key, keylen);
	snprintf(line, sizeof(line), "WEBSTOR write origin=%s kind=%s key=%s\n",
		 area->origin, area->session ? "session" : "local", kbuf);
	nsk_log(line);
}

/* ------------------------------------------------------------------ */
/* persistence                                                          */
/* ------------------------------------------------------------------ */

/* One file per origin: <profile>/ws_<fnv1a32(origin)>.dat, flat in the
 * profile directory because tools/fat16_carry.py (which keeps the profile
 * across deploys) copies files only, never subdirectories.
 *
 * Why per origin, and why one write: the old single webstorage.dat held
 * every origin ever visited and was rewritten whole, record by record
 * through stdio, on every flush. At 2.4 MB (bloomberg alone 1.2 MB) that
 * was 850 ms per flush and 6.1 s of a 94 s tomshardware load, all for one
 * 64 KB key of its own -- SCHEDTOP fn=webstorage_flush_cb. Now a flush
 * touches only the files of the areas that changed, and each file is
 * serialised into memory and handed to the kernel in ONE write(): a
 * binary-mode write() in this newlib is a single fn 70 call, whereas
 * every stdio flush was its own syscall, each re-walking the FAT chain
 * and rewriting the directory entry.
 *
 * Record format is unchanged, one per line:
 *     <origin> <keylen> <valuelen> <key><value>\n
 * Lengths are explicit because keys and values are arbitrary byte strings --
 * they may contain spaces, newlines and NULs, so nothing may be inferred from
 * a delimiter. Every record still carries its origin, so two origins whose
 * hashes collide simply share a file (they are written and loaded together).
 * Only localStorage is written; sessionStorage is by definition not
 * persistent.
 *
 * The pre-split webstorage.dat is read once, its areas marked dirty and
 * written out per origin, and the old file removed only when every write
 * succeeded. */

#ifndef O_BINARY
#define O_BINARY 0
#endif

#define WEBSTORAGE_FILE_PREFIX "ws_"
#define WEBSTORAGE_FILE_SUFFIX ".dat"
#define WEBSTORAGE_LEGACY_FILE "webstorage.dat"

static uint32_t webstorage_origin_hash(const char *s)
{
	uint32_t h = 2166136261u;

	while (*s != '\0') {
		h ^= (unsigned char) *s++;
		h *= 16777619u;
	}
	return h;
}

static void webstorage_file_path(char *out, size_t outsz, uint32_t hash)
{
	snprintf(out, outsz, "%s" WEBSTORAGE_FILE_PREFIX "%08lx"
		 WEBSTORAGE_FILE_SUFFIX, webstorage_dir, (unsigned long) hash);
}

/* Serialise every persistent area hashing to \a hash into one heap buffer.
 * *out is NULL and *outlen 0 when there is nothing to write. */
static nserror
webstorage_serialise(uint32_t hash, char **out, size_t *outlen)
{
	struct webstorage *area;
	size_t total = 0;
	char *buf, *p;

	*out = NULL;
	*outlen = 0;

	for (area = webstorage_areas; area != NULL; area = area->next) {
		struct webstorage_item *item;

		if (area->session || area->hash != hash) {
			continue;
		}
		for (item = area->items; item != NULL; item = item->next) {
			/* origin, two decimal lengths, three spaces, newline */
			total += strlen(area->origin) + 2 * 10 + 4 +
				 item->keylen + item->valuelen;
		}
	}
	if (total == 0) {
		return NSERROR_OK;
	}

	buf = malloc(total);
	if (buf == NULL) {
		return NSERROR_NOMEM;
	}
	p = buf;

	for (area = webstorage_areas; area != NULL; area = area->next) {
		struct webstorage_item *item;

		if (area->session || area->hash != hash) {
			continue;
		}
		for (item = area->items; item != NULL; item = item->next) {
			size_t olen = strlen(area->origin);

			memcpy(p, area->origin, olen);
			p += olen;
			p += sprintf(p, " %u %u ", (unsigned) item->keylen,
				     (unsigned) item->valuelen);
			memcpy(p, item->key, item->keylen);
			p += item->keylen;
			memcpy(p, item->value, item->valuelen);
			p += item->valuelen;
			*p++ = '\n';
		}
	}

	*out = buf;
	*outlen = (size_t) (p - buf);
	return NSERROR_OK;
}

/* One open, one write, one close. */
static bool
webstorage_write_file(const char *path, const char *buf, size_t len)
{
	int fd;
	ssize_t wr;

	fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_BINARY,
		  S_IRUSR | S_IWUSR);
	if (fd < 0) {
		return false;
	}
	wr = write(fd, buf, len);
	close(fd);

	return wr == (ssize_t) len;
}

/* Write every file that holds a dirty area. Returns the number of files
 * whose write failed, so the legacy migration knows whether it may delete
 * the old .dat. */
static unsigned webstorage_save(void)
{
	struct webstorage *area;
	uint64_t t0 = 0, t1 = 0;
	unsigned files = 0, failed = 0;
	size_t bytes = 0;

	if (webstorage_dir == NULL || !webstorage_dirty) {
		return 0;
	}
	nsu_getmonotonic_ms(&t0);

	for (area = webstorage_areas; area != NULL; area = area->next) {
		struct webstorage *other;
		char path[512];
		char *buf = NULL;
		size_t len = 0;
		bool ok;

		if (area->session || !area->dirty) {
			continue;
		}

		webstorage_file_path(path, sizeof(path), area->hash);
		if (webstorage_serialise(area->hash, &buf, &len) != NSERROR_OK) {
			failed++;
			continue;
		}
		if (buf == NULL) {
			/* Nothing left under this hash: clear() or the last
			 * removeItem(). A missing file is the same as an empty
			 * one, so unlink's result does not matter. */
			(void) unlink(path);
			ok = true;
		} else {
			ok = webstorage_write_file(path, buf, len);
			free(buf);
		}

		if (ok) {
			files++;
			bytes += len;
		} else {
			failed++;
			if (nsk_log_enabled) {
				char line[600];

				/* Through nsk_log as well: an unwritable
				 * profile directory is exactly the failure the
				 * WEBSTOR lines are read to diagnose, and NSLOG
				 * at INFO is below the log's filter. */
				snprintf(line, sizeof(line),
					 "WEBSTOR save FAILED path=%s\n", path);
				nsk_log(line);
			}
			NSLOG(netsurf, INFO, "unable to write %s", path);
		}

		/* The file carries every area with this hash; clean them
		 * all, whether or not the write succeeded (retrying on the
		 * next flush would only fail the same way). */
		for (other = webstorage_areas; other != NULL;
		     other = other->next) {
			if (!other->session && other->hash == area->hash) {
				other->dirty = false;
			}
		}
	}
	webstorage_dirty = false;

	nsu_getmonotonic_ms(&t1);
	if (nsk_log_enabled) {
		char line[160];

		snprintf(line, sizeof(line),
			 "WEBSTOR save files=%u bytes=%u ms=%u%s\n",
			 files, (unsigned) bytes, (unsigned) (t1 - t0),
			 failed ? " FAILED" : "");
		nsk_log(line);
	}

	return failed;
}

static nserror webstorage_area_for_origin(const char *origin, bool session,
					  struct webstorage **out);
static nserror webstorage_set(struct webstorage *area,
			      const char *key, size_t keylen,
			      const char *value, size_t valuelen,
			      bool mark_dirty);

/* Read one file's records into the areas. \a legacy marks what was read
 * as dirty, so the migration writes it back out per origin. */
static void webstorage_load_file(const char *path, bool legacy)
{
	struct stat sb;
	char *buf, *p, *end;
	ssize_t rd;
	int fd;

	if (stat(path, &sb) != 0 || sb.st_size <= 0) {
		return;
	}
	buf = malloc((size_t) sb.st_size);
	if (buf == NULL) {
		return;
	}
	fd = open(path, O_RDONLY | O_BINARY);
	if (fd < 0) {
		free(buf);
		return;
	}
	rd = read(fd, buf, (size_t) sb.st_size);
	close(fd);
	if (rd <= 0) {
		free(buf);
		return;
	}

	p = buf;
	end = buf + rd;
	while (p < end) {
		char origin[256];
		char *sp, *q;
		unsigned long keylen, valuelen;
		size_t olen;
		struct webstorage *area;

		sp = memchr(p, ' ', (size_t) (end - p));
		if (sp == NULL) {
			break;
		}
		olen = (size_t) (sp - p);
		if (olen == 0 || olen >= sizeof(origin)) {
			break;	/* corrupt; do not trust the rest */
		}
		memcpy(origin, p, olen);
		origin[olen] = '\0';

		keylen = strtoul(sp + 1, &q, 10);
		if (q == sp + 1 || *q != ' ') {
			break;
		}
		valuelen = strtoul(q + 1, &q, 10);
		if (*q != ' ') {
			break;
		}
		q++;
		if (keylen > WEBSTORAGE_MAX_BYTES ||
		    valuelen > WEBSTORAGE_MAX_BYTES ||
		    (size_t) (end - q) < keylen + valuelen + 1) {
			break;
		}

		if (webstorage_area_for_origin(origin, false,
					       &area) == NSERROR_OK) {
			/* not dirty: this is what is already on disk */
			webstorage_set(area, q, keylen, q + keylen, valuelen,
				       false);
			if (legacy) {
				area->dirty = true;
				webstorage_dirty = true;
			}
		}
		p = q + keylen + valuelen + 1;	/* past the newline */
	}

	free(buf);
}

static bool webstorage_is_area_file(const char *name)
{
	size_t n = strlen(name);
	size_t pre = sizeof(WEBSTORAGE_FILE_PREFIX) - 1;
	size_t suf = sizeof(WEBSTORAGE_FILE_SUFFIX) - 1;

	/* FAT hands names back in whatever case it kept, so compare
	 * case-insensitively. */
	return n == pre + 8 + suf &&
	       strncasecmp(name, WEBSTORAGE_FILE_PREFIX, pre) == 0 &&
	       strcasecmp(name + pre + 8, WEBSTORAGE_FILE_SUFFIX) == 0;
}

static void webstorage_load(void)
{
	char path[512];
	char dir[512];
	size_t dlen;
	bool legacy;
	DIR *d;

	if (webstorage_dir == NULL) {
		return;
	}

	/* The old single file first, so per-origin files (newer) win
	 * where both hold the same key. */
	snprintf(path, sizeof(path), "%s" WEBSTORAGE_LEGACY_FILE,
		 webstorage_dir);
	legacy = (access(path, F_OK) == 0);
	if (legacy) {
		webstorage_load_file(path, true);
	}

	/* readdir wants the directory without its trailing slash. */
	dlen = strlen(webstorage_dir);
	if (dlen >= sizeof(dir)) {
		return;
	}
	memcpy(dir, webstorage_dir, dlen + 1);
	while (dlen > 1 && dir[dlen - 1] == '/') {
		dir[--dlen] = '\0';
	}
	d = opendir(dir);
	if (d != NULL) {
		struct dirent *ent;

		while ((ent = readdir(d)) != NULL) {
			if (!webstorage_is_area_file(ent->d_name)) {
				continue;
			}
			snprintf(path, sizeof(path), "%s%s", webstorage_dir,
				 ent->d_name);
			webstorage_load_file(path, false);
		}
		closedir(d);
	}

	if (legacy) {
		/* Migrate: one synchronous save at startup, then the old
		 * file goes -- unless something failed to write, in which
		 * case it stays as the source for the next start. Deleted
		 * after the listing, never during it: readdir here is index
		 * based and skips an entry for every one removed. */
		snprintf(path, sizeof(path), "%s" WEBSTORAGE_LEGACY_FILE,
			 webstorage_dir);
		if (webstorage_save() == 0) {
			(void) unlink(path);
		}
	}
}

void webstorage_set_path(const char *dir)
{
	free(webstorage_dir);
	webstorage_dir = (dir != NULL) ? strdup(dir) : NULL;
	webstorage_load();

	/* Names the profile directory in the log, so a run that saved nothing
	 * can be told from a run that had nowhere to save to. */
	if (nsk_log_enabled) {
		char line[160];

		snprintf(line, sizeof(line), "WEBSTOR path=%s loaded=%s\n",
			 (webstorage_dir != NULL) ? webstorage_dir : "(none)",
			 (webstorage_areas != NULL) ? "yes" : "no");
		nsk_log(line);
	}
}

/* ------------------------------------------------------------------ */
/* areas                                                               */
/* ------------------------------------------------------------------ */

static nserror webstorage_area_for_origin(const char *origin, bool session,
					  struct webstorage **out)
{
	struct webstorage *area;

	for (area = webstorage_areas; area != NULL; area = area->next) {
		if (area->session == session &&
		    strcmp(area->origin, origin) == 0) {
			*out = area;
			return NSERROR_OK;
		}
	}

	area = calloc(1, sizeof(*area));
	if (area == NULL) {
		return NSERROR_NOMEM;
	}
	area->origin = strdup(origin);
	if (area->origin == NULL) {
		free(area);
		return NSERROR_NOMEM;
	}
	area->session = session;
	area->hash = webstorage_origin_hash(origin);
	area->next = webstorage_areas;
	webstorage_areas = area;

	*out = area;
	return NSERROR_OK;
}

nserror webstorage_get(struct nsurl *url, bool session,
		       struct webstorage **storage)
{
	char origin[256];

	if (url == NULL) {
		return NSERROR_BAD_PARAMETER;
	}

	/* Origin, not host: the spec keeps http and https apart, and a
	 * document served from one must not see the other's data. The same
	 * serialisation window.origin reports, so a page that files data under
	 * its own origin finds it again. */
	nsurl_origin(url, origin, sizeof(origin));

	return webstorage_area_for_origin(origin, session, storage);
}

/* ------------------------------------------------------------------ */
/* items                                                               */
/* ------------------------------------------------------------------ */

static struct webstorage_item *webstorage_find(struct webstorage *storage,
					       const char *key, size_t keylen)
{
	struct webstorage_item *item;

	for (item = storage->items; item != NULL; item = item->next) {
		if (item->keylen == keylen &&
		    memcmp(item->key, key, keylen) == 0) {
			return item;
		}
	}
	return NULL;
}

size_t webstorage_length(struct webstorage *storage)
{
	return (storage != NULL) ? storage->count : 0;
}

const char *webstorage_key(struct webstorage *storage, size_t idx, size_t *len)
{
	struct webstorage_item *item;

	if (storage == NULL) {
		return NULL;
	}
	for (item = storage->items; item != NULL; item = item->next) {
		if (idx-- == 0) {
			if (len != NULL) {
				*len = item->keylen;
			}
			return item->key;
		}
	}
	return NULL;
}

const char *webstorage_get_item(struct webstorage *storage,
				const char *key, size_t keylen, size_t *len)
{
	struct webstorage_item *item;

	if (storage == NULL) {
		return NULL;
	}
	item = webstorage_find(storage, key, keylen);
	if (item == NULL) {
		return NULL;
	}
	if (len != NULL) {
		*len = item->valuelen;
	}
	return item->value;
}

static nserror webstorage_set(struct webstorage *area,
			      const char *key, size_t keylen,
			      const char *value, size_t valuelen,
			      bool mark_dirty)
{
	struct webstorage_item *item;
	char *nvalue;

	item = webstorage_find(area, key, keylen);
	if (item != NULL) {
		if (area->bytes - item->valuelen + valuelen >
		    WEBSTORAGE_MAX_BYTES) {
			return NSERROR_NOSPACE;
		}
		nvalue = malloc(valuelen + 1);
		if (nvalue == NULL) {
			return NSERROR_NOMEM;
		}
		memcpy(nvalue, value, valuelen);
		nvalue[valuelen] = '\0';

		area->bytes = area->bytes - item->valuelen + valuelen;
		free(item->value);
		item->value = nvalue;
		item->valuelen = valuelen;
	} else {
		struct webstorage_item **tail;

		if (area->bytes + keylen + valuelen > WEBSTORAGE_MAX_BYTES) {
			return NSERROR_NOSPACE;
		}
		item = calloc(1, sizeof(*item));
		if (item == NULL) {
			return NSERROR_NOMEM;
		}
		item->key = malloc(keylen + 1);
		item->value = malloc(valuelen + 1);
		if (item->key == NULL || item->value == NULL) {
			free(item->key);
			free(item->value);
			free(item);
			return NSERROR_NOMEM;
		}
		memcpy(item->key, key, keylen);
		item->key[keylen] = '\0';
		item->keylen = keylen;
		memcpy(item->value, value, valuelen);
		item->value[valuelen] = '\0';
		item->valuelen = valuelen;

		/* Appended, because key(index) must follow insertion order. */
		for (tail = &area->items; *tail != NULL; tail = &(*tail)->next)
			;
		*tail = item;

		area->count++;
		area->bytes += keylen + valuelen;
	}

	/* mark_dirty is false when the loader is replaying the .dat, so this
	 * only ever fires for a write the page itself made. */
	if (mark_dirty) {
		webstorage_log_first(area, key, keylen);
	}

	if (mark_dirty && !area->session) {
		webstorage_schedule_save(area);
	}
	return NSERROR_OK;
}

nserror webstorage_set_item(struct webstorage *storage,
			    const char *key, size_t keylen,
			    const char *value, size_t valuelen)
{
	if (storage == NULL) {
		return NSERROR_BAD_PARAMETER;
	}
	return webstorage_set(storage, key, keylen, value, valuelen, true);
}

void webstorage_remove_item(struct webstorage *storage,
			    const char *key, size_t keylen)
{
	struct webstorage_item **prev, *item;

	if (storage == NULL) {
		return;
	}
	for (prev = &storage->items; *prev != NULL; prev = &(*prev)->next) {
		item = *prev;
		if (item->keylen == keylen &&
		    memcmp(item->key, key, keylen) == 0) {
			*prev = item->next;
			storage->count--;
			storage->bytes -= item->keylen + item->valuelen;
			free(item->key);
			free(item->value);
			free(item);
			if (!storage->session) {
				webstorage_schedule_save(storage);
			}
			return;
		}
	}
}

void webstorage_clear(struct webstorage *storage)
{
	struct webstorage_item *item, *next;

	if (storage == NULL || storage->items == NULL) {
		return;
	}
	for (item = storage->items; item != NULL; item = next) {
		next = item->next;
		free(item->key);
		free(item->value);
		free(item);
	}
	storage->items = NULL;
	storage->count = 0;
	storage->bytes = 0;

	if (!storage->session) {
		webstorage_schedule_save(storage);
	}
}

void webstorage_finalise(void)
{
	struct webstorage *area, *next;

	if (webstorage_flush_armed && guit != NULL && guit->misc != NULL &&
	    guit->misc->schedule != NULL) {
		guit->misc->schedule(-1, webstorage_flush_cb, NULL);
		webstorage_flush_armed = false;
	}
	(void) webstorage_save();

	for (area = webstorage_areas; area != NULL; area = next) {
		struct webstorage_item *item, *inext;

		next = area->next;

		/* Final state per area, so the log says what was kept and not
		 * merely what was touched. Areas that only ever got read (a
		 * page probing localStorage without writing) show count=0. */
		if (nsk_log_enabled) {
			char line[160];

			snprintf(line, sizeof(line),
				 "WEBSTOR area origin=%s kind=%s keys=%u bytes=%u\n",
				 area->origin,
				 area->session ? "session" : "local",
				 (unsigned) area->count, (unsigned) area->bytes);
			nsk_log(line);
		}

		/* Freed directly rather than through webstorage_clear, which
		 * would rewrite the file once per area and leave on disk only
		 * whatever had not been torn down yet. */
		for (item = area->items; item != NULL; item = inext) {
			inext = item->next;
			free(item->key);
			free(item->value);
			free(item);
		}
		free(area->origin);
		free(area);
	}
	webstorage_areas = NULL;

	free(webstorage_dir);
	webstorage_dir = NULL;
}
