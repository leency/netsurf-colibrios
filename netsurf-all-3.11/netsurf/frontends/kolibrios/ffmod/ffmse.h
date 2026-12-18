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
 * Media Source Extensions inside lib/ffmod.dll: what ffmse.c keeps for a
 * MediaSource, and what the player in ffmod.c reads out of it.
 *
 * A SourceBuffer is fed ISO BMFF byte stream -- an initialization segment
 * (moov) and media segments (moof + mdat) -- in pieces of any size, in any
 * order of time, with removals and re-appends in between. ffmpeg 2.8's mov
 * demuxer cannot follow that: it reads a fragmented file front to back, and
 * running into the end of the bytes so far loses its place for good
 * (next_root_atom is cleared before the read that fails). So the boxes are
 * parsed here and every coded frame is stored as a sample -- times, key flag,
 * bytes -- which is also exactly what `buffered`, remove() and seeking need.
 * The player hands the samples to avcodec as packets; avformat is not
 * involved at all.
 *
 * Times are seconds, doubles, with timestampOffset already applied.
 */

#ifndef NETSURF_KOLIBRIOS_FFMSE_H
#define NETSURF_KOLIBRIOS_FFMSE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "kolibrios/kolibri_media.h"

/** SourceBuffers per MediaSource. A player uses one video and one audio;
 * the spare room is for pages that add and remove them. */
#define NSK_MSE_SOURCES 4

/** Track buffers per MediaSource, over all its SourceBuffers. */
#define NSK_MSE_TRACKS 4

enum nsk_mse_codec {
	NSK_MSE_CODEC_NONE = 0,
	NSK_MSE_CODEC_H264,
	NSK_MSE_CODEC_AAC,
	NSK_MSE_CODEC_MP3
};

enum nsk_mse_kind {
	NSK_MSE_KIND_VIDEO = 1,
	NSK_MSE_KIND_AUDIO = 2
};

/** The payload of one media segment: every sample of a moof points into
 * the block made from its mdat. */
struct nsk_mse_block {
	uint8_t *data;
	size_t len;
	unsigned refs;
};

struct nsk_mse_sample {
	double dts;
	double pts;
	double dur;
	struct nsk_mse_block *blk;
	uint32_t off;
	uint32_t size;
	uint16_t cfg;           /**< index into the track's cfg[] */
	uint8_t key;
	uint8_t pad;
};

/** What one initialization segment said about a track. A new one arrives
 * with every quality switch; samples keep the index of theirs. */
struct nsk_mse_cfg {
	enum nsk_mse_codec codec;
	uint8_t *extra;         /**< avcC / AudioSpecificConfig payload */
	size_t extra_len;
	int width;
	int height;
	int rate;
	int channels;
};

struct nsk_mse_track {
	bool used;
	enum nsk_mse_kind kind;
	int source;

	/* From the latest initialization segment. */
	uint32_t track_id;
	uint32_t timescale;
	uint32_t trex_duration;
	uint32_t trex_size;
	uint32_t trex_flags;

	struct nsk_mse_cfg *cfg;
	unsigned ncfg;
	unsigned cur_cfg;

	/* Coded frames in decode order. */
	struct nsk_mse_sample *s;
	size_t n;
	size_t cap;
	size_t bytes;

	/* Where the next moof without a tfdt continues, in timescale units. */
	int64_t next_decode;
	bool have_next;

	/* The spec's "need random access point" flag: after an init segment,
	 * an abort() or a frame the append window cut, frames are dropped
	 * until a key frame. */
	bool need_rap;
};

struct nsk_mse_source {
	bool used;
	bool have_init;

	/* Bytes of a box not yet complete. */
	uint8_t *pend;
	size_t pend_len;
	size_t pend_cap;

	/* Bytes of a box being skipped (mdat, sidx, ...) still to come. */
	uint64_t skip;

	/* Stream offset of pend[0]: a tfhd base_data_offset is relative to
	 * the whole byte stream appended so far. */
	uint64_t stream_pos;

	/* Sequence mode. */
	bool group_start_pending;
	double group_end;
};

struct nsk_mse {
	struct nsk_mse_source src[NSK_MSE_SOURCES];
	struct nsk_mse_track trk[NSK_MSE_TRACKS];
	double duration;
	bool eos;

	/** Bumped on every change to any track, so a player can tell. */
	unsigned gen;
};

/** Index of the first sample whose dts is at or after \a t. */
size_t nsk_mse_track_at(const struct nsk_mse_track *t, double t_sec);

/** Index of the first sample whose dts is after \a t (by more than a
 * rounding error). */
size_t nsk_mse_track_after(const struct nsk_mse_track *t, double t_sec);

/**
 * The sample decoding has to start from to present \a t: the last key frame
 * at or before it, provided the frames from there to \a t are all here.
 *
 * \return index, or -1 if \a t is not buffered in this track
 */
long nsk_mse_track_start(const struct nsk_mse_track *t, double t_sec);

/**
 * Buffered ranges of every used track -- or of the tracks of one source --
 * intersected, with the spec's extension of the last range to the highest
 * end time once the stream has ended.
 *
 * \param sb   source index, or -1 for all sources (the media element's view)
 * \param out  pairs of start, end
 * \return number of ranges written
 */
int nsk_mse_ranges(const struct nsk_mse *mse, int sb, double *out, int max);

#endif
