/* Host harness: which rewrites does the prescan actually arm for a sheet?
 *
 * csstime.exe runs every pass unconditionally; the browser runs only the ones
 * nscss_prescan_sheet() found a token for. Without this the host pipeline
 * total counts passes the device never pays for.
 *
 * Build & run (see build-scanflags.sh):
 *   ./build-scanflags.sh && ./scanflags.exe some.css
 */
#include <stdio.h>
#include <stdlib.h>

#include "content/handlers/css/customprops.h"

static const struct { unsigned int flag; const char *name; } flags[] = {
	{ NSCSS_SCAN_LAYER,        "layer          (libcss parses it)" },
	{ NSCSS_SCAN_SHADOW,       "shadow         (drop_shadow_selectors)" },
	{ NSCSS_SCAN_SUPPORTS,     "supports       (unwrap_supports)" },
	{ NSCSS_SCAN_CONTAINER,    "container      (unwrap_container)" },
	{ NSCSS_SCAN_NESTING,      "nesting        (flatten_css_nesting)" },
	{ NSCSS_SCAN_MEDIA,        "media-nested   (flatten_nested_media)" },
	{ NSCSS_SCAN_MEDIA_TOP,    "media-top      (prune_media)" },
	{ NSCSS_SCAN_COLOR_SCHEME, "color-scheme   (rewrite_color_scheme)" },
	{ NSCSS_SCAN_SUBGRID,      "subgrid        (rewrite_subgrid)" },
	{ NSCSS_SCAN_MODERN_SEL,   "modern-sel     (rewrite_modern_selectors)" },
	{ NSCSS_SCAN_SEL_COMPAT,   "sel-compat     (rewrite_selector_compat)" },
	{ NSCSS_SCAN_ASPECT,       "aspect         (rewrite_aspect_spacers)" },
	{ NSCSS_SCAN_VAR,          "var            (resolve_custom_properties)" },
	{ NSCSS_SCAN_CUSTOMPROP,   "customprop     (   \"      \"   )" },
	{ NSCSS_SCAN_INVERT,       "invert         [fused]" },
	{ NSCSS_SCAN_TRANSLATE,    "translate      [fused]" },
	{ NSCSS_SCAN_GRADIENT,     "gradient       [fused]" },
	{ NSCSS_SCAN_LOGICAL,      "logical        [fused]" },
	{ NSCSS_SCAN_INSET,        "inset          [fused]" },
	{ NSCSS_SCAN_INTRINSIC,    "intrinsic      [fused]" },
	{ NSCSS_SCAN_HIDDEN,       "hidden         [fused]" },
	{ 0, NULL }
};

int main(int argc, char **argv)
{
	int a;

	for (a = 1; a < argc; a++) {
		FILE *f = fopen(argv[a], "rb");
		char *b;
		long sz;
		size_t n;
		unsigned int scan;
		int i;

		if (f == NULL) {
			printf("%s: read fail\n", argv[a]);
			continue;
		}
		fseek(f, 0, SEEK_END);
		sz = ftell(f);
		fseek(f, 0, SEEK_SET);
		b = malloc(sz + 1);
		n = fread(b, 1, sz, f);
		b[n] = 0;
		fclose(f);

		scan = nscss_prescan_sheet(b, n);
		printf("%s  (%u bytes)  scan=0x%06x\n", argv[a], (unsigned) n,
				scan);
		for (i = 0; flags[i].name != NULL; i++)
			printf("  %-3s %s\n",
					(scan & flags[i].flag) ? "ARM" : " . ",
					flags[i].name);
		free(b);
	}
	return 0;
}
