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
 * Media Source Extensions, the byte stream half (see ffmse.h): ISO BMFF
 * initialization and media segments in, coded frames out.
 *
 * Only what MSE players actually send is understood: fragmented MP4 with
 * H.264 video (avc1/avc3) and AAC or MP3 audio (mp4a). That is what
 * nsk_mse_type_supported() in kolibri_media.c admits, so a page asking about
 * WebM, VP9, Opus or HEVC is told no before it builds a SourceBuffer.
 *
 * Nothing in this file needs ffmpeg; the player that decodes the samples is
 * in ffmod.c.
 */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kolibrios/ffmod/ffmse.h"

extern void nsk_log(const char *);

#define FOURCC(a, b, c, d) (((uint32_t) (a) << 24) | ((uint32_t) (b) << 16) | \
		((uint32_t) (c) << 8) | (uint32_t) (d))

/* How much one SourceBuffer may hold. YouTube at 360p is 2-5 MB a minute of
 * video and under 1 MB of audio, and it keeps well under a couple of
 * minutes ahead; a page that goes past these gets the coded frame eviction
 * below and then QuotaExceededError, which every MSE player handles by
 * removing what is behind the playhead. */
#define NSK_MSE_QUOTA_VIDEO (48u * 1024 * 1024)
#define NSK_MSE_QUOTA_AUDIO (8u * 1024 * 1024)

/* Larger than any moov or moof a real stream has, small enough that a
 * garbage size field is refused before anything is allocated for it. */
#define NSK_MSE_BOX_MAX (16u * 1024 * 1024)

/* Timestamps from different timescales meet here as doubles. */
#define NSK_MSE_EPS 1e-4

/* Frames further apart than this in decode order are a hole, not a
 * continuation (seeking into it waits for the hole to be filled). */
#define NSK_MSE_GAP 0.5

/* Ranges kept on the stack while intersecting. */
#define NSK_MSE_RANGES 32

#define NSK_MSE_NEED_MORE (-1)


static int mse_log_budget = 300;

static void mse_log(const char *fmt, ...)
{
	char b[200];
	va_list ap;

	if (mse_log_budget <= 0) {
		return;
	}
	mse_log_budget--;

	va_start(ap, fmt);
	vsnprintf(b, sizeof b, fmt, ap);
	va_end(ap);
	nsk_log(b);
}

static void mse_fourcc(uint32_t v, char *out)
{
	int i;

	for (i = 0; i < 4; i++) {
		char c = (char) ((v >> (24 - 8 * i)) & 0xff);

		out[i] = (c >= 32 && c < 127) ? c : '?';
	}
	out[4] = '\0';
}


/* ---- box reading ------------------------------------------------------ */

static uint16_t rb16(const uint8_t *p)
{
	return (uint16_t) ((p[0] << 8) | p[1]);
}

static uint32_t rb32(const uint8_t *p)
{
	return ((uint32_t) p[0] << 24) | ((uint32_t) p[1] << 16) |
	       ((uint32_t) p[2] << 8) | (uint32_t) p[3];
}

static uint64_t rb64(const uint8_t *p)
{
	return ((uint64_t) rb32(p) << 32) | rb32(p + 4);
}

struct mse_box {
	const uint8_t *p;       /**< payload */
	size_t len;
	uint32_t type;
};

/** Step over one complete box inside [*pp, end). */
static bool mse_next_box(const uint8_t **pp, const uint8_t *end,
		struct mse_box *b)
{
	const uint8_t *p = *pp;
	size_t room;
	uint64_t size;
	size_t hdr = 8;

	if (p >= end) {
		return false;
	}
	room = (size_t) (end - p);
	if (room < 8) {
		return false;
	}
	size = rb32(p);
	b->type = rb32(p + 4);
	if (size == 1) {
		if (room < 16) {
			return false;
		}
		size = rb64(p + 8);
		hdr = 16;
	} else if (size == 0) {
		size = room;
	}
	if (size < hdr || size > room) {
		return false;
	}
	b->p = p + hdr;
	b->len = (size_t) size - hdr;
	*pp = p + (size_t) size;
	return true;
}

static bool mse_child(const uint8_t *p, size_t len, uint32_t type,
		struct mse_box *out)
{
	const uint8_t *q = p;
	struct mse_box b;

	while (mse_next_box(&q, p + len, &b)) {
		if (b.type == type) {
			*out = b;
			return true;
		}
	}
	return false;
}


/* ---- samples ---------------------------------------------------------- */

static void mse_block_unref(struct nsk_mse_block *blk)
{
	if (blk != NULL && --blk->refs == 0) {
		free(blk->data);
		free(blk);
	}
}

static bool mse_track_reserve(struct nsk_mse_track *t, size_t more)
{
	size_t cap = t->cap != 0 ? t->cap : 256;
	struct nsk_mse_sample *grown;

	if (t->n + more <= t->cap) {
		return true;
	}
	while (cap < t->n + more) {
		cap *= 2;
	}
	grown = realloc(t->s, cap * sizeof(*grown));
	if (grown == NULL) {
		return false;
	}
	t->s = grown;
	t->cap = cap;
	return true;
}

/**
 * Drop samples [a, b), and for video the frames after them that can no longer
 * be decoded: everything up to the next key frame.
 */
static void mse_track_erase(struct nsk_mse_track *t, size_t a, size_t b)
{
	size_t i;

	if (a >= b || a >= t->n) {
		return;
	}
	if (b > t->n) {
		b = t->n;
	}
	if (t->kind == NSK_MSE_KIND_VIDEO) {
		while (b < t->n && t->s[b].key == 0) {
			b++;
		}
	}
	for (i = a; i < b; i++) {
		t->bytes -= t->s[i].size;
		mse_block_unref(t->s[i].blk);
	}
	memmove(t->s + a, t->s + b, (t->n - b) * sizeof(*t->s));
	t->n -= b - a;
}

/** remove(): coded frames presented in [start, end), and their dependents. */
static bool mse_track_remove(struct nsk_mse_track *t, double start,
		double end)
{
	size_t i, out = 0;
	bool deps = false;
	bool changed = false;

	for (i = 0; i < t->n; i++) {
		struct nsk_mse_sample s = t->s[i];
		bool kill = s.pts >= start - NSK_MSE_EPS &&
			    s.pts < end - NSK_MSE_EPS;

		if (kill == false && deps && s.key == 0) {
			kill = true;
		}
		if (kill) {
			t->bytes -= s.size;
			mse_block_unref(s.blk);
			changed = true;
			deps = (t->kind == NSK_MSE_KIND_VIDEO);
			continue;
		}
		if (s.key) {
			deps = false;
		}
		t->s[out++] = s;
	}
	t->n = out;

	return changed;
}

static void mse_track_clear(struct nsk_mse_track *t)
{
	unsigned i;

	mse_track_erase(t, 0, t->n);
	free(t->s);
	for (i = 0; i < t->ncfg; i++) {
		free(t->cfg[i].extra);
	}
	free(t->cfg);
	memset(t, 0, sizeof(*t));
}

/* exported function documented in ffmse.h */
size_t nsk_mse_track_at(const struct nsk_mse_track *t, double x)
{
	size_t lo = 0, hi = t->n;

	while (lo < hi) {
		size_t mid = lo + (hi - lo) / 2;

		if (t->s[mid].dts < x - 1e-6) {
			lo = mid + 1;
		} else {
			hi = mid;
		}
	}
	return lo;
}

/* exported function documented in ffmse.h */
size_t nsk_mse_track_after(const struct nsk_mse_track *t, double x)
{
	size_t lo = 0, hi = t->n;

	while (lo < hi) {
		size_t mid = lo + (hi - lo) / 2;

		if (t->s[mid].dts <= x + 1e-6) {
			lo = mid + 1;
		} else {
			hi = mid;
		}
	}
	return lo;
}

/* exported function documented in ffmse.h */
long nsk_mse_track_start(const struct nsk_mse_track *t, double x)
{
	size_t j = nsk_mse_track_after(t, x);
	size_t k;

	if (j > 0) {
		const struct nsk_mse_sample *last = &t->s[j - 1];
		double end = last->pts > last->dts ? last->pts : last->dts;

		/* x inside the frames: either the next one continues them,
		 * or the last one here still covers it. */
		if ((j < t->n && t->s[j].dts - (last->dts + last->dur) <=
				NSK_MSE_GAP) || x < end + last->dur + 0.1) {
			for (k = j - 1; ; k--) {
				if (t->s[k].key) {
					return (long) k;
				}
				if (k == 0 || t->s[k].dts - (t->s[k - 1].dts +
						t->s[k - 1].dur) >
						NSK_MSE_GAP) {
					break;
				}
			}
		}
	}

	/* Nothing decodes at or before x, but the data may start a moment
	 * after it: a first frame at 0.067 s and a seek to 0, or audio and
	 * video segments whose starts are a few ms apart. */
	if (j < t->n && t->s[j].key && t->s[j].pts - x <= 0.3) {
		return (long) j;
	}

	return -1;
}


/* ---- buffered ranges -------------------------------------------------- */

static int mse_add_range(double *out, int n, int max, double s, double e)
{
	if (n > 0 && s <= out[2 * n - 1]) {
		if (e > out[2 * n - 1]) {
			out[2 * n - 1] = e;
		}
		return n;
	}
	if (n >= max) {
		return n;
	}
	out[2 * n] = s;
	out[2 * n + 1] = e;
	return n + 1;
}

static int mse_track_ranges(const struct nsk_mse_track *t, double *out,
		int max)
{
	int n = 0;
	size_t i;
	double cs = 0.0, ce = 0.0, prev_end = 0.0;
	bool have = false;

	for (i = 0; i < t->n; i++) {
		const struct nsk_mse_sample *s = &t->s[i];
		double st = s->pts;
		double en = s->pts + s->dur;
		double tol = s->dur * 3.0;

		if (tol < 0.1) {
			tol = 0.1;
		} else if (tol > NSK_MSE_GAP) {
			tol = NSK_MSE_GAP;
		}

		if (have && s->dts <= prev_end + tol) {
			if (st < cs) {
				cs = st;
			}
			if (en > ce) {
				ce = en;
			}
		} else {
			if (have) {
				n = mse_add_range(out, n, max, cs, ce);
			}
			cs = st;
			ce = en;
			have = true;
		}
		if (s->dts + s->dur > prev_end || i == 0) {
			prev_end = s->dts + s->dur;
		}
	}
	if (have) {
		n = mse_add_range(out, n, max, cs, ce);
	}
	return n;
}

static int mse_intersect(const double *a, int na, const double *b, int nb,
		double *out, int max)
{
	int i = 0, j = 0, n = 0;

	while (i < na && j < nb) {
		double s = a[2 * i] > b[2 * j] ? a[2 * i] : b[2 * j];
		double e = a[2 * i + 1] < b[2 * j + 1] ? a[2 * i + 1] :
				b[2 * j + 1];

		if (s < e && n < max) {
			out[2 * n] = s;
			out[2 * n + 1] = e;
			n++;
		}
		if (a[2 * i + 1] < b[2 * j + 1]) {
			i++;
		} else {
			j++;
		}
	}
	return n;
}

static bool mse_track_counts(const struct nsk_mse *mse, int i, int sb)
{
	const struct nsk_mse_track *t = &mse->trk[i];

	return t->used && (sb < 0 || t->source == sb) &&
	       mse->src[t->source].used;
}

/* exported function documented in ffmse.h */
int nsk_mse_ranges(const struct nsk_mse *mse, int sb, double *out, int max)
{
	double acc[2 * NSK_MSE_RANGES], tr[2 * NSK_MSE_RANGES];
	double tmp[2 * NSK_MSE_RANGES];
	double highest = 0.0;
	int na = -1;
	int i, k;

	if (max > NSK_MSE_RANGES) {
		max = NSK_MSE_RANGES;
	}

	if (mse->eos) {
		for (i = 0; i < NSK_MSE_TRACKS; i++) {
			int nt;

			if (mse_track_counts(mse, i, sb) == false) {
				continue;
			}
			nt = mse_track_ranges(&mse->trk[i], tr, NSK_MSE_RANGES);
			if (nt > 0 && tr[2 * nt - 1] > highest) {
				highest = tr[2 * nt - 1];
			}
		}
	}

	for (i = 0; i < NSK_MSE_TRACKS; i++) {
		int nt;

		if (mse_track_counts(mse, i, sb) == false) {
			continue;
		}
		nt = mse_track_ranges(&mse->trk[i], tr, NSK_MSE_RANGES);
		if (mse->eos && nt > 0 && tr[2 * nt - 1] < highest) {
			tr[2 * nt - 1] = highest;
		}
		if (na < 0) {
			memcpy(acc, tr, sizeof(double) * 2 * nt);
			na = nt;
		} else {
			na = mse_intersect(acc, na, tr, nt, tmp,
					NSK_MSE_RANGES);
			memcpy(acc, tmp, sizeof(double) * 2 * na);
		}
	}

	if (na <= 0) {
		return 0;
	}
	for (k = 0; k < na && k < max; k++) {
		out[2 * k] = acc[2 * k];
		out[2 * k + 1] = acc[2 * k + 1];
	}
	return k;
}


/* ---- initialization segment ------------------------------------------- */

struct mse_trak_info {
	uint32_t id;
	uint32_t timescale;
	enum nsk_mse_kind kind;
	struct nsk_mse_cfg cfg;
};

static bool mse_desc_len(const uint8_t **pp, const uint8_t *end,
		uint32_t *len)
{
	int i;

	*len = 0;
	for (i = 0; i < 4; i++) {
		uint8_t c;

		if (*pp >= end) {
			return false;
		}
		c = *(*pp)++;
		*len = (*len << 7) | (c & 0x7f);
		if ((c & 0x80) == 0) {
			break;
		}
	}
	return true;
}

static bool mse_dup_extra(struct nsk_mse_cfg *cfg, const uint8_t *p,
		size_t len)
{
	cfg->extra = malloc(len != 0 ? len : 1);
	if (cfg->extra == NULL) {
		return false;
	}
	memcpy(cfg->extra, p, len);
	cfg->extra_len = len;
	return true;
}

/** esds: the ES descriptor, and the AudioSpecificConfig inside it. */
static bool mse_parse_esds(const uint8_t *p, size_t len,
		struct nsk_mse_cfg *cfg)
{
	const uint8_t *q = p + 4;
	const uint8_t *end = p + len;
	uint32_t dl;
	uint8_t tag, oti;

	if (len < 6) {
		return false;
	}
	tag = *q++;
	if (mse_desc_len(&q, end, &dl) == false) {
		return false;
	}
	if (tag == 3) {
		uint8_t fl;

		if (end - q < 3) {
			return false;
		}
		q += 2;
		fl = *q++;
		if (fl & 0x80) {
			q += 2;
		}
		if (fl & 0x40) {
			if (q >= end) {
				return false;
			}
			q += 1 + *q;
		}
		if (fl & 0x20) {
			q += 2;
		}
		if (q >= end) {
			return false;
		}
		tag = *q++;
		if (mse_desc_len(&q, end, &dl) == false) {
			return false;
		}
	}
	if (tag != 4 || end - q < 13) {
		return false;
	}

	oti = q[0];
	q += 13;
	switch (oti) {
	case 0x40: case 0x66: case 0x67: case 0x68:
		cfg->codec = NSK_MSE_CODEC_AAC;
		break;
	case 0x69: case 0x6b:
		cfg->codec = NSK_MSE_CODEC_MP3;
		break;
	default:
		mse_log("MSE esds object type 0x%02x not supported\n", oti);
		return false;
	}

	if (q < end && *q == 5) {
		q++;
		if (mse_desc_len(&q, end, &dl) == false) {
			return false;
		}
		if (dl > (uint32_t) (end - q)) {
			dl = (uint32_t) (end - q);
		}
		if (mse_dup_extra(cfg, q, dl) == false) {
			return false;
		}
	}

	if (cfg->codec == NSK_MSE_CODEC_AAC && cfg->extra_len < 2) {
		free(cfg->extra);
		cfg->extra = NULL;
		cfg->extra_len = 0;
		mse_log("MSE mp4a without an AudioSpecificConfig\n");
		return false;
	}
	return true;
}

static bool mse_parse_stsd(const uint8_t *p, size_t len,
		enum nsk_mse_kind kind, struct nsk_mse_cfg *cfg)
{
	const uint8_t *q;
	struct mse_box e, c;
	char cc[5];

	memset(cfg, 0, sizeof(*cfg));
	if (len < 8) {
		return false;
	}
	q = p + 8;
	if (mse_next_box(&q, p + len, &e) == false) {
		return false;
	}
	mse_fourcc(e.type, cc);

	if (kind == NSK_MSE_KIND_VIDEO) {
		if (e.type != FOURCC('a', 'v', 'c', '1') &&
		    e.type != FOURCC('a', 'v', 'c', '3')) {
			mse_log("MSE video sample entry %s not supported\n",
				cc);
			return false;
		}
		if (e.len < 78) {
			return false;
		}
		cfg->codec = NSK_MSE_CODEC_H264;
		cfg->width = rb16(e.p + 24);
		cfg->height = rb16(e.p + 26);
		/* avc3 keeps its parameter sets in the stream and may carry
		 * an avcC with none; the decoder copes either way. */
		if (mse_child(e.p + 78, e.len - 78, FOURCC('a', 'v', 'c', 'C'),
				&c) && c.len >= 7) {
			return mse_dup_extra(cfg, c.p, c.len);
		}
		return e.type == FOURCC('a', 'v', 'c', '3');
	}

	if (e.type != FOURCC('m', 'p', '4', 'a')) {
		mse_log("MSE audio sample entry %s not supported\n", cc);
		return false;
	}
	if (e.len < 28) {
		return false;
	}
	{
		unsigned ver = rb16(e.p + 8);
		size_t off = 28 + (ver == 1 ? 16 : ver == 2 ? 36 : 0);

		cfg->channels = rb16(e.p + 16);
		cfg->rate = (int) (rb32(e.p + 24) >> 16);
		if (e.len < off || mse_child(e.p + off, e.len - off,
				FOURCC('e', 's', 'd', 's'), &c) == false) {
			mse_log("MSE mp4a without esds\n");
			return false;
		}
	}
	return mse_parse_esds(c.p, c.len, cfg);
}

static bool mse_parse_trak(const uint8_t *p, size_t len,
		struct mse_trak_info *ti)
{
	struct mse_box tkhd, mdia, mdhd, hdlr, minf, stbl, stsd;
	uint32_t handler;

	memset(ti, 0, sizeof(*ti));

	if (mse_child(p, len, FOURCC('t', 'k', 'h', 'd'), &tkhd) == false ||
	    tkhd.len < 24 ||
	    mse_child(p, len, FOURCC('m', 'd', 'i', 'a'), &mdia) == false ||
	    mse_child(mdia.p, mdia.len, FOURCC('m', 'd', 'h', 'd'),
		      &mdhd) == false || mdhd.len < 24 ||
	    mse_child(mdia.p, mdia.len, FOURCC('h', 'd', 'l', 'r'),
		      &hdlr) == false || hdlr.len < 12) {
		return false;
	}

	ti->id = tkhd.p[0] == 1 ? rb32(tkhd.p + 20) : rb32(tkhd.p + 12);
	ti->timescale = mdhd.p[0] == 1 ? rb32(mdhd.p + 20) : rb32(mdhd.p + 12);
	handler = rb32(hdlr.p + 8);

	if (handler == FOURCC('v', 'i', 'd', 'e')) {
		ti->kind = NSK_MSE_KIND_VIDEO;
	} else if (handler == FOURCC('s', 'o', 'u', 'n')) {
		ti->kind = NSK_MSE_KIND_AUDIO;
	} else {
		return false;	/* text, metadata: not ours, not an error */
	}
	if (ti->timescale == 0) {
		return false;
	}

	if (mse_child(mdia.p, mdia.len, FOURCC('m', 'i', 'n', 'f'),
		      &minf) == false ||
	    mse_child(minf.p, minf.len, FOURCC('s', 't', 'b', 'l'),
		      &stbl) == false ||
	    mse_child(stbl.p, stbl.len, FOURCC('s', 't', 's', 'd'),
		      &stsd) == false) {
		return false;
	}

	return mse_parse_stsd(stsd.p, stsd.len, ti->kind, &ti->cfg);
}

static bool mse_cfg_equal(const struct nsk_mse_cfg *a,
		const struct nsk_mse_cfg *b)
{
	return a->codec == b->codec && a->extra_len == b->extra_len &&
	       a->width == b->width && a->height == b->height &&
	       a->rate == b->rate && a->channels == b->channels &&
	       (a->extra_len == 0 ||
		memcmp(a->extra, b->extra, a->extra_len) == 0);
}

static int mse_parse_init(struct nsk_mse *mse, int sb, const uint8_t *p,
		size_t len)
{
	struct mse_trak_info ti[NSK_MSE_TRACKS];
	struct {
		uint32_t id, dur, size, flags;
	} tx[NSK_MSE_TRACKS];
	bool claimed[NSK_MSE_TRACKS];
	const uint8_t *q = p;
	struct mse_box b;
	int nt = 0, nx = 0, i, j, took = 0;

	memset(claimed, 0, sizeof claimed);

	while (mse_next_box(&q, p + len, &b)) {
		if (b.type == FOURCC('t', 'r', 'a', 'k') &&
		    nt < NSK_MSE_TRACKS) {
			if (mse_parse_trak(b.p, b.len, &ti[nt])) {
				nt++;
			}
		} else if (b.type == FOURCC('m', 'v', 'e', 'x')) {
			const uint8_t *r = b.p;
			struct mse_box c;

			while (mse_next_box(&r, b.p + b.len, &c)) {
				if (c.type != FOURCC('t', 'r', 'e', 'x') ||
				    c.len < 24 || nx >= NSK_MSE_TRACKS) {
					continue;
				}
				tx[nx].id = rb32(c.p + 4);
				tx[nx].dur = rb32(c.p + 12);
				tx[nx].size = rb32(c.p + 16);
				tx[nx].flags = rb32(c.p + 20);
				nx++;
			}
		}
	}

	for (i = 0; i < nt; i++) {
		struct nsk_mse_track *t = NULL;
		struct nsk_mse_cfg *grown;

		for (j = 0; j < NSK_MSE_TRACKS; j++) {
			if (mse->trk[j].used && mse->trk[j].source == sb &&
			    mse->trk[j].kind == ti[i].kind && !claimed[j]) {
				t = &mse->trk[j];
				break;
			}
		}
		if (t == NULL) {
			for (j = 0; j < NSK_MSE_TRACKS; j++) {
				if (mse->trk[j].used == false) {
					t = &mse->trk[j];
					memset(t, 0, sizeof(*t));
					t->used = true;
					t->source = sb;
					t->kind = ti[i].kind;
					break;
				}
			}
		}
		if (t == NULL) {
			mse_log("MSE no room for another track\n");
			free(ti[i].cfg.extra);
			continue;
		}
		claimed[j] = true;
		took++;

		if (t->timescale != ti[i].timescale) {
			t->have_next = false;
		}
		t->track_id = ti[i].id;
		t->timescale = ti[i].timescale;
		t->trex_duration = 0;
		t->trex_size = 0;
		t->trex_flags = 0;
		for (j = 0; j < nx; j++) {
			if (tx[j].id == ti[i].id) {
				t->trex_duration = tx[j].dur;
				t->trex_size = tx[j].size;
				t->trex_flags = tx[j].flags;
			}
		}

		if (t->ncfg > 0 &&
		    mse_cfg_equal(&t->cfg[t->cur_cfg], &ti[i].cfg)) {
			free(ti[i].cfg.extra);
		} else if (t->ncfg >= 0xffff ||
			   (grown = realloc(t->cfg, (t->ncfg + 1) *
					    sizeof(*grown))) == NULL) {
			free(ti[i].cfg.extra);
		} else {
			t->cfg = grown;
			t->cfg[t->ncfg] = ti[i].cfg;
			t->cur_cfg = t->ncfg++;
		}
		t->need_rap = true;

		mse_log("MSE init sb=%d track=%d id=%u %s codec=%d %dx%d "
			"%dHz %dch timescale=%u extra=%u cfg=%u\n", sb,
			(int) (t - mse->trk), (unsigned) t->track_id,
			t->kind == NSK_MSE_KIND_VIDEO ? "video" : "audio",
			(int) ti[i].cfg.codec, ti[i].cfg.width,
			ti[i].cfg.height, ti[i].cfg.rate, ti[i].cfg.channels,
			(unsigned) t->timescale,
			(unsigned) ti[i].cfg.extra_len, t->cur_cfg);
	}

	if (took == 0) {
		mse_log("MSE init segment with no usable track\n");
		return NSK_MSE_PARSE_ERROR;
	}

	mse->src[sb].have_init = true;
	mse->gen++;
	return NSK_MSE_OK;
}


/* ---- media segment ---------------------------------------------------- */

struct mse_raw {
	int64_t dt;
	int64_t cts;
	uint32_t dur;
	uint32_t size;
	int64_t off;            /**< from the first byte of the moof */
	bool key;
};

struct mse_traf {
	int track;
	struct mse_raw *s;
	size_t n;
	int64_t next_dt;
};

/**
 * Add one track fragment's frames to its track buffer: the coded frame
 * processing algorithm, less what a player never exercises.
 */
static void mse_track_add(struct nsk_mse *mse, struct nsk_mse_source *src,
		struct nsk_mse_track *t, const struct mse_traf *tf,
		struct nsk_mse_block *blk, int64_t base,
		struct nsk_mse_append *io)
{
	struct nsk_mse_sample *add;
	double ts = (double) t->timescale;
	size_t i, k = 0, a;
	double d0, d1;

	if (tf->n > 0) {
		t->next_decode = tf->next_dt;
		t->have_next = true;
	}

	add = malloc((tf->n != 0 ? tf->n : 1) * sizeof(*add));
	if (add == NULL) {
		return;
	}

	for (i = 0; i < tf->n; i++) {
		const struct mse_raw *r = &tf->s[i];
		double dts = (double) r->dt / ts;
		double pts = (double) (r->dt + r->cts) / ts;
		double dur = (double) r->dur / ts;

		if (io->sequence && src->group_start_pending) {
			io->timestamp_offset = src->group_end - pts;
			src->group_start_pending = false;
		}
		dts += io->timestamp_offset;
		pts += io->timestamp_offset;

		if (pts < io->window_start - NSK_MSE_EPS ||
		    pts + dur > io->window_end + NSK_MSE_EPS) {
			t->need_rap = true;
			continue;
		}
		if (t->need_rap) {
			if (r->key == false) {
				continue;
			}
			t->need_rap = false;
		}
		if (r->size == 0 || r->off < base ||
		    (uint64_t) (r->off - base) + r->size > blk->len) {
			continue;
		}

		add[k].dts = dts;
		add[k].pts = pts;
		add[k].dur = dur;
		add[k].blk = blk;
		add[k].off = (uint32_t) (r->off - base);
		add[k].size = r->size;
		add[k].cfg = (uint16_t) t->cur_cfg;
		add[k].key = r->key ? 1 : 0;
		add[k].pad = 0;
		k++;

		if (pts + dur > src->group_end) {
			src->group_end = pts + dur;
		}
	}

	if (k == 0 || mse_track_reserve(t, k) == false) {
		free(add);
		return;
	}

	/* Whatever was buffered over the same stretch is replaced -- a
	 * quality switch re-appends time that is already here. */
	d0 = add[0].dts;
	d1 = add[k - 1].dts + add[k - 1].dur;
	a = nsk_mse_track_at(t, d0 - NSK_MSE_EPS);
	mse_track_erase(t, a, nsk_mse_track_at(t, d1 - NSK_MSE_EPS));

	a = nsk_mse_track_at(t, d0 - NSK_MSE_EPS);
	memmove(t->s + a + k, t->s + a, (t->n - a) * sizeof(*t->s));
	memcpy(t->s + a, add, k * sizeof(*add));
	t->n += k;
	for (i = 0; i < k; i++) {
		t->bytes += add[i].size;
	}
	blk->refs += (unsigned) k;
	mse->gen++;

	free(add);
}

/**
 * Parse a moof and, once the bytes it points at are all here, store its
 * frames.
 *
 * \param moof      first byte of the moof box
 * \param avail     bytes available from there
 * \param size      size of the moof box
 * \param hdr       size of its header
 * \param moof_pos  its offset in the source's byte stream
 * \return NSK_MSE_OK, NSK_MSE_PARSE_ERROR or NSK_MSE_NEED_MORE
 */
static int mse_parse_moof(struct nsk_mse *mse, int sb, const uint8_t *moof,
		size_t avail, size_t size, size_t hdr, uint64_t moof_pos,
		struct nsk_mse_append *io)
{
	struct mse_traf tf[NSK_MSE_TRACKS * 2];
	struct nsk_mse_block *blk = NULL;
	const uint8_t *q = moof + hdr;
	const uint8_t *end = moof + size;
	struct mse_box traf;
	int64_t implicit = 0;
	int64_t min_start = INT64_MAX;
	int64_t max_end = (int64_t) size;
	int ntf = 0, rc = NSK_MSE_OK, i;
	uint32_t nsamp = 0;	/* samples in this moof, all runs */

	while (rc == NSK_MSE_OK && mse_next_box(&q, end, &traf)) {
		struct mse_box tfhd, tfdt, run;
		const uint8_t *r;
		struct nsk_mse_track *t = NULL;
		uint32_t fl, id;
		int64_t base, dt, run_end;
		size_t o = 8;
		bool have_dur = false, have_size = false, have_flags = false;
		uint32_t def_dur = 0, def_size = 0, def_flags = 0;
		bool first_run = true;

		if (traf.type != FOURCC('t', 'r', 'a', 'f')) {
			continue;
		}
		if (mse_child(traf.p, traf.len, FOURCC('t', 'f', 'h', 'd'),
			      &tfhd) == false || tfhd.len < 8) {
			rc = NSK_MSE_PARSE_ERROR;
			break;
		}
		fl = rb32(tfhd.p) & 0xffffff;
		id = rb32(tfhd.p + 4);

		if (fl & 0x1) {
			if (tfhd.len < o + 8) {
				rc = NSK_MSE_PARSE_ERROR;
				break;
			}
			base = (int64_t) (rb64(tfhd.p + o) - moof_pos);
			o += 8;
		} else if (fl & 0x20000) {
			base = 0;
		} else {
			base = implicit;
		}
		if (fl & 0x2) {
			o += 4;
		}
		if (fl & 0x8) {
			if (tfhd.len < o + 4) {
				rc = NSK_MSE_PARSE_ERROR;
				break;
			}
			def_dur = rb32(tfhd.p + o);
			have_dur = true;
			o += 4;
		}
		if (fl & 0x10) {
			if (tfhd.len < o + 4) {
				rc = NSK_MSE_PARSE_ERROR;
				break;
			}
			def_size = rb32(tfhd.p + o);
			have_size = true;
			o += 4;
		}
		if (fl & 0x20) {
			if (tfhd.len < o + 4) {
				rc = NSK_MSE_PARSE_ERROR;
				break;
			}
			def_flags = rb32(tfhd.p + o);
			have_flags = true;
			o += 4;
		}

		for (i = 0; i < NSK_MSE_TRACKS; i++) {
			if (mse->trk[i].used && mse->trk[i].source == sb &&
			    mse->trk[i].track_id == id) {
				t = &mse->trk[i];
				break;
			}
		}
		if (t == NULL || ntf >= (int) (sizeof tf / sizeof tf[0])) {
			continue;	/* a track we did not take */
		}

		if (mse_child(traf.p, traf.len, FOURCC('t', 'f', 'd', 't'),
			      &tfdt) && tfdt.len >= 8) {
			dt = tfdt.p[0] == 1 && tfdt.len >= 12 ?
				(int64_t) rb64(tfdt.p + 4) :
				(int64_t) rb32(tfdt.p + 4);
		} else {
			dt = t->have_next ? t->next_decode : 0;
		}

		tf[ntf].track = i;
		tf[ntf].s = NULL;
		tf[ntf].n = 0;
		run_end = base;

		r = traf.p;
		while (mse_next_box(&r, traf.p + traf.len, &run)) {
			uint32_t rfl, cnt, first_flags = 0, n;
			int64_t start, acc = 0;
			size_t fsz, ro = 8;
			struct mse_raw *grown;
			unsigned ver;

			if (run.type != FOURCC('t', 'r', 'u', 'n')) {
				continue;
			}
			if (run.len < 8) {
				rc = NSK_MSE_PARSE_ERROR;
				break;
			}
			ver = run.p[0];
			rfl = rb32(run.p) & 0xffffff;
			cnt = rb32(run.p + 4);

			if (rfl & 0x1) {
				if (run.len < ro + 4) {
					rc = NSK_MSE_PARSE_ERROR;
					break;
				}
				start = base + (int32_t) rb32(run.p + ro);
				ro += 4;
			} else {
				start = first_run ? base : run_end;
			}
			first_run = false;
			if (rfl & 0x4) {
				if (run.len < ro + 4) {
					rc = NSK_MSE_PARSE_ERROR;
					break;
				}
				first_flags = rb32(run.p + ro);
				ro += 4;
			}

			fsz = ((rfl & 0x100) ? 4 : 0) + ((rfl & 0x200) ? 4 : 0) +
			      ((rfl & 0x400) ? 4 : 0) + ((rfl & 0x800) ? 4 : 0);
			/* The per-sample fields are the only bytes a trun has to
			 * carry; with none of them set (fsz 0) the count is not
			 * backed by anything, and zero-size samples take no mdat
			 * either -- so the cap is on the whole moof, not on one
			 * run, or a small moof made millions of table rows the
			 * byte quota never saw. */
			if (cnt > (1u << 20) || nsamp + cnt > (1u << 20) ||
			    (size_t) cnt * fsz > run.len - ro || start < 0) {
				rc = NSK_MSE_PARSE_ERROR;
				break;
			}
			if (cnt == 0) {
				continue;
			}
			nsamp += cnt;

			grown = realloc(tf[ntf].s, (tf[ntf].n + cnt) *
					sizeof(*grown));
			if (grown == NULL) {
				rc = NSK_MSE_PARSE_ERROR;
				break;
			}
			tf[ntf].s = grown;

			for (n = 0; n < cnt; n++) {
				struct mse_raw *s = &tf[ntf].s[tf[ntf].n++];
				uint32_t sf;

				s->dur = (rfl & 0x100) ? rb32(run.p + ro) :
					 have_dur ? def_dur : t->trex_duration;
				ro += (rfl & 0x100) ? 4 : 0;
				s->size = (rfl & 0x200) ? rb32(run.p + ro) :
					  have_size ? def_size : t->trex_size;
				ro += (rfl & 0x200) ? 4 : 0;
				if (rfl & 0x400) {
					sf = rb32(run.p + ro);
					ro += 4;
				} else if (n == 0 && (rfl & 0x4)) {
					sf = first_flags;
				} else {
					sf = have_flags ? def_flags :
						t->trex_flags;
				}
				if (rfl & 0x800) {
					uint32_t c = rb32(run.p + ro);

					s->cts = ver == 0 ? (int64_t) c :
						 (int64_t) (int32_t) c;
					ro += 4;
				} else {
					s->cts = 0;
				}
				s->dt = dt;
				s->off = start + acc;
				/* Every audio frame is a random access
				 * point; for video it is the sample's
				 * non-sync bit. */
				s->key = t->kind == NSK_MSE_KIND_AUDIO ||
					 (sf & 0x10000) == 0;
				acc += s->size;
				dt += s->dur;
			}

			run_end = start + acc;
			if (start < min_start) {
				min_start = start;
			}
			if (run_end > max_end) {
				max_end = run_end;
			}
		}

		tf[ntf].next_dt = dt;
		ntf++;
		implicit = run_end;
	}

	if (rc == NSK_MSE_OK && max_end > (int64_t) avail) {
		rc = NSK_MSE_NEED_MORE;
	}

	if (rc == NSK_MSE_OK && min_start < max_end) {
		blk = calloc(1, sizeof(*blk));
		if (blk != NULL) {
			blk->len = (size_t) (max_end - min_start);
			blk->data = malloc(blk->len);
			if (blk->data == NULL) {
				free(blk);
				blk = NULL;
			} else {
				memcpy(blk->data, moof + min_start, blk->len);
			}
		}
		if (blk == NULL) {
			rc = NSK_MSE_QUOTA;
		}
	}

	for (i = 0; i < ntf; i++) {
		if (blk != NULL) {
			mse_track_add(mse, &mse->src[sb],
				      &mse->trk[tf[i].track], &tf[i], blk,
				      min_start, io);
		}
		free(tf[i].s);
	}
	if (blk != NULL && blk->refs == 0) {
		free(blk->data);
		free(blk);
	}

	return rc;
}


/* ---- appending -------------------------------------------------------- */

static bool mse_source_is_video(const struct nsk_mse *mse, int sb)
{
	int i;
	bool any = false;

	for (i = 0; i < NSK_MSE_TRACKS; i++) {
		if (mse->trk[i].used && mse->trk[i].source == sb) {
			any = true;
			if (mse->trk[i].kind == NSK_MSE_KIND_VIDEO) {
				return true;
			}
		}
	}
	return any == false;
}

static size_t mse_source_bytes(const struct nsk_mse *mse, int sb)
{
	size_t n = mse->src[sb].pend_len;
	int i;

	for (i = 0; i < NSK_MSE_TRACKS; i++) {
		if (mse->trk[i].used && mse->trk[i].source == sb) {
			/* The sample table is memory the source costs too:
			 * zero-size samples add rows and no payload. */
			n += mse->trk[i].bytes +
			     mse->trk[i].n * sizeof(struct nsk_mse_sample);
		}
	}
	return n;
}

/**
 * The coded frame eviction algorithm: make room for \a incoming bytes by
 * dropping whole GOPs well behind the playhead, then far ahead of it.
 */
static void mse_evict(struct nsk_mse *mse, int sb, size_t incoming,
		double now)
{
	size_t quota = mse_source_is_video(mse, sb) ? NSK_MSE_QUOTA_VIDEO :
			NSK_MSE_QUOTA_AUDIO;
	size_t before = mse_source_bytes(mse, sb);
	int i, pass;

	if (before + incoming <= quota) {
		return;
	}

	for (pass = 0; pass < 2; pass++) {
		for (i = 0; i < NSK_MSE_TRACKS; i++) {
			struct nsk_mse_track *t = &mse->trk[i];
			size_t j, cut = 0;
			bool found = false;

			if (t->used == false || t->source != sb) {
				continue;
			}
			for (j = 0; j < t->n; j++) {
				if (t->s[j].key == 0) {
					continue;
				}
				if (pass == 0 && t->s[j].pts <= now - 10.0) {
					cut = j;
					found = true;
				} else if (pass == 1 &&
					   t->s[j].pts >= now + 30.0) {
					cut = j;
					found = true;
					break;
				}
			}
			if (found && pass == 0) {
				mse_track_erase(t, 0, cut);
			} else if (found) {
				mse_track_erase(t, cut, t->n);
			}
		}
		mse->gen++;
		if (mse_source_bytes(mse, sb) + incoming <= quota) {
			break;
		}
	}

	mse_log("MSE evict sb=%d %uK -> %uK (incoming %uK, now %d)\n", sb,
		(unsigned) (before >> 10),
		(unsigned) (mse_source_bytes(mse, sb) >> 10),
		(unsigned) (incoming >> 10), (int) now);
}

/* exported function documented in kolibri_media.h */
int nsk_mse_append(struct nsk_mse *mse, int sb, const uint8_t *data,
		size_t len, struct nsk_mse_append *io)
{
	struct nsk_mse_source *src;
	size_t pos = 0;
	size_t quota;
	int rc = NSK_MSE_OK;

	if (mse == NULL || sb < 0 || sb >= NSK_MSE_SOURCES ||
	    mse->src[sb].used == false || io == NULL) {
		return NSK_MSE_PARSE_ERROR;
	}
	src = &mse->src[sb];

	mse_evict(mse, sb, len, io->now);
	quota = mse_source_is_video(mse, sb) ? NSK_MSE_QUOTA_VIDEO :
		NSK_MSE_QUOTA_AUDIO;
	if (mse_source_bytes(mse, sb) + len > quota) {
		mse_log("MSE quota sb=%d have=%uK incoming=%uK\n", sb,
			(unsigned) (mse_source_bytes(mse, sb) >> 10),
			(unsigned) (len >> 10));
		return NSK_MSE_QUOTA;
	}

	if (src->skip > 0 && len > 0) {
		size_t n = src->skip < len ? (size_t) src->skip : len;

		src->skip -= n;
		src->stream_pos += n;
		data += n;
		len -= n;
	}

	if (len > 0) {
		if (src->pend_len + len > src->pend_cap) {
			size_t cap = src->pend_cap != 0 ? src->pend_cap :
					65536;
			uint8_t *grown;

			while (cap < src->pend_len + len) {
				cap *= 2;
			}
			grown = realloc(src->pend, cap);
			if (grown == NULL) {
				return NSK_MSE_QUOTA;
			}
			src->pend = grown;
			src->pend_cap = cap;
		}
		memcpy(src->pend + src->pend_len, data, len);
		src->pend_len += len;
	}

	while (rc == NSK_MSE_OK) {
		const uint8_t *p = src->pend + pos;
		size_t avail = src->pend_len - pos;
		uint64_t size;
		uint32_t type;
		size_t hdr = 8;
		char cc[5];

		if (avail < 8) {
			break;
		}
		size = rb32(p);
		type = rb32(p + 4);
		if (size == 1) {
			if (avail < 16) {
				break;
			}
			size = rb64(p + 8);
			hdr = 16;
		}
		mse_fourcc(type, cc);
		if (size == 0 || size < hdr) {
			mse_log("MSE box %s with size %u: not a byte stream "
				"this can follow\n", cc, (unsigned) size);
			rc = NSK_MSE_PARSE_ERROR;
			break;
		}

		if (type == FOURCC('m', 'o', 'o', 'v') ||
		    type == FOURCC('m', 'o', 'o', 'f')) {
			if (size > NSK_MSE_BOX_MAX) {
				mse_log("MSE %s of %u bytes refused\n", cc,
					(unsigned) size);
				rc = NSK_MSE_PARSE_ERROR;
				break;
			}
			if (avail < size) {
				break;
			}
			if (type == FOURCC('m', 'o', 'o', 'v')) {
				rc = mse_parse_init(mse, sb, p + hdr,
						(size_t) size - hdr);
			} else if (src->have_init == false) {
				mse_log("MSE media segment before any "
					"initialization segment\n");
				rc = NSK_MSE_PARSE_ERROR;
			} else {
				int r = mse_parse_moof(mse, sb, p, avail,
						(size_t) size, hdr,
						src->stream_pos + pos, io);

				if (r == NSK_MSE_NEED_MORE) {
					break;
				}
				rc = r;
			}
			if (rc == NSK_MSE_OK) {
				pos += (size_t) size;
			}
			continue;
		}

		/* ftyp, styp, sidx, emsg, prft, free, mdat: nothing to keep
		 * (a moof has already copied out the mdat it points at). A
		 * large one is not held in memory to be skipped. */
		if (avail >= size) {
			pos += (size_t) size;
		} else {
			src->skip = size - avail;
			pos = src->pend_len;
			break;
		}
	}

	src->stream_pos += pos;
	if (rc != NSK_MSE_OK) {
		src->pend_len = 0;
		src->skip = 0;
	} else if (pos > 0) {
		memmove(src->pend, src->pend + pos, src->pend_len - pos);
		src->pend_len -= pos;
	}
	if (src->pend_len == 0 && src->pend_cap > 4u * 1024 * 1024) {
		free(src->pend);
		src->pend = NULL;
		src->pend_cap = 0;
	}

	return rc;
}


/* ---- the rest of the SourceBuffer ------------------------------------- */

/* exported function documented in kolibri_media.h */
struct nsk_mse *nsk_mse_new(void)
{
	return calloc(1, sizeof(struct nsk_mse));
}

/* exported function documented in kolibri_media.h */
int nsk_mse_add_source(struct nsk_mse *mse)
{
	int i;

	if (mse == NULL) {
		return -1;
	}
	for (i = 0; i < NSK_MSE_SOURCES; i++) {
		if (mse->src[i].used == false) {
			memset(&mse->src[i], 0, sizeof(mse->src[i]));
			mse->src[i].used = true;
			mse->src[i].group_start_pending = true;
			mse->gen++;
			return i;
		}
	}
	return -1;
}

/* exported function documented in kolibri_media.h */
void nsk_mse_remove_source(struct nsk_mse *mse, int sb)
{
	int i;

	if (mse == NULL || sb < 0 || sb >= NSK_MSE_SOURCES ||
	    mse->src[sb].used == false) {
		return;
	}
	for (i = 0; i < NSK_MSE_TRACKS; i++) {
		if (mse->trk[i].used && mse->trk[i].source == sb) {
			mse_track_clear(&mse->trk[i]);
		}
	}
	free(mse->src[sb].pend);
	memset(&mse->src[sb], 0, sizeof(mse->src[sb]));
	mse->gen++;
}

/* exported function documented in kolibri_media.h */
void nsk_mse_free(struct nsk_mse *mse)
{
	int i;

	if (mse == NULL) {
		return;
	}
	for (i = 0; i < NSK_MSE_SOURCES; i++) {
		nsk_mse_remove_source(mse, i);
	}
	free(mse);
}

/* exported function documented in kolibri_media.h */
void nsk_mse_abort(struct nsk_mse *mse, int sb)
{
	struct nsk_mse_source *src;
	int i;

	if (mse == NULL || sb < 0 || sb >= NSK_MSE_SOURCES ||
	    mse->src[sb].used == false) {
		return;
	}
	src = &mse->src[sb];
	src->pend_len = 0;
	src->skip = 0;
	src->stream_pos = 0;
	src->group_start_pending = true;
	for (i = 0; i < NSK_MSE_TRACKS; i++) {
		if (mse->trk[i].used && mse->trk[i].source == sb) {
			mse->trk[i].need_rap = true;
		}
	}
}

/* exported function documented in kolibri_media.h */
void nsk_mse_remove(struct nsk_mse *mse, int sb, double start, double end)
{
	int i;

	if (mse == NULL || sb < 0 || sb >= NSK_MSE_SOURCES) {
		return;
	}
	for (i = 0; i < NSK_MSE_TRACKS; i++) {
		if (mse->trk[i].used && mse->trk[i].source == sb &&
		    mse_track_remove(&mse->trk[i], start, end)) {
			mse->gen++;
		}
	}
}

/* exported function documented in kolibri_media.h */
int nsk_mse_buffered(struct nsk_mse *mse, int sb, double *ranges, int max)
{
	if (mse == NULL || ranges == NULL || max <= 0 ||
	    sb >= NSK_MSE_SOURCES || (sb >= 0 && mse->src[sb].used == false)) {
		return 0;
	}
	return nsk_mse_ranges(mse, sb, ranges, max);
}

/* exported function documented in kolibri_media.h */
void nsk_mse_set_duration(struct nsk_mse *mse, double duration)
{
	if (mse != NULL) {
		mse->duration = duration > 0.0 ? duration : 0.0;
		mse->gen++;
	}
}

/* exported function documented in kolibri_media.h */
void nsk_mse_set_eos(struct nsk_mse *mse, bool eos)
{
	if (mse != NULL && mse->eos != eos) {
		mse->eos = eos;
		mse->gen++;
	}
}

/* exported function documented in kolibri_media.h */
unsigned nsk_mse_state(struct nsk_mse *mse, int *width, int *height)
{
	unsigned st = 0;
	bool any = false, all = true, sized = false;
	int i;

	if (width != NULL) {
		*width = 0;
	}
	if (height != NULL) {
		*height = 0;
	}
	if (mse == NULL) {
		return 0;
	}

	for (i = 0; i < NSK_MSE_SOURCES; i++) {
		if (mse->src[i].used) {
			any = true;
			if (mse->src[i].have_init == false) {
				all = false;
			}
		}
	}
	if (any && all) {
		st |= NSK_MSE_STATE_INIT;
	}

	for (i = 0; i < NSK_MSE_TRACKS; i++) {
		const struct nsk_mse_track *t = &mse->trk[i];

		if (t->used == false) {
			continue;
		}
		if (t->kind == NSK_MSE_KIND_AUDIO) {
			st |= NSK_MSE_STATE_AUDIO;
			continue;
		}
		st |= NSK_MSE_STATE_VIDEO;
		if (sized == false && t->ncfg > 0) {
			sized = true;
			if (width != NULL) {
				*width = t->cfg[t->cur_cfg].width;
			}
			if (height != NULL) {
				*height = t->cfg[t->cur_cfg].height;
			}
		}
	}

	if (mse->eos) {
		st |= NSK_MSE_STATE_EOS;
	}
	return st;
}
