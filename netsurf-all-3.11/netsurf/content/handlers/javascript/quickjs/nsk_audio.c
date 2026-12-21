/*
 * Copyright 2026 NetSurf KolibriOS port
 *
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * Released under the terms of the MIT License,
 *         http://www.opensource.org/licenses/mit-license
 */

/**
 * \file
 * Web Audio output for script. See nsk_audio.h for the shape.
 */

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <sound.h>

#include "utils/errors.h"
#include "netsurf/misc.h"
#include "desktop/gui_internal.h"

#include "javascript/quickjs/qjs.h"
#include "javascript/quickjs/nsk_audio.h"
#include "kolibrios/kolibri_debug.h"

/* The one format the stream is created with: 48 kHz, stereo, s16. The
 * polyfill's AudioContext reports sampleRate 48000, so the page (SDL, a
 * tracker player) resamples to it and nothing is resampled here. */
#define NSK_AUDIO_RATE 48000
#define NSK_AUDIO_FRAME 4                  /* bytes: 2 channels x 16 bit */

/* How far ahead of the speaker the page may queue. Lower is snappier; the
 * floor is set by the browser's own stalls -- SCHEDSTALL of 300-800 ms is
 * ordinary during a page load, and every one longer than this is a gap in
 * the sound. 200 ms is what a ScriptProcessor of 4096 frames needs anyway. */
#define NSK_AUDIO_LATENCY_FRAMES (NSK_AUDIO_RATE / 5)

/* No write for this long means the page stopped feeding: navigated away,
 * suspended its context, or froze. The stream is reset so the driver does
 * not keep a stale ring around; the next write starts it again.
 *
 * Longer than any ordinary loop stall: at 400 ms a SCHEDSTALL of that size
 * let this run ahead of the late pump and threw away the audio still
 * queued, so every stall became a hole (websdr.org, 64 holes in 30 s). */
#define NSK_AUDIO_IDLE_MS 1500

/* One write's conversion buffer. write() takes at most this many frames per
 * call; the polyfill never offers more than a ScriptProcessor block (16384
 * frames max by spec), and a longer call is simply cut short. */
#define NSK_AUDIO_CHUNK_FRAMES 16384

static SNDBUF nsk_audio_snd;
static int nsk_audio_version = -1;         /* -1 unknown, 0 no service */
static bool nsk_audio_running;
static int nsk_audio_users;
static short nsk_audio_pcm[NSK_AUDIO_CHUNK_FRAMES * 2];

/**
 * Create the stream on first use. Kept for the life of the process: the
 * sound service has a small number of streams and creating one per page
 * would leak the ones a crashed page's close() never came for.
 */
static bool nsk_audio_device(void)
{
	char lb[96];
	int err;

	if (nsk_audio_snd != 0) {
		return true;
	}

	if (nsk_audio_version < 0) {
		int v = 0;

		if (InitSound(&v) != 0) {
			nsk_log("WEBAUDIO no sound service\n");
			nsk_audio_version = 0;
			return false;
		}
		nsk_audio_version = v;
	}
	if (nsk_audio_version == 0) {
		return false;
	}

	err = CreateBuffer(PCM_2_16_48 | PCM_OUT, 0, &nsk_audio_snd);
	if (err != 0 || nsk_audio_snd == 0) {
		snprintf(lb, sizeof lb, "WEBAUDIO CreateBuffer failed err=%d\n",
			 err);
		nsk_log(lb);
		nsk_audio_snd = 0;
		return false;
	}
	SetVolume(nsk_audio_snd, 0, 0);

	nsk_log("WEBAUDIO stream open 48000/2/s16\n");
	return true;
}

/** Stop the stream and drop what it held. */
static void nsk_audio_stop(void)
{
	if (nsk_audio_snd == 0 || nsk_audio_running == false) {
		return;
	}
	/* ResetBuffer, not StopBuffer: the driver refuses StopBuffer on a
	 * PCM_OUT stream (see nsk_media_audio_stop in ffmod.c). */
	ResetBuffer(nsk_audio_snd, 0);
	nsk_audio_running = false;
}

/** The idle watchdog; re-armed by every write. */
static void nsk_audio_idle_cb(void *p)
{
	(void)p;
	if (nsk_audio_running) {
		nsk_log("WEBAUDIO idle, stream reset\n");
	}
	nsk_audio_stop();
}

/**
 * Frames the stream will take right now without passing the target.
 *
 * \param block  the page's block size; the target is widened to three of
 *               them, or a ScriptProcessor bigger than the target would
 *               never be offered room at all
 */
static int nsk_audio_room_frames(int block)
{
	int size = 0, room = 0, queued, frames, target;

	if (nsk_audio_snd == 0) {
		return 0;
	}
	if (GetBufferFree(nsk_audio_snd, &room) != 0) {
		return 0;
	}
	if (nsk_audio_running == false) {
		/* A reset stream is empty whatever it reports. */
		queued = 0;
	} else if (GetBufferSize(nsk_audio_snd, &size) == 0 && size >= room) {
		queued = (size - room) / NSK_AUDIO_FRAME;
	} else {
		queued = 0;
	}

	/* Three of the page's blocks: the device takes whole 4096-frame
	 * blocks, so with two queued the second is already being played
	 * when a slow turn comes round, and the stream runs dry. */
	target = NSK_AUDIO_LATENCY_FRAMES;
	if (block > 0 && block <= NSK_AUDIO_CHUNK_FRAMES &&
	    target < 3 * block) {
		target = 3 * block;
	}

	frames = room / NSK_AUDIO_FRAME;
	if (frames > target - queued) {
		frames = target - queued;
	}
	return frames > 0 ? frames : 0;
}

/** __nsk_audio.open() */
static JSValue nsk_audio_open_cb(JSContext *ctx, JSValueConst this_val,
				 int argc, JSValueConst *argv)
{
	bool ok = nsk_audio_device();

	(void)this_val; (void)argc; (void)argv;
	if (ok) {
		nsk_audio_users++;
	}
	return JS_NewBool(ctx, ok);
}

/** __nsk_audio.close() */
static JSValue nsk_audio_close_cb(JSContext *ctx, JSValueConst this_val,
				  int argc, JSValueConst *argv)
{
	(void)ctx; (void)this_val; (void)argc; (void)argv;
	if (nsk_audio_users > 0 && --nsk_audio_users == 0) {
		nsk_audio_stop();
		guit->misc->schedule(-1, nsk_audio_idle_cb, NULL);
	}
	return JS_UNDEFINED;
}

/** __nsk_audio.room(block) */
static JSValue nsk_audio_room_cb(JSContext *ctx, JSValueConst this_val,
				 int argc, JSValueConst *argv)
{
	int32_t block = 0;

	(void)this_val;
	if (argc > 0 && JS_ToInt32(ctx, &block, argv[0]) != 0) {
		return JS_EXCEPTION;
	}
	return JS_NewInt32(ctx, nsk_audio_room_frames(block));
}

static short nsk_audio_s16(float v)
{
	/* NaN fails both tests and lands on 0 below. */
	if (v >= 1.0f) {
		return 32767;
	}
	if (v <= -1.0f) {
		return -32767;
	}
	if (v == v) {
		return (short)(v * 32767.0f);
	}
	return 0;
}

/** __nsk_audio.write(left, right, frames) */
static JSValue nsk_audio_write_cb(JSContext *ctx, JSValueConst this_val,
				  int argc, JSValueConst *argv)
{
	size_t lsz = 0, rsz = 0;
	const float *l, *r;
	int32_t frames = 0;
	int room, i;

	(void)this_val;
	if (argc < 3) {
		return JS_NewInt32(ctx, 0);
	}
	l = (const float *)nsq_bytes(ctx, argv[0], &lsz);
	r = (const float *)nsq_bytes(ctx, argv[1], &rsz);
	if (JS_ToInt32(ctx, &frames, argv[2]) != 0) {
		return JS_EXCEPTION;
	}

	if (l == NULL || nsk_audio_snd == 0 || frames <= 0) {
		return JS_NewInt32(ctx, 0);
	}
	if (r == NULL) {
		r = l;                         /* mono: both speakers */
		rsz = lsz;
	}
	if ((size_t)frames > lsz / sizeof(float)) {
		frames = (int)(lsz / sizeof(float));
	}
	if ((size_t)frames > rsz / sizeof(float)) {
		frames = (int)(rsz / sizeof(float));
	}
	if (frames > NSK_AUDIO_CHUNK_FRAMES) {
		frames = NSK_AUDIO_CHUNK_FRAMES;
	}

	/* WaveOut() blocks while the ring is full; the free-space bound keeps
	 * that from ever being the browser's UI thread. */
	room = 0;
	if (GetBufferFree(nsk_audio_snd, &room) != 0) {
		room = 0;
	}
	if (frames > room / NSK_AUDIO_FRAME) {
		frames = room / NSK_AUDIO_FRAME;
	}
	if (frames <= 0) {
		return JS_NewInt32(ctx, 0);
	}

	for (i = 0; i < frames; i++) {
		nsk_audio_pcm[2 * i] = nsk_audio_s16(l[i]);
		nsk_audio_pcm[2 * i + 1] = nsk_audio_s16(r[i]);
	}

	/* There is no PlayBuffer() for a waveout stream: the first WaveOut()
	 * after create or reset is what starts the device. */
	if (WaveOut(nsk_audio_snd, nsk_audio_pcm,
		    frames * NSK_AUDIO_FRAME) != 0) {
		return JS_NewInt32(ctx, 0);
	}
	if (nsk_audio_running == false) {
		nsk_audio_running = true;
		nsk_log("WEBAUDIO stream started\n");
	}
	guit->misc->schedule(NSK_AUDIO_IDLE_MS, nsk_audio_idle_cb, NULL);

	return JS_NewInt32(ctx, frames);
}

/* exported function documented in nsk_audio.h */
void nsk_audio_install(JSContext *ctx)
{
	JSValue global = JS_GetGlobalObject(ctx);
	JSValue a = JS_NewObject(ctx);

	JS_SetPropertyStr(ctx, a, "open",
			  JS_NewCFunction(ctx, nsk_audio_open_cb, "open", 0));
	JS_SetPropertyStr(ctx, a, "close",
			  JS_NewCFunction(ctx, nsk_audio_close_cb, "close", 0));
	JS_SetPropertyStr(ctx, a, "room",
			  JS_NewCFunction(ctx, nsk_audio_room_cb, "room", 1));
	JS_SetPropertyStr(ctx, a, "write",
			  JS_NewCFunction(ctx, nsk_audio_write_cb, "write", 3));
	JS_SetPropertyStr(ctx, global, "__nsk_audio", a);
	JS_FreeValue(ctx, global);
}
