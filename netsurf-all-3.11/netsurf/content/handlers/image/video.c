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
 * Content handler for the video MIME types, decoding through ffmpeg
 * (frontends/kolibrios/kolibri_media.c).
 *
 * This file used to hold upstream's GStreamer sketch, which never built for
 * any frontend. The shape is the same idea -- a content whose bitmap is the
 * current frame -- but everything below is the ColibriOS port's.
 *
 * A video behaves as an ANIMATED IMAGE: it reports CONTENT_IMAGE, so every
 * replaced-element path (layout, scaling, the object machinery in
 * html/object.c) treats it exactly as it treats a GIF, and the frame pump is
 * modelled on nsgif's -- a scheduler callback that decodes, repaints the
 * bitmap and broadcasts CONTENT_MSG_REDRAW. Playback runs while the content
 * has users, which is what makes a <video> that scrolls out of the document
 * stop decoding.
 *
 * Sound goes out through the ColibriOS sound service from this same tick
 * (kolibri_media.c), and when it is playing IT is the clock the frames are
 * paced against.
 *
 * Not here for a picture: streaming. The fetch completes before the first
 * frame is decoded -- see kolibri_media.h. Sound alone does start early,
 * from nsvideo_process_data() below.
 */

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include <nsutils/time.h>

#include "utils/log.h"
#include "utils/messages.h"
#include "utils/nsoption.h"
#include "utils/nsurl.h"
/* NOF_ELEMENTS, used by CONTENT_FACTORY_REGISTER_TYPES below. Without it the
 * macro compiles to an implicit call and the link fails on the symbol. */
#include "utils/utils.h"
#include "netsurf/misc.h"
#include "netsurf/bitmap.h"
#include "netsurf/content.h"
#include "netsurf/plotters.h"
/* guit->layout->width(): the control bar measures its time text. */
#include "netsurf/layout.h"
/* browser_window_navigate(): the download button of a page that is an mp3. */
#include "netsurf/browser_window.h"
#include "content/content.h"
#include "content/content_factory.h"
#include "content/content_protected.h"
#include "content/llcache.h"
#include "desktop/bitmap.h"
#include "desktop/gui_internal.h"

#include "image/image.h"
#include "image/video.h"
/* fire_generic_dom_event(): `ended` has to reach the element, and the
 * element is the html layer's. Reaching across for one function is what
 * html/object.c does for the reverse direction (nsvideo_set_loop). */
#include "html/private.h"
#include "utils/corestrings.h"
#include "kolibrios/kolibri_media.h"
#include "image/video_mse.h"
#include "kolibrios/kolibri_debug.h"

typedef struct nsvideo_content {
	struct content base;

	struct nsk_media *media;
	struct bitmap *bitmap;

	/* Wall clock at which presentation time zero happened, so a frame is
	 * due when (now - epoch) has passed its pts. Moved forward on every
	 * pause so that resuming does not jump. */
	uint64_t epoch_ms;
	double paused_at;

	bool playing;
	bool toplevel;          /**< opened as the page: bar has a download */
	bool have_frame;
	bool audio;             /**< sound device open and running */
	bool loop;              /**< the element's `loop` attribute */

	/* No picture: an <audio> element's resource, or a video file that
	 * only carries sound. There is no frame buffer, the box (when there
	 * is one -- `controls`) shows a control bar drawn here, and being off
	 * screen means nothing: music plays whether or not it is looked at. */
	bool audio_only;

	/* Last `timeupdate` / control-bar repaint, so a 40 ms sound tick does
	 * not fire a DOM event and a redraw every time round. */
	uint64_t tu_ms;

	/* The bar's time text, kept here rather than on the redraw's stack;
	 * see nsaudio_draw_bar(). */
	char timelbl[40];
	unsigned lbl_logged;

	/* The <video> element this is the content of, so playback can fire
	 * `ended` at it. Referenced, because the box tree it was reached
	 * through is rebuilt on every DOM mutation while this content lives
	 * on. NULL for a video that is not in a document (a background
	 * image, a directly-loaded URL). */
	struct dom_node *node;

	/* The frame buffer, which is NOT the stream's size: a 1920x1080 loop
	 * in a 237px-wide box costs a full-frame colour conversion per frame if
	 * it is presented at its intrinsic size, and every one of those pixels
	 * is then thrown away by the plotter. Sized from what the last redraw
	 * actually asked for (\ref nsvideo_resize). */
	int bm_w;
	int bm_h;
	int want_w;             /**< size the last redraw drew at */
	int want_h;

	/* Last time the box was actually painted. A video scrolled out of view
	 * is still a live content with users, and decoding one is pure waste on
	 * a machine that cannot spare it. */
	uint64_t seen_ms;
	bool hidden;
	bool counted;           /**< included in nsvideo_playing */

	/* The readiness events have been delivered to \ref node. One-shot:
	 * the element is told once that its decoder exists. */
	bool ready_fired;

	/* nsvideo_play() ran and `playing` has not been fired for it yet.
	 * Delivered from the first tick, so a handler that reads
	 * currentTime or tears the element down does so outside play(). */
	bool playing_pending;

	/* Sound, opened while the fetch is still running: see
	 * nsvideo_process_data(). `tried_len` is how much data the last
	 * failed open saw, so the next try waits for more rather than
	 * repeating itself on every chunk; `total` what the fetch promised.
	 * `progress` is rate-limited and delivered from a task. */
	bool progressive;
	size_t tried_len;
	unsigned tries;
	size_t total;
	uint64_t prog_ms;
	bool prog_pending;

	/* Cost of one tick (decode + present), smoothed. This is what the
	 * pacing below spends: see nsvideo_delay(). */
	unsigned int cost_ms;

	/* Media time between the last two decoded frames -- the stream's own
	 * frame interval, learnt rather than assumed. */
	double step;
	double last_pos;

	/* Playback accounting, reported once at the end: the only way to see
	 * whether the machine actually kept up. */
	unsigned int frames;
	unsigned int ticks;
	unsigned int slow_ms;   /**< media time skipped by slow motion */

	/* ---- Media Source Extensions ----
	 * Set when the src was a MediaSource's object URL: the frames come
	 * from the page's SourceBuffers (image/video_mse.c), not the fetch. */
	struct nsk_mse *mse;
	bool stalled;           /**< playing, but waiting for frames */
	bool seeking;           /**< seek target not buffered yet */
	bool audio_wanted;      /**< play() found no audio track yet */
	bool mse_meta;          /**< loadedmetadata delivered */
	bool mse_data;          /**< loadeddata delivered */
	bool mse_update_pending;
	int mse_rs;             /**< readyState last reported */
	int mse_w;              /**< picture size last seen */
	int mse_h;
	bool mse_stale;         /**< the element's src names another one */
} nsvideo_content;


static void nsvideo_tick(void *p);

/**
 * Point a progressive decoder at where the bytes are now.
 *
 * llcache grows its buffer with realloc() as data arrives and tells the
 * content later, in its own catch-up pass, so between the two the pointer
 * nsvideo_process_data() last fed is freed memory. A tick in that gap read
 * 32 KB from it: soundcloud, the second track, a page fault in memcpy.
 * Every path into the demuxer asks again first.
 */
static void nsvideo_refeed(nsvideo_content *v)
{
	struct content *c = (struct content *) v;
	const uint8_t *src;
	size_t len;

	if (v->progressive == false || v->media == NULL) {
		return;
	}
	src = content__get_source_data(c, &len);
	if (src != NULL && len != 0) {
		nsk_media_feed(v->media, src, len,
			       c->status == CONTENT_STATUS_DONE);
	}
}

/**
 * How many videos are decoding right now.
 *
 * Software H.264 runs on the browser's own thread, so the pacing below has to
 * share one CPU between however many videos a page is playing at once -- CNN's
 * front page autoplays three, all 720p or bigger, all looping. Without this
 * each would pace itself as though it had the machine to itself and the three
 * together would ask for 300% of it.
 *
 * Videos whose box is off screen are not in this count: they are not decoding,
 * so they must not slow down the one the reader is actually looking at.
 */
static unsigned int nsvideo_playing;

/**
 * Share of wall-clock time all videos together may spend decoding.
 *
 * The rest belongs to layout, painting and input -- the things whose absence
 * reads as "the page is frozen". A third is enough to keep a small loop
 * moving and leave the UI plainly responsive.
 */
#define NSVIDEO_CPU_SHARE 3

/** Longest edge of the frame buffer before a redraw has said what it needs. */
#define NSVIDEO_INITIAL_EDGE 512

/** Assume this frame interval until two frames have been decoded. */
#define NSVIDEO_DEFAULT_STEP (1.0 / 25.0)

/** How long a box may go unpainted before it is assumed to be off screen. */
#define NSVIDEO_HIDDEN_MS 2000

/** How often a hidden video asks to be painted, to notice it is back. */
#define NSVIDEO_PROBE_MS 1000

/** The intrinsic size of an <audio controls> box: a bar, not a picture.
 * Browsers draw theirs 300 wide (the CSS default object width) and 32 to 54
 * tall; the page's CSS overrides either as usual. */
#define NSAUDIO_BAR_W 300
#define NSAUDIO_BAR_H 32

/** How often `timeupdate` fires and the control bar is repainted. The spec
 * says every 15 to 250 ms; the slow end is plenty for a progress bar and
 * keeps the event off the JS thread's back. */
#define NSVIDEO_TIMEUPDATE_MS 250

/** Sound with no device to play it on still has to move: the clock is the
 * wall clock then, and this is how often the decoder is asked to follow it. */
#define NSAUDIO_SILENT_TICK_MS 100


/**
 * Add or remove this video from the shared-CPU count, at most once each way.
 */
static void nsvideo_count(nsvideo_content *v, bool on)
{
	if (on && v->counted == false) {
		v->counted = true;
		nsvideo_playing++;
	} else if (on == false && v->counted) {
		v->counted = false;
		if (nsvideo_playing > 0) {
			nsvideo_playing--;
		}
	}
}


/**
 * The frame buffer's byte order, in the decoder's terms.
 *
 * bitmap_fmt.layout is resolved to a concrete byte order by the frontend at
 * startup (desktop/bitmap.h), so the "8888" aliases never reach here.
 */
static enum nsk_media_layout nsvideo_layout(void)
{
	switch (bitmap_fmt.layout) {
	case BITMAP_LAYOUT_R8G8B8A8: return NSK_MEDIA_RGBA;
	case BITMAP_LAYOUT_B8G8R8A8: return NSK_MEDIA_BGRA;
	case BITMAP_LAYOUT_A8R8G8B8: return NSK_MEDIA_ARGB;
	case BITMAP_LAYOUT_A8B8G8R8: return NSK_MEDIA_ABGR;
	default:                     return NSK_MEDIA_RGBA;
	}
}


/**
 * Give the content a frame buffer of \a w x \a h.
 *
 * \return true if there is a usable bitmap afterwards
 */
static bool nsvideo_make_bitmap(nsvideo_content *v, int w, int h)
{
	struct bitmap *bm;

	if (w < 16) {
		w = 16;
	}
	if (h < 16) {
		h = 16;
	}
	if (w > v->base.width) {
		w = v->base.width;
	}
	if (h > v->base.height) {
		h = v->base.height;
	}

	/* An alpha clip is composited, not copied: the flag has to be right
	 * at creation, because a frontend may pick the buffer's own layout
	 * from it. */
	bm = guit->bitmap->create(w, h,
			nsk_media_has_alpha(v->media) ? 0 : BITMAP_OPAQUE);
	if (bm == NULL) {
		return v->bitmap != NULL;
	}

	if (v->bitmap != NULL) {
		v->base.size -= (size_t) v->bm_w * v->bm_h * 4;
		guit->bitmap->destroy(v->bitmap);
	}

	v->bitmap = bm;
	v->bm_w = w;
	v->bm_h = h;
	v->base.size += (size_t) w * h * 4;
	/* Nothing has been painted into it yet: a fresh buffer holds whatever
	 * the allocator had, and drawing that is worse than drawing the
	 * placeholder. */
	v->have_frame = false;

	return true;
}


/**
 * Match the frame buffer to the size the box is actually drawn at.
 *
 * Called between frames, never from inside a redraw: the plotter is handed
 * this bitmap while it paints.
 *
 * Growing happens as soon as the box is bigger than the buffer, because that
 * is visible as blur. Shrinking waits until the buffer is twice what is
 * needed, so a box whose size wobbles by a pixel does not rebuild the scaler
 * every frame.
 */
static bool nsvideo_resize(nsvideo_content *v)
{
	if (v->want_w <= 0 || v->want_h <= 0 || v->bitmap == NULL) {
		return false;
	}

	if (v->want_w > v->bm_w || v->want_h > v->bm_h ||
			(v->want_w * 2 < v->bm_w && v->want_h * 2 < v->bm_h)) {
		if (v->bm_w >= v->base.width && v->bm_h >= v->base.height &&
				(v->want_w > v->bm_w || v->want_h > v->bm_h)) {
			/* Already at the stream's own size; there is no more
			 * detail to be had. */
			return false;
		}
		return nsvideo_make_bitmap(v, v->want_w, v->want_h);
	}

	return false;
}


/**
 * Paint the decoder's current frame into the content's bitmap.
 */
static bool nsvideo_present(nsvideo_content *v)
{
	unsigned char *pixels;
	int stride;

	if (v->bitmap == NULL) {
		return false;
	}

	pixels = guit->bitmap->get_buffer(v->bitmap);
	if (pixels == NULL) {
		return false;
	}
	stride = guit->bitmap->get_rowstride(v->bitmap);

	if (nsk_media_render(v->media, pixels, stride,
			v->bm_w, v->bm_h,
			nsvideo_layout()) == false) {
		return false;
	}

	guit->bitmap->modified(v->bitmap);
	v->have_frame = true;

	return true;
}


static void nsvideo_repaint(nsvideo_content *v)
{
	union content_msg_data data;

	data.redraw.x = 0;
	data.redraw.y = 0;
	data.redraw.width = v->base.width;
	data.redraw.height = v->base.height;

	content_broadcast(&v->base, CONTENT_MSG_REDRAW, &data);
}


/**
 * Where playback has got to, in seconds.
 *
 * With sound, the card's own playback position is the clock: it consumes
 * samples at its rate whatever the host is doing, so any wall-clock estimate
 * drifts against it -- and drift against the audio is exactly what is heard.
 * Without sound, the wall clock since the epoch.
 */
static double nsvideo_clock(nsvideo_content *v)
{
	uint64_t now = 0;

	/* A stalled MediaSource holds the clock where the frames ran out. */
	if (v->playing == false || v->stalled) {
		return v->paused_at;
	}

	if (v->audio) {
		double a = nsk_media_audio_clock(v->media);

		if (a >= 0.0) {
			return a;
		}
	}

	nsu_getmonotonic_ms(&now);

	return (double) (now - v->epoch_ms) / 1000.0;
}


/**
 * Milliseconds until this video should decode again.
 *
 * The natural answer is the frame interval. The floor is what keeps the
 * browser usable: a frame that costs 40 ms to decode is allowed to run every
 * 40 * NSVIDEO_CPU_SHARE ms, and that budget is divided between however many
 * videos are playing. When the floor wins, playback is in slow motion -- see
 * nsvideo_tick(), which re-anchors the clock so slow motion is what actually
 * happens rather than the alternative, which is decoding every frame of the
 * file and having time to show about one in fifteen.
 */
static int nsvideo_delay(nsvideo_content *v)
{
	unsigned int share = nsvideo_playing > 0 ? nsvideo_playing : 1;
	int natural = (int) ((v->step > 0.0 ? v->step : NSVIDEO_DEFAULT_STEP) *
			1000.0);
	int budget = (int) (v->cost_ms * NSVIDEO_CPU_SHARE * share);

	if (natural < 10) {
		natural = 10;
	}

	/* With sound the tick is also the refill, so it cannot sleep for
	 * longer than the device's buffer lasts -- the picture gives way to
	 * the sound here, because a gap in the sound is far more noticeable
	 * than a repeated frame. */
	if (v->audio) {
		return natural > 40 ? 40 : natural;
	}

	/* Sound-only with no device: nothing to refill and nothing to draw,
	 * just a clock to follow so that currentTime and `ended` happen. */
	if (v->audio_only) {
		return NSAUDIO_SILENT_TICK_MS;
	}

	return budget > natural ? (budget > 1000 ? 1000 : budget) : natural;
}


/* ---- Media Source Extensions ------------------------------------------- *
 *
 * A <video> whose src is a MediaSource's object URL plays frames the page
 * appends while it plays. Two things differ from a file. Readiness goes up
 * and down with what is buffered around the playhead, so the readyState
 * events are worked out again whenever the store changes rather than fired
 * once. And running out of frames is a stall -- the clock stops, `waiting`
 * goes out, and playback carries on by itself once a second is in hand --
 * not the end, which only endOfStream() brings.
 */

/** Buffered past the playhead before a stall ends. */
#define NSVIDEO_MSE_RESUME 1.0

/** How often a stalled video looks again. */
#define NSVIDEO_MSE_STALL_MS 100

static void nsvideo_mse_update(nsvideo_content *v);

static void nsvideo_mse_update_cb(void *p)
{
	nsvideo_content *v = p;

	v->mse_update_pending = false;
	nsvideo_mse_update(v);
}

/** Work readiness out again, from a task: callers are inside a tick, a
 * binding or the page's appendBuffer(). */
static void nsvideo_mse_update_soon(nsvideo_content *v)
{
	if (v->mse == NULL || v->mse_update_pending) {
		return;
	}
	v->mse_update_pending = true;
	guit->misc->schedule(0, nsvideo_mse_update_cb, v);
}

/** HTMLMediaElement.readyState, from what is buffered at the playhead. */
/**
 * Has the element moved on to another MediaSource?
 *
 * The content of the old src lives on until its box lets go of it, and its
 * v->node is the same element. youtube.com (2026-09-14) plays the ad and the
 * video through one <video>: after the ad, removeAttribute('src') + load()
 * woke the ad's content, and when the next update ran the element's src
 * already named the video's MediaSource. The ad's content took the play()
 * mark meant for the new one, started from its own end (6.06 s), and sent
 * `waiting` to the element -- while the new content never played at all.
 *
 * Only a src naming another MediaSource counts: no src attribute (a
 * <source> child, or the gap between removeAttribute and the next src) is
 * not proof of anything.
 */
static bool nsvideo_mse_stale(nsvideo_content *v)
{
	dom_string *name, *src = NULL;
	bool stale = false;

	if (v->mse_stale) {
		return true;
	}
	if (v->node == NULL ||
	    dom_string_create((const uint8_t *) "src", 3, &name) != DOM_NO_ERR) {
		return false;
	}
	if (dom_element_get_attribute(v->node, name, &src) == DOM_NO_ERR &&
	    src != NULL) {
		size_t len = dom_string_byte_length(src);
		char *url = malloc(len + 1);

		if (url != NULL) {
			memcpy(url, dom_string_data(src), len);
			url[len] = '\0';
			stale = strncmp(url, "blob:", 5) == 0 &&
				nsvideo_mse_url_names(url, v->mse) == false;
			free(url);
		}
		dom_string_unref(src);
	}
	dom_string_unref(name);

	if (stale) {
		char lb[96];

		v->mse_stale = true;
		snprintf(lb, sizeof lb, "MEDIA mse stale content=%p node=%p "
			 "playing=%d\n", (void *) v, (void *) v->node,
			 (int) v->playing);
		nsk_log(lb);
		nsvideo_pause((struct content *) v);
	}
	return stale;
}

static int nsvideo_mse_ready_state(nsvideo_content *v)
{
	double pos, end;

	if (v->media == NULL || v->mse_meta == false) {
		return 0;               /* HAVE_NOTHING */
	}
	if (nsk_mse_state(v->mse, NULL, NULL) & NSK_MSE_STATE_EOS) {
		return 4;
	}
	pos = nsvideo_clock(v);
	end = nsk_media_buffered_until(v->media, pos);
	if (end < 0.0) {
		return 1;               /* HAVE_METADATA */
	}
	if (v->stalled == false && end - pos >= 2.0) {
		return 4;               /* HAVE_ENOUGH_DATA */
	}
	if (v->stalled == false && end - pos >= 0.2) {
		return 3;               /* HAVE_FUTURE_DATA */
	}
	return 2;                       /* HAVE_CURRENT_DATA */
}

/**
 * Fire \a type at the element.
 *
 * \return false if the handler took the decoder or the element away
 */
static bool nsvideo_mse_fire(nsvideo_content *v, dom_string *type)
{
	if (v->node == NULL) {
		return false;
	}
	fire_generic_dom_event(type, v->node, false, false);
	return v->media != NULL && v->node != NULL;
}

static void nsvideo_mse_update(nsvideo_content *v)
{
	struct content *c = (struct content *) v;
	int w = 0, h = 0, rs, prev;
	unsigned st;

	if (v->mse == NULL || v->media == NULL || nsvideo_mse_stale(v)) {
		return;
	}
	st = nsk_mse_state(v->mse, &w, &h);

	/* The picture's size, from the latest initialization segment. */
	if (w > 0 && h > 0 && (w != v->mse_w || h != v->mse_h)) {
		bool first = v->mse_w == 0;
		char lb[64];

		v->mse_w = w;
		v->mse_h = h;
		c->width = w;
		c->height = h;
		if (v->bitmap == NULL) {
			int bw = w, bh = h, edge = w > h ? w : h;

			if (edge > NSVIDEO_INITIAL_EDGE) {
				bw = w * NSVIDEO_INITIAL_EDGE / edge;
				bh = h * NSVIDEO_INITIAL_EDGE / edge;
			}
			nsvideo_make_bitmap(v, bw, bh);
		}
		snprintf(lb, sizeof lb, "MEDIA mse size %dx%d\n", w, h);
		nsk_log(lb);
		if (first == false &&
		    nsvideo_mse_fire(v, corestring_dom_resize) == false) {
			return;
		}
	}

	if (v->node == NULL) {
		return;
	}

	if ((st & NSK_MSE_STATE_INIT) && v->mse_meta == false) {
		v->mse_meta = true;
		nsk_log("MEDIA mse metadata\n");
		if (nsvideo_mse_fire(v, corestring_dom_durationchange) == false ||
		    nsvideo_mse_fire(v, corestring_dom_loadedmetadata) == false) {
			return;
		}
	}

	rs = nsvideo_mse_ready_state(v);
	prev = v->mse_rs;
	v->mse_rs = rs;

	if (rs >= 2 && v->mse_data == false) {
		v->mse_data = true;
		if (nsvideo_mse_fire(v, corestring_dom_loadeddata) == false) {
			return;
		}
	}
	if (rs >= 3 && prev < 3 &&
	    nsvideo_mse_fire(v, corestring_dom_canplay) == false) {
		return;
	}
	if (rs >= 4 && prev < 4 &&
	    nsvideo_mse_fire(v, corestring_dom_canplaythrough) == false) {
		return;
	}
	if (v->seeking && rs >= 2) {
		v->seeking = false;
		if (nsvideo_mse_fire(v, corestring_dom_timeupdate) == false ||
		    nsvideo_mse_fire(v, corestring_dom_seeked) == false) {
			return;
		}
	}

	/* play() before the content existed (HTMLMediaElement binding). */
	if (v->mse_meta) {
		void *pending = NULL;

		if (dom_node_get_user_data(v->node,
				corestring_dom___ns_key_media_play_pending,
				&pending) == DOM_NO_ERR && pending != NULL) {
			void *old = NULL;

			dom_node_set_user_data(v->node,
				corestring_dom___ns_key_media_play_pending,
				NULL, NULL, &old);
			nsk_log("MEDIA deferred play() honoured (mse)\n");
			nsvideo_play(c);
		}
	}
}

/**
 * The MediaSource part of a tick: stall when the frames run out, resume
 * when there are enough again.
 *
 * \return false if the tick is over (it has rescheduled itself)
 */
static bool nsvideo_mse_tick(nsvideo_content *v)
{
	bool eos = (nsk_mse_state(v->mse, NULL, NULL) &
		    NSK_MSE_STATE_EOS) != 0;
	double pos = nsvideo_clock(v);
	double end = nsk_media_buffered_until(v->media, pos);
	char lb[112];

	/* Paused by the check: no tick is scheduled any more. */
	if (nsvideo_mse_stale(v)) {
		return false;
	}

	/* play() came before the audio SourceBuffer had its first segment:
	 * the track exists now, so the sound joins at the playhead. Once --
	 * a machine without a sound device must not rewind the audio
	 * decoder every tick. */
	if (v->audio_wanted && v->stalled == false && v->audio == false &&
	    nsk_media_has_audio(v->media)) {
		v->audio_wanted = false;
		nsk_media_audio_seek(v->media, pos);
		v->audio = nsk_media_audio_start(v->media, pos);
	}

	if (v->stalled == false) {
		if (eos == false && (end < 0.0 || pos >= end - 0.05)) {
			v->stalled = true;
			v->paused_at = (end >= 0.0 && end < pos) ? end : pos;
			if (v->audio) {
				nsk_media_audio_stop(v->media);
				v->audio = false;
				nsk_media_audio_seek(v->media, v->paused_at);
			}
			snprintf(lb, sizeof lb, "MEDIA mse stall at=%dms "
				 "buffered_to=%dms\n",
				 (int) (v->paused_at * 1000.0),
				 (int) (end * 1000.0));
			nsk_log(lb);
			if (v->node != NULL) {
				fire_generic_dom_event(corestring_dom_waiting,
						       v->node, false, false);
				if (v->playing == false || v->media == NULL) {
					return false;
				}
			}
			nsvideo_mse_update_soon(v);
		}
	} else if (eos || (end >= 0.0 &&
			   end - v->paused_at >= NSVIDEO_MSE_RESUME)) {
		uint64_t now = 0;

		nsu_getmonotonic_ms(&now);
		v->stalled = false;
		v->epoch_ms = now - (uint64_t) (v->paused_at * 1000.0);
		v->audio = nsk_media_audio_start(v->media, v->paused_at);
		/* `playing` goes out from the tick, as after play(). */
		v->playing_pending = true;
		snprintf(lb, sizeof lb, "MEDIA mse resume at=%dms "
			 "buffered_to=%dms audio=%d\n",
			 (int) (v->paused_at * 1000.0), (int) (end * 1000.0),
			 (int) v->audio);
		nsk_log(lb);
		nsvideo_mse_update_soon(v);
	}

	if (v->stalled) {
		/* The frame at the playhead, which after a seek is the one the
		 * page is waiting to see. This also fills the sound FIFO. */
		if (nsk_media_advance(v->media, v->paused_at) &&
		    nsvideo_present(v)) {
			nsvideo_repaint(v);
		}
		guit->misc->schedule(NSVIDEO_MSE_STALL_MS, nsvideo_tick, v);
		return false;
	}
	return true;
}

/**
 * The convert for a MediaSource: there are no bytes, and nothing about the
 * media is known yet. The content is ready at once -- the element needs it
 * to exist before the page will append anything -- and says more as the
 * initialization segments arrive (nsvideo_mse_update()).
 */
static bool nsvideo_convert_mse(struct content *c, nsvideo_content *v,
		struct content *replaced)
{
	bool resume = false;
	char lb[96];

	v->media = nsk_media_open_mse(v->mse);
	if (v->media == NULL) {
		nsvideo_mse_detach(c);
		v->mse = NULL;
		content_broadcast_error(c, NSERROR_UNKNOWN, NULL);
		return false;
	}

	/* The CSS default for a replaced element, until a moov says. */
	c->width = 300;
	c->height = 150;

	/* The element's box was rebuilt and fetched its src again while the
	 * old content was playing: carry on from where that one was, or the
	 * page's video jumps back to the start under its player. */
	if (replaced != NULL && nsvideo_is_mse(replaced)) {
		double at = nsvideo_get_position(replaced);

		resume = nsvideo_is_playing(replaced);
		if (resume) {
			nsvideo_pause(replaced);
		}
		nsk_media_seek(v->media, at);
		v->paused_at = at;
		snprintf(lb, sizeof lb, "MEDIA mse takes over at=%dms "
			 "playing=%d\n", (int) (at * 1000.0), (int) resume);
		nsk_log(lb);
	}

	nsk_log("MEDIA ready mse\n");

	content_set_ready(c);
	content_set_done(c);
	content_set_status(c, "");

	if (resume) {
		nsvideo_play(c);
	}
	nsvideo_mse_update_soon(v);
	return true;
}

/**
 * Scheduler callback: catch the decoder up to the clock and repaint.
 */
static void nsvideo_tick(void *p)
{
	nsvideo_content *v = p;
	double clock;
	uint64_t t0 = 0, t1 = 0;
	unsigned int cost;
	bool slip;
	int delay;

	if (v->playing == false || v->media == NULL) {
		return;
	}
	nsvideo_refeed(v);

	nsu_getmonotonic_ms(&t0);

	/* Off screen: no decoding at all, just an occasional repaint request
	 * so that scrolling the box back into view is noticed. The clock is
	 * re-anchored below, so the picture resumes where it stopped rather
	 * than jumping forward by however long it was away.
	 *
	 * Not for sound alone: an <audio> element usually has no box at all
	 * (no `controls`, or built by script and never inserted), and music
	 * that stops when its player scrolls off is broken music.
	 *
	 * Nor for a <video> that is playing sound: the sound FIFO is filled by
	 * the demux in nsk_media_advance(), so suspending the picture starves
	 * the device too. YouTube Music plays through a muxed mp4 in a
	 * <video> that its own player covers, and was silent. */
	/* Nor for a MediaSource stalled for data: it decodes nothing while it
	 * waits, and no frame means no repaint to prove it is on screen, so it
	 * would flip between hidden and visible every two seconds. */
	if (v->audio_only == false && v->audio == false &&
	    v->stalled == false &&
	    t0 - v->seen_ms > NSVIDEO_HIDDEN_MS) {
		if (v->hidden == false) {
			v->hidden = true;
			nsvideo_count(v, false);
			nsk_log("MEDIA hidden: decode suspended\n");
		}
		v->epoch_ms = t0 - (uint64_t)
				(nsk_media_position(v->media) * 1000.0);
		nsvideo_repaint(v);
		guit->misc->schedule(NSVIDEO_PROBE_MS, nsvideo_tick, v);
		return;
	}
	if (v->hidden) {
		v->hidden = false;
		nsk_log("MEDIA visible again: decode resumed\n");
	}
	nsvideo_count(v, true);

	if (v->mse != NULL && nsvideo_mse_tick(v) == false) {
		return;
	}

	/* Sound first: the device is the clock the picture is about to be
	 * paced against, and it must not be allowed to run dry while frames
	 * are being decoded. */
	if (v->audio) {
		nsk_media_audio_feed(v->media);
	}

	if (nsvideo_resize(v)) {
		/* The buffer that held the picture has just been replaced, so
		 * repaint the frame the decoder still holds into the new one --
		 * a tick that decodes nothing must not leave an empty bitmap
		 * for the next redraw. */
		nsvideo_present(v);
	}

	v->ticks++;
	clock = nsvideo_clock(v);

	{
		double step = v->step > 0.0 ? v->step : NSVIDEO_DEFAULT_STEP;

		/* Falling behind by more than a couple of frames means the
		 * machine cannot decode this stream at speed. Chasing the wall
		 * clock then decodes every frame of the file -- H.264 has no
		 * other way to reach a later one -- and leaves time to PAINT
		 * about one in fifteen, which is why three CNN loops read as a
		 * still picture and a pinned CPU.
		 *
		 * So: decode exactly one frame and move the clock to it. The
		 * video plays slowly, in every frame, and the browser gets its
		 * thread back between frames. */
		slip = (v->audio == false && v->audio_only == false &&
				clock - nsk_media_position(v->media) >
					2.0 * step);
		if (slip) {
			clock = nsk_media_position(v->media) + 0.001;
		}
	}

	if (nsk_media_advance(v->media, clock)) {
		double pos = nsk_media_position(v->media);

		v->frames++;
		if (pos > v->last_pos && pos - v->last_pos < 1.0) {
			v->step = pos - v->last_pos;
		}
		v->last_pos = pos;

		if (nsvideo_present(v)) {
			nsvideo_repaint(v);
		}

		if (slip) {
			uint64_t now = 0;

			nsu_getmonotonic_ms(&now);
			if ((double) (now - v->epoch_ms) / 1000.0 > pos) {
				v->slow_ms += (unsigned int)
					((double) (now - v->epoch_ms) -
					 pos * 1000.0);
				v->epoch_ms = now - (uint64_t) (pos * 1000.0);
			}
		}
	}

	nsu_getmonotonic_ms(&t1);
	cost = (unsigned int) (t1 - t0);
	/* Smoothed, and never below 1: a cost of zero would ask for a floor of
	 * zero and the clock here only steps in 10 ms anyway. */
	v->cost_ms = v->cost_ms == 0 ? (cost | 1) :
			(v->cost_ms * 3 + cost + 3) / 4;

	/* `playing`: playback has actually begun. `play` alone says only
	 * that play() was called, and a state machine built on the spec
	 * waits for this one before it leaves "buffering". Bandcamp's
	 * HTML5Player (daily.bandcamp.com) is exactly that: without it the
	 * player stayed BUFFERING for ever and the button showed the
	 * loading dots instead of pause while the track played. */
	if (v->playing_pending && v->node != NULL) {
		v->playing_pending = false;
		fire_generic_dom_event(corestring_dom_playing, v->node,
				       false, false);
		if (v->playing == false || v->media == NULL) {
			return;
		}
	}

	/* `timeupdate`, and the control bar's progress with it. This is what
	 * a page's own player reads currentTime on, and without it a custom
	 * progress bar never moves. */
	if (t1 - v->tu_ms >= NSVIDEO_TIMEUPDATE_MS) {
		v->tu_ms = t1;
		if (v->audio_only) {
			nsvideo_repaint(v);
		}
		/* canplaythrough and friends follow the playhead too. */
		nsvideo_mse_update_soon(v);
		if (v->node != NULL) {
			fire_generic_dom_event(corestring_dom_timeupdate,
					       v->node, false, false);
			/* The handler may have paused or torn us down. */
			if (v->playing == false || v->media == NULL) {
				return;
			}
		}
	}

	if (nsk_media_ended(v->media)) {
		char lb[128];
		double media = nsk_media_duration(v->media);

		snprintf(lb, sizeof lb,
			 "MEDIA end frames=%u ticks=%u clock=%d.%02ds "
			 "media=%d.%02ds audio=%d cost=%ums slow=%ums "
			 "bm=%dx%d\n",
			 v->frames, v->ticks,
			 (int) clock, (int) ((clock - (int) clock) * 100),
			 (int) media, (int) ((media - (int) media) * 100),
			 (int) v->audio, v->cost_ms, v->slow_ms,
			 v->bm_w, v->bm_h);
		nsk_log(lb);

		nsvideo_count(v, false);
		v->playing = false;
		v->paused_at = nsk_media_duration(v->media);
		if (v->audio) {
			nsk_media_audio_stop(v->media);
			v->audio = false;
		}
		if (v->audio_only) {
			/* The bar shows the play glyph again. */
			nsvideo_repaint(v);
		}

		if (v->node != NULL) {
			fire_generic_dom_event(corestring_dom_ended, v->node,
					       false, false);
		}

		if (v->loop) {
			/* `loop`: straight back to the start. The seek also
			 * restarts the sound buffer, so this is not a special
			 * case for audio. */
			nsvideo_set_position((struct content *) v, 0.0);
			nsvideo_play((struct content *) v);
		}
		return;
	}

	/* Next wake-up: the frame interval, or the share of the machine this
	 * video is allowed, whichever is longer. */
	delay = nsvideo_delay(v);

	guit->misc->schedule(delay, nsvideo_tick, v);
}


/* ---- playback control (called from the HTMLMediaElement binding) ------- */

static const content_handler nsvideo_content_handler;

/* exported function documented in image/video.h */
bool nsvideo_is_video(struct content *c)
{
	return c != NULL && c->handler == &nsvideo_content_handler;
}


void nsvideo_play(struct content *c)
{
	nsvideo_content *v = (nsvideo_content *) c;
	uint64_t now = 0;

	if (nsvideo_is_video(c) == false || v->media == NULL || v->playing) {
		return;
	}
	nsvideo_refeed(v);

	if (nsk_media_ended(v->media)) {
		nsk_media_seek(v->media, 0.0);
		v->paused_at = 0.0;
	}

	nsu_getmonotonic_ms(&now);
	v->epoch_ms = now - (uint64_t) (v->paused_at * 1000.0);
	v->playing = true;
	v->last_pos = v->paused_at;
	v->hidden = false;
	v->tu_ms = now;
	/* Start the visibility clock here rather than at zero: a video whose box
	 * is below the fold is never painted at all, and "never painted" has to
	 * mean hidden, not "no evidence yet, decode at full speed forever". */
	v->seen_ms = now;
	nsvideo_count(v, true);

	if (v->paused_at == 0.0) {
		/* A fresh run: the end-of-play line reports this run alone,
		 * not every loop iteration since the page loaded. */
		v->frames = 0;
		v->ticks = 0;
		v->slow_ms = 0;
	}

	/* Silence is not a failure: no track, no sound service, or a machine
	 * with no audio hardware all end up here and play the picture. */
	v->stalled = false;
	v->audio = nsk_media_audio_start(v->media, v->paused_at);
	/* A MediaSource whose audio track has not had a segment yet gets its
	 * sound from the tick once it has (nsvideo_mse_tick). */
	v->audio_wanted = v->mse != NULL && v->audio == false &&
			  nsk_media_has_audio(v->media) == false;
	v->playing_pending = true;

	{
		char lb[96];

		snprintf(lb, sizeof lb, "MEDIA play at=%d.%02ds audio=%d "
			 "node=%p\n", (int) v->paused_at,
			 (int) ((v->paused_at - (int) v->paused_at) * 100),
			 (int) v->audio, (void *) v->node);
		nsk_log(lb);
	}

	guit->misc->schedule(0, nsvideo_tick, v);
}


void nsvideo_pause(struct content *c)
{
	nsvideo_content *v = (nsvideo_content *) c;

	if (nsvideo_is_video(c) == false || v->playing == false) {
		return;
	}

	nsvideo_refeed(v);
	v->paused_at = nsvideo_clock(v);
	v->playing = false;
	v->stalled = false;
	nsvideo_count(v, false);

	{
		char lb[64];

		snprintf(lb, sizeof lb, "MEDIA pause at=%d.%02ds audio=%d\n",
			 (int) v->paused_at,
			 (int) ((v->paused_at - (int) v->paused_at) * 100),
			 (int) v->audio);
		nsk_log(lb);
	}

	guit->misc->schedule(-1, nsvideo_tick, v);

	if (v->audio) {
		nsk_media_audio_stop(v->media);
		v->audio = false;

		/* The stop threw away everything queued past the clock --
		 * up to a third of a second in the device's ring, plus the
		 * FIFO -- so the decoder is now ahead of where playback
		 * stopped. Put it back, or resuming plays sound from ahead
		 * of the picture. Only with audio: without it nothing was
		 * queued and the decoder sits exactly at the clock.
		 *
		 * A MediaSource player puts back the sound alone: its picture
		 * is where it was, and a full seek would decode the GOP
		 * again from its key frame. */
		if (nsk_media_audio_seek(v->media, v->paused_at) == false &&
		    nsk_media_seek(v->media, v->paused_at)) {
			nsk_media_advance(v->media, v->paused_at);
		}
	}
}


/**
 * Tell the element its decoder is ready.
 *
 * A media element announces its readiness with a run of events, and pages
 * wait on them: HAVE_ENOUGH_DATA is reported by `readyState`, but a script
 * that asks before the fetch has landed reads HAVE_NOTHING and then waits
 * for `canplaythrough` instead. Firing none of them left those pages waiting
 * for ever -- and a page that puts a deadline on the wait concludes the
 * video is broken and tears its own player down.
 *
 * www.apple.com is exactly that. Its InlineMedia component calls `load()`,
 * arms `setTimeout(destroy, 4000)`, and plays either straight away
 * (readyState 4) or from a `canplaythrough` listener. The webm needed a
 * second to arrive, so the listener was the branch taken, nothing fired,
 * and four seconds later destroy() removed the whole `.inline-media-wrapper`
 * and dropped the `enhanced` class -- taking the "College, sorted." hero
 * with it and leaving the tile blank.
 *
 * Deferred to a 0ms task rather than fired from the convert: readiness
 * arrives inside the fetch callback, and a page's handler is free to touch
 * the DOM (Apple's calls play(), which is re-entry into this content).
 */
static void nsvideo_ready_events_cb(void *p)
{
	nsvideo_content *v = p;

	if (v->node == NULL || v->media == NULL) {
		return;
	}

	fire_generic_dom_event(corestring_dom_loadstart, v->node,
			       false, false);
	fire_generic_dom_event(corestring_dom_durationchange, v->node,
			       false, false);
	fire_generic_dom_event(corestring_dom_loadedmetadata, v->node,
			       false, false);
	fire_generic_dom_event(corestring_dom_loadeddata, v->node,
			       false, false);
	fire_generic_dom_event(corestring_dom_canplay, v->node,
			       false, false);
	fire_generic_dom_event(corestring_dom_canplaythrough, v->node,
			       false, false);

	/* play() was called while the resource was still on its way (the
	 * HTMLMediaElement binding leaves this mark rather than failing):
	 * honour it now that there is something to play. The handlers above
	 * may have started playback themselves, which nsvideo_play() treats
	 * as nothing to do. */
	if (v->node != NULL && v->media != NULL) {
		void *pending = NULL;

		if (dom_node_get_user_data(v->node,
				corestring_dom___ns_key_media_play_pending,
				&pending) == DOM_NO_ERR && pending != NULL) {
			void *old = NULL;

			dom_node_set_user_data(v->node,
				corestring_dom___ns_key_media_play_pending,
				NULL, NULL, &old);
			nsk_log("MEDIA deferred play() honoured\n");
			nsvideo_play((struct content *) v);
		}
	}
}


/**
 * Queue the readiness events, once, as soon as there is both a decoder and
 * an element to deliver them to.
 *
 * Which of the two arrives last depends on the page: the element is attached
 * when the box for it is built (html_object_video_attrs()), and the decoder
 * when the fetch converts. So both paths call this.
 */
static void nsvideo_ready_events(nsvideo_content *v)
{
	/* A MediaSource's readiness is not a one-off run. */
	if (v->mse != NULL) {
		nsvideo_mse_update_soon(v);
		return;
	}

	if (v->ready_fired || v->media == NULL || v->node == NULL) {
		return;
	}

	v->ready_fired = true;
	nsk_log("MEDIA readiness events queued\n");
	guit->misc->schedule(0, nsvideo_ready_events_cb, v);
}


/* exported function documented in image/video.h */
void nsvideo_notify_ready(struct content *c)
{
	nsvideo_content *v = (nsvideo_content *) c;

	if (nsvideo_is_video(c) == false) {
		return;
	}

	v->ready_fired = false;
	nsvideo_ready_events(v);
}


bool nsvideo_is_playing(struct content *c)
{
	nsvideo_content *v = (nsvideo_content *) c;

	return nsvideo_is_video(c) && v->playing;
}


/* exported function documented in image/video.h */
bool nsvideo_has_ended(struct content *c)
{
	nsvideo_content *v = (nsvideo_content *) c;

	return nsvideo_is_video(c) && nsk_media_ended(v->media);
}


/* exported function documented in image/video.h */
void nsvideo_set_node(struct content *c, struct dom_node *node)
{
	nsvideo_content *v = (nsvideo_content *) c;

	if (nsvideo_is_video(c) == false || v->node == node) {
		return;
	}

	if (v->node != NULL) {
		dom_node_unref(v->node);
	}

	v->node = node;

	if (node != NULL) {
		dom_node_ref(node);
	}

	nsvideo_ready_events(v);
}


/* exported function documented in image/video.h */
void nsvideo_set_loop(struct content *c, bool loop)
{
	nsvideo_content *v = (nsvideo_content *) c;

	if (nsvideo_is_video(c)) {
		v->loop = loop;
	}
}


/* exported function documented in image/video.h */
void nsvideo_toggle(struct content *c)
{
	nsvideo_content *v = (nsvideo_content *) c;

	if (nsvideo_is_video(c) == false) {
		return;
	}

	if (v->playing) {
		nsvideo_pause(c);
	} else {
		nsvideo_play(c);
	}
}


/* exported function documented in image/video.h */
int nsvideo_get_width(struct content *c)
{
	nsvideo_content *v = (nsvideo_content *) c;

	/* videoWidth of sound is 0, whatever size the control bar lays out
	 * at. */
	return nsvideo_is_video(c) && v->audio_only == false ? c->width : 0;
}


/* exported function documented in image/video.h */
int nsvideo_get_height(struct content *c)
{
	nsvideo_content *v = (nsvideo_content *) c;

	return nsvideo_is_video(c) && v->audio_only == false ? c->height : 0;
}



/* exported function documented in image/video.h */
bool nsvideo_has_decoder(struct content *c)
{
	nsvideo_content *v = (nsvideo_content *) c;

	return nsvideo_is_video(c) && v->media != NULL;
}


/* exported function documented in image/video.h */
bool nsvideo_is_mse(struct content *c)
{
	return nsvideo_is_video(c) && ((nsvideo_content *) c)->mse != NULL;
}


/* exported function documented in image/video.h */
unsigned nsvideo_ready_state(struct content *c)
{
	nsvideo_content *v = (nsvideo_content *) c;

	if (nsvideo_is_video(c) == false) {
		return 0;
	}
	if (v->mse != NULL) {
		return (unsigned) nsvideo_mse_ready_state(v);
	}
	/* A file is decoded from memory whole (or, for sound, a second
	 * ahead of the bytes): all or nothing. */
	return 4;
}


/* exported function documented in image/video.h */
bool nsvideo_is_seeking(struct content *c)
{
	return nsvideo_is_video(c) && ((nsvideo_content *) c)->seeking;
}


/* exported function documented in image/video.h */
void nsvideo_mse_notify(struct content *c)
{
	if (nsvideo_is_video(c)) {
		nsvideo_mse_update_soon((nsvideo_content *) c);
	}
}


/* exported function documented in image/video.h */
bool nsvideo_is_loading(struct content *c)
{
	return nsvideo_is_video(c) && c->status != CONTENT_STATUS_DONE;
}


/* exported function documented in image/video.h */
double nsvideo_get_buffered(struct content *c)
{
	nsvideo_content *v = (nsvideo_content *) c;
	double dur;
	size_t have;

	if (nsvideo_has_decoder(c) == false) {
		return 0.0;
	}
	dur = nsk_media_duration(v->media);

	if (v->progressive && c->status != CONTENT_STATUS_DONE &&
			v->total > 0) {
		/* Bytes in over bytes promised, as a share of the duration:
		 * exact for CBR, near enough for anything else. */
		content__get_source_data(c, &have);
		if (have < v->total) {
			return dur * (double) have / (double) v->total;
		}
	}

	return dur;
}


/* ---- the control bar ---------------------------------------------------
 *
 * What an <audio controls> box shows: a play/pause glyph at the left, a
 * progress track, and "m:ss / m:ss" at the right when the box is wide enough
 * to carry it. Colours are the image placeholder's (image.c), 0xBBGGRR.
 */

static const plot_style_t nsaudio_style_bg = {
	.fill_type = PLOT_OP_TYPE_SOLID,
	.fill_colour = 0xf5f3f1,
};

static const plot_style_t nsaudio_style_track = {
	.fill_type = PLOT_OP_TYPE_SOLID,
	.fill_colour = 0xd8d2cc,
};

static const plot_style_t nsaudio_style_ink = {
	.fill_type = PLOT_OP_TYPE_SOLID,
	.fill_colour = 0x8a8078,
};

static const plot_font_style_t nsaudio_fstyle = {
	.family = PLOT_FONT_FAMILY_SANS_SERIF,
	.size = 11 * PLOT_STYLE_SCALE,
	.weight = 400,
	.flags = FONTF_NONE,
	.background = 0xf5f3f1,
	.foreground = 0x8a8078,
};

/** Left edge of the track: past the glyph. */
#define NSAUDIO_GLYPH_W 30
/** Room kept for the time text at the right, when there is room. */
#define NSAUDIO_TIME_W 84
/** Narrower than this and the time text is dropped. */
#define NSAUDIO_TIME_MIN_W 200
/** The download button at the right of a page's own bar. */
#define NSAUDIO_DL_W 30

/** Width of the download button in a bar of  width pixels, or 0. */
static int nsaudio_dl_w(const nsvideo_content *v, int width)
{
	return (v->toplevel && width >= NSAUDIO_TIME_MIN_W + NSAUDIO_DL_W) ?
		NSAUDIO_DL_W : 0;
}

/**
 * Where the track sits inside a bar of \a width pixels.
 */
static void nsaudio_track(int width, int *x0, int *x1)
{
	*x0 = NSAUDIO_GLYPH_W;
	*x1 = width - (width >= NSAUDIO_TIME_MIN_W ? NSAUDIO_TIME_W : 8);
	if (*x1 < *x0 + 8) {
		*x1 = *x0 + 8;
	}
}

static void nsaudio_fmt_time(char *out, size_t n, double secs)
{
	int s;

	if (!(secs >= 0.0)) {
		secs = 0.0;
	}
	s = (int) secs;
	if (s >= 3600) {
		snprintf(out, n, "%d:%02d:%02d", s / 3600, (s / 60) % 60,
			 s % 60);
	} else {
		snprintf(out, n, "%d:%02d", s / 60, s % 60);
	}
}

/**
 * Paint the bar into the box's padding box.
 */
static bool nsaudio_draw_bar(nsvideo_content *v, int x, int y, int width,
		int height, const struct redraw_context *ctx)
{
	struct rect r = { .x0 = x, .y0 = y, .x1 = x + width, .y1 = y + height };
	int cy = y + height / 2;
	int tx0, tx1;
	int dl = nsaudio_dl_w(v, width);
	double dur = nsk_media_duration(v->media);
	double pos = nsvideo_clock(v);

	if (ctx->plot->rectangle(ctx, &nsaudio_style_bg, &r) != NSERROR_OK) {
		return false;
	}

	if (width < 24 || height < 8) {
		return true;
	}

	/* Download: an arrow down onto a line, in the last NSAUDIO_DL_W. The
	 * rest of the bar is laid out as if it ended before it. */
	if (dl > 0 && height >= 24) {
		int ix = x + width - dl / 2 - 4;
		struct rect shaft = { .x0 = ix - 2, .y0 = cy - 9, .x1 = ix + 2,
				      .y1 = cy + 1 };
		struct rect base = { .x0 = ix - 7, .y0 = cy + 8, .x1 = ix + 8,
				     .y1 = cy + 10 };
		int head[6] = { ix - 7, cy + 1, ix + 7, cy + 1, ix, cy + 7 };

		if (ctx->plot->rectangle(ctx, &nsaudio_style_ink, &shaft) !=
				NSERROR_OK ||
		    ctx->plot->polygon(ctx, &nsaudio_style_ink, head, 3) !=
				NSERROR_OK ||
		    ctx->plot->rectangle(ctx, &nsaudio_style_ink, &base) !=
				NSERROR_OK) {
			return false;
		}
		width -= dl;
	}

	/* Glyph: a triangle to play, two bars while playing. */
	if (v->playing) {
		struct rect b1 = { .x0 = x + 10, .y0 = cy - 6, .x1 = x + 14,
				   .y1 = cy + 6 };
		struct rect b2 = { .x0 = x + 17, .y0 = cy - 6, .x1 = x + 21,
				   .y1 = cy + 6 };

		if (ctx->plot->rectangle(ctx, &nsaudio_style_ink, &b1) !=
				NSERROR_OK ||
		    ctx->plot->rectangle(ctx, &nsaudio_style_ink, &b2) !=
				NSERROR_OK) {
			return false;
		}
	} else {
		int tri[6] = { x + 11, cy - 7, x + 11, cy + 7, x + 22, cy };

		if (ctx->plot->polygon(ctx, &nsaudio_style_ink, tri, 3) !=
				NSERROR_OK) {
			return false;
		}
	}

	/* The track, and how much of it has been played. */
	nsaudio_track(width, &tx0, &tx1);
	if (tx1 > tx0) {
		struct rect t = { .x0 = x + tx0, .y0 = cy - 2, .x1 = x + tx1,
				  .y1 = cy + 2 };
		struct rect f = t;

		if (ctx->plot->rectangle(ctx, &nsaudio_style_track, &t) !=
				NSERROR_OK) {
			return false;
		}

		if (dur > 0.0) {
			double frac = pos / dur;

			if (frac < 0.0) {
				frac = 0.0;
			} else if (frac > 1.0) {
				frac = 1.0;
			}
			f.x1 = t.x0 + (int) ((t.x1 - t.x0) * frac);
			if (f.x1 > f.x0 &&
			    ctx->plot->rectangle(ctx, &nsaudio_style_ink, &f) !=
					NSERROR_OK) {
				return false;
			}
		}
	}

	/* "1:23 / 4:56", right-aligned. Built by hand into a buffer the
	 * content owns rather than snprintf'd onto the stack: the first guest
	 * run drew "0:02H???" -- the right bytes for the position and junk
	 * where " / 0:06" should have been -- and the log below is there to
	 * say which of the two was at fault. */
	if (width >= NSAUDIO_TIME_MIN_W && height >= 14) {
		char a[16], b[16];
		char *lbl = v->timelbl;
		size_t la, lb, n;
		int lw = 0;

		nsaudio_fmt_time(a, sizeof a, pos);
		nsaudio_fmt_time(b, sizeof b, dur);
		la = strlen(a);
		lb = strlen(b);
		if (la > 15) la = 15;
		if (lb > 15) lb = 15;
		memcpy(lbl, a, la);
		n = la;
		memcpy(lbl + n, " / ", 3);
		n += 3;
		memcpy(lbl + n, b, lb);
		n += lb;
		lbl[n] = '\0';

		if (v->lbl_logged < 3) {
			char lb2[160];
			size_t i;
			int o;

			v->lbl_logged++;
			o = snprintf(lb2, sizeof lb2,
				     "MEDIA bar label n=%u [%s] hex=",
				     (unsigned) n, lbl);
			for (i = 0; i < n && o < (int) sizeof lb2 - 4; i++) {
				o += snprintf(lb2 + o, sizeof lb2 - o, "%02x",
					      (unsigned char) lbl[i]);
			}
			snprintf(lb2 + o, sizeof lb2 - o, "\n");
			nsk_log(lb2);
		}

		if (guit->layout->width(&nsaudio_fstyle, lbl, n,
				&lw) == NSERROR_OK &&
		    ctx->plot->text(ctx, &nsaudio_fstyle, x + width - 8 - lw,
				cy + 4, lbl, n) != NSERROR_OK) {
			return false;
		}
	}

	return true;
}


/* exported function documented in image/video.h */
void nsvideo_click(struct content *c, int rx, int width)
{
	nsvideo_content *v = (nsvideo_content *) c;
	int tx0, tx1;

	if (nsvideo_is_video(c) == false || v->media == NULL) {
		return;
	}

	if (v->audio_only == false) {
		nsvideo_toggle(c);
		return;
	}

	nsaudio_track(width, &tx0, &tx1);
	if (rx >= tx0 - 2 && rx <= tx1 + 2 && tx1 > tx0) {
		double dur = nsk_media_duration(v->media);
		double frac = (double) (rx - tx0) / (double) (tx1 - tx0);

		if (frac < 0.0) {
			frac = 0.0;
		} else if (frac > 1.0) {
			frac = 1.0;
		}
		if (dur > 0.0) {
			bool was = v->playing;

			/* A seek while playing goes through pause and play
			 * so the sound device is restarted at the new spot
			 * rather than left with samples from the old one. */
			if (was) {
				nsvideo_pause(c);
			}
			nsvideo_set_position(c, frac * dur);
			if (was) {
				nsvideo_play(c);
			}
			if (v->node != NULL) {
				fire_generic_dom_event(corestring_dom_seeked,
						       v->node, false, false);
			}
		}
		return;
	}

	nsvideo_toggle(c);
	if (v->node != NULL) {
		fire_generic_dom_event(v->playing ? corestring_dom_play :
				       corestring_dom_pause, v->node,
				       false, false);
	}
}


double nsvideo_get_position(struct content *c)
{
	nsvideo_content *v = (nsvideo_content *) c;

	if (nsvideo_is_video(c) == false) {
		return 0.0;
	}

	return nsvideo_clock(v);
}


double nsvideo_get_duration(struct content *c)
{
	nsvideo_content *v = (nsvideo_content *) c;

	return nsvideo_is_video(c) ? nsk_media_duration(v->media) : 0.0;
}


void nsvideo_set_position(struct content *c, double secs)
{
	nsvideo_content *v = (nsvideo_content *) c;
	uint64_t now = 0;

	if (nsvideo_is_video(c) == false || v->media == NULL) {
		return;
	}
	nsvideo_refeed(v);

	{
		bool ok = nsk_media_seek(v->media, secs);
		char lb[80];

		snprintf(lb, sizeof lb, "MEDIA seek to=%d.%02ds ok=%d "
			 "playing=%d audio=%d\n", (int) secs,
			 (int) ((secs - (int) secs) * 100), (int) ok,
			 (int) v->playing, (int) v->audio);
		nsk_log(lb);
		if (ok == false) {
			return;
		}
	}

	v->paused_at = secs;
	nsu_getmonotonic_ms(&now);
	v->epoch_ms = now - (uint64_t) (secs * 1000.0);

	if (v->mse != NULL) {
		/* Over once the frames at the target are buffered, which for
		 * a MediaSource is usually after the page has appended them:
		 * `seeked` comes from nsvideo_mse_update(). */
		v->seeking = true;
		nsvideo_mse_update_soon(v);
	}

	/* Show where we landed even while paused. */
	if (nsk_media_advance(v->media, secs) && nsvideo_present(v)) {
		nsvideo_repaint(v);
	} else if (v->audio_only) {
		nsvideo_repaint(v);
	}
}


/* ---- content handler -------------------------------------------------- */

/* ---- sound before the fetch is done -------------------------------------
 *
 * A <video> is opened when its fetch completes: the first frame is decoded
 * at open and the picture is paced from there. Doing the same for sound
 * broke soundcloud.com (2026-09-11): its player calls play(), then watches
 * the element for a few seconds, and an element that reports HAVE_NOTHING,
 * paused and currentTime 0 for that long is a dead track to it -- so it
 * moved on to the next one, whose 5 MB mp3 was no quicker, and so on
 * through twelve tracks. Nothing played.
 *
 * So a resource the server calls audio/ * is handed to the demuxer once the
 * first 64 KB are in (four seconds of 128 kbps mp3, and an ID3 tag with a
 * cover picture usually fits too), the element is told it is ready, and the
 * rest of the bytes are fed in as they land. Only sound: a file that turns
 * out to carry a picture is refused by nsk_media_open_stream() and opened
 * the ordinary way at the end.
 *
 * The content goes READY there, with the fetch still running, and its users
 * are told CONTENT_MSG_READY: that is what attaches the element to the
 * decoder (html/object.c) and the point from which
 * html_object_media_for_node() answers with it. READY and not LOADING,
 * because a browser window navigated straight to the mp3 takes the message
 * as the page becoming current and reformats it -- content__reformat()
 * asserts READY or DONE, and LOADING froze the browser there (2026-10-16).
 * content_convert_inner() lets a READY content through for the same reason.
 */

/** Bytes before the first open, and between a failed open and the next. */
#define NSAUDIO_STREAM_MIN  (64 * 1024)
#define NSAUDIO_STREAM_STEP (64 * 1024)
/** Failed opens before giving up until the fetch is done. */
#define NSAUDIO_STREAM_TRIES 4

/** Least interval between `progress` events. */
#define NSAUDIO_PROGRESS_MS 500

static void nsvideo_progress_cb(void *p)
{
	nsvideo_content *v = p;

	v->prog_pending = false;
	if (v->node != NULL && v->media != NULL) {
		fire_generic_dom_event(corestring_dom_progress, v->node,
				       false, false);
	}
}

/** Queue a `progress` event for the element, at most every half second. */
static void nsvideo_progress(nsvideo_content *v)
{
	uint64_t now = 0;

	nsu_getmonotonic_ms(&now);
	if (v->prog_pending || now - v->prog_ms < NSAUDIO_PROGRESS_MS) {
		return;
	}
	v->prog_ms = now;
	v->prog_pending = true;
	guit->misc->schedule(0, nsvideo_progress_cb, v);
}

/** What the fetch promised: Content-Length, or 0 when it did not say. */
static size_t nsvideo_promised_size(struct content *c)
{
	const char *h = llcache_handle_get_header(c->llcache,
						  "Content-Length");

	if (h == NULL) {
		return 0;
	}
	return (size_t) strtoul(h, NULL, 10);
}

static bool nsvideo_process_data(struct content *c, const char *data,
		unsigned int size)
{
	nsvideo_content *v = (nsvideo_content *) c;
	const uint8_t *src;
	size_t len;
	char lb[128];

	(void) data;
	(void) size;

	if (v->progressive == false) {
		return true;
	}

	/* The whole of it so far, not this chunk: the demuxer reads from
	 * the start, and the buffer may have moved since it last looked. */
	src = content__get_source_data(c, &len);
	if (src == NULL || len == 0) {
		return true;
	}

	if (v->media != NULL) {
		nsk_media_feed(v->media, src, len, false);
		nsvideo_progress(v);
		return true;
	}

	if (len < NSAUDIO_STREAM_MIN || v->tries >= NSAUDIO_STREAM_TRIES ||
			len - v->tried_len < NSAUDIO_STREAM_STEP) {
		return true;
	}
	v->tried_len = len;
	v->tries++;
	if (v->total == 0) {
		v->total = nsvideo_promised_size(c);
	}

	v->media = nsk_media_open_stream(src, len, v->total);
	if (v->media == NULL) {
		/* Not enough yet, or not sound at all: the convert has the
		 * last word when the fetch is done. A few more tries, each
		 * on 64 KB more; not one per chunk for the whole of a file
		 * that is really a video, since each try probes from the
		 * start. */
		return true;
	}

	v->audio_only = true;
	c->width = NSAUDIO_BAR_W;
	c->height = NSAUDIO_BAR_H;

	/* The first second, so that play() starts at once. */
	nsk_media_advance(v->media, 0.0);

	snprintf(lb, sizeof lb, "MEDIA ready audio dur=%ds have=%uK of %uK\n",
		 (int) nsk_media_duration(v->media), (unsigned) (len >> 10),
		 (unsigned) (v->total >> 10));
	nsk_log(lb);

	/* Not content_set_ready(): that one is the convert's, and asserts
	 * the lock the convert holds. */
	c->status = CONTENT_STATUS_READY;
	content_set_status(c, "");
	content_broadcast(c, CONTENT_MSG_READY, NULL);
	nsvideo_ready_events(v);

	return true;
}


static nserror nsvideo_create(const content_handler *handler,
		lwc_string *imime_type, const struct http_parameter *params,
		llcache_handle *llcache,
		const char *fallback_charset, bool quirks,
		struct content **c)
{
	nsvideo_content *video;
	nserror error;

	video = calloc(1, sizeof(nsvideo_content));
	if (video == NULL) {
		return NSERROR_NOMEM;
	}

	error = content__init(&video->base, handler, imime_type, params,
			llcache, fallback_charset, quirks);
	if (error != NSERROR_OK) {
		free(video);
		return error;
	}

	/* Sound is opened before its fetch is done, a picture is not; and
	 * what the bytes are is not known until the demuxer has looked, so
	 * the server's word for it decides. */
	if (imime_type != NULL) {
		const char *t = lwc_string_data(imime_type);

		video->progressive = (t != NULL &&
				      strncasecmp(t, "audio/", 6) == 0);
	}

	*c = (struct content *) video;

	return NSERROR_OK;
}


static bool nsvideo_convert(struct content *c)
{
	nsvideo_content *v = (nsvideo_content *) c;
	const uint8_t *data;
	size_t size;
	char lb[96];

	/* A MediaSource's object URL (fetchers/blob.c): the body is empty and
	 * the frames come from the page. */
	if (v->mse == NULL) {
		nsurl *url = content_get_url(c);
		const char *s = url != NULL ? nsurl_access(url) : NULL;
		struct content *replaced = NULL;

		if (s != NULL && strncmp(s, "blob:", 5) == 0) {
			v->mse = nsvideo_mse_attach(s, c, &replaced);
		}
		if (v->mse != NULL) {
			return nsvideo_convert_mse(c, v, replaced);
		}
	}

	if (v->progressive && v->media != NULL) {
		/* Sound that has been playing since nsvideo_process_data()
		 * opened it: the last bytes, and the real end of the file
		 * for the decoder to run into. */
		data = (const uint8_t *) content__get_source_data(c, &size);
		nsk_media_feed(v->media, data, size, true);

		snprintf(lb, sizeof lb, "MEDIA complete len=%uK dur=%ds\n",
			 (unsigned) (size >> 10),
			 (int) nsk_media_duration(v->media));
		nsk_log(lb);

		/* READY went out from nsvideo_process_data(); not again.
		 * A browser window navigated straight to the mp3 took that
		 * one as the page becoming current, and a second would meet
		 * its `loading_content == c` assertion with nothing loading.
		 * So only the unlock content_set_ready() would do, and DONE
		 * the ordinary way. */
		c->locked = false;
		content_set_done(c);
		content_set_status(c, "");

		nsvideo_ready_events(v);
		return true;
	}

	/* Borrowed for the life of the content: the demuxer seeks back into
	 * this buffer for every packet (kolibri_media.h). */
	data = (const uint8_t *) content__get_source_data(c, &size);

	v->media = nsk_media_open(data, size);
	if (v->media == NULL) {
		content_broadcast_error(c, NSERROR_UNKNOWN, NULL);
		return false;
	}

	c->width = nsk_media_width(v->media);
	c->height = nsk_media_height(v->media);

	if (c->width <= 0 || c->height <= 0) {
		/* Sound only. The size is the control bar's, for the box an
		 * <audio controls> gets; there is no frame buffer. The first
		 * second is decoded now so that play() starts at once. */
		v->audio_only = true;
		c->width = NSAUDIO_BAR_W;
		c->height = NSAUDIO_BAR_H;

		nsk_media_advance(v->media, 0.0);

		snprintf(lb, sizeof lb, "MEDIA ready audio dur=%ds\n",
			 (int) nsk_media_duration(v->media));
		nsk_log(lb);

		content_set_ready(c);
		content_set_done(c);
		content_set_status(c, "");

		nsvideo_ready_events(v);

		/* No autoplay for sound, whatever the option says: the
		 * option is about a page's decorative loops, and a page that
		 * starts singing on load is what every browser blocks. Play
		 * comes from the bar, or from the page's own play() call. */
		return true;
	}

	/* Nothing has been laid out yet, so the box size is not knowable here.
	 * Start modest -- a 1920x1080 buffer is 8 MB and a full-frame colour
	 * conversion per frame -- and let the first redraw say what is really
	 * wanted (nsvideo_resize()). */
	{
		int w = c->width;
		int h = c->height;
		int edge = w > h ? w : h;

		if (edge > NSVIDEO_INITIAL_EDGE) {
			w = w * NSVIDEO_INITIAL_EDGE / edge;
			h = h * NSVIDEO_INITIAL_EDGE / edge;
		}

		if (nsvideo_make_bitmap(v, w, h) == false) {
			nsk_media_close(v->media);
			v->media = NULL;
			content_broadcast_error(c, NSERROR_NOMEM, NULL);
			return false;
		}
	}

	/* Decode the first frame now: it is what the element shows before
	 * anything presses play, and it is also the proof that the codec
	 * works -- a file that opens but cannot decode should fail here
	 * rather than paint a grey rectangle forever. */
	if (nsk_media_advance(v->media, 0.0) == false ||
			nsvideo_present(v) == false) {
		nsk_log("MEDIA first frame failed\n");
		guit->bitmap->destroy(v->bitmap);
		v->bitmap = NULL;
		nsk_media_close(v->media);
		v->media = NULL;
		content_broadcast_error(c, NSERROR_UNKNOWN, NULL);
		return false;
	}

	snprintf(lb, sizeof lb, "MEDIA ready %dx%d dur=%ds\n",
		 c->width, c->height, (int) nsk_media_duration(v->media));
	nsk_log(lb);

	content_set_ready(c);
	content_set_done(c);
	content_set_status(c, "");

	/* Usually a no-op here -- the element is attached later, when the box
	 * for it is built -- but a re-boxed video whose content is served
	 * from the cache arrives the other way round. */
	nsvideo_ready_events(v);

	/* Start here as well as in add_user(): the users are attached while
	 * the fetch is still running, so by the time there IS a decoder every
	 * add_user() call has already been and gone. This is the same
	 * arrangement nsgif has, and missing it means nothing ever plays. */
	if (nsoption_bool(video_autoplay)) {
		nsvideo_play(c);
	}

	return true;
}


static void nsvideo_destroy(struct content *c)
{
	nsvideo_content *v = (nsvideo_content *) c;

	{
		char lb[96];

		snprintf(lb, sizeof lb,
			 "MEDIA destroy node=%p playing=%d audio=%d frames=%u\n",
			 (void *) v->node, (int) v->playing, (int) v->audio,
			 v->frames);
		nsk_log(lb);
	}

	guit->misc->schedule(-1, nsvideo_tick, v);
	guit->misc->schedule(-1, nsvideo_ready_events_cb, v);
	guit->misc->schedule(-1, nsvideo_progress_cb, v);
	guit->misc->schedule(-1, nsvideo_mse_update_cb, v);

	nsvideo_count(v, false);
	v->playing = false;

	if (v->bitmap != NULL) {
		guit->bitmap->destroy(v->bitmap);
		v->bitmap = NULL;
	}

	nsk_media_close(v->media);
	v->media = NULL;

	/* After the close: the player reads the store to the end. */
	if (v->mse != NULL) {
		nsvideo_mse_detach(c);
		v->mse = NULL;
	}

	if (v->node != NULL) {
		dom_node_unref(v->node);
		v->node = NULL;
	}
}


static bool nsvideo_redraw(struct content *c, struct content_redraw_data *data,
		const struct rect *clip, const struct redraw_context *ctx)
{
	nsvideo_content *v = (nsvideo_content *) c;
	uint64_t now = 0;

	/* This is the only evidence the content has that its box is on screen,
	 * and what it is scaled to. Both are acted on between frames, in
	 * nsvideo_tick(). */
	nsu_getmonotonic_ms(&now);
	v->seen_ms = now;
	if (data->width > 0 && data->height > 0) {
		v->want_w = data->width;
		v->want_h = data->height;
	}

	if (v->audio_only) {
		return nsaudio_draw_bar(v, data->x, data->y, data->width,
					data->height, ctx);
	}

	/* A MediaSource player's box before its first frame is the page's to
	 * cover (YouTube puts its thumbnail over it); a placeholder with a
	 * play badge would show through every transparent part of that. */
	if (v->mse != NULL && (v->bitmap == NULL || v->have_frame == false)) {
		return true;
	}

	if (v->bitmap == NULL || v->have_frame == false) {
		/* With the play badge: this box IS a video, it just has no
		 * frame yet. */
		return image_plot_holder("VIDEO", true, data->x, data->y,
					 data->width, data->height, ctx);
	}

	return image_bitmap_plot(v->bitmap, data, clip, ctx);
}


/**
 * Playback follows the users, exactly as GIF animation does: the first user
 * starts it, the last one to leave stops it. A <video> the page has dropped
 * must not go on decoding.
 */
static void nsvideo_add_user(struct content *c)
{
	nsvideo_content *v = (nsvideo_content *) c;

	if (v->media == NULL) {
		return;
	}

	/* Not a MediaSource: its page's player calls play() itself. */
	if (content_count_users(c) == 1 && nsoption_bool(video_autoplay) &&
			v->audio_only == false && v->mse == NULL) {
		nsvideo_play(c);
	}
}


static void nsvideo_remove_user(struct content *c)
{
	nsvideo_content *v = (nsvideo_content *) c;

	if (content_count_users(c) == 1) {
		nsvideo_count(v, false);
		v->playing = false;
		if (v->audio) {
			nsk_media_audio_stop(v->media);
			v->audio = false;
		}
		guit->misc->schedule(-1, nsvideo_tick, v);
	}
}


static nserror nsvideo_clone(const struct content *old, struct content **newc)
{
	/* A clone would need its own decoder over the same bytes, and the
	 * only caller is the "duplicate a content for a second box" path that
	 * no_share already prevents. */
	return NSERROR_CLONE_FAILED;
}


static content_type nsvideo_type(void)
{
	/* Deliberately CONTENT_IMAGE: everything that lays out or paints a
	 * replaced box switches on this, and a video is an image that moves.
	 * CONTENT_VIDEO does not exist in this tree. */
	return CONTENT_IMAGE;
}


static void *nsvideo_get_internal(const struct content *c, void *context)
{
	nsvideo_content *v = (nsvideo_content *) c;

	return v->bitmap;
}


static bool nsvideo_is_opaque(struct content *c)
{
	nsvideo_content *v = (nsvideo_content *) c;

	return nsk_media_has_alpha(v->media) == false;
}


/**
 * Opened as the page itself (`page` is NULL; an <audio>/<video> element is
 * opened with its document): a link to an mp3 was followed to hear it, so it
 * plays, the bar's own autoplay rule notwithstanding.
 */
static nserror nsvideo_open(struct content *c, struct browser_window *bw,
		struct content *page, struct object_params *params)
{
	(void) bw;
	(void) params;

	if (page == NULL) {
		/* The bar gets its download button with the next paint. */
		((nsvideo_content *) c)->toplevel = true;
		nsvideo_play(c);
	}
	return NSERROR_OK;
}


/** A click on the page that is a media file: download, the bar, or
 * play/pause. */
static nserror nsvideo_mouse_action(struct content *c,
		struct browser_window *bw, browser_mouse_state mouse,
		int x, int y)
{
	nsvideo_content *v = (nsvideo_content *) c;
	int dl = nsaudio_dl_w(v, c->width);

	if (!(mouse & BROWSER_MOUSE_CLICK_1) || x < 0 || y < 0 ||
			x >= c->width || y >= c->height) {
		return NSERROR_OK;
	}

	if (dl > 0 && x >= c->width - dl) {
		nsurl *url = content_get_url(c);

		if (url != NULL && bw != NULL) {
			nsk_log("MEDIA download button\n");
			browser_window_navigate(bw, url, NULL,
					BW_NAVIGATE_DOWNLOAD, NULL, NULL,
					NULL);
		}
		return NSERROR_OK;
	}

	nsvideo_click(c, x, c->width - dl);
	return NSERROR_OK;
}


static const content_handler nsvideo_content_handler = {
	.create = nsvideo_create,
	.process_data = nsvideo_process_data,
	.data_complete = nsvideo_convert,
	.destroy = nsvideo_destroy,
	.redraw = nsvideo_redraw,
	.open = nsvideo_open,
	.mouse_action = nsvideo_mouse_action,
	.clone = nsvideo_clone,
	.add_user = nsvideo_add_user,
	.remove_user = nsvideo_remove_user,
	.type = nsvideo_type,
	.get_internal = nsvideo_get_internal,
	.is_opaque = nsvideo_is_opaque,
	/* One decoder per element: two boxes sharing a content would share a
	 * playback position and a frame buffer. */
	.no_share = true
};

/* Mirrored by nsk_media_can_play() in kolibri_media.c: a type answered
 * "probably" there has to arrive here, and one that arrives here has to be
 * one it says yes to. */
static const char *nsvideo_types[] = {
	"video/mp4",
	"video/webm",
	"video/x-matroska",
	"video/ogg",
	"video/quicktime",

	/* <audio>: the same demuxers, no picture. */
	"audio/mpeg",
	"audio/mp3",
	"audio/x-mp3",
	"audio/mpeg3",
	"audio/mp4",
	"audio/x-m4a",
	"audio/m4a",
	"audio/aac",
	"audio/aacp",
	"audio/x-aac",
	"audio/wav",
	"audio/x-wav",
	"audio/wave",
	"audio/vnd.wave",
	"audio/ogg",
	"application/ogg",
	"audio/webm",
	"audio/x-matroska",
	"audio/flac",
	"audio/x-flac"
};

CONTENT_FACTORY_REGISTER_TYPES(nsvideo, nsvideo_types,
		nsvideo_content_handler);
