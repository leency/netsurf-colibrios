/* avifImageScale{,WithLimit} without libyuv, for the ColibriOS build.
 *
 * libavif 1.1.1's src/scale.c is a thin wrapper over libyuv's ScalePlane() and
 * has no fallback: it `#include <libyuv.h>` unconditionally, so the file
 * cannot be compiled in a build that has no libyuv. build-libavif.sh leaves it
 * out and compiles this instead.
 *
 * Dropping the functions was not an option: src/read.c calls
 * avifImageScaleWithLimit() whenever a tile decodes at a size other than the
 * one its `ispe` declares, which is how libavif reconciles a producer that
 * codes at one resolution and displays at another. That is uncommon but it is
 * not an error, and an unresolved symbol at link time is not a design.
 *
 * The plane bookkeeping below deliberately mirrors upstream's -- detach the
 * source planes, resize the image, let avifImageAllocatePlanes() lay out the
 * destination, resample into it, then free whatever the image owned -- so that
 * the ownership and cleanup semantics stay identical. Only the resampling
 * kernel differs: a bilinear filter over the source plane rather than libyuv's
 * kFilterBox. Box is better when shrinking by a large factor; the sizes this
 * path sees differ by a few percent, where the two are indistinguishable.
 *
 * 8-bit only, matching the rest of this port: build-dav1d.sh builds CONFIG_8BPC
 * alone, so a >8-bit image never reaches here with pixels to resample. It is
 * still refused explicitly rather than silently misread as 8-bit.
 */

#include <stdint.h>
#include <string.h>

#include "avif/internal.h"

/* Bilinear resample of one 8-bit plane.
 *
 * Source coordinates are computed on pixel centres ((d + 0.5) * s/d - 0.5),
 * which is what keeps the output centred; sampling from pixel origins shifts
 * the image half a destination pixel towards the top left, and at these scale
 * factors that shift is the whole visible difference.
 *
 * Fixed point: 16 fractional bits for the coordinate, and the two-tap weights
 * are taken at 8 bits, so the accumulator stays well inside 32 bits for 8-bit
 * samples (255 * 256 * 256 = 16.7M).
 */
static void nsk_scale_plane_u8(const uint8_t *const src, const uint32_t src_stride,
			       const uint32_t src_w, const uint32_t src_h,
			       uint8_t *const dst, const uint32_t dst_stride,
			       const uint32_t dst_w, const uint32_t dst_h)
{
	const uint32_t x_step = (uint32_t)(((uint64_t)src_w << 16) / dst_w);
	const uint32_t y_step = (uint32_t)(((uint64_t)src_h << 16) / dst_h);
	uint32_t dy;

	for (dy = 0; dy < dst_h; ++dy) {
		/* (dy + 0.5) * src_h / dst_h - 0.5, clamped at the top edge */
		const int64_t sy64 = (int64_t)((2 * dy + 1) * (uint64_t)y_step / 2) - 32768;
		const uint32_t sy = sy64 < 0 ? 0 : (uint32_t)sy64;
		uint32_t y0 = sy >> 16;
		uint32_t y1 = y0 + 1;
		const uint32_t wy = (sy >> 8) & 0xff;
		const uint8_t *r0, *r1;
		uint8_t *const out = dst + (size_t)dy * dst_stride;
		uint32_t dx;

		if (y0 >= src_h - 1) {
			y0 = src_h - 1;
			y1 = y0;
		}
		if (y1 >= src_h)
			y1 = src_h - 1;
		r0 = src + (size_t)y0 * src_stride;
		r1 = src + (size_t)y1 * src_stride;

		for (dx = 0; dx < dst_w; ++dx) {
			const int64_t sx64 =
				(int64_t)((2 * dx + 1) * (uint64_t)x_step / 2) - 32768;
			const uint32_t sx = sx64 < 0 ? 0 : (uint32_t)sx64;
			uint32_t x0 = sx >> 16;
			uint32_t x1 = x0 + 1;
			const uint32_t wx = (sx >> 8) & 0xff;
			uint32_t a, b;

			if (x0 >= src_w - 1) {
				x0 = src_w - 1;
				x1 = x0;
			}
			if (x1 >= src_w)
				x1 = src_w - 1;

			a = r0[x0] * (256 - wx) + r0[x1] * wx;   /* .8 */
			b = r1[x0] * (256 - wx) + r1[x1] * wx;   /* .8 */
			out[dx] = (uint8_t)((a * (256 - wy) + b * wy) >> 16);
		}
	}
}

avifResult avifImageScaleWithLimit(avifImage *image,
				   uint32_t dstWidth,
				   uint32_t dstHeight,
				   uint32_t imageSizeLimit,
				   uint32_t imageDimensionLimit,
				   avifDiagnostics *diag)
{
	uint8_t *srcYUVPlanes[AVIF_PLANE_COUNT_YUV];
	uint32_t srcYUVRowBytes[AVIF_PLANE_COUNT_YUV];
	avifBool srcImageOwnsYUVPlanes, srcImageOwnsAlphaPlane;
	uint8_t *srcAlphaPlane;
	uint32_t srcAlphaRowBytes;
	uint32_t srcWidth, srcHeight, srcUVWidth, srcUVHeight;
	avifResult result = AVIF_RESULT_OK;
	int i;

	if ((image->width == dstWidth) && (image->height == dstHeight))
		return AVIF_RESULT_OK;

	if ((dstWidth == 0) || (dstHeight == 0)) {
		avifDiagnosticsPrintf(diag,
			"avifImageScaleWithLimit requested invalid dst dimensions [%ux%u]",
			dstWidth, dstHeight);
		return AVIF_RESULT_INVALID_ARGUMENT;
	}
	if (avifDimensionsTooLarge(dstWidth, dstHeight, imageSizeLimit,
				   imageDimensionLimit)) {
		avifDiagnosticsPrintf(diag,
			"avifImageScaleWithLimit requested dst dimensions that are too large [%ux%u]",
			dstWidth, dstHeight);
		return AVIF_RESULT_NOT_IMPLEMENTED;
	}
	if (image->depth > 8 && (image->yuvPlanes[0] || image->alphaPlane)) {
		avifDiagnosticsPrintf(diag,
			"avifImageScaleWithLimit: this build resamples 8-bit planes only (depth %u)",
			image->depth);
		return AVIF_RESULT_NOT_IMPLEMENTED;
	}

	for (i = 0; i < AVIF_PLANE_COUNT_YUV; ++i) {
		srcYUVPlanes[i] = image->yuvPlanes[i];
		image->yuvPlanes[i] = NULL;
		srcYUVRowBytes[i] = image->yuvRowBytes[i];
		image->yuvRowBytes[i] = 0;
	}
	srcImageOwnsYUVPlanes = image->imageOwnsYUVPlanes;
	image->imageOwnsYUVPlanes = AVIF_FALSE;

	srcAlphaPlane = image->alphaPlane;
	image->alphaPlane = NULL;
	srcAlphaRowBytes = image->alphaRowBytes;
	image->alphaRowBytes = 0;
	srcImageOwnsAlphaPlane = image->imageOwnsAlphaPlane;
	image->imageOwnsAlphaPlane = AVIF_FALSE;

	srcWidth = image->width;
	srcHeight = image->height;
	srcUVWidth = avifImagePlaneWidth(image, AVIF_CHAN_U);
	srcUVHeight = avifImagePlaneHeight(image, AVIF_CHAN_U);
	image->width = dstWidth;
	image->height = dstHeight;

	if (srcYUVPlanes[0]) {
		const avifResult alloc = avifImageAllocatePlanes(image, AVIF_PLANES_YUV);

		if (alloc != AVIF_RESULT_OK) {
			avifDiagnosticsPrintf(diag, "Allocation of YUV planes failed: %s",
					      avifResultToString(alloc));
			result = AVIF_RESULT_OUT_OF_MEMORY;
			goto cleanup;
		}

		for (i = 0; i < AVIF_PLANE_COUNT_YUV; ++i) {
			uint32_t sw, sh, dw, dh;

			if (!srcYUVPlanes[i])
				continue;

			sw = (i == AVIF_CHAN_Y) ? srcWidth : srcUVWidth;
			sh = (i == AVIF_CHAN_Y) ? srcHeight : srcUVHeight;
			dw = avifImagePlaneWidth(image, i);
			dh = avifImagePlaneHeight(image, i);
			if (!sw || !sh || !dw || !dh)
				continue;

			nsk_scale_plane_u8(srcYUVPlanes[i], srcYUVRowBytes[i], sw, sh,
					   image->yuvPlanes[i], image->yuvRowBytes[i],
					   dw, dh);
		}
	}

	if (srcAlphaPlane) {
		const avifResult alloc = avifImageAllocatePlanes(image, AVIF_PLANES_A);

		if (alloc != AVIF_RESULT_OK) {
			avifDiagnosticsPrintf(diag, "Allocation of alpha plane failed: %s",
					      avifResultToString(alloc));
			result = AVIF_RESULT_OUT_OF_MEMORY;
			goto cleanup;
		}

		nsk_scale_plane_u8(srcAlphaPlane, srcAlphaRowBytes, srcWidth, srcHeight,
				   image->alphaPlane, image->alphaRowBytes,
				   dstWidth, dstHeight);
	}

cleanup:
	if (srcYUVPlanes[0] && srcImageOwnsYUVPlanes) {
		for (i = 0; i < AVIF_PLANE_COUNT_YUV; ++i)
			avifFree(srcYUVPlanes[i]);
	}
	if (srcAlphaPlane && srcImageOwnsAlphaPlane)
		avifFree(srcAlphaPlane);
	return result;
}

avifResult avifImageScale(avifImage *image, uint32_t dstWidth, uint32_t dstHeight,
			  avifDiagnostics *diag)
{
	avifDiagnosticsClearError(diag);
	return avifImageScaleWithLimit(image, dstWidth, dstHeight,
				       AVIF_DEFAULT_IMAGE_SIZE_LIMIT,
				       AVIF_DEFAULT_IMAGE_DIMENSION_LIMIT, diag);
}
