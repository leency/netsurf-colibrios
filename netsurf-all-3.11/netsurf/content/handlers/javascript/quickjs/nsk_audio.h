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
 * Web Audio output for script: the native half of the polyfill's
 * AudioContext.
 *
 * The polyfill runs the audio graph (ScriptProcessor callbacks, mixing) in
 * JS and hands finished 48 kHz stereo float blocks to this, which converts
 * them to 16-bit PCM and queues them on one process-wide waveout stream of
 * the ColibriOS sound service -- the same kind of stream ffmod.c plays
 * <video>/<audio> through.
 *
 * __nsk_audio.open()          -> true when the device is available
 * __nsk_audio.room()          -> frames the page may queue right now
 * __nsk_audio.write(L, R, n)  -> frames queued (Float32Array L and R)
 * __nsk_audio.close()
 *
 * room() is bounded by a latency target, not just by the device's free
 * space, so a game's sound effects stay near the picture.
 */

#ifndef NETSURF_JAVASCRIPT_NSK_AUDIO_H
#define NETSURF_JAVASCRIPT_NSK_AUDIO_H

#include "javascript/quickjs/qjs.h"

/**
 * Install the `__nsk_audio` helper object on the global. polyfill.js picks
 * it up and deletes the property before page script runs.
 */
void nsk_audio_install(JSContext *ctx);

#endif
