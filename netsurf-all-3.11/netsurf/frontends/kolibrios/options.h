/*
 * Copyright 2012 Vincent Sanders <vince@netsurf-browser.org>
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

#ifndef _NETSURF_FRAMEBUFFER_OPTIONS_H_
#define _NETSURF_FRAMEBUFFER_OPTIONS_H_

/* currently nothing here */

#endif

/***** surface options *****/

NSOPTION_INTEGER(fb_depth, 32)
NSOPTION_INTEGER(fb_refresh, 70)
NSOPTION_STRING(fb_device, NULL)
NSOPTION_STRING(fb_input_devpath, NULL)
NSOPTION_STRING(fb_input_glob, NULL)

/***** toolkit options *****/

/** toolkit furniture size */
NSOPTION_INTEGER(fb_furniture_size, 18)
/** toolbar furniture size */
NSOPTION_INTEGER(fb_toolbar_size, 30)
/** toolbar layout */
NSOPTION_STRING(fb_toolbar_layout, NULL)
/** enable on screen keyboard */
NSOPTION_BOOL(fb_osk, false)

/***** diagnostics *****/

/** write nsdbg.txt at all. Off means no trace, no log file, and none of the
 * per-line FAT16 writes it costs; F2 still turns it back on at runtime.
 * Read before nsoption_init() too (see nsk_scan_enable_log() in gui.c), so the
 * setting applies to the very first line rather than from option-read time. */
NSOPTION_BOOL(enable_log, true)

/** flush nsdbg.txt a line at a time instead of in 32 KiB blocks. Read before
 * nsoption_init() as well (gui.c scans settings.cfg for it directly), same as
 * enable_log; it is declared here so about:settings can offer it -- without a
 * declaration the key in settings.cfg rendered as "not a known option". */
NSOPTION_BOOL(log_unbuffered, false)

/** Time the author-sheet rewrite passes against themselves and log the result
 * as CSSRWPROF. Off by default: it re-runs the two fused walks once per
 * rewrite they contain, so a page carrying a megabyte stylesheet takes several
 * extra seconds to load.
 *
 * It exists because the host harnesses do not model this target. On ibm.com's
 * 1.6MB bundle the same pass is 18ms under mingw-gcc -O2 and 740ms here, and
 * the ratio is not a constant across passes -- it runs from 3x to 41x, so a
 * rewrite that looks dominant on the host need not be dominant here. Anything
 * we intend to make faster has to be measured where it actually runs. */
NSOPTION_BOOL(css_rw_profile, false)

/** Autotest runs only: zone profile from the start. Read straight from
 * settings.cfg in gui.c (before options load); listed here so the
 * settings page knows it. */
NSOPTION_BOOL(prof_zones, false)

/***** content blocking *****/

/** block third-party requests to domains listed in res/adblock.dat */
NSOPTION_BOOL(js_adblock, true)

/** hide ad furniture with the UA stylesheet res/adblock.css. Front for the
 * core block_advertisements option, which main() copies this into. */
NSOPTION_BOOL(css_adblock, true)

/***** caches and storage *****/

/* User-facing sizes are in megabytes; main() converts them into the core's
 * byte-denominated memory_cache_size / disc_cache_size once settings.cfg has
 * been read (set_defaults() runs before the file exists). */

/** in-RAM content cache: "48" = MiB, "30%" = per cent of the free RAM at
 * startup (fn 18.16). NULL means the built-in default, NSK_MEM_CACHE_DEFAULT. */
NSOPTION_STRING(memory_cache, NULL)

/** on-disc content cache, MiB */
NSOPTION_INTEGER(disc_cache_mb, 128)

/** where downloaded files are written; NULL means the built-in default */
NSOPTION_STRING(download_path, NULL)

/***** image options *****/

/** bilinear filtering of scaled images; also the F1 toggle at runtime */
NSOPTION_BOOL(img_smoothing, false)

/** decode and draw SVG images. Off draws a labelled placeholder instead,
 * the way a poster-less <video> does: vector rasterising is the most
 * expensive image path the port has, and a sprite-heavy page pays it per
 * icon. Covers inline <svg> too -- that is serialised into an SVG object. */
NSOPTION_BOOL(enable_svg, true)

/** decode and draw WebP images. As above; off gives the placeholder. */
NSOPTION_BOOL(enable_webp, true)

/* AVIF is the most expensive decode in the port -- an AV1 intra frame,
 * decoded in C. Off would still lay every image box out at its real
 * intrinsic size (avif.c reads the container either way); only the frame
 * decode is skipped. */
NSOPTION_BOOL(enable_avif, true)

/***** font options *****/

/** Download the fonts a page's @font-face rules name, and render its text in
 * them instead of in the bundled faces.
 *
 * On by default: it is what makes a page look like itself. Icon fonts are the
 * sharpest case -- a toolbar of <i class="icon-..."></i> buttons is delivered
 * entirely as a font, and without this the port has to guess at it from a
 * bundled Font Awesome and a substitution table (see fb_pua_icon_subst()).
 *
 * What it costs is a download and a FreeType face per weight the page uses,
 * and a reflow when each arrives -- text measured in the fallback face has to
 * be measured again. Capped hard in webfont.c: so many faces, so many bytes,
 * so large a single file. Off is not a broken page, it is the page in the
 * bundled faces, which is what every version before this one showed.
 *
 * Part of the fast_mode bundle: the reflow is the reason, not the download.
 * (See the fast_mode commentary in desktop/options.h.) */
NSOPTION_BOOL(enable_webfonts, true)

/** render all fonts monochrome */
NSOPTION_BOOL(fb_font_monochrome, false)

/* Subpixel (ClearType-style) text rendering. Off by default: it is only correct
 * on a physical LCD whose subpixel order is known, and under a VM or over VNC it
 * just puts colour fringes on the glyphs. Ignored when fb_font_monochrome is
 * set, which asks for no antialiasing at all. */
NSOPTION_BOOL(fb_font_subpixel, false)

/* Set for a BGR-striped panel rather than the RGB default. */
NSOPTION_BOOL(fb_font_subpixel_bgr, false)
/** size of font glyph cache in kilobytes. */
NSOPTION_INTEGER(fb_font_cachesize, 2048)

/* Font face paths. These are treated as absolute paths if they start
 * with a / otherwise the compile time resource path is searched. 
 */
NSOPTION_STRING(fb_face_sans_serif, NULL)
NSOPTION_STRING(fb_face_sans_serif_bold, NULL)
NSOPTION_STRING(fb_face_sans_serif_italic, NULL)
NSOPTION_STRING(fb_face_sans_serif_italic_bold, NULL)
NSOPTION_STRING(fb_face_serif, NULL)
NSOPTION_STRING(fb_face_serif_bold, NULL)
NSOPTION_STRING(fb_face_monospace, NULL)
NSOPTION_STRING(fb_face_monospace_bold, NULL)
NSOPTION_STRING(fb_face_cursive, NULL)
NSOPTION_STRING(fb_face_fantasy, NULL)

/*
 * Local Variables:
 * c-basic-offset:8
 * End:
 */
