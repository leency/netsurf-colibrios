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
 * <video> in the browser (see kolibri_media.h): canPlayType() is answered
 * here, and everything else goes to lib/ffmod.dll.
 *
 * The decoder -- ffmpeg 2.8 and ffmod/ffmod.c around it -- is a PE DLL mapped
 * on the first nsk_media_open(); kolibri_ffmod.h says why, kolibri_pedll.c
 * how. A browser that cannot load it (file missing, a DLL built for another
 * NSKM_ABI, an import this build does not provide) says so once in the log
 * and from then on treats every video as one it has no decoder for.
 */

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "utils/nsoption.h"

#include "kolibrios/kolibri_media.h"
#include "kolibrios/kolibri_ffmod.h"
#include "kolibrios/kolibri_pedll.h"
#include "kolibrios/findfile.h"
#include "kolibrios/kolibri_debug.h"

/** The DLL's function table: NULL until it is loaded, and for good once
 * loading has failed. */
static const struct nskm_api *nskm;
static bool nskm_tried;


/**
 * Map the DLL and take its function table, once.
 */
static const struct nskm_api *nskm_load(void)
{
	char path[320];
	char why[160];
	char lb[512];
	struct nsk_pedll *dll;
	nskm_get_api_fn get;
	struct nskm_host host;

	if (nskm != NULL || nskm_tried) {
		return nskm;
	}

	/* fast_mode keeps the 5.7 MB image out of memory altogether, not just
	 * the decoding: box_video() already fetches nothing under it, and this
	 * covers the paths that do not go through a <video> (an .mp4 opened as
	 * the page itself). The open fails the way an undecodable file does, so
	 * the element falls back to its poster. Not remembered as a failure:
	 * with fast_mode switched off again, the next video loads the DLL. */
	if (nsoption_bool(fast_mode)) {
		static bool said;

		if (!said) {
			nsk_log("MEDIA " NSKM_DLL_NAME " not loaded: fast_mode\n");
			said = true;
		}
		return NULL;
	}

	nskm_tried = true;

	if (!nsk_pedll_libpath(NSKM_DLL_NAME, path, sizeof(path))) {
		nsk_log("MEDIA " NSKM_DLL_NAME " not loaded: no resource "
			"path to find lib/ from\n");
		return NULL;
	}

	dll = nsk_pedll_load(path, nskm_host_symbol, why, sizeof(why));
	if (dll == NULL) {
		snprintf(lb, sizeof(lb), "MEDIA " NSKM_DLL_NAME
			 " not loaded: %s\n", why);
		nsk_log(lb);
		return NULL;
	}

	host.abi = NSKM_ABI;
	host.ctype_ptr = __ctype_ptr__;

	get = (nskm_get_api_fn) nsk_pedll_sym(dll, NSKM_ENTRY);
	if (get != NULL) {
		nskm = get(&host);
	}

	/* The base goes in the log even on success: a fault inside the DLL
	 * is an address in this range, and netsurf311-ffmod.dll (deploy.sh)
	 * symbolises it once the base is subtracted. */
	snprintf(lb, sizeof(lb), "MEDIA %s base=0x%08x size=%u imports=%u%s\n",
		 path, (unsigned) nsk_pedll_base(dll),
		 (unsigned) nsk_pedll_size(dll), nsk_pedll_imports(dll),
		 get == NULL ? " -- no " NSKM_ENTRY " export, not loaded" :
		 nskm == NULL ? " -- built for another NSKM_ABI, not loaded "
				"(rebuild both)" : "");
	nsk_log(lb);

	/* A refused DLL stays mapped: nothing here unloads, and this happens
	 * once per run at most. */
	return nskm;
}


/* ---- canPlayType ------------------------------------------------------ */

/**
 * Compare a token of `n` bytes against a NUL-terminated name, ignoring case.
 */
static bool nsk_media_tokeq(const char *tok, size_t n, const char *name)
{
	size_t i;

	for (i = 0; i < n; i++) {
		if (name[i] == '\0' || tolower((unsigned char) tok[i]) !=
				name[i]) {
			return false;
		}
	}

	return name[i] == '\0';
}


/**
 * Is `codecs=` naming something this ffmpeg was built with?
 *
 * The names are RFC 6381 identifiers -- `avc1.42E01E`, `hvc1`, `mp4a.40.2`,
 * `vp09.00.10.08` -- whose leading element is the codec and whose remaining
 * dot-separated elements are the profile and level. Only the first element is
 * judged here: this build has no table of profiles, and a stream whose
 * profile is out of reach still decodes into something rather than nothing.
 */
static bool nsk_media_codec_ok(const char *tok, size_t n)
{
	/* Mirrors the --enable-decoder list in build-ffmpeg.sh. */
	static const char *const known[] = {
		"avc1", "avc3", "avc", "h264", "h.264",	/* h264 */
		"vp8", "vp08", "vp9", "vp09",		/* vp8, vp9 */
		"mjpg", "jpeg",				/* mjpeg */
		/* aac (mp4a.40.x is MPEG-4 AAC, mp4a.67 MPEG-2 AAC; the
		 * profile is cut off below), mp3 (mp4a.6B / .69 in MP4) */
		"mp4a", "aac", "mp3", "mp4a.40",
		"opus", "vorbis",			/* opus, vorbis */
		"flac",					/* flac */
		"pcm", "1", "sowt", "lpcm", "twos",	/* pcm_* */
		"ulaw", "alaw",				/* pcm_mulaw/alaw */
		NULL
	};
	const char *const *k;
	size_t i;

	/* Cut the profile off: `avc1.42E01E` is judged as `avc1`. */
	for (i = 0; i < n && tok[i] != '.'; i++) {
		continue;
	}
	n = i;

	for (k = known; *k != NULL; k++) {
		if (nsk_media_tokeq(tok, n, *k)) {
			return true;
		}
	}

	return false;
}


/* exported function documented in kolibri_media.h */
bool nsk_media_can_play(const char *type)
{
	/* Mirrored by nsvideo_types[] in image/video.c, which is what routes
	 * the fetched bytes to the decoder. */
	static const char *const container[] = {
		"video/mp4", "video/webm", "video/x-matroska", "video/ogg",
		"video/quicktime",
		/* <audio> */
		"audio/mpeg", "audio/mp3", "audio/x-mp3", "audio/mpeg3",
		"audio/mp4", "audio/x-m4a", "audio/m4a",
		"audio/aac", "audio/aacp", "audio/x-aac",
		"audio/wav", "audio/x-wav", "audio/wave", "audio/vnd.wave",
		"audio/ogg", "application/ogg",
		"audio/webm", "audio/x-matroska",
		"audio/flac", "audio/x-flac",
		NULL
	};
	const char *const *c;
	const char *p, *end;
	size_t n;
	bool ok = false;

	if (type == NULL) {
		return false;
	}

	/* Answered from the type alone, without loading the decoder -- but
	 * once loading it has failed, nothing is playable, and saying so lets
	 * a page fall back to whatever else it offers. */
	if (nskm_tried && nskm == NULL) {
		return false;
	}

	/* The container is everything before the first parameter. */
	for (n = 0; type[n] != '\0' && type[n] != ';' && type[n] != ' '; n++) {
		continue;
	}

	/* Only what build-ffmpeg.sh actually enabled. Saying yes to more is
	 * worse than saying no: canPlayType() is how a page decides which
	 * <source> to use, and a wrong yes leaves it with a file that then
	 * fails to open. */
	for (c = container; *c != NULL; c++) {
		if (nsk_media_tokeq(type, n, *c)) {
			ok = true;
			break;
		}
	}
	if (ok == false) {
		return false;
	}

	/* And the container alone is not enough. airbnb.com's search-bar
	 * icons are `video/mp4; codecs="hvc1"` followed by a `video/webm`
	 * that this build can decode; judging the container alone took the
	 * HEVC one, which then opened with no stream ffmpeg had a decoder
	 * for -- so the nav showed four placeholders with a working
	 * alternative one sibling away. */
	p = strstr(type, "codecs");
	if (p == NULL) {
		return true;
	}
	p += sizeof("codecs") - 1;
	while (*p == ' ') {
		p++;
	}
	if (*p != '=') {
		return true;	/* some other parameter starting "codecs" */
	}
	p++;
	while (*p == ' ') {
		p++;
	}

	/* The list is quoted whenever it has more than one entry, and often
	 * when it has one; the closing quote or a `;` ends it. */
	end = NULL;
	if (*p == '"' || *p == '\'') {
		char q = *p++;
		end = strchr(p, q);
	}
	if (end == NULL) {
		end = strchr(p, ';');
	}
	if (end == NULL) {
		end = p + strlen(p);
	}

	/* Every codec named has to be one of ours: the parameter says what
	 * the resource actually uses, not what it could fall back to. */
	while (p < end) {
		const char *tok;

		while (p < end && (*p == ' ' || *p == ',')) {
			p++;
		}
		tok = p;
		while (p < end && *p != ',') {
			p++;
		}
		for (n = (size_t) (p - tok); n > 0 && tok[n - 1] == ' '; n--) {
			continue;
		}

		if (n > 0 && nsk_media_codec_ok(tok, n) == false) {
			return false;
		}
	}

	return true;
}


/* ---- through to the DLL ----------------------------------------------- *
 *
 * Only nsk_media_open() can load it. A decoder handle exists only if that
 * succeeded, so every call that takes one can use the table without checking
 * it; NULL handles get the answers the DLL itself gives them.
 */

/* exported function documented in kolibri_media.h */
struct nsk_media *nsk_media_open(const uint8_t *data, size_t len)
{
	if (data == NULL || len == 0 || nskm_load() == NULL) {
		return NULL;
	}
	return nskm->open(data, len);
}

/* exported function documented in kolibri_media.h */
struct nsk_media *nsk_media_open_stream(const uint8_t *data, size_t len,
		size_t total)
{
	if (data == NULL || len == 0 || nskm_load() == NULL) {
		return NULL;
	}
	return nskm->open_stream(data, len, total);
}

/* exported function documented in kolibri_media.h */
void nsk_media_feed(struct nsk_media *m, const uint8_t *data, size_t len,
		bool complete)
{
	if (m != NULL) {
		nskm->feed(m, data, len, complete);
	}
}

/* exported function documented in kolibri_media.h */
void nsk_media_close(struct nsk_media *m)
{
	if (m != NULL) {
		nskm->close(m);
	}
}

int nsk_media_width(const struct nsk_media *m)
{
	return m != NULL ? nskm->width(m) : 0;
}

int nsk_media_height(const struct nsk_media *m)
{
	return m != NULL ? nskm->height(m) : 0;
}

bool nsk_media_has_alpha(const struct nsk_media *m)
{
	return m != NULL && nskm->has_alpha(m);
}

double nsk_media_duration(const struct nsk_media *m)
{
	return m != NULL ? nskm->duration(m) : 0.0;
}

double nsk_media_position(const struct nsk_media *m)
{
	return m != NULL ? nskm->position(m) : 0.0;
}

bool nsk_media_ended(const struct nsk_media *m)
{
	return m != NULL ? nskm->ended(m) : true;
}

bool nsk_media_advance(struct nsk_media *m, double upto)
{
	return m != NULL && nskm->advance(m, upto);
}

bool nsk_media_render(struct nsk_media *m, uint8_t *dst, int stride,
		int dst_w, int dst_h, enum nsk_media_layout layout)
{
	return m != NULL && nskm->render(m, dst, stride, dst_w, dst_h,
			layout);
}

bool nsk_media_seek(struct nsk_media *m, double secs)
{
	return m != NULL && nskm->seek(m, secs);
}

bool nsk_media_has_audio(const struct nsk_media *m)
{
	return m != NULL && nskm->has_audio(m);
}

bool nsk_media_audio_start(struct nsk_media *m, double at)
{
	return m != NULL && nskm->audio_start(m, at);
}

void nsk_media_audio_stop(struct nsk_media *m)
{
	if (m != NULL) {
		nskm->audio_stop(m);
	}
}

void nsk_media_audio_feed(struct nsk_media *m)
{
	if (m != NULL) {
		nskm->audio_feed(m);
	}
}

double nsk_media_audio_clock(struct nsk_media *m)
{
	return m != NULL ? nskm->audio_clock(m) : -1.0;
}


/* ---- Media Source Extensions ------------------------------------------ */

/** Tallest picture MediaSource.isTypeSupported() admits when a page names
 * one (`height=`, the YouTube/Cobalt capability probe). Software H.264
 * under emulation runs at a small fraction of real time even at 240p. */
#define NSK_MSE_MAX_HEIGHT 360
#define NSK_MSE_MAX_WIDTH 640
#define NSK_MSE_MAX_FPS 30

/** H.264 level_idc ceiling: 3.0 is 480p, and it is also the level YouTube
 * tags its 360p renditions with (avc1.4d401e); 720p is 3.1. */
#define NSK_MSE_MAX_AVC_LEVEL 30

static int nsk_mse_hex(char c)
{
	if (c >= '0' && c <= '9') return c - '0';
	c = (char) tolower((unsigned char) c);
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	return -1;
}

/** One entry of the `codecs` list. */
static bool nsk_mse_codec_ok(const char *tok, size_t n)
{
	size_t i;

	/* avc1.PPCCLL / avc3.PPCCLL: profile, constraints, level in hex. */
	if (n >= 4 && (nsk_media_tokeq(tok, 4, "avc1") ||
		       nsk_media_tokeq(tok, 4, "avc3"))) {
		int v[6];

		if (n == 4) {
			return true;
		}
		if (n != 11 || tok[4] != '.') {
			return false;
		}
		for (i = 0; i < 6; i++) {
			v[i] = nsk_mse_hex(tok[5 + i]);
			if (v[i] < 0) {
				return false;
			}
		}
		/* Baseline, Main, Extended, High. High 10 and up are not
		 * something this decoder does in real time anywhere. */
		switch (v[0] * 16 + v[1]) {
		case 0x42: case 0x4d: case 0x58: case 0x64:
			break;
		default:
			return false;
		}
		return v[4] * 16 + v[5] <= NSK_MSE_MAX_AVC_LEVEL;
	}

	/* mp4a.40.2 (AAC-LC), .40.5 (HE-AAC), .40.29 (HE-AACv2), .40.34
	 * (MP3 as an MPEG-4 audio object), .67 (MPEG-2 AAC), .69/.6B (MP3). */
	if (n >= 4 && nsk_media_tokeq(tok, 4, "mp4a")) {
		static const char *const ok[] = {
			"mp4a", "mp4a.40", "mp4a.40.2", "mp4a.40.02",
			"mp4a.40.5", "mp4a.40.05", "mp4a.40.29", "mp4a.40.34",
			"mp4a.67", "mp4a.69", "mp4a.6b", NULL
		};
		const char *const *k;

		for (k = ok; *k != NULL; k++) {
			if (nsk_media_tokeq(tok, n, *k)) {
				return true;
			}
		}
		return false;
	}

	return false;
}

/** The number after `name=` in a type's parameters, or -1. */
static double nsk_mse_param(const char *type, const char *name)
{
	size_t len = strlen(name);
	const char *p = type;

	while ((p = strchr(p, ';')) != NULL) {
		p++;
		while (*p == ' ') {
			p++;
		}
		if (strncasecmp(p, name, len) == 0 && p[len] == '=') {
			p += len + 1;
			if (*p == '"') {
				p++;
			}
			return strtod(p, NULL);
		}
	}
	return -1.0;
}

/* exported function documented in kolibri_media.h */
bool nsk_mse_type_supported(const char *type)
{
	const char *p, *end;
	size_t n;
	double v;

	if (type == NULL || nsoption_bool(fast_mode) ||
	    (nskm_tried && nskm == NULL)) {
		return false;
	}

	for (n = 0; type[n] != '\0' && type[n] != ';' && type[n] != ' '; n++) {
		continue;
	}
	/* Fragmented MP4 is the one byte stream ffmse.c parses. WebM would
	 * bring VP9 and Opus, which a player then prefers and this machine
	 * decodes slowest of all. */
	if (nsk_media_tokeq(type, n, "video/mp4") == false &&
	    nsk_media_tokeq(type, n, "audio/mp4") == false) {
		return false;
	}

	if (((v = nsk_mse_param(type, "height")) > NSK_MSE_MAX_HEIGHT) ||
	    ((v = nsk_mse_param(type, "width")) > NSK_MSE_MAX_WIDTH) ||
	    ((v = nsk_mse_param(type, "framerate")) > NSK_MSE_MAX_FPS + 0.5)) {
		return false;
	}

	p = strstr(type, "codecs");
	if (p == NULL) {
		return true;
	}
	p += sizeof("codecs") - 1;
	while (*p == ' ') {
		p++;
	}
	if (*p != '=') {
		return true;
	}
	p++;
	while (*p == ' ') {
		p++;
	}
	end = NULL;
	if (*p == '"' || *p == '\'') {
		char q = *p++;

		end = strchr(p, q);
	}
	if (end == NULL) {
		end = strchr(p, ';');
	}
	if (end == NULL) {
		end = p + strlen(p);
	}

	while (p < end) {
		const char *tok;

		while (p < end && (*p == ' ' || *p == ',')) {
			p++;
		}
		tok = p;
		while (p < end && *p != ',') {
			p++;
		}
		for (n = (size_t) (p - tok); n > 0 && tok[n - 1] == ' '; n--) {
			continue;
		}
		if (n > 0 && nsk_mse_codec_ok(tok, n) == false) {
			return false;
		}
	}

	return true;
}

/* exported function documented in kolibri_media.h */
struct nsk_mse *nsk_mse_new(void)
{
	if (nskm_load() == NULL) {
		return NULL;
	}
	return nskm->mse_new();
}

/* The rest take a store, which exists only if nsk_mse_new() loaded the
 * DLL, so the table is there whenever the pointer is not NULL. */

void nsk_mse_free(struct nsk_mse *mse)
{
	if (mse != NULL) {
		nskm->mse_free(mse);
	}
}

int nsk_mse_add_source(struct nsk_mse *mse)
{
	return mse != NULL ? nskm->mse_add_source(mse) : -1;
}

void nsk_mse_remove_source(struct nsk_mse *mse, int sb)
{
	if (mse != NULL) {
		nskm->mse_remove_source(mse, sb);
	}
}

int nsk_mse_append(struct nsk_mse *mse, int sb, const uint8_t *data,
		size_t len, struct nsk_mse_append *io)
{
	return mse != NULL ? nskm->mse_append(mse, sb, data, len, io) :
			NSK_MSE_PARSE_ERROR;
}

void nsk_mse_abort(struct nsk_mse *mse, int sb)
{
	if (mse != NULL) {
		nskm->mse_abort(mse, sb);
	}
}

void nsk_mse_remove(struct nsk_mse *mse, int sb, double start, double end)
{
	if (mse != NULL) {
		nskm->mse_remove(mse, sb, start, end);
	}
}

int nsk_mse_buffered(struct nsk_mse *mse, int sb, double *ranges, int max)
{
	return mse != NULL ? nskm->mse_buffered(mse, sb, ranges, max) : 0;
}

void nsk_mse_set_duration(struct nsk_mse *mse, double duration)
{
	if (mse != NULL) {
		nskm->mse_set_duration(mse, duration);
	}
}

void nsk_mse_set_eos(struct nsk_mse *mse, bool eos)
{
	if (mse != NULL) {
		nskm->mse_set_eos(mse, eos);
	}
}

unsigned nsk_mse_state(struct nsk_mse *mse, int *width, int *height)
{
	if (mse == NULL) {
		if (width != NULL) {
			*width = 0;
		}
		if (height != NULL) {
			*height = 0;
		}
		return 0;
	}
	return nskm->mse_state(mse, width, height);
}

struct nsk_media *nsk_media_open_mse(struct nsk_mse *mse)
{
	return mse != NULL ? nskm->open_mse(mse) : NULL;
}

double nsk_media_buffered_until(struct nsk_media *m, double t)
{
	return m != NULL ? nskm->buffered_until(m, t) : -1.0;
}

bool nsk_media_audio_seek(struct nsk_media *m, double secs)
{
	return m != NULL && nskm->audio_seek(m, secs);
}
