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
 * lib/ffmod.dll: <video> decoding on ffmpeg 2.8 (see kolibri_media.h).
 *
 * Built by build-ffmod.sh, not by the browser's make, and mapped by the
 * browser on the first <video> (kolibri_ffmod.h). The functions below are
 * the browser's nsk_media_* API, reached through the table nskm_get_api()
 * hands back at the end of this file -- all but nsk_media_can_play(), which
 * the browser answers itself (kolibri_media.c) so that canPlayType() never
 * loads the DLL.
 *
 * The C library everything here calls is the BROWSER's: each libc function
 * this file and ffmpeg need is an import the browser binds when it maps the
 * DLL (kolibri_ffmod_host.c), so there is one heap and one errno.
 */

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/imgutils.h>
#include <libavutil/intreadwrite.h>
#include <libavutil/opt.h>
#include <libswscale/swscale.h>
#include <libswresample/swresample.h>

/* ColibriOS sound service (contrib/sdk/sources/sound). */
#include <sound.h>

#include "kolibrios/kolibri_media.h"
#include "kolibrios/kolibri_ffmod.h"
#include "kolibrios/ffmod/ffmse.h"

extern void nsk_log(const char *);

/** Size of the demuxer's own read window into the source buffer. */
#define NSK_MEDIA_IO_BUF (32 * 1024)

/** Everything is resampled to this: the one format every ColibriOS sound
 * driver is required to take (PCM_2_16_48), so no negotiation is needed. */
#define NSK_MEDIA_RATE 48000
#define NSK_MEDIA_FRAME_BYTES 4        /* 16-bit stereo */

/** Decoded PCM waiting for room in the sound buffer: two seconds, which is
 * far more than the demuxer can run ahead within one tick and small enough
 * not to matter next to the video frames. */
#define NSK_MEDIA_FIFO (2 * NSK_MEDIA_RATE * NSK_MEDIA_FRAME_BYTES)

/** How far ahead of the clock an audio-only stream is decoded, in seconds.
 * With a picture the audio rides along with the frames the clock asks for
 * and the container's interleaving keeps it ahead; with no picture there is
 * nothing to ride along with, so the decoder runs this far in front instead.
 * The FIFO above holds twice this. */
#define NSK_MEDIA_AUDIO_AHEAD 1.0

struct nsk_media {
	/* The source, borrowed from the content (see kolibri_media.h). */
	const uint8_t *data;
	size_t len;
	size_t pos;

	/* A source still arriving (nsk_media_open_stream): `len` grows with
	 * every nsk_media_feed(), `total` is what the fetch promised
	 * (Content-Length; 0 if it did not say) and `complete` that the last
	 * byte is in. `opened` tells the two ways of running out of bytes
	 * apart -- see nsk_media_read(). */
	size_t total;
	bool complete;
	bool opened;
	unsigned stalls;

	AVFormatContext *fmt;
	AVIOContext *io;
	AVCodecContext *vctx;
	AVFrame *frame;
	struct SwsContext *sws;

	/* ---- WebM alpha ----
	 *
	 * A VP8/VP9 track in Matroska can carry a second, complete video
	 * frame per block, in BlockAdditional with an id of 1, whose luma
	 * plane IS the alpha channel (WebM container guide, "Alpha
	 * Channel"). It is the same codec, so it needs a second decoder
	 * context and nothing else -- neither this ffmpeg's native vp9 nor
	 * its native vp8 knows anything about alpha, and the demuxer hands
	 * the extra frame over as packet side data rather than as a stream.
	 *
	 * This is not an exotic corner: it is how every animated icon with
	 * a transparent background is served. airbnb.com's nav icons are
	 * 180x162 VP9 with alpha, and without this they are four black
	 * squares on a white bar. */
	bool has_alpha;
	AVCodecContext *vctx_a;
	AVFrame *frame_a;
	bool have_alpha;

	/* The alpha plane, scaled to the frame buffer's size. GRAY8, so it
	 * goes through its own scaler. */
	struct SwsContext *sws_a;
	uint8_t *abuf;
	int abuf_w;
	int abuf_h;
	/* The source size sws_a was built for: VP9 can change resolution
	 * mid-stream, and a scaler left at the old, larger width read past
	 * the new alpha plane. */
	int sws_a_src_w;
	int sws_a_src_h;

	/* What the scaler was last set up for. Rebuilt when the box is
	 * resized, which for a <video> happens on every window resize. */
	int sws_w;
	int sws_h;
	enum AVPixelFormat sws_fmt;

	int vstream;
	int width;
	int height;
	double duration;
	double position;

	bool have_frame;
	bool ended;

	/* ---- audio-only ----
	 *
	 * An <audio> element's resource -- or a video file with no picture --
	 * has no frames to pace by, so the decode step runs on the sound
	 * track's own timestamps instead (nsk_media_advance_audio()).
	 * width/height are 0, and render() has nothing to draw. */
	bool audio_only;
	bool eof;		/**< demuxer has run out of packets */
	double apos;		/**< end of the last decoded audio frame */

	/* ---- audio ---- */
	int astream;
	AVCodecContext *actx;
	AVFrame *aframe;
	struct SwrContext *swr;
	/* What the resampler was built for. Some tracks only say what they
	 * are on the first decoded frame (an ADTS AAC stream has no rate in
	 * its header), so it is built from the frame, not the codec context,
	 * and rebuilt if a later frame differs. */
	int swr_rate;
	int swr_channels;
	int64_t swr_layout;
	enum AVSampleFormat swr_fmt;

	/* Samples earlier than this are dropped on their way into the FIFO.
	 * A seek lands the demuxer on the keyframe BEFORE the target, and the
	 * video frames from there are decoded and thrown away to reach it --
	 * the audio in between has to be thrown away too, or a seek to 4.0 s
	 * on a 2 s GOP plays two seconds of sound ahead of the picture. */
	double audio_skip_to;

	/* Circular FIFO of resampled S16 stereo, filled by the demux loop and
	 * drained into the sound buffer by nsk_media_audio_feed(). */
	uint8_t *fifo;
	size_t fifo_rd;
	size_t fifo_len;

	/* Scratch for one swr_convert() output. */
	uint8_t *swr_buf;
	size_t swr_cap;

	SNDBUF snd;
	bool snd_playing;

	/* Time bases of the decoded frames' timestamps: the streams' own for
	 * a file, microseconds for MSE, whose packets are built here. */
	AVRational vtb;
	AVRational atb;

	/* The source side of what the colour scaler was built for. An MSE
	 * quality switch changes the picture size in the middle of a stream,
	 * and a scaler built for the old one reads past the new planes. */
	int sws_src_w;
	int sws_src_h;
	int sws_src_fmt;

	/* ---- Media Source Extensions (nsk_media_open_mse) ----
	 *
	 * No avformat: the store (ffmse.c) holds the coded frames, and the
	 * two decoders here are fed from it by timestamp. `mv`/`ma` are the
	 * tracks in use; the cursors are the dts of the last frame handed to
	 * each decoder, since the sample arrays move under every append and
	 * remove and an index would not stay put. */
	struct nsk_mse *mse;
	int mv;
	int ma;
	unsigned vcfg;          /**< cfg the video decoder was opened for */
	unsigned acfg;
	bool v_started;         /**< v_last_* describe a frame */
	bool v_need_key;
	bool v_seek;            /**< start again from v_target */
	bool v_catchup;         /**< frames before v_target are not shown */
	double v_target;
	double v_from;
	double v_last_dts;
	double v_last_end;
	bool a_started;
	bool a_seek;
	double a_target;
	double a_from;
	double a_last_dts;
	double a_last_end;
	uint8_t *pkt;           /**< one frame, padded as avcodec wants */
	size_t pkt_cap;
};

/* ---- source access ---------------------------------------------------- *
 *
 * avio over the memory buffer. mov's demuxer seeks constantly (the sample
 * tables are at one end of the file and the samples at the other), so the
 * seek callback is not optional -- without it avformat_open_input() fails on
 * anything but a fragmented file.
 */

static int nsk_media_read(void *opaque, uint8_t *buf, int size)
{
	struct nsk_media *m = opaque;
	size_t left = m->len - m->pos;

	if (left == 0) {
		/* Three ends. The real one; the edge of what has arrived so
		 * far, which is EAGAIN -- read_frame_internal() returns that
		 * without flushing the parsers, so the half frame the parser
		 * holds is finished by the next feed rather than emitted
		 * truncated; and the same edge met while opening, where
		 * probing treats EAGAIN as failure. 0 there: avio marks its
		 * eof without a sticky error, and nsk_media_feed() clears
		 * the mark when there is more. */
		if (m->complete) {
			return AVERROR_EOF;
		}
		if (m->opened) {
			return AVERROR(EAGAIN);
		}
		return 0;
	}
	if ((size_t) size > left) {
		size = (int) left;
	}

	memcpy(buf, m->data + m->pos, size);
	m->pos += size;

	return size;
}

static int64_t nsk_media_seek_io(void *opaque, int64_t offset, int whence)
{
	struct nsk_media *m = opaque;
	/* The file's size is what the fetch promised, not what has arrived:
	 * a CBR mp3 with no Xing header gets its duration from
	 * size * 8 / bitrate, and the size of half a download is half a
	 * song. Seeking, on the other hand, can only land on bytes that are
	 * here. */
	int64_t size = (int64_t) (m->total > m->len ? m->total : m->len);
	int64_t base;

	if (whence == AVSEEK_SIZE) {
		return size;
	}

	switch (whence) {
	case SEEK_SET: base = 0; break;
	case SEEK_CUR: base = (int64_t) m->pos; break;
	case SEEK_END: base = size; break;
	default: return -1;
	}

	offset += base;
	if (offset < 0 || offset > (int64_t) m->len) {
		return -1;
	}

	m->pos = (size_t) offset;

	return offset;
}


/* ---- audio ------------------------------------------------------------ */

/**
 * Append \a len bytes of interleaved S16 stereo to the FIFO.
 *
 * Anything that does not fit is dropped, and dropped from the END: the sound
 * already queued is what the clock is running on, and overwriting it would
 * make the picture chase a time that never played. Overflow means the video
 * side stopped asking for frames (a scrolled-away element, a stalled tick),
 * and playback stops making progress anyway.
 */
static void nsk_media_fifo_write(struct nsk_media *m, const uint8_t *data,
		size_t len)
{
	size_t space = NSK_MEDIA_FIFO - m->fifo_len;
	size_t wr;

	if (m->fifo == NULL || len == 0) {
		return;
	}

	if (len > space) {
		len = space;
	}

	wr = (m->fifo_rd + m->fifo_len) % NSK_MEDIA_FIFO;

	if (wr + len <= NSK_MEDIA_FIFO) {
		memcpy(m->fifo + wr, data, len);
	} else {
		size_t first = NSK_MEDIA_FIFO - wr;

		memcpy(m->fifo + wr, data, first);
		memcpy(m->fifo, data + first, len - first);
	}

	m->fifo_len += len;
}


/**
 * Decode one audio packet and queue the samples.
 *
 * \a pkt is consumed as a copy: avcodec_decode_audio4() advances data/size
 * as it goes, and the caller still has to free the original.
 */
static bool nsk_media_swr_for(struct nsk_media *m, const AVFrame *f)
{
	int64_t layout = av_frame_get_channel_layout(f);
	int channels = av_frame_get_channels(f);

	if (layout == 0 ||
			channels != av_get_channel_layout_nb_channels(layout)) {
		layout = av_get_default_channel_layout(channels);
	}

	if (m->swr != NULL && m->swr_rate == f->sample_rate &&
			m->swr_channels == channels &&
			m->swr_layout == layout &&
			m->swr_fmt == (enum AVSampleFormat) f->format) {
		return true;
	}

	if (m->swr != NULL) {
		swr_free(&m->swr);
	}

	m->swr = swr_alloc_set_opts(NULL,
			AV_CH_LAYOUT_STEREO, AV_SAMPLE_FMT_S16, NSK_MEDIA_RATE,
			layout, (enum AVSampleFormat) f->format, f->sample_rate,
			0, NULL);
	if (m->swr == NULL || swr_init(m->swr) < 0) {
		if (m->swr != NULL) {
			swr_free(&m->swr);
		}
		nsk_log("MEDIA swr_init failed\n");
		return false;
	}

	m->swr_rate = f->sample_rate;
	m->swr_channels = channels;
	m->swr_layout = layout;
	m->swr_fmt = (enum AVSampleFormat) f->format;

	return true;
}


static void nsk_media_decode_audio(struct nsk_media *m, AVPacket *pkt)
{
	AVPacket tmp = *pkt;

	if (m->actx == NULL || m->aframe == NULL || m->fifo == NULL) {
		return;
	}

	/* An empty packet is the flush at end of stream: the decoder is
	 * asked again and again until it has nothing more to give. A real
	 * packet is consumed until its bytes run out. */
	for (;;) {
		int got = 0;
		int used = avcodec_decode_audio4(m->actx, m->aframe, &got,
				&tmp);
		int out_max;
		int out;

		if (used < 0) {
			return;
		}

		if (tmp.size > 0) {
			tmp.data += used;
			tmp.size -= used;
		}

		if (got == 0) {
			if (tmp.size == 0) {
				return;
			}
			continue;
		}

		{
			int64_t ts = av_frame_get_best_effort_timestamp(
					m->aframe);
			double end = -1.0;

			if (ts != AV_NOPTS_VALUE &&
					m->aframe->sample_rate > 0) {
				double t = (double) ts * av_q2d(m->atb);

				end = t + (double) m->aframe->nb_samples /
						(double) m->aframe->sample_rate;
			} else if (m->aframe->sample_rate > 0) {
				/* No timestamp on the frame (a raw ADTS
				 * stream, some MP3s): count samples. */
				end = m->apos + (double) m->aframe->nb_samples /
						(double) m->aframe->sample_rate;
			}

			if (m->audio_skip_to > 0.0) {
				/* Whole frames only: an AAC frame is ~21 ms
				 * and cutting one in the middle is not worth
				 * the arithmetic. */
				if (end >= 0.0 && end <= m->audio_skip_to) {
					if (tmp.size == 0 && pkt->size != 0) {
						return;
					}
					continue;
				}
				m->audio_skip_to = 0.0;
			}

			if (end >= 0.0) {
				m->apos = end;
			}
		}

		if (nsk_media_swr_for(m, m->aframe) == false) {
			return;
		}

		/* Worst case for the rate change, plus the resampler's own
		 * delay line. */
		out_max = (int) av_rescale_rnd(
				swr_get_delay(m->swr, m->aframe->sample_rate) +
					m->aframe->nb_samples,
				NSK_MEDIA_RATE, m->aframe->sample_rate,
				AV_ROUND_UP);

		if ((size_t) out_max * NSK_MEDIA_FRAME_BYTES > m->swr_cap) {
			size_t want = (size_t) out_max * NSK_MEDIA_FRAME_BYTES;
			uint8_t *grown = realloc(m->swr_buf, want);

			if (grown == NULL) {
				return;
			}
			m->swr_buf = grown;
			m->swr_cap = want;
		}

		out = swr_convert(m->swr, &m->swr_buf, out_max,
				(const uint8_t **) m->aframe->extended_data,
				m->aframe->nb_samples);
		if (out > 0) {
			nsk_media_fifo_write(m, m->swr_buf,
					(size_t) out * NSK_MEDIA_FRAME_BYTES);
		}

		/* A real packet is done once its bytes are; the flush goes
		 * round again until the decoder answers with no frame. */
		if (tmp.size == 0 && pkt->size != 0) {
			return;
		}
	}
}


/**
 * Open the audio track, if there is one this build can decode.
 *
 * A failure here is never fatal: the video plays silently.
 */
static void nsk_media_open_audio(struct nsk_media *m)
{
	AVCodec *codec = NULL;
	char lb[96];

	m->astream = av_find_best_stream(m->fmt, AVMEDIA_TYPE_AUDIO, -1, -1,
			&codec, 0);
	if (m->astream < 0 || codec == NULL) {
		return;
	}

	m->actx = m->fmt->streams[m->astream]->codec;
	m->actx->thread_count = 1;

	if (avcodec_open2(m->actx, codec, NULL) < 0) {
		m->actx = NULL;
		m->astream = -1;
		return;
	}
	m->atb = m->fmt->streams[m->astream]->time_base;

	m->aframe = av_frame_alloc();
	if (m->aframe == NULL) {
		goto give_up;
	}

	m->fifo = malloc(NSK_MEDIA_FIFO);
	if (m->fifo == NULL) {
		goto give_up;
	}

	snprintf(lb, sizeof lb, "MEDIA audio %s %dHz %dch -> 48000 stereo\n",
		 codec->name != NULL ? codec->name : "?",
		 m->actx->sample_rate, m->actx->channels);
	nsk_log(lb);

	return;

give_up:
	if (m->aframe != NULL) {
		av_frame_free(&m->aframe);
	}
	avcodec_close(m->actx);
	m->actx = NULL;
	m->astream = -1;
}


/* exported function documented in kolibri_media.h */
bool nsk_media_has_audio(const struct nsk_media *m)
{
	/* An MSE player opens its decoder on the first frame, but has sound
	 * as soon as it has taken up an audio track. */
	if (m != NULL && m->mse != NULL) {
		return m->ma >= 0 && m->fifo != NULL;
	}
	return m != NULL && m->actx != NULL && m->fifo != NULL;
}


/* exported function documented in kolibri_media.h */
bool nsk_media_audio_start(struct nsk_media *m, double at)
{
	static int sound_version = -1;
	char lb[96];
	int err;

	if (nsk_media_has_audio(m) == false) {
		return false;
	}

	if (m->snd == 0) {
		if (sound_version < 0) {
			int v = 0;

			if (InitSound(&v) != 0) {
				nsk_log("MEDIA no sound service\n");
				sound_version = 0;
				return false;
			}
			sound_version = v;
		}
		if (sound_version == 0) {
			return false;
		}

		err = CreateBuffer(PCM_2_16_48 | PCM_OUT, 0, &m->snd);
		if (err != 0 || m->snd == 0) {
			snprintf(lb, sizeof lb,
				 "MEDIA CreateBuffer failed err=%d\n", err);
			nsk_log(lb);
			m->snd = 0;
			return false;
		}

		SetVolume(m->snd, 0, 0);
	}

	/* The timestamp the device reports is media time, not device time,
	 * once the base is set -- which is what makes it usable as the clock
	 * straight after a seek. The driver keeps both in MILLISECONDS
	 * (infinity.asm .snd_gettimestamp: samples / 48 + base); fplay's
	 * get_master_clock() is in ms for the same reason. */
	SetTimeBase(m->snd, at * 1000.0);

	/* There is no PlayBuffer() for a waveout stream: the driver refuses
	 * it (play_buffer: `test PCM_OUT / jnz .fail`) because the first
	 * WaveOut() is what starts the device. So starting IS feeding. A
	 * stream that was reset (paused, seeked) is in SND_STOP, and the
	 * driver's wave_out re-primes its ring on the way in. */
	m->snd_playing = true;
	nsk_media_audio_feed(m);

	return true;
}


/* exported function documented in kolibri_media.h */
void nsk_media_audio_stop(struct nsk_media *m)
{
	if (m == NULL || m->snd == 0) {
		return;
	}

	/* StopBuffer() is for static and ring streams only (the driver
	 * fails it on PCM_OUT); ResetBuffer() is what stops a waveout stream
	 * -- flags to SND_STOP and the ring emptied. Whatever was queued is
	 * dropped, so the caller must re-seek to where the clock stopped or
	 * the next start plays sound from up to a third of a second ahead of
	 * the picture. */
	ResetBuffer(m->snd, 0);
	m->snd_playing = false;

	/* The FIFO's contents came after the ring's, so they are just as
	 * stale. */
	m->fifo_rd = 0;
	m->fifo_len = 0;
}


/* exported function documented in kolibri_media.h */
void nsk_media_audio_feed(struct nsk_media *m)
{
	int room = 0;

	if (m == NULL || m->snd == 0 || m->fifo == NULL) {
		return;
	}

	if (GetBufferFree(m->snd, &room) != 0) {
		return;
	}

	while (room >= NSK_MEDIA_FRAME_BYTES && m->fifo_len > 0) {
		size_t run = NSK_MEDIA_FIFO - m->fifo_rd;
		size_t chunk = m->fifo_len;

		if (chunk > run) {
			chunk = run;             /* stop at the wrap */
		}
		if (chunk > (size_t) room) {
			chunk = (size_t) room;
		}
		chunk -= chunk % NSK_MEDIA_FRAME_BYTES;
		if (chunk == 0) {
			break;
		}

		/* WaveOut() blocks when the buffer is full, which is why the
		 * free-space query above bounds every write: this must never
		 * be the reason the browser stops answering. */
		if (WaveOut(m->snd, m->fifo + m->fifo_rd, (int) chunk) != 0) {
			break;
		}

		m->fifo_rd = (m->fifo_rd + chunk) % NSK_MEDIA_FIFO;
		m->fifo_len -= chunk;
		room -= (int) chunk;
	}
}


/* exported function documented in kolibri_media.h */
double nsk_media_audio_clock(struct nsk_media *m)
{
	double ts = -1.0;

	if (m == NULL || m->snd == 0 || m->snd_playing == false) {
		return -1.0;
	}

	if (GetTimeStamp(m->snd, &ts) != 0) {
		return -1.0;
	}

	/* Milliseconds from the driver (see nsk_media_audio_start). */
	return ts / 1000.0;
}


/* ---- setup ------------------------------------------------------------ *
 *
 * nsk_media_can_play() is not here: the browser answers canPlayType() from
 * the type alone (kolibri_media.c), without loading this DLL.
 */

static void nsk_media_init_once(void)
{
	static bool done = false;

	if (done == false) {
		av_register_all();
		avcodec_register_all();
		/* ffmpeg logs to stderr, which on this port goes to the debug
		 * board a character at a time. Errors only. */
		av_log_set_level(AV_LOG_ERROR);
		done = true;
	}
}


/**
 * Open the second decoder that a WebM alpha track needs.
 *
 * The alpha frames are the same codec, the same size and the same extradata
 * as the colour ones -- they are literally another encode of the same clip --
 * so the context is a copy of the one already open. Failing here is not fatal
 * to the video: has_alpha stays false and the clip plays opaque, which is
 * what happened before any of this existed.
 */
static void nsk_media_open_alpha(struct nsk_media *m, AVCodec *codec)
{
	AVStream *st = m->fmt->streams[m->vstream];
	AVDictionaryEntry *e;

	/* The demuxer exports the track's AlphaMode as a metadata tag; that
	 * is the container saying every block carries an alpha frame. Opening
	 * the decoder on a track without it would cost a context per video on
	 * every page for nothing. */
	e = av_dict_get(st->metadata, "alpha_mode", NULL, 0);
	if (e == NULL || e->value == NULL || strcmp(e->value, "1") != 0) {
		return;
	}

	m->vctx_a = avcodec_alloc_context3(codec);
	if (m->vctx_a == NULL) {
		return;
	}

	if (avcodec_copy_context(m->vctx_a, m->vctx) < 0) {
		avcodec_free_context(&m->vctx_a);
		return;
	}

	m->vctx_a->thread_count = 1;
	m->vctx_a->skip_loop_filter = AVDISCARD_ALL;
	m->vctx_a->flags2 |= AV_CODEC_FLAG2_FAST;

	if (avcodec_open2(m->vctx_a, codec, NULL) < 0) {
		avcodec_free_context(&m->vctx_a);
		return;
	}

	m->frame_a = av_frame_alloc();
	if (m->frame_a == NULL) {
		avcodec_close(m->vctx_a);
		avcodec_free_context(&m->vctx_a);
		return;
	}

	m->has_alpha = true;
}


static struct nsk_media *nsk_media_open_common(const uint8_t *data,
		size_t len, size_t total, bool complete)
{
	struct nsk_media *m;
	AVCodec *codec = NULL;
	unsigned char *iobuf;
	char lb[128];
	int err;

	if (data == NULL || len == 0) {
		return NULL;
	}

	nsk_media_init_once();

	m = calloc(1, sizeof(*m));
	if (m == NULL) {
		return NULL;
	}

	m->data = data;
	m->len = len;
	m->total = total;
	m->complete = complete;
	m->vstream = -1;
	m->astream = -1;

	iobuf = av_malloc(NSK_MEDIA_IO_BUF);
	if (iobuf == NULL) {
		free(m);
		return NULL;
	}

	m->io = avio_alloc_context(iobuf, NSK_MEDIA_IO_BUF, 0, m,
			nsk_media_read, NULL, nsk_media_seek_io);
	if (m->io == NULL) {
		av_free(iobuf);
		free(m);
		return NULL;
	}

	m->fmt = avformat_alloc_context();
	if (m->fmt == NULL) {
		goto fail;
	}
	m->fmt->pb = m->io;
	m->fmt->flags |= AVFMT_FLAG_CUSTOM_IO;

	/* Keep packet side data as side data.
	 *
	 * Without this, read_frame_internal() calls
	 * av_packet_merge_side_data() on the way out of av_read_frame(): the
	 * side data is appended to the packet's own buffer with a five-byte
	 * header and a marker, side_data_elems goes back to zero, and
	 * av_packet_get_side_data() finds nothing. Which is exactly what
	 * happened to WebM alpha -- the demuxer built the BlockAdditional side
	 * data for every packet (verified on the host: additional_size=1582,
	 * id=1 on airbnb's house-twirl.webm) and this call then hid it, so
	 * every transparent icon rendered as a black square.
	 *
	 * The merged form is a legacy of decoders that split it again
	 * themselves; ffmpeg made keeping it the only behaviour a few releases
	 * later. Nothing here reads a merged packet. */
	m->fmt->flags |= AVFMT_FLAG_KEEP_SIDE_DATA;

	/* Name the container when the bytes already say what it is.
	 *
	 * Which demuxer gets a file is decided by probe scores, and a
	 * permissive demuxer can take it away from the right one. Enabling
	 * mpegtsraw for HLS did exactly that to a fragmented MP4: it opened
	 * without error and with no streams at all, so the failure surfaced
	 * three calls later as "no video stream". mpegtsraw is gone again,
	 * but the lesson stands -- when the first box is ftyp/styp/moov this
	 * is an MP4 and there is nothing to probe for.
	 */
	{
		AVInputFormat *want = NULL;

		if (len > 12 && (memcmp(data + 4, "ftyp", 4) == 0 ||
				 memcmp(data + 4, "styp", 4) == 0 ||
				 memcmp(data + 4, "moov", 4) == 0)) {
			want = av_find_input_format("mp4");
		}

		err = avformat_open_input(&m->fmt, NULL, want, NULL);
	}
	if (err < 0) {
		/* avformat_open_input() frees the context on failure, so
		 * there is nothing left to close below. */
		m->fmt = NULL;
		snprintf(lb, sizeof lb, "MEDIA open failed err=%d len=%u\n",
			 err, (unsigned) len);
		nsk_log(lb);
		goto fail;
	}

	/* Fragmented MP4 assembled from DASH segments needs room here. The
	 * init segment's moov carries no samples at all, and these streams
	 * are avc3, which keeps the parameter sets in the bitstream rather
	 * than in avcC -- so nothing can be said about the video until the
	 * first fragment has been read. The default probe gives up long
	 * before that and answers "no stream info" for a file that is
	 * perfectly playable. The whole thing is already in memory, so a
	 * generous probe costs no I/O. Set through av_opt so it works
	 * whichever of probesize/probesize2 this ffmpeg calls it.
	 */
	if (complete) {
		av_opt_set_int(m->fmt, "probesize", 32 * 1024 * 1024, 0);
		av_opt_set_int(m->fmt, "analyzeduration", 10 * AV_TIME_BASE,
			       0);
	} else {
		/* Half a download: the probe must stop short of the edge.
		 * Running into it while find_stream_info reads would flush
		 * the parser and emit whatever half frame it held (see
		 * nsk_media_read()). An mp3 parser has its parameters from
		 * the first frame, so half of what is here is plenty. */
		av_opt_set_int(m->fmt, "probesize", (int64_t) (len / 2), 0);
		av_opt_set_int(m->fmt, "analyzeduration", AV_TIME_BASE, 0);
	}

	/* A partial answer is not a failure. find_stream_info reports an
	 * error if it could not fill in EVERY stream -- an audio track it
	 * could not parse is enough -- while still having found the video
	 * perfectly well. What actually matters is whether there is a video
	 * stream with a size, and the checks below ask exactly that. */
	snprintf(lb, sizeof lb, "MEDIA container=%s len=%u\n",
		 (m->fmt->iformat != NULL &&
		  m->fmt->iformat->name != NULL) ?
			 m->fmt->iformat->name : "?", (unsigned) len);
	nsk_log(lb);

	err = avformat_find_stream_info(m->fmt, NULL);
	if (err < 0) {
		snprintf(lb, sizeof lb,
			 "MEDIA stream info incomplete err=%d, continuing\n",
			 err);
		nsk_log(lb);
	}

	/* From here the edge of the data is a stall, not an end. */
	m->opened = true;

	m->vstream = av_find_best_stream(m->fmt, AVMEDIA_TYPE_VIDEO, -1, -1,
			&codec, 0);
	/* Cover art is not video. An MP3 with an ID3 APIC frame demuxes as
	 * a one-packet mjpeg stream flagged ATTACHED_PIC, and best_stream
	 * hands it back when it is the only picture there is. Opened as
	 * video, bandcamp's box-less <audio> became a 700x700 clip that was
	 * "hidden" a second later and never made a sound. */
	if (m->vstream >= 0 && (m->fmt->streams[m->vstream]->disposition &
				AV_DISPOSITION_ATTACHED_PIC) != 0) {
		nsk_log("MEDIA picture stream is cover art, sound only\n");
		m->vstream = -1;
		codec = NULL;
	}
	if (m->vstream >= 0 && codec != NULL && complete == false) {
		/* Sound was promised and a picture arrived. The video path
		 * decodes its first frame at open and paces by it; that is
		 * not done on a partial file. Fail now, and the caller opens
		 * the ordinary way once the fetch is done. */
		nsk_log("MEDIA stream open: has video, waiting for all of it\n");
		goto fail;
	}
	if (m->vstream < 0 || codec == NULL) {
		/* No picture. An <audio> element's MP3, or a container that
		 * only carries sound: playable all the same, as long as the
		 * sound track is one this build decodes. */
		m->vstream = -1;
		nsk_media_open_audio(m);
		if (nsk_media_has_audio(m) == false) {
			nsk_log("MEDIA no video or audio stream\n");
			goto fail;
		}
		m->audio_only = true;

		if (m->fmt->duration != AV_NOPTS_VALUE) {
			m->duration = (double) m->fmt->duration / AV_TIME_BASE;
		} else {
			AVStream *st = m->fmt->streams[m->astream];

			if (st->duration != AV_NOPTS_VALUE) {
				m->duration = (double) st->duration *
						av_q2d(st->time_base);
			}
		}

		snprintf(lb, sizeof lb,
			 "MEDIA open audio-only dur=%d.%02ds\n",
			 (int) m->duration,
			 (int) ((m->duration - (int) m->duration) * 100));
		nsk_log(lb);

		return m;
	}

	m->vctx = m->fmt->streams[m->vstream]->codec;
	/* This ffmpeg is built --disable-pthreads, so frame threading is not
	 * available; say so rather than let the decoder discover it. */
	m->vctx->thread_count = 1;
	/* Software H.264 on an emulated CPU decodes 1080p at a few frames a
	 * second, and the picture is going into a box a few hundred pixels
	 * wide. The in-loop deblocking filter is a large share of that time
	 * and its absence is invisible at that size; FAST allows the other
	 * non-conforming shortcuts. */
	m->vctx->skip_loop_filter = AVDISCARD_ALL;
	m->vctx->flags2 |= AV_CODEC_FLAG2_FAST;

	if (avcodec_open2(m->vctx, codec, NULL) < 0) {
		nsk_log("MEDIA codec open failed\n");
		m->vctx = NULL;
		goto fail;
	}
	m->vtb = m->fmt->streams[m->vstream]->time_base;

	m->frame = av_frame_alloc();
	if (m->frame == NULL) {
		goto fail;
	}

	nsk_media_open_alpha(m, codec);

	nsk_media_open_audio(m);

	m->width = m->vctx->width;
	m->height = m->vctx->height;
	if (m->fmt->duration != AV_NOPTS_VALUE) {
		m->duration = (double) m->fmt->duration / AV_TIME_BASE;
	}

	snprintf(lb, sizeof lb,
		 "MEDIA open %dx%d dur=%d.%02ds codec=%s%s\n",
		 m->width, m->height, (int) m->duration,
		 (int) ((m->duration - (int) m->duration) * 100),
		 codec->name != NULL ? codec->name : "?",
		 m->has_alpha ? " +alpha" : "");
	nsk_log(lb);

	if (m->width <= 0 || m->height <= 0) {
		goto fail;
	}

	return m;

fail:
	nsk_media_close(m);
	return NULL;
}


/* exported function documented in kolibri_media.h */
struct nsk_media *nsk_media_open(const uint8_t *data, size_t len)
{
	return nsk_media_open_common(data, len, len, true);
}


/* exported function documented in kolibri_media.h */
struct nsk_media *nsk_media_open_stream(const uint8_t *data, size_t len,
		size_t total)
{
	return nsk_media_open_common(data, len, total, false);
}


/* exported function documented in kolibri_media.h */
void nsk_media_feed(struct nsk_media *m, const uint8_t *data, size_t len,
		bool complete)
{
	if (m == NULL || data == NULL || len < m->len) {
		return;
	}

	m->data = data;
	m->len = len;
	m->complete = complete;

	/* avio remembered running out (fill_buffer() does nothing once
	 * eof_reached is set, and avio_read() answers a sticky error).
	 * There is more now, or the real end to report: let it ask again.
	 * The bytes it already buffered are copies and stay good; the
	 * next read carries on from m->pos. */
	if (m->io != NULL && (m->pos < m->len || complete)) {
		m->io->eof_reached = 0;
		m->io->error = 0;
	}
}


/* exported function documented in kolibri_media.h */
void nsk_media_close(struct nsk_media *m)
{
	if (m == NULL) {
		return;
	}

	if (m->snd != 0) {
		ResetBuffer(m->snd, 0);
		DestroyBuffer(m->snd);
		m->snd = 0;
	}
	if (m->mse != NULL) {
		/* The decoders are this player's own, not a stream's; the
		 * store is the browser's. */
		if (m->actx != NULL) {
			avcodec_free_context(&m->actx);
		}
		if (m->vctx != NULL) {
			avcodec_free_context(&m->vctx);
		}
		free(m->pkt);
		m->pkt = NULL;
	}
	if (m->swr != NULL) {
		swr_free(&m->swr);
	}
	if (m->actx != NULL) {
		avcodec_close(m->actx);
	}
	if (m->aframe != NULL) {
		av_frame_free(&m->aframe);
	}
	free(m->fifo);
	free(m->swr_buf);

	if (m->vctx_a != NULL) {
		avcodec_close(m->vctx_a);
		avcodec_free_context(&m->vctx_a);
	}
	if (m->frame_a != NULL) {
		av_frame_free(&m->frame_a);
	}
	if (m->sws_a != NULL) {
		sws_freeContext(m->sws_a);
		m->sws_a = NULL;
	}
	free(m->abuf);
	m->abuf = NULL;

	if (m->sws != NULL) {
		sws_freeContext(m->sws);
	}
	if (m->frame != NULL) {
		av_frame_free(&m->frame);
	}
	if (m->vctx != NULL) {
		avcodec_close(m->vctx);
	}
	if (m->fmt != NULL) {
		/* Custom IO: the context is ours, so avformat must not free
		 * it -- clear pb first (avformat_close_input() would call
		 * avio_close() on it otherwise). */
		m->fmt->pb = NULL;
		avformat_close_input(&m->fmt);
	}
	if (m->io != NULL) {
		av_free(m->io->buffer);
		av_free(m->io);
	}

	free(m);
}


static const struct nsk_mse_cfg *mse_video_cfg(const struct nsk_media *m);

int nsk_media_width(const struct nsk_media *m)
{
	if (m != NULL && m->mse != NULL) {
		const struct nsk_mse_cfg *cfg = mse_video_cfg(m);

		return cfg != NULL ? cfg->width : 0;
	}
	return m != NULL ? m->width : 0;
}

int nsk_media_height(const struct nsk_media *m)
{
	if (m != NULL && m->mse != NULL) {
		const struct nsk_mse_cfg *cfg = mse_video_cfg(m);

		return cfg != NULL ? cfg->height : 0;
	}
	return m != NULL ? m->height : 0;
}

double nsk_media_duration(const struct nsk_media *m)
{
	if (m != NULL && m->mse != NULL) {
		return m->mse->duration;
	}
	return m != NULL ? m->duration : 0.0;
}

double nsk_media_position(const struct nsk_media *m)
{
	return m != NULL ? m->position : 0.0;
}

bool nsk_media_ended(const struct nsk_media *m)
{
	if (m == NULL) {
		return true;
	}

	/* A MediaSource is over only once the page has said so: running out
	 * of frames before endOfStream() is waiting for the next append. */
	if (m->mse != NULL && m->mse->eos == false) {
		return false;
	}

	if (m->audio_only || (m->mse != NULL && m->mv < 0)) {
		/* Over when the file has been read, the FIFO is empty and the
		 * device has played what it was given: the last write left up
		 * to a third of a second in its ring, and cutting that off is
		 * the end of every song going missing. Without a device the
		 * FIFO is all there is. */
		if (m->eof == false || m->fifo_len > 0) {
			return false;
		}
		if (m->snd != 0 && m->snd_playing) {
			double ts = 0.0;

			if (GetTimeStamp(m->snd, &ts) == 0 &&
					ts / 1000.0 < m->apos - 0.05) {
				return false;
			}
		}
		return true;
	}

	return m->ended;
}


/* ---- decode ----------------------------------------------------------- */

/**
 * Decode the alpha frame that came attached to \a pkt, if there is one.
 *
 * The side data is the BlockAdditional payload with its 8-byte BlockAddID in
 * front; id 1 is the alpha channel and nothing else is defined for video.
 * Neither VP8 nor VP9 in WebM delays output, so the frame this produces is
 * the mate of the colour frame the same packet just produced -- there is no
 * queue to keep them paired through.
 *
 * A failure clears have_alpha rather than the whole video: one undecodable
 * alpha frame should cost transparency for that frame, not the clip.
 */
static void nsk_media_decode_alpha(struct nsk_media *m, AVPacket *pkt)
{
	uint8_t *side;
	int side_size = 0;
	AVPacket apkt;
	int got = 0;

	m->have_alpha = false;

	if (m->has_alpha == false) {
		return;
	}

	side = av_packet_get_side_data(pkt,
			AV_PKT_DATA_MATROSKA_BLOCKADDITIONAL, &side_size);
	if (side == NULL || side_size <= 8 || AV_RB64(side) != 1) {
		return;
	}

	av_init_packet(&apkt);
	apkt.data = side + 8;
	apkt.size = side_size - 8;
	apkt.flags = pkt->flags;

	if (avcodec_decode_video2(m->vctx_a, m->frame_a, &got, &apkt) < 0 ||
			got == 0) {
		return;
	}

	/* The alpha frame has to cover the picture it masks; a smaller one
	 * would be read past the end when it is scaled. */
	if (m->frame_a->data[0] == NULL ||
			m->frame_a->width < m->vctx->width ||
			m->frame_a->height < m->vctx->height) {
		return;
	}

	m->have_alpha = true;
}


/**
 * Decode exactly one more frame into m->frame.
 *
 * \return true if a frame came out, false at end of stream
 */
static bool nsk_media_decode_one(struct nsk_media *m)
{
	AVPacket pkt;
	int got = 0;

	while (got == 0) {
		av_init_packet(&pkt);
		pkt.data = NULL;
		pkt.size = 0;

		if (av_read_frame(m->fmt, &pkt) < 0) {
			/* Flush: a decoder holds frames back (B-frames, and
			 * the one-frame delay every H.264 stream has), and
			 * without this the tail of every video is missing. */
			av_init_packet(&pkt);
			pkt.data = NULL;
			pkt.size = 0;

			if (avcodec_decode_video2(m->vctx, m->frame, &got,
					&pkt) < 0 || got == 0) {
				/* The decoder unrefs the frame on entry: what
				 * have_frame described is gone, and a render
				 * after this (the box resized once the clip
				 * ended) handed sws_scale NULL planes. */
				m->have_frame = false;
				m->ended = true;
				return false;
			}
			/* Nothing was flushed out of the alpha decoder to
			 * go with it, and last frame's mask is not this
			 * frame's. */
			m->have_alpha = false;
			break;
		}

		if (pkt.stream_index == m->vstream) {
			if (avcodec_decode_video2(m->vctx, m->frame, &got,
					&pkt) < 0) {
				av_free_packet(&pkt);
				m->have_frame = false;	/* unref'd on entry */
				m->ended = true;
				return false;
			}
			if (got != 0) {
				nsk_media_decode_alpha(m, &pkt);
			}
		} else if (pkt.stream_index == m->astream) {
			nsk_media_decode_audio(m, &pkt);
		}

		av_free_packet(&pkt);
	}

	{
		int64_t ts = av_frame_get_best_effort_timestamp(m->frame);

		if (ts != AV_NOPTS_VALUE) {
			m->position = (double) ts * av_q2d(m->vtb);
		}
	}

	m->have_frame = true;

	return true;
}


/**
 * The audio-only decode step: keep the FIFO filled to \a upto plus a lead.
 *
 * There is no frame to stop at, so this reads packets until the sound track
 * has been decoded NSK_MEDIA_AUDIO_AHEAD past the clock, the FIFO is three
 * quarters full, or the file is out of packets. The bound on iterations is
 * the same courtesy the video path pays the browser's thread: this runs on
 * it, and an MP3 frame is 26 ms, so 96 of them is well over two seconds of
 * material -- more than the FIFO holds anyway.
 *
 * \return true if any packet was decoded
 */
static bool nsk_media_advance_audio(struct nsk_media *m, double upto)
{
	AVPacket pkt;
	bool got = false;
	int guard = 0;

	upto += NSK_MEDIA_AUDIO_AHEAD;

	while (guard++ < 96 && m->eof == false && m->apos < upto &&
			m->fifo_len < NSK_MEDIA_FIFO - NSK_MEDIA_FIFO / 4) {
		av_init_packet(&pkt);
		pkt.data = NULL;
		pkt.size = 0;

		int ret = av_read_frame(m->fmt, &pkt);

		if (ret == AVERROR(EAGAIN)) {
			/* The edge of a download still arriving: not the end,
			 * and nothing to flush -- the parser keeps its half
			 * frame for the bytes that come next. */
			if (m->stalls++ == 0) {
				char lb[80];

				snprintf(lb, sizeof lb,
					 "MEDIA stall at %uK of %uK\n",
					 (unsigned) (m->len >> 10),
					 (unsigned) (m->total >> 10));
				nsk_log(lb);
			}
			break;
		}
		if (ret < 0) {
			/* Flush what the decoder holds back. */
			av_init_packet(&pkt);
			pkt.data = NULL;
			pkt.size = 0;
			nsk_media_decode_audio(m, &pkt);
			m->eof = true;
			break;
		}

		if (pkt.stream_index == m->astream) {
			nsk_media_decode_audio(m, &pkt);
			got = true;
		}

		av_free_packet(&pkt);
	}

	/* position() is "how far the decoder has got", which for sound is the
	 * end of what has been queued. The clock the browser shows is the
	 * device's own (audio_clock), not this. */
	m->position = m->apos;

	return got;
}


static bool mse_advance(struct nsk_media *m, double upto);

/* exported function documented in kolibri_media.h */
bool nsk_media_advance(struct nsk_media *m, double upto)
{
	bool got = false;
	int guard = 0;

	if (m == NULL) {
		return false;
	}

	if (m->mse != NULL) {
		return mse_advance(m, upto);
	}

	if (m->audio_only) {
		return nsk_media_advance_audio(m, upto);
	}

	if (m->ended) {
		return false;
	}

	/* Catch up, but never spend an unbounded amount of time here: this
	 * runs on the browser's own thread, and a video that decodes slower
	 * than it plays would otherwise never give the UI a turn again. 16
	 * frames is half a second of 30fps material; falling further behind
	 * than that is dropped rather than chased. */
	while (guard++ < 16) {
		if (m->have_frame && m->position >= upto) {
			break;
		}
		if (nsk_media_decode_one(m) == false) {
			break;
		}
		got = true;
	}

	return got;
}


/**
 * Pixel format for a destination byte order.
 *
 * Both the ffmpeg names and NetSurf's are byte-order-in-memory, so this is a
 * straight mapping -- with one wrinkle: ffmpeg's ARGB/ABGR write the alpha
 * byte, RGB0/0RGB do not. The bitmap is created opaque and the alpha byte is
 * meaningless, but writing 0 there would make it transparent on the frontends
 * that do read it, so the alpha-writing forms are the ones used.
 */
static enum AVPixelFormat nsk_media_avfmt(enum nsk_media_layout layout)
{
	switch (layout) {
	case NSK_MEDIA_RGBA: return AV_PIX_FMT_RGBA;
	case NSK_MEDIA_BGRA: return AV_PIX_FMT_BGRA;
	case NSK_MEDIA_ARGB: return AV_PIX_FMT_ARGB;
	case NSK_MEDIA_ABGR: return AV_PIX_FMT_ABGR;
	}

	return AV_PIX_FMT_RGBA;
}


/**
 * Where the alpha byte sits in a pixel of \a layout.
 *
 * The names are byte order in memory, so this is the first byte for the two
 * that lead with A and the last for the two that trail with it.
 */
static int nsk_media_alpha_off(enum nsk_media_layout layout)
{
	switch (layout) {
	case NSK_MEDIA_ARGB:
	case NSK_MEDIA_ABGR:
		return 0;
	case NSK_MEDIA_RGBA:
	case NSK_MEDIA_BGRA:
		break;
	}

	return 3;
}


/**
 * Replace the frame buffer's alpha bytes with the decoded alpha plane.
 *
 * The plane is the alpha frame's luma, at the video's own size, and it is
 * taken as full-range 0..255 -- which is what the WebM alpha writers produce
 * and what every player reads. It is scaled to the buffer through a scaler of
 * its own because the buffer is whatever size the box is drawn at.
 *
 * The colour is straight, not premultiplied, which is what NetSurf's plotters
 * composite: checked against libvpx's own output on airbnb's house-twirl.webm,
 * where every half-transparent pixel decodes to the same RGB either way. Only
 * the fully transparent ones come out black, and their colour is not read.
 * So there is nothing to undo here -- the alpha byte is all that is missing.
 */
static void nsk_media_render_alpha(struct nsk_media *m, uint8_t *dst,
		int stride, int dst_w, int dst_h,
		enum nsk_media_layout layout)
{
	uint8_t *planes[4] = { NULL, NULL, NULL, NULL };
	int strides[4] = { 0, 0, 0, 0 };
	int off, x, y;

	if (m->has_alpha == false || m->have_alpha == false) {
		return;
	}

	if (m->abuf == NULL || m->abuf_w != dst_w || m->abuf_h != dst_h) {
		free(m->abuf);
		m->abuf = malloc((size_t) dst_w * dst_h);
		if (m->abuf == NULL) {
			m->abuf_w = 0;
			m->abuf_h = 0;
			return;
		}
		m->abuf_w = dst_w;
		m->abuf_h = dst_h;

		if (m->sws_a != NULL) {
			sws_freeContext(m->sws_a);
			m->sws_a = NULL;
		}
	}

	/* The alpha frame was checked against the picture size when it was
	 * decoded; the picture may have grown since. */
	if (m->frame_a->width < m->vctx->width ||
	    m->frame_a->height < m->vctx->height)
		return;

	if (m->sws_a != NULL && (m->sws_a_src_w != m->vctx->width ||
				 m->sws_a_src_h != m->vctx->height)) {
		sws_freeContext(m->sws_a);
		m->sws_a = NULL;
	}

	if (m->sws_a == NULL) {
		m->sws_a_src_w = m->vctx->width;
		m->sws_a_src_h = m->vctx->height;
		m->sws_a = sws_getContext(m->vctx->width, m->vctx->height,
				AV_PIX_FMT_GRAY8, dst_w, dst_h,
				AV_PIX_FMT_GRAY8, SWS_FAST_BILINEAR,
				NULL, NULL, NULL);
		if (m->sws_a == NULL) {
			return;
		}
	}

	planes[0] = m->abuf;
	strides[0] = dst_w;

	sws_scale(m->sws_a, (const uint8_t * const *) m->frame_a->data,
			m->frame_a->linesize, 0, m->vctx->height,
			planes, strides);

	off = nsk_media_alpha_off(layout);

	for (y = 0; y < dst_h; y++) {
		const uint8_t *src = m->abuf + (size_t) y * dst_w;
		uint8_t *row = dst + (size_t) y * stride + off;

		for (x = 0; x < dst_w; x++) {
			row[x * 4] = src[x];
		}
	}
}


/* exported function documented in kolibri_media.h */
bool nsk_media_render(struct nsk_media *m, uint8_t *dst, int stride,
		int dst_w, int dst_h, enum nsk_media_layout layout)
{
	enum AVPixelFormat want = nsk_media_avfmt(layout);
	uint8_t *planes[4] = { NULL, NULL, NULL, NULL };
	int strides[4] = { 0, 0, 0, 0 };

	if (m == NULL || m->have_frame == false || dst == NULL ||
			m->frame == NULL || m->frame->data[0] == NULL ||
			dst_w <= 0 || dst_h <= 0) {
		return false;
	}

	/* The frame's own size and format, not the codec context's: they are
	 * the same for a file, but an MSE decoder is reopened on every
	 * quality switch. */
	if (m->frame->width <= 0 || m->frame->height <= 0 ||
			m->frame->format < 0) {
		return false;
	}

	if (m->sws == NULL || m->sws_w != dst_w || m->sws_h != dst_h ||
			m->sws_fmt != want ||
			m->sws_src_w != m->frame->width ||
			m->sws_src_h != m->frame->height ||
			m->sws_src_fmt != m->frame->format) {
		if (m->sws != NULL) {
			sws_freeContext(m->sws);
		}
		/* SWS_FAST_BILINEAR, not SWS_BILINEAR: this runs once per
		 * painted frame on a CPU that is also decoding, and the
		 * difference is visible in the frame rate, not the picture. */
		m->sws = sws_getContext(m->frame->width, m->frame->height,
				(enum AVPixelFormat) m->frame->format,
				dst_w, dst_h, want,
				SWS_FAST_BILINEAR, NULL, NULL, NULL);
		if (m->sws == NULL) {
			nsk_log("MEDIA sws_getContext failed\n");
			return false;
		}
		m->sws_w = dst_w;
		m->sws_h = dst_h;
		m->sws_fmt = want;
		m->sws_src_w = m->frame->width;
		m->sws_src_h = m->frame->height;
		m->sws_src_fmt = m->frame->format;
	}

	planes[0] = dst;
	strides[0] = stride;

	sws_scale(m->sws, (const uint8_t * const *) m->frame->data,
			m->frame->linesize, 0, m->frame->height,
			planes, strides);

	/* sws writes 0xff into the alpha byte of every pixel, so an opaque
	 * clip is already right and this only has to run for the other kind.
	 */
	nsk_media_render_alpha(m, dst, stride, dst_w, dst_h, layout);

	return true;
}


/* exported function documented in kolibri_media.h */
bool nsk_media_has_alpha(const struct nsk_media *m)
{
	return m != NULL && m->has_alpha;
}


static void mse_seek(struct nsk_media *m, double secs);

/* exported function documented in kolibri_media.h */
bool nsk_media_seek(struct nsk_media *m, double secs)
{
	int64_t ts;

	if (m != NULL && m->mse != NULL) {
		mse_seek(m, secs);
		if (m->snd != 0) {
			bool was = m->snd_playing;

			nsk_media_audio_stop(m);
			if (was) {
				nsk_media_audio_start(m, secs);
			}
		}
		return true;
	}

	if (m == NULL || m->fmt == NULL) {
		return false;
	}

	ts = (int64_t) (secs * AV_TIME_BASE);

	if (av_seek_frame(m->fmt, -1, ts, AVSEEK_FLAG_BACKWARD) < 0) {
		return false;
	}

	if (m->vctx != NULL) {
		avcodec_flush_buffers(m->vctx);
	}

	if (m->vctx_a != NULL) {
		avcodec_flush_buffers(m->vctx_a);
		m->have_alpha = false;
	}

	if (m->actx != NULL) {
		avcodec_flush_buffers(m->actx);
	}

	/* Everything queued belongs to the old position, and everything
	 * decoded from the keyframe up to the target belongs to nobody. */
	m->fifo_rd = 0;
	m->fifo_len = 0;
	m->audio_skip_to = secs;

	if (m->snd != 0) {
		bool was = m->snd_playing;

		nsk_media_audio_stop(m);

		if (was) {
			nsk_media_audio_start(m, secs);
		}
	}

	m->have_frame = false;
	m->ended = false;
	m->eof = false;
	m->apos = secs;
	m->position = secs;

	return true;
}


/* ---- Media Source Extensions: the player ------------------------------ *
 *
 * The frames come out of the store by timestamp and go into avcodec as
 * packets built here, so a decoder never sees the byte stream. Everything
 * the store can do between two calls -- append earlier or later time,
 * remove, switch quality -- is met by looking the next frame up again
 * from the dts of the last one.
 */

/** Frames further apart than this are a hole to wait at, not to decode
 * across (ffmse.c keeps the same figure for buffered ranges). */
#define NSK_MSE_PLAY_GAP 0.5

static int64_t mse_us(double t)
{
	return (int64_t) (t * 1000000.0 + (t >= 0.0 ? 0.5 : -0.5));
}

static const struct nsk_mse_cfg *mse_video_cfg(const struct nsk_media *m)
{
	int i;

	for (i = 0; i < NSK_MSE_TRACKS; i++) {
		const struct nsk_mse_track *t = &m->mse->trk[i];

		if (t->used && t->kind == NSK_MSE_KIND_VIDEO && t->ncfg > 0) {
			return &t->cfg[t->cur_cfg];
		}
	}
	return NULL;
}

/**
 * (Re)open a decoder for one initialization segment's configuration.
 */
static bool mse_open_codec(AVCodecContext **pctx,
		const struct nsk_mse_cfg *cfg)
{
	enum AVCodecID id;
	AVCodec *codec;
	AVCodecContext *ctx;
	char lb[128];

	if (*pctx != NULL) {
		avcodec_free_context(pctx);
	}

	switch (cfg->codec) {
	case NSK_MSE_CODEC_H264: id = AV_CODEC_ID_H264; break;
	case NSK_MSE_CODEC_AAC:  id = AV_CODEC_ID_AAC;  break;
	case NSK_MSE_CODEC_MP3:  id = AV_CODEC_ID_MP3;  break;
	default: return false;
	}

	codec = avcodec_find_decoder(id);
	if (codec == NULL) {
		return false;
	}
	ctx = avcodec_alloc_context3(codec);
	if (ctx == NULL) {
		return false;
	}

	if (cfg->extra_len > 0) {
		ctx->extradata = av_mallocz(cfg->extra_len +
				AV_INPUT_BUFFER_PADDING_SIZE);
		if (ctx->extradata == NULL) {
			avcodec_free_context(&ctx);
			return false;
		}
		memcpy(ctx->extradata, cfg->extra, cfg->extra_len);
		ctx->extradata_size = (int) cfg->extra_len;
	}

	ctx->thread_count = 1;
	ctx->pkt_timebase = (AVRational) { 1, 1000000 };
	if (cfg->codec == NSK_MSE_CODEC_H264) {
		ctx->width = cfg->width;
		ctx->height = cfg->height;
		/* As for a file: see nsk_media_open_common(). */
		ctx->skip_loop_filter = AVDISCARD_ALL;
		ctx->flags2 |= AV_CODEC_FLAG2_FAST;
		/* m->frame must own its picture. Without refcounting the
		 * planes belong to the decoder (avctx->internal->to_free),
		 * and this player frees the decoder while the frame is still
		 * shown: a new init segment ("keep the old picture" until its
		 * key frame), a removed video SourceBuffer in mse_pick(). The
		 * next render then scaled freed memory. decode_video2 unrefs
		 * the frame on entry, so nothing extra is held. */
		ctx->refcounted_frames = 1;
	} else {
		ctx->sample_rate = cfg->rate;
		ctx->channels = cfg->channels;
	}

	if (avcodec_open2(ctx, codec, NULL) < 0) {
		snprintf(lb, sizeof lb, "MEDIA mse %s decoder open failed\n",
			 codec->name != NULL ? codec->name : "?");
		nsk_log(lb);
		avcodec_free_context(&ctx);
		return false;
	}

	snprintf(lb, sizeof lb, "MEDIA mse decoder %s %dx%d %dHz %dch "
		 "extra=%u\n", codec->name != NULL ? codec->name : "?",
		 cfg->width, cfg->height, cfg->rate, cfg->channels,
		 (unsigned) cfg->extra_len);
	nsk_log(lb);

	*pctx = ctx;
	return true;
}

/**
 * Take up the tracks the store has now, and let go of any whose
 * SourceBuffer has been removed.
 */
static void mse_pick(struct nsk_media *m)
{
	struct nsk_mse *mse = m->mse;
	int i;

	if (m->mv >= 0 && (mse->trk[m->mv].used == false ||
			   mse->trk[m->mv].kind != NSK_MSE_KIND_VIDEO)) {
		m->mv = -1;
		if (m->vctx != NULL) {
			avcodec_free_context(&m->vctx);
		}
		m->v_started = false;
	}
	if (m->ma >= 0 && (mse->trk[m->ma].used == false ||
			   mse->trk[m->ma].kind != NSK_MSE_KIND_AUDIO)) {
		m->ma = -1;
		if (m->actx != NULL) {
			avcodec_free_context(&m->actx);
		}
		m->a_started = false;
	}

	for (i = 0; m->mv < 0 && i < NSK_MSE_TRACKS; i++) {
		if (mse->trk[i].used && mse->trk[i].ncfg > 0 &&
		    mse->trk[i].kind == NSK_MSE_KIND_VIDEO) {
			m->mv = i;
			m->v_seek = true;
			m->v_target = m->position;
		}
	}
	for (i = 0; m->ma < 0 && i < NSK_MSE_TRACKS; i++) {
		if (mse->trk[i].used && mse->trk[i].ncfg > 0 &&
		    mse->trk[i].kind == NSK_MSE_KIND_AUDIO) {
			if (m->fifo == NULL) {
				m->fifo = malloc(NSK_MEDIA_FIFO);
				if (m->fifo == NULL) {
					break;
				}
			}
			if (m->aframe == NULL) {
				m->aframe = av_frame_alloc();
				if (m->aframe == NULL) {
					break;
				}
			}
			m->ma = i;
			m->a_seek = true;
			m->a_target = m->apos;
		}
	}
}

/** Copy a sample into the padded packet buffer. */
static bool mse_packet(struct nsk_media *m, const struct nsk_mse_sample *s,
		AVPacket *pkt)
{
	size_t want = (size_t) s->size + AV_INPUT_BUFFER_PADDING_SIZE;

	if (want > m->pkt_cap) {
		uint8_t *grown = realloc(m->pkt, want);

		if (grown == NULL) {
			return false;
		}
		m->pkt = grown;
		m->pkt_cap = want;
	}
	memcpy(m->pkt, s->blk->data + s->off, s->size);
	memset(m->pkt + s->size, 0, AV_INPUT_BUFFER_PADDING_SIZE);

	av_init_packet(pkt);
	pkt->data = m->pkt;
	pkt->size = (int) s->size;
	pkt->pts = mse_us(s->pts);
	pkt->dts = mse_us(s->dts);
	pkt->duration = (int) mse_us(s->dur);
	pkt->flags = s->key ? AV_PKT_FLAG_KEY : 0;
	return true;
}

static void mse_took_frame(struct nsk_media *m)
{
	int64_t ts = av_frame_get_best_effort_timestamp(m->frame);

	if (ts != AV_NOPTS_VALUE) {
		m->position = (double) ts / 1000000.0;
	}
	m->have_frame = true;
	if (m->v_catchup && m->position >= m->v_target - 0.05) {
		m->v_catchup = false;
	}
}

/**
 * Decode until one more picture comes out.
 *
 * \return true if one did; false when the frames run out (a stall until the
 * next append, or the end after endOfStream()), or the call has done enough
 * work for one tick
 */
static bool mse_decode_video(struct nsk_media *m)
{
	struct nsk_mse_track *t;
	int skips = 0, decodes = 0;

	mse_pick(m);
	if (m->mv < 0 || m->frame == NULL) {
		return false;
	}
	t = &m->mse->trk[m->mv];

	if (m->ended && m->mse->eos == false) {
		/* An append after endOfStream(): the flush emptied the
		 * decoder, and it takes frames again after a reset. */
		m->ended = false;
		if (m->vctx != NULL) {
			avcodec_flush_buffers(m->vctx);
		}
		m->v_need_key = true;
	}
	if (m->ended) {
		return false;
	}

	while (skips < 4096 && decodes < 64) {
		const struct nsk_mse_sample *s;
		AVPacket pkt;
		int got = 0;
		size_t i;

		if (m->v_seek) {
			long k = nsk_mse_track_start(t, m->v_target);

			if (k < 0) {
				return false;	/* nothing there yet */
			}
			m->v_seek = false;
			m->v_started = false;
			m->v_need_key = true;
			m->v_from = t->s[k].dts;
		}

		i = m->v_started ? nsk_mse_track_after(t, m->v_last_dts) :
				nsk_mse_track_at(t, m->v_from);

		if (i >= t->n) {
			if (m->mse->eos == false) {
				return false;
			}
			/* The end: what the decoder holds back comes out
			 * on empty packets. */
			if (m->vctx != NULL) {
				av_init_packet(&pkt);
				pkt.data = NULL;
				pkt.size = 0;
				if (avcodec_decode_video2(m->vctx, m->frame,
						&got, &pkt) >= 0 && got != 0) {
					mse_took_frame(m);
					return true;
				}
			}
			/* unref'd on entry, as in nsk_media_decode_one() */
			m->have_frame = false;
			m->ended = true;
			return false;
		}

		s = &t->s[i];
		if (m->v_started &&
		    s->dts - m->v_last_end > NSK_MSE_PLAY_GAP) {
			return false;	/* a hole: wait for it */
		}

		m->v_started = true;
		m->v_last_dts = s->dts;
		m->v_last_end = s->dts + s->dur;

		if (m->vctx == NULL || s->cfg != m->vcfg) {
			/* A new initialization segment's frames start on a
			 * key frame; until one comes, keep the old picture. */
			if (s->key == 0 ||
			    mse_open_codec(&m->vctx, &t->cfg[s->cfg]) ==
					false) {
				skips++;
				continue;
			}
			m->vcfg = s->cfg;
			m->v_need_key = false;
		}
		if (m->v_need_key) {
			if (s->key == 0) {
				skips++;
				continue;
			}
			m->v_need_key = false;
		}

		if (mse_packet(m, s, &pkt) == false) {
			return false;
		}

		/* Catching up to a seek target: the frames in between have
		 * to be decoded, but the ones nothing refers to need not. */
		m->vctx->skip_frame = (m->v_catchup &&
				       s->pts < m->v_target - 0.1) ?
				AVDISCARD_NONREF : AVDISCARD_DEFAULT;

		decodes++;
		if (avcodec_decode_video2(m->vctx, m->frame, &got, &pkt) < 0) {
			continue;
		}
		if (got != 0) {
			mse_took_frame(m);
			return true;
		}
	}

	return false;
}

/** The audio half of mse_advance(): fill the FIFO to a second past \a upto. */
static bool mse_advance_audio(struct nsk_media *m, double upto)
{
	struct nsk_mse_track *t;
	bool got = false;
	int guard = 0;

	if (m->ma < 0 || m->fifo == NULL) {
		return false;
	}
	t = &m->mse->trk[m->ma];

	if (m->eof && m->mse->eos == false) {
		m->eof = false;
	}

	upto += NSK_MEDIA_AUDIO_AHEAD;

	while (guard++ < 96 && m->eof == false && m->apos < upto &&
			m->fifo_len < NSK_MEDIA_FIFO - NSK_MEDIA_FIFO / 4) {
		const struct nsk_mse_sample *s;
		AVPacket pkt;
		size_t i;

		if (m->a_seek) {
			long k = nsk_mse_track_start(t, m->a_target);

			if (k < 0) {
				break;
			}
			m->a_seek = false;
			m->a_started = false;
			m->a_from = t->s[k].dts;
		}

		i = m->a_started ? nsk_mse_track_after(t, m->a_last_dts) :
				nsk_mse_track_at(t, m->a_from);
		if (i >= t->n) {
			if (m->mse->eos) {
				if (m->actx != NULL) {
					av_init_packet(&pkt);
					pkt.data = NULL;
					pkt.size = 0;
					nsk_media_decode_audio(m, &pkt);
				}
				m->eof = true;
			}
			break;
		}

		s = &t->s[i];
		if (m->a_started &&
		    s->dts - m->a_last_end > NSK_MSE_PLAY_GAP) {
			break;
		}
		m->a_started = true;
		m->a_last_dts = s->dts;
		m->a_last_end = s->dts + s->dur;

		if (m->actx == NULL || s->cfg != m->acfg) {
			if (mse_open_codec(&m->actx, &t->cfg[s->cfg]) ==
					false) {
				continue;
			}
			m->acfg = s->cfg;
		}

		if (mse_packet(m, s, &pkt) == false) {
			break;
		}
		nsk_media_decode_audio(m, &pkt);
		got = true;
	}

	return got;
}

static bool mse_advance(struct nsk_media *m, double upto)
{
	bool got = false;
	int guard = 0;

	mse_pick(m);

	/* Sound first, as for a file: the device is the clock. */
	got = mse_advance_audio(m, upto);

	if (m->mv < 0) {
		if (m->ma >= 0) {
			m->position = m->apos;
		}
		return got;
	}

	got = false;
	while (guard++ < 16) {
		if (m->have_frame && m->v_catchup == false &&
		    m->position >= upto) {
			break;
		}
		if (mse_decode_video(m) == false) {
			break;
		}
		got = true;
	}

	return got;
}

static void mse_audio_reset(struct nsk_media *m, double secs)
{
	if (m->actx != NULL) {
		avcodec_flush_buffers(m->actx);
	}
	m->fifo_rd = 0;
	m->fifo_len = 0;
	m->audio_skip_to = secs;
	m->a_seek = true;
	m->a_target = secs;
	m->eof = false;
	m->apos = secs;
}

static void mse_seek(struct nsk_media *m, double secs)
{
	if (m->vctx != NULL) {
		avcodec_flush_buffers(m->vctx);
	}
	m->have_frame = false;
	m->ended = false;
	m->v_seek = true;
	m->v_target = secs;
	m->v_catchup = true;
	mse_audio_reset(m, secs);
	m->position = secs;
}

/* exported function documented in kolibri_media.h */
struct nsk_media *nsk_media_open_mse(struct nsk_mse *mse)
{
	struct nsk_media *m;

	if (mse == NULL) {
		return NULL;
	}
	nsk_media_init_once();

	m = calloc(1, sizeof(*m));
	if (m == NULL) {
		return NULL;
	}
	m->mse = mse;
	m->mv = -1;
	m->ma = -1;
	m->vstream = -1;
	m->astream = -1;
	m->vtb = (AVRational) { 1, 1000000 };
	m->atb = (AVRational) { 1, 1000000 };
	m->frame = av_frame_alloc();
	if (m->frame == NULL) {
		free(m);
		return NULL;
	}

	nsk_log("MEDIA open mse\n");
	return m;
}

/* exported function documented in kolibri_media.h */
double nsk_media_buffered_until(struct nsk_media *m, double t)
{
	double r[2 * 16];
	int n, i;

	if (m == NULL || m->mse == NULL) {
		return -1.0;
	}
	n = nsk_mse_ranges(m->mse, -1, r, 16);
	for (i = 0; i < n; i++) {
		/* The same allowance at the start as nsk_mse_track_start():
		 * a first frame a moment after the position still plays. */
		if (t >= r[2 * i] - 0.3 && t < r[2 * i + 1]) {
			return r[2 * i + 1];
		}
	}
	return -1.0;
}

/* exported function documented in kolibri_media.h */
bool nsk_media_audio_seek(struct nsk_media *m, double secs)
{
	if (m == NULL || m->mse == NULL) {
		return false;
	}
	mse_audio_reset(m, secs);
	if (m->mv < 0) {
		m->position = secs;
	}
	return true;
}


/* ---- the DLL's interface ---------------------------------------------- */

/* newlib's ctype table pointer, which <ctype.h> reads as a variable -- and a
 * variable is the one thing the import table cannot carry. The browser binds
 * functions by writing their addresses into the IAT; a reference to data
 * would need the auto-import pseudo-relocations that nothing here applies
 * (build-ffmod.sh links with them disabled). ffmpeg's isdigit() and friends
 * read it, so the DLL keeps its own copy of the pointer, set from the
 * browser's before anything else here can run. */
char *__ctype_ptr__;

static const struct nskm_api nskm_api = {
	.abi = NSKM_ABI,

	.open = nsk_media_open,
	.close = nsk_media_close,
	.width = nsk_media_width,
	.height = nsk_media_height,
	.has_alpha = nsk_media_has_alpha,
	.duration = nsk_media_duration,
	.position = nsk_media_position,
	.ended = nsk_media_ended,
	.advance = nsk_media_advance,
	.render = nsk_media_render,
	.seek = nsk_media_seek,

	.has_audio = nsk_media_has_audio,
	.audio_start = nsk_media_audio_start,
	.audio_stop = nsk_media_audio_stop,
	.audio_feed = nsk_media_audio_feed,
	.audio_clock = nsk_media_audio_clock,

	.open_stream = nsk_media_open_stream,
	.feed = nsk_media_feed,

	.mse_new = nsk_mse_new,
	.mse_free = nsk_mse_free,
	.mse_add_source = nsk_mse_add_source,
	.mse_remove_source = nsk_mse_remove_source,
	.mse_append = nsk_mse_append,
	.mse_abort = nsk_mse_abort,
	.mse_remove = nsk_mse_remove,
	.mse_buffered = nsk_mse_buffered,
	.mse_set_duration = nsk_mse_set_duration,
	.mse_set_eos = nsk_mse_set_eos,
	.mse_state = nsk_mse_state,
	.open_mse = nsk_media_open_mse,
	.buffered_until = nsk_media_buffered_until,
	.audio_seek = nsk_media_audio_seek,
};


/* The one export; see nskm_get_api_fn in kolibri_ffmod.h. */
__declspec(dllexport) const struct nskm_api *
nskm_get_api(const struct nskm_host *host)
{
	if (host == NULL || host->abi != NSKM_ABI ||
			host->ctype_ptr == NULL) {
		return NULL;
	}

	__ctype_ptr__ = host->ctype_ptr;

	return &nskm_api;
}


/* The PE entry point the linker wants. The browser's loader never calls it:
 * there is nothing to set up that nskm_get_api() does not. */
int nskm_entry(void)
{
	return 1;
}
