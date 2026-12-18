/* AVIF decode harness for the HOST -- libavif + dav1d, no NetSurf.
 *
 * Proves the two libraries built by ../build-dav1d.sh / ../build-libavif.sh
 * actually decode the files the port chokes on, without a ColibriOS boot in
 * the loop. Built from the same upstream sources with the same reductions
 * (8-bit only, one thread, and the same x86 asm), so a pass here means the
 * container
 * parsing, the AV1 decode and the YUV->RGB conversion are all sound; what it
 * cannot cover is the pthread shim and NetSurf's bitmap plumbing.
 *
 *   ./build-aviftest.sh && ./aviftest.exe some.avif [out.ppm] [repeat]
 *
 * Prints one line per image with the properties the NetSurf handler will care
 * about, and optionally writes the RGB result as a binary PPM so it can be
 * eyeballed.
 *
 * With a repeat count it also times the decode: the whole sequence the
 * NetSurf handler performs (create, parse, decode, YUV->RGB) is run that many
 * times and the mean reported. Timing one run is meaningless at these
 * durations -- process start alone is larger. This is what an asm-vs-C
 * comparison is read from:
 *
 *   ./build-aviftest.sh && DAV1D_ASM=0 ./build-aviftest.sh
 *   ./aviftest.exe f.avif "" 50 ; ./aviftest-noasm.exe f.avif "" 50
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "avif/avif.h"

static int write_ppm(const char *path, const avifRGBImage *rgb)
{
	FILE *f = fopen(path, "wb");
	uint32_t y;

	if (f == NULL) {
		fprintf(stderr, "aviftest: cannot write %s\n", path);
		return 1;
	}
	fprintf(f, "P6\n%u %u\n255\n", rgb->width, rgb->height);
	/* rgb.format is RGB below, so a row is width*3 bytes with no padding
	 * beyond rowBytes. */
	for (y = 0; y < rgb->height; ++y)
		fwrite(rgb->pixels + (size_t)y * rgb->rowBytes, 1,
		       (size_t)rgb->width * 3, f);
	fclose(f);
	return 0;
}

/* One full decode, as content/handlers/image/avif.c performs it: this is the
 * unit the repeat timing measures. Deliberately includes the decoder create
 * and container parse, because the handler pays those on every cache miss
 * too. */
static int decode_once(const char *path)
{
	avifDecoder *dec = avifDecoderCreate();
	avifRGBImage rgb;
	int rc = 1;

	if (dec == NULL)
		return 1;
	dec->maxThreads = 1;

	if (avifDecoderSetIOFile(dec, path) != AVIF_RESULT_OK ||
	    avifDecoderParse(dec) != AVIF_RESULT_OK ||
	    avifDecoderNextImage(dec) != AVIF_RESULT_OK)
		goto out;

	avifRGBImageSetDefaults(&rgb, dec->image);
	rgb.format = AVIF_RGB_FORMAT_RGB;
	rgb.depth = 8;
	rgb.maxThreads = 1;
	if (avifRGBImageAllocatePixels(&rgb) != AVIF_RESULT_OK)
		goto out;
	if (avifImageYUVToRGB(dec->image, &rgb) == AVIF_RESULT_OK)
		rc = 0;
	avifRGBImageFreePixels(&rgb);
out:
	avifDecoderDestroy(dec);
	return rc;
}

int main(int argc, char **argv)
{
	avifDecoder *dec;
	avifRGBImage rgb;
	avifResult r;
	int rc = 1;

	if (argc < 2) {
		fprintf(stderr, "usage: aviftest <file.avif> [out.ppm]\n");
		return 2;
	}

	{
		char codecs[256];

		avifCodecVersions(codecs);
		printf("libavif %s / %s\n", avifVersion(), codecs);
	}

	dec = avifDecoderCreate();
	if (dec == NULL) {
		fprintf(stderr, "aviftest: avifDecoderCreate failed\n");
		return 1;
	}
	/* Matches what the NetSurf handler will ask for: one thread, and the
	 * still image rather than an animation sequence. */
	dec->maxThreads = 1;

	r = avifDecoderSetIOFile(dec, argv[1]);
	if (r != AVIF_RESULT_OK) {
		fprintf(stderr, "aviftest: SetIOFile: %s\n", avifResultToString(r));
		goto out;
	}
	r = avifDecoderParse(dec);
	if (r != AVIF_RESULT_OK) {
		fprintf(stderr, "aviftest: parse: %s (%s)\n", avifResultToString(r),
			dec->diag.error);
		goto out;
	}

	printf("parse   %ux%u depth=%u yuv=%d range=%s alpha=%s frames=%d\n",
	       dec->image->width, dec->image->height, dec->image->depth,
	       (int)dec->image->yuvFormat,
	       dec->image->yuvRange == AVIF_RANGE_FULL ? "full" : "limited",
	       dec->alphaPresent ? "yes" : "no", dec->imageCount);

	r = avifDecoderNextImage(dec);
	if (r != AVIF_RESULT_OK) {
		fprintf(stderr, "aviftest: decode: %s (%s)\n", avifResultToString(r),
			dec->diag.error);
		goto out;
	}

	avifRGBImageSetDefaults(&rgb, dec->image);
	rgb.format = AVIF_RGB_FORMAT_RGB;
	rgb.depth = 8;
	rgb.maxThreads = 1;
	r = avifRGBImageAllocatePixels(&rgb);
	if (r != AVIF_RESULT_OK) {
		fprintf(stderr, "aviftest: alloc: %s\n", avifResultToString(r));
		goto out;
	}
	r = avifImageYUVToRGB(dec->image, &rgb);
	if (r != AVIF_RESULT_OK) {
		fprintf(stderr, "aviftest: yuv2rgb: %s\n", avifResultToString(r));
		avifRGBImageFreePixels(&rgb);
		goto out;
	}

	/* A decoded-but-blank image is the failure mode that matters here (it
	 * is what the port shows today), so say something about the content
	 * rather than only that the call returned OK. */
	{
		size_t i, n = (size_t)rgb.width * rgb.height * 3;
		unsigned lo = 255, hi = 0;
		unsigned long sum = 0;

		for (i = 0; i < n; ++i) {
			const unsigned v = rgb.pixels[i];

			if (v < lo) lo = v;
			if (v > hi) hi = v;
			sum += v;
		}
		printf("rgb     %ux%u min=%u max=%u mean=%lu\n",
		       rgb.width, rgb.height, lo, hi, sum / (n ? n : 1));
	}

	if (argc > 2 && argv[2][0] != '\0' && write_ppm(argv[2], &rgb) != 0) {
		avifRGBImageFreePixels(&rgb);
		goto out;
	}

	avifRGBImageFreePixels(&rgb);

	if (argc > 3) {
		const int reps = atoi(argv[3]);
		clock_t t0;
		int i;

		if (reps > 0) {
			t0 = clock();
			for (i = 0; i < reps; i++) {
				if (decode_once(argv[1]) != 0) {
					fprintf(stderr, "aviftest: repeat %d failed\n", i);
					goto out;
				}
			}
			printf("time    %.2f ms/decode (%d runs)\n",
			       1000.0 * (double)(clock() - t0) /
			       (double)CLOCKS_PER_SEC / reps, reps);
		}
	}

	rc = 0;
out:
	avifDecoderDestroy(dec);
	return rc;
}
