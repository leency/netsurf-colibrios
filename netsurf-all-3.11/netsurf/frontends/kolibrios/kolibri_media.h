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
 * Media decoding for the <video> element, over ffmpeg 2.8
 * (../../../build-ffmpeg.sh) in lib/ffmod.dll: kolibri_media.c answers
 * canPlayType() and hands every other call to the DLL (kolibri_ffmod.h).
 *
 * The resource is decoded from MEMORY: NetSurf fetches it (HTTP, TLS,
 * cookies, cache, adblock -- all of which ffmpeg's own protocols would have to
 * duplicate, and --disable-network says it cannot anyway) and hands the
 * source buffer over. For a picture that is the complete buffer, so a <video>
 * starts once its fetch is done. Sound alone can start on the first few
 * tens of KB and be fed the rest as it lands (nsk_media_open_stream /
 * nsk_media_feed): a page's player gives up on an element that shows no
 * sign of life for a few seconds, and a five-minute mp3 takes longer than
 * that to arrive.
 *
 * Nothing here knows about NetSurf's content system; content/handlers/image/
 * video.c is the other half.
 */

#ifndef NETSURF_KOLIBRIOS_MEDIA_H
#define NETSURF_KOLIBRIOS_MEDIA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct nsk_media;

/** Byte order of the frame buffer nsk_media_frame() fills. Mirrors
 * enum bitmap_layout, which this header must not include (the frontend and
 * the content handler both use it, and only one of them has desktop/). */
enum nsk_media_layout {
	NSK_MEDIA_RGBA,
	NSK_MEDIA_BGRA,
	NSK_MEDIA_ARGB,
	NSK_MEDIA_ABGR
};

/**
 * Is there a decoder for this media type?
 *
 * Answers from the type alone, without any data -- it is what canPlayType()
 * needs, and what decides whether a <video> is given its src to render.
 *
 * \param type  Full media type, parameters and all:
 *              `video/mp4; codecs="avc1.42E01E"`. The `codecs` parameter is
 *              judged along with the container -- the same container holds
 *              codecs this build has no decoder for, and answering yes to
 *              one of those loses a playable <source> further down.
 */
bool nsk_media_can_play(const char *type);

/**
 * Open a media resource held in memory.
 *
 * \param data  Source bytes. BORROWED: the caller must keep them alive and
 *              unmoved until nsk_media_close(), because the demuxer seeks
 *              back into them for every packet it reads.
 * \param len   Number of bytes
 * \return Decoder, or NULL if the container or codec is not one of ours
 */
struct nsk_media *nsk_media_open(const uint8_t *data, size_t len);

/**
 * Open a resource whose fetch is still running.
 *
 * Sound only: a file that turns out to carry a picture is refused, and the
 * caller opens it with nsk_media_open() once it has all of it. The demuxer
 * is probed on what is here (give it 64 KB or more), and from then on
 * running into the edge of the data is a stall rather than the end --
 * decoding waits for the next nsk_media_feed().
 *
 * \param data   Source bytes so far. BORROWED, as for nsk_media_open(), but
 *               the caller may MOVE them: every feed brings the pointer
 *               again, and the decoder reads through nothing else.
 * \param len    Number of bytes so far
 * \param total  Size the fetch promised (Content-Length), 0 if unknown. It
 *               is what a CBR mp3's duration is worked out from.
 */
struct nsk_media *nsk_media_open_stream(const uint8_t *data, size_t len,
		size_t total);

/**
 * More of a streamed resource has arrived (or all of it).
 *
 * \param data      Source bytes, from the start -- the buffer may have been
 *                  reallocated since the last call
 * \param len       Number of bytes now, never fewer than before
 * \param complete  The last byte is in: the next edge is the real end
 */
void nsk_media_feed(struct nsk_media *m, const uint8_t *data, size_t len,
		bool complete);

void nsk_media_close(struct nsk_media *m);

/** Intrinsic frame size, 0 if the file carries no video stream. */
int nsk_media_width(const struct nsk_media *m);
int nsk_media_height(const struct nsk_media *m);

/**
 * Does this clip carry a WebM alpha channel?
 *
 * The frame buffer it renders into must not be marked opaque when it does,
 * and its content must not claim to be -- a <video> of an animated icon is
 * meant to be seen through, and an opaque buffer is composited by copying.
 */
bool nsk_media_has_alpha(const struct nsk_media *m);

/** Duration in seconds, or 0 if the container does not say. */
double nsk_media_duration(const struct nsk_media *m);

/** Presentation time of the frame currently in the decoder, in seconds. */
double nsk_media_position(const struct nsk_media *m);

/** True once the last frame has been decoded. */
bool nsk_media_ended(const struct nsk_media *m);

/**
 * Decode forward until the newest frame not later than \a upto is held.
 *
 * Decode and presentation are separate calls because they cost very different
 * things: on this target a 360p H.264 frame decodes in single-digit
 * milliseconds while scaling it to the box size is a full-frame pass. When
 * playback falls behind -- and under emulation it will -- the frames in
 * between have to be decoded (H.264 is not seekable frame to frame) but must
 * NOT each be scaled and painted. So the handler paces with this, then paints
 * once with nsk_media_render().
 *
 * \param upto  Presentation time to catch up to, in seconds
 * \return true if a frame is held and it is newer than the one before
 */
bool nsk_media_advance(struct nsk_media *m, double upto);

/**
 * Scale the held frame into \a dst.
 *
 * \param dst     Destination pixels, \a dst_w x \a dst_h in \a layout
 * \param stride  Destination row stride in bytes
 * \return true if a frame was written
 */
bool nsk_media_render(struct nsk_media *m, uint8_t *dst, int stride,
		int dst_w, int dst_h, enum nsk_media_layout layout);

/**
 * Seek to \a secs and drop everything buffered.
 *
 * Position lands on the nearest preceding keyframe, so the next frame out of
 * nsk_media_frame() is at or before \a secs.
 */
bool nsk_media_seek(struct nsk_media *m, double secs);


/* ---- audio ------------------------------------------------------------- *
 *
 * The ColibriOS sound service takes PCM through a streaming buffer with a
 * free-space query, so the whole thing runs from the caller's own tick: ask
 * how much room there is, write that much, come back later. fplay needs a
 * thread only because it uses the RING mode, whose GetNotify() blocks -- and
 * a thread here would mean a second caller inside an allocator and a content
 * system that have exactly one.
 *
 * When there is sound, IT is the clock: the card consumes samples at its own
 * rate and no wall-clock estimate can stay in step with that.
 */

/** Does the resource carry an audio track this build can decode? */
bool nsk_media_has_audio(const struct nsk_media *m);

/**
 * Open the sound device and begin playing from \a at seconds.
 *
 * False if there is no audio track, no sound service (ColibriOS without a
 * driver, or QEMU started without a sound device) or the format was refused
 * -- all of which are ordinary, and leave the caller pacing video by the
 * wall clock as before.
 */
bool nsk_media_audio_start(struct nsk_media *m, double at);

/** Stop playback and release the buffer. Safe if it was never started. */
void nsk_media_audio_stop(struct nsk_media *m);

/** Push as much decoded PCM into the sound buffer as it has room for. */
void nsk_media_audio_feed(struct nsk_media *m);

/**
 * The sound device's own playback position, in seconds of media time.
 *
 * \return Position, or a negative number when audio is not playing
 */
double nsk_media_audio_clock(struct nsk_media *m);


/* ---- Media Source Extensions -------------------------------------------- *
 *
 * A MediaSource is a store of coded frames (struct nsk_mse, ffmod/ffmse.c)
 * that the page fills through its SourceBuffers -- each source index below is
 * one SourceBuffer -- and a player (nsk_media_open_mse) decodes out of while
 * it is being filled. The store belongs to the browser, which frees it only
 * after closing every player opened on it.
 *
 * Fragmented MP4 only: H.264, and AAC or MP3. nsk_mse_type_supported() is
 * what MediaSource.isTypeSupported() answers, and it says no to the rest so
 * that a player picks one of those.
 */

struct nsk_mse;

/** Result of nsk_mse_append(). */
enum nsk_mse_status {
	NSK_MSE_OK = 0,
	NSK_MSE_PARSE_ERROR = 1,  /**< the append error algorithm */
	NSK_MSE_QUOTA = 2         /**< QuotaExceededError, nothing taken */
};

/** SourceBuffer state an append needs. */
struct nsk_mse_append {
	/** timestampOffset; written back in sequence mode */
	double timestamp_offset;
	double window_start;      /**< appendWindowStart */
	double window_end;        /**< appendWindowEnd (HUGE_VAL for none) */
	double now;               /**< the element's currentTime */
	bool sequence;            /**< mode == "sequence" */
};

/** nsk_mse_state() bits. */
#define NSK_MSE_STATE_INIT  1   /**< every SourceBuffer has had a moov */
#define NSK_MSE_STATE_VIDEO 2
#define NSK_MSE_STATE_AUDIO 4
#define NSK_MSE_STATE_EOS   8

/** MediaSource.isTypeSupported(), from the type alone. */
bool nsk_mse_type_supported(const char *type);

/** A new, empty store. Loads the decoder DLL; NULL if that fails. */
struct nsk_mse *nsk_mse_new(void);
void nsk_mse_free(struct nsk_mse *mse);

/** addSourceBuffer(): the new source's index, or -1 if there is no room. */
int nsk_mse_add_source(struct nsk_mse *mse);
void nsk_mse_remove_source(struct nsk_mse *mse, int sb);

/**
 * appendBuffer(): parse \a len bytes, which may end in the middle of a box.
 * Evicts old frames around \a io->now first if the source is over quota.
 *
 * \return an nsk_mse_status
 */
int nsk_mse_append(struct nsk_mse *mse, int sb, const uint8_t *data,
		size_t len, struct nsk_mse_append *io);

/** abort(): drop a half-parsed segment. */
void nsk_mse_abort(struct nsk_mse *mse, int sb);

/** remove(): frames presented in [start, end), and what depends on them. */
void nsk_mse_remove(struct nsk_mse *mse, int sb, double start, double end);

/**
 * Buffered time ranges as start/end pairs.
 *
 * \param sb  a source (SourceBuffer.buffered), or -1 for the intersection of
 *            all of them (HTMLMediaElement.buffered)
 * \return number of ranges
 */
int nsk_mse_buffered(struct nsk_mse *mse, int sb, double *ranges, int max);

void nsk_mse_set_duration(struct nsk_mse *mse, double duration);

/** endOfStream() (true), or an append that reopened it (false). */
void nsk_mse_set_eos(struct nsk_mse *mse, bool eos);

/** NSK_MSE_STATE_* bits, and the video track's size (0 if none yet). */
unsigned nsk_mse_state(struct nsk_mse *mse, int *width, int *height);

/**
 * A player over the store. Tracks may not exist yet: it picks them up as
 * initialization segments arrive, and until there are frames at the position
 * advance() decodes nothing.
 */
struct nsk_media *nsk_media_open_mse(struct nsk_mse *mse);

/**
 * End of the buffered stretch that contains \a t, over the tracks the player
 * uses. What playback may run to before it has to wait for data.
 *
 * \return end time, or a negative number if \a t is not buffered
 */
double nsk_media_buffered_until(struct nsk_media *m, double t);

/**
 * Move only the sound to \a secs: after a pause or a stall the picture is
 * still where it was, and re-decoding it from the last key frame is seconds
 * of work under emulation.
 *
 * \return false if this player cannot (a file, not MSE): seek instead
 */
bool nsk_media_audio_seek(struct nsk_media *m, double secs);

#endif
