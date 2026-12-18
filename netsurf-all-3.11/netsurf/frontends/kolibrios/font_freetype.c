/*
 * Copyright 2005 James Bursa <bursa@users.sourceforge.net>
 *           2008 Vincent Sanders <vince@simtec.co.uk>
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

#include <assert.h>
#include <stdio.h>   /* FILE, fopen/fseek/ftell/fread/fclose for load_fontfile */
#include <stdlib.h>  /* malloc/free */
#include <string.h>  /* strcmp */

#include <ft2build.h>
#include FT_CACHE_H
#include FT_LCD_FILTER_H  /* FT_Library_SetLcdGeometry */
#include FT_COLOR_H       /* COLRv0 layers: FT_Get_Color_Glyph_Layer, CPAL */
#include FT_MULTIPLE_MASTERS_H /* variable web fonts: the 'wght' axis */
#include FT_TRUETYPE_TABLES_H  /* FT_Load_Sfnt_Table: the GSUB 'liga' walk */
#include FT_TRUETYPE_TAGS_H

#include "netsurf/inttypes.h"
#include "utils/filepath.h"
#include "utils/linebreak.h"
#include "utils/utf8.h"
#include "utils/log.h"
#include "utils/nsoption.h"
#include "utils/utils.h"    /* NOF_ELEMENTS */
#include "netsurf/utf8.h"
#include "netsurf/layout.h"
#include "netsurf/browser.h"
#include "netsurf/plot_style.h"

#include "kolibrios/gui.h"
#include "kolibrios/font.h"
#include "kolibrios/findfile.h"

#include "kolibrios/kolibri_prof.h"

/* glyph cache minimum size */
#define CACHE_MIN_SIZE (100 * 1024)

/* Weight at which the BOLD face is used. The port ships two weights per
 * family (regular ~400 and bold ~700), so every desired weight has to pick one
 * of them. CSS font matching checks HEAVIER faces first for any desired weight
 * above 500, which puts 600 on the bold face -- and 600 is what modern design
 * systems use for headings (brave.com's `.text-h2`/`.text-h4`, and its whole
 * Leo card). With the threshold at 700 those headings rendered at regular
 * weight and looked visibly thinner than in a real browser. 500 stays on the
 * regular face, as the spec's "check 400 first" rule requires. */
#define BOLD_WEIGHT 600

static FT_Library library; 
static FTC_Manager ft_cmanager;
static FTC_CMapCache ft_cmap_cache ;
static FTC_ImageCache ft_image_cache;

int ft_load_type;

/* cache manager faceID data to create freetype faceid on demand */
typedef struct fb_faceid_s {
        char *fontfile; /* path to font, NULL for a downloaded face */
        /* A downloaded @font-face: the file's bytes, owned by this struct.
         * They have to stay resident for the life of the face -- FreeType
         * does not copy what FT_New_Memory_Face() is given, and the cache
         * manager closes and re-opens faces under memory pressure, coming
         * back through ft_face_requester() for the bytes each time. */
        unsigned char *data;
        long datalen;
        int owns_data;  /* free data with this faceid; the per-weight
                         * instances of a variable face share the base
                         * face's copy and set this to 0 */
        int var_weight; /* instance the 'wght' axis at this CSS weight, or 0
                         * for the file's default instance; see
                         * fb_webfont_instance() */
        int index; /* index of font */
        int cidx; /* character map index for unicode */
        int has_kern; /* FT_HAS_KERNING result, -1 until first asked */
        int has_colr; /* FT_HAS_COLOR result, -1 until first asked */
        int use_bytecode; /* run the face's own hinting bytecode, not the
                           * auto-hinter; see fb_hint_flags() */
        int oblique; /* slant the outlines on load; see fb_new_oblique_face() */
} fb_faceid_t;


enum fb_face_e {
	FB_FACE_SANS_SERIF = 0,
	FB_FACE_SANS_SERIF_BOLD,
	FB_FACE_SANS_SERIF_ITALIC,
	FB_FACE_SANS_SERIF_ITALIC_BOLD,
	FB_FACE_SERIF,
	FB_FACE_SERIF_BOLD,
	FB_FACE_SERIF_ITALIC,		/* synthetic: serif.ttf, slanted */
	FB_FACE_SERIF_ITALIC_BOLD,	/* synthetic: serif_bold.ttf, slanted */
	FB_FACE_MONOSPACE,
	FB_FACE_MONOSPACE_BOLD,
	FB_FACE_MONOSPACE_ITALIC,	/* synthetic */
	FB_FACE_MONOSPACE_ITALIC_BOLD,	/* synthetic */
	/* Cursive and fantasy carry all four styles, in the regular, bold,
	 * italic, italic-bold order the offsets below assume. */
	FB_FACE_CURSIVE,
	FB_FACE_CURSIVE_BOLD,
	FB_FACE_CURSIVE_ITALIC,
	FB_FACE_CURSIVE_ITALIC_BOLD,
	FB_FACE_FANTASY,
	FB_FACE_FANTASY_BOLD,
	FB_FACE_FANTASY_ITALIC,
	FB_FACE_FANTASY_ITALIC_BOLD,
	FB_FACE_EMOJI,	/* fallback face for glyphs the text fonts lack (emoji) */
	/* Bundled Font Awesome 6 Free, for the Private Use Area codepoints
	 * icon webfonts use. Loaded lazily -- see fb_icon_glyph(). */
	FB_FACE_ICONS,	/* res/fonts/icons.ttf */
	FB_FACE_COUNT
};

/* Offsets from the regular slot of a four-style family. */
#define FB_STYLE_BOLD		1
#define FB_STYLE_ITALIC		2
#define FB_STYLE_ITALIC_BOLD	3

/* defines for accesing the faces */
#define FB_FACE_DEFAULT 0

static fb_faceid_t *fb_faces[FB_FACE_COUNT];

/* Font-file bytes kept resident in memory. The FreeType cache manager may
   re-open a face at any time; opening from a memory buffer (FT_New_Memory_Face)
   avoids re-reading the ~1.5 MB .ttf from the slow FAT16 disk every time — that
   re-reading was making even the local welcome.html take ~9 seconds. */
struct fontfile_cache_s {
        const char *path;
        unsigned char *data;
        long size;
};
static struct fontfile_cache_s fontfile_cache[12];
static int fontfile_cache_count = 0;

static unsigned char *load_fontfile(const char *path, long *size_out)
{
        int i;
        FILE *fp;
        long sz;
        unsigned char *buf;

        if (path == NULL)
                return NULL;

        for (i = 0; i < fontfile_cache_count; i++) {
                if (strcmp(fontfile_cache[i].path, path) == 0) {
                        *size_out = fontfile_cache[i].size;
                        return fontfile_cache[i].data;
                }
        }

        fp = fopen(path, "rb");
        if (fp == NULL)
                return NULL;
        fseek(fp, 0, SEEK_END);
        sz = ftell(fp);
        fseek(fp, 0, SEEK_SET);
        if (sz <= 0) { fclose(fp); return NULL; }
        buf = malloc(sz);
        if (buf == NULL) { fclose(fp); return NULL; }
        if (fread(buf, 1, (size_t) sz, fp) != (size_t) sz) {
                free(buf);
                fclose(fp);
                return NULL;
        }
        fclose(fp);

        if (fontfile_cache_count <
            (int)(sizeof(fontfile_cache) / sizeof(fontfile_cache[0]))) {
                /* Our own copy of the path: the caller's is the face's
                 * fontfile string, which fb_new_face() frees when FreeType
                 * rejects the file, and the cache then compared against
                 * freed memory on every later lookup. */
                char *own = strdup(path);

                if (own != NULL) {
                        fontfile_cache[fontfile_cache_count].path = own;
                        fontfile_cache[fontfile_cache_count].data = buf;
                        fontfile_cache[fontfile_cache_count].size = sz;
                        fontfile_cache_count++;
                }
        }
        *size_out = sz;
        return buf;
}

/**
 * map cache manager handle to face id
 */
static FT_Error
ft_face_requester(FTC_FaceID face_id,
		  FT_Library  library,
		  FT_Pointer request_data,
		  FT_Face *face )
{
        FT_Error error;
        fb_faceid_t *fb_face = (fb_faceid_t *)face_id;
        int cidx;
        long fsize = fb_face->datalen;
        unsigned char *fdata = fb_face->data;

        if (fdata == NULL) {
                fdata = load_fontfile(fb_face->fontfile, &fsize);
        }

        if (fdata != NULL) {
                /* open from the resident memory copy (no disk I/O) */
                error = FT_New_Memory_Face(library, fdata, fsize,
                                           fb_face->index, face);
        } else {
                error = FT_New_Face(library, fb_face->fontfile,
                                    fb_face->index, face);
        }
        if (error) {
                NSLOG(netsurf, INFO, "Could not find font (code %d)", error);
        } else {

                /* Synthetic oblique. The shear is face state, not per-glyph
                 * work: FT_Load_Glyph applies it inside the cache manager, so
                 * FTC stores already-slanted bitmaps and the drawing path is
                 * untouched. It has to be re-applied here rather than once at
                 * startup because FTC closes and re-opens faces under memory
                 * pressure, coming back through this requester each time.
                 *
                 * 0x0366A is what FT_GlyphSlot_Oblique uses, ~12 degrees. The
                 * advance is unaffected: shearing (adv, 0) leaves x alone, so
                 * metrics match the upright face and layout does not shift. */
                /* A variable font carries every weight in one file, and
                 * FreeType hands back its default instance -- for a
                 * `font-weight: 100 900` face that is Regular, so a page
                 * whose headings are 700 would render them at 400 and lose
                 * the contrast the design has. Set the 'wght' axis instead.
                 *
                 * Done here rather than once at registration for the same
                 * reason as the shear below: the cache manager closes and
                 * re-opens faces under memory pressure and comes back
                 * through this requester, and the axis has to be re-applied
                 * each time. One fb_faceid_t per weight, so FTC keys its
                 * glyphs per instance and the instances cannot bleed into
                 * each other. */
                if (fb_face->var_weight > 0) {
                        FT_MM_Var *mm = NULL;

                        if (FT_Get_MM_Var(*face, &mm) == 0 && mm != NULL) {
                                FT_Fixed coords[8];
                                FT_UInt n = mm->num_axis;
                                FT_UInt a;

                                if (n > 8)
                                        n = 8;

                                for (a = 0; a < n; a++) {
                                        if (mm->axis[a].tag == 0x77676874) {
                                                /* 'wght' */
                                                coords[a] = (FT_Fixed)
                                                    fb_face->var_weight << 16;
                                                if (coords[a] <
                                                    mm->axis[a].minimum)
                                                        coords[a] =
                                                          mm->axis[a].minimum;
                                                if (coords[a] >
                                                    mm->axis[a].maximum)
                                                        coords[a] =
                                                          mm->axis[a].maximum;
                                        } else {
                                                coords[a] =
                                                    mm->axis[a].def;
                                        }
                                }

                                FT_Set_Var_Design_Coordinates(*face, n,
                                                              coords);
                                FT_Done_MM_Var(library, mm);
                        }
                }

                if (fb_face->oblique != 0) {
                        FT_Matrix shear;

                        shear.xx = 0x10000L;
                        shear.xy = 0x0366AL;
                        shear.yx = 0x00000L;
                        shear.yy = 0x10000L;

                        FT_Set_Transform(*face, &shear, NULL);
                }

                error = FT_Select_Charmap(*face, FT_ENCODING_UNICODE);
                if (error) {
                        NSLOG(netsurf, INFO,
                              "Could not select charmap (code %d)", error);
                } else {
                        for (cidx = 0; cidx < (*face)->num_charmaps; cidx++) {
                                if ((*face)->charmap == (*face)->charmaps[cidx]) {
                                        fb_face->cidx = cidx;
                                        break;
                                }
                        }
                }
        }
        NSLOG(netsurf, INFO, "Loaded face from %s",
              fb_face->fontfile != NULL ? fb_face->fontfile : "(download)");

        return error;
}

/**
 * create new framebuffer face and cause it to be loaded to check its ok
 */
static fb_faceid_t *
fb_new_face(const char *option, const char *resname, const char *fontname)
{
        fb_faceid_t *newf;
        FT_Error error;
        FT_Face aface;
	char buf[PATH_MAX];

        newf = calloc(1, sizeof(fb_faceid_t));
        if (newf == NULL)
                return NULL;    /* callers treat a missing face as absent */
        newf->has_kern = -1;    /* not yet determined */
        newf->has_colr = -1;

        if (option != NULL) {
                newf->fontfile = strdup(option);
                error = FTC_Manager_LookupFace(ft_cmanager,
                                               (FTC_FaceID)newf, &aface);
        } else {
		/* ColibriOS: faces live next to the exe, in
		 * <exe dir>/res/fonts (respaths[0] is the res directory),
		 * under the generic resource names -- monospace.ttf,
		 * sans_serif_bold.ttf and so on.
		 *
		 * Each name is tried in res/fonts first and then in res
		 * itself, because bundles from before the faces were moved
		 * into their own directory have them loose in res, and an
		 * install that is only half updated should still come up with
		 * text on screen. sans_serif.ttf carries a second name for
		 * the same reason: the historical bundle called the default
		 * face sans.ttf.
		 *
		 * A face no candidate finds returns NULL here and the caller
		 * falls back along its usual chain (bold->regular,
		 * serif->sans, ...). */
                static const char * const dirs[] = { "fonts/", "" };
                const char *names[2];
                size_t nnames = 1, d, n;

                names[0] = resname;
                if (strcmp(resname, "sans_serif.ttf") == 0)
                        names[nnames++] = "sans.ttf";

                error = FT_Err_Cannot_Open_Resource;
                for (n = 0; n < nnames && error; n++) {
                        for (d = 0; d < NOF_ELEMENTS(dirs) && error; d++) {
                                snprintf(buf, sizeof(buf), "%s/%s%s",
                                         respaths[0], dirs[d], names[n]);
                                free(newf->fontfile);
                                newf->fontfile = strdup(buf);
                                error = FTC_Manager_LookupFace(ft_cmanager,
                                                (FTC_FaceID)newf, &aface);
                        }
                }
        }

        if (error) {
                NSLOG(netsurf, INFO, "Could not find font face %s (code %d)",
                      fontname, error);
                free(newf->fontfile);
                free(newf);
                newf = NULL;
        }

        return newf;
}

/**
 * Slanted twin of an existing face, for a family that ships no italic file.
 *
 * The trick is that FTC keys everything on the FTC_FaceID pointer, so a second
 * fb_faceid_t naming the same file is, as far as the cache manager is
 * concerned, a different face: it gets its own FT_Face, its own glyph cache
 * entries and its own advance-cache keys, and the shear applied in
 * ft_face_requester() stays confined to it. Nothing is re-read from disk --
 * load_fontfile() already holds the bytes resident and hands the same buffer to
 * both FT_New_Memory_Face calls -- and nothing is added to res/.
 *
 * Returns NULL if \a base is NULL, i.e. if the upright face is itself missing.
 */
static fb_faceid_t *fb_new_oblique_face(const fb_faceid_t *base)
{
        fb_faceid_t *newf;
        FT_Face aface;

        if (base == NULL)
                return NULL;

        newf = calloc(1, sizeof(fb_faceid_t));
        if (newf == NULL)
                return NULL;

        newf->fontfile = strdup(base->fontfile);
        if (newf->fontfile == NULL) {
                free(newf);
                return NULL;
        }

        newf->index = base->index;
        newf->has_kern = -1;    /* determined against its own FT_Face */
        newf->has_colr = -1;
        newf->use_bytecode = base->use_bytecode;
        newf->oblique = 1;

        if (FTC_Manager_LookupFace(ft_cmanager, (FTC_FaceID)newf,
                                   &aface) != 0) {
                free(newf->fontfile);
                free(newf);
                return NULL;
        }

        /* cidx was filled in by the requester, off this face's own charmap
         * list; it is the same file as the base, so it matches. */

        return newf;
}

/**
 * Fill the four style slots of a family that may have no file of its own.
 *
 * This is the cursive/fantasy case. The bundle ships neither, and the point of
 * the helper is that their absence should not cost the user bold and italic:
 * with no file the four slots alias the four sans ones, which are backed by
 * real FreeSans faces, so <b> and <em> behave inside a cursive run exactly as
 * they do in ordinary text.
 *
 * With a file present, \a resname supplies the regular face and \a boldname an
 * optional companion beside it; the italic slots are slanted from whichever of
 * the two they belong with. There is no synthetic bold, so a family that ships
 * only a regular renders bold at regular weight -- visible, but honest, and the
 * same thing the serif and monospace slots have always done.
 *
 * \a base is the regular slot; the other three follow at the FB_STYLE_ offsets.
 */
static void fb_font_init_alias_family(const char *option,
                                      const char *resname,
                                      const char *boldname,
                                      const char *fontname,
                                      enum fb_face_e base)
{
        fb_faceid_t *regular;
        fb_faceid_t *bold;

        regular = fb_new_face(option, resname, fontname);

        if (regular == NULL) {
                fb_faces[base] = fb_faces[FB_FACE_SANS_SERIF];
                fb_faces[base + FB_STYLE_BOLD] =
                                fb_faces[FB_FACE_SANS_SERIF_BOLD];
                fb_faces[base + FB_STYLE_ITALIC] =
                                fb_faces[FB_FACE_SANS_SERIF_ITALIC];
                fb_faces[base + FB_STYLE_ITALIC_BOLD] =
                                fb_faces[FB_FACE_SANS_SERIF_ITALIC_BOLD];
                return;
        }

        fb_faces[base] = regular;

        bold = fb_new_face(NULL, boldname, fontname);
        if (bold == NULL)
                bold = regular;
        fb_faces[base + FB_STYLE_BOLD] = bold;

        fb_faces[base + FB_STYLE_ITALIC] = fb_new_oblique_face(regular);
        fb_faces[base + FB_STYLE_ITALIC_BOLD] = fb_new_oblique_face(bold);
}

/* exported interface documented in framebuffer/font.h */
bool fb_font_init(void)
{
        FT_Error error;
        FT_ULong max_cache_size;
        /* One FT_Face per FTC_FaceID, and the synthetic oblique slots each
         * add one over the same file, so the ceiling is above the slot count.
         *
         * Raised for web fonts: a page's downloaded faces, and the per-weight
         * instances of any variable one among them, are FTC_FaceIDs too, and
         * this is the number the manager will keep OPEN. Past it, it closes
         * the least recently used one and re-opens it on the next glyph --
         * which for a .woff2 means decompressing the whole file through
         * brotli again, per eviction. Cheaper to hold a few more open. */
        /* One FT_Face per @font-face slot (FB_WEBFONT_MAX = 32), plus a
         * 'wght' instance for each slot whose declared weight is not the
         * file's default (see fb_webfont_instance()), plus the bundled
         * families. A Google Fonts page reaches all of it: sport.rbc.ua
         * asks for six weights across five unicode-ranges and registers
         * 28 slots on its own. At 48 the cache thrashed -- every
         * measurement closed and re-opened faces, and a flush landing
         * between an FTC lookup and the FT_Face it returned corrupted
         * what came back. */
        FT_UInt max_faces = 128;
	fb_faceid_t *fb_face;

        /* freetype library initialise */
        error = FT_Init_FreeType( &library ); 
        if (error) {
                NSLOG(netsurf, INFO,
                      "Freetype could not initialised (code %d)", error);
                return false;
        }

        /* set the Glyph cache size up */
        max_cache_size = nsoption_int(fb_font_cachesize) * 1024; 

	if (max_cache_size < CACHE_MIN_SIZE) {
		max_cache_size = CACHE_MIN_SIZE;
	}

        /* cache manager initialise */
        error = FTC_Manager_New(library, 
                                max_faces, 
                                0, 
                                max_cache_size, 
                                ft_face_requester, 
                                NULL, 
                                &ft_cmanager);
        if (error) {
                NSLOG(netsurf, INFO,
                      "Freetype could not initialise cache manager (code %d)",
                      error);
                FT_Done_FreeType(library);
                return false;
        }

        error = FTC_CMapCache_New(ft_cmanager, &ft_cmap_cache);

        error = FTC_ImageCache_New(ft_cmanager, &ft_image_cache);

	/* need to obtain the generic font faces */

	/* Start with the sans serif font */
	fb_face = fb_new_face(nsoption_charp(fb_face_sans_serif),
			      "sans_serif.ttf",
			      NETSURF_FB_FONT_SANS_SERIF);
	if (fb_face == NULL) {
		/* The sans serif font is the default and must be found. */
                NSLOG(netsurf, INFO, "Could not find the default font");
                FTC_Manager_Done(ft_cmanager);
                FT_Done_FreeType(library);
                return false;
        } else {
		fb_faces[FB_FACE_SANS_SERIF] = fb_face;
	}

	/* Bold sans serif face */
	fb_face = fb_new_face(nsoption_charp(fb_face_sans_serif_bold),
                            "sans_serif_bold.ttf",
                            NETSURF_FB_FONT_SANS_SERIF_BOLD);
	if (fb_face == NULL) {
		/* seperate bold face unavailabe use the normal weight version */
		fb_faces[FB_FACE_SANS_SERIF_BOLD] = fb_faces[FB_FACE_SANS_SERIF];
	} else {
		fb_faces[FB_FACE_SANS_SERIF_BOLD] = fb_face;
	}

	/* Italic sans serif face */
	fb_face = fb_new_face(nsoption_charp(fb_face_sans_serif_italic),
			      "sans_serif_italic.ttf",
			      NETSURF_FB_FONT_SANS_SERIF_ITALIC);
	if (fb_face == NULL) {
		/* seperate italic face unavailabe use the normal weight version */
		fb_faces[FB_FACE_SANS_SERIF_ITALIC] = fb_faces[FB_FACE_SANS_SERIF];
	} else {
		fb_faces[FB_FACE_SANS_SERIF_ITALIC] = fb_face;
	}

	/* Bold italic sans serif face */
	fb_face = fb_new_face(nsoption_charp(fb_face_sans_serif_italic_bold), 
			      "sans_serif_italic_bold.ttf",
			      NETSURF_FB_FONT_SANS_SERIF_ITALIC_BOLD);
	if (fb_face == NULL) {
		/* seperate italic face unavailabe use the normal weight version */
		fb_faces[FB_FACE_SANS_SERIF_ITALIC_BOLD] = fb_faces[FB_FACE_SANS_SERIF];
	} else {
		fb_faces[FB_FACE_SANS_SERIF_ITALIC_BOLD] = fb_face;
	}

	/* No face sets use_bytecode, so every one of them is auto-hinted. The
	 * per-face machinery (fb_hint_flags()) is kept because the choice is a
	 * property of the font, not of the port -- but for this bundle the
	 * answer turned out to be the same for all nine files.
	 *
	 * FreeSans looked like the obvious exception: 4151 of its 4170 simple
	 * glyphs carry instructions, 725 KB of them, against 320 of 2061 for
	 * DejaVu Serif and none at all for Twemoji. Running it was tried and
	 * reverted twice now, because coverage is not quality -- FreeSans's
	 * instructions are FontForge's automatic output, and at the sizes this
	 * browser actually renders they close counters (the upper bowl of a
	 * 20px bold Cyrillic ve fills solid) and pull advances in until
	 * neighbouring words touch at 11px. The auto-hinter is duller and
	 * correct.
	 *
	 * Since no face runs its bytecode, the instruction streams and the
	 * fpgm/prep/cvt tables are dead weight in every file: ~1.2 MB across the
	 * four sans faces, ~92 KB across the rest. tools/strip-font-names.py is
	 * the place to drop them if that memory is wanted.
	 *
	 * Swapping the sans family (use-font.sh) is the case worth re-testing:
	 * a family with hand-tuned hinting would want the flag set on its four
	 * faces here. */

	/* serif face */
	fb_face = fb_new_face(nsoption_charp(fb_face_serif),
                            "serif.ttf",
			      NETSURF_FB_FONT_SERIF);
	if (fb_face == NULL) {
		/* serif face unavailabe use the default */
		fb_faces[FB_FACE_SERIF] = fb_faces[FB_FACE_SANS_SERIF];
	} else {
		fb_faces[FB_FACE_SERIF] = fb_face;
	}

	/* bold serif face*/
	fb_face = fb_new_face(nsoption_charp(fb_face_serif_bold),
			      "serif_bold.ttf",
			      NETSURF_FB_FONT_SERIF_BOLD);
	if (fb_face == NULL) {
		/* bold serif face unavailabe use the normal weight */
		fb_faces[FB_FACE_SERIF_BOLD] = fb_faces[FB_FACE_SERIF];
	} else {
		fb_faces[FB_FACE_SERIF_BOLD] = fb_face;
	}


	/* monospace face */
	fb_face = fb_new_face(nsoption_charp(fb_face_monospace),
			      "monospace.ttf",
			      NETSURF_FB_FONT_MONOSPACE);
	if (fb_face == NULL) {
		/* serif face unavailabe use the default */
		fb_faces[FB_FACE_MONOSPACE] = fb_faces[FB_FACE_SANS_SERIF];
	} else {
		fb_faces[FB_FACE_MONOSPACE] = fb_face;
	}

	/* bold monospace face*/
	fb_face = fb_new_face(nsoption_charp(fb_face_monospace_bold),
			      "monospace_bold.ttf",
			      NETSURF_FB_FONT_MONOSPACE_BOLD);
	if (fb_face == NULL) {
		/* bold serif face unavailabe use the normal weight */
		fb_faces[FB_FACE_MONOSPACE_BOLD] = fb_faces[FB_FACE_MONOSPACE];
	} else {
		fb_faces[FB_FACE_MONOSPACE_BOLD] = fb_face;
	}

	/* Italic serif and monospace, synthesised by slanting the upright face.
	 *
	 * The bundle has no serif_italic.ttf or monospace_italic.ttf, and until
	 * now fb_fill_scalar() did not even look at the italic flag for those
	 * two families: <em> inside serif body text and inside <pre> came out
	 * upright, indistinguishable from its surroundings.
	 *
	 * A sheared upright is not a real italic -- a true serif italic is a
	 * different design, with a single-storey a and cursive letterforms, and
	 * DejaVu Serif Italic exists if we ever want to ship it. But for
	 * monospace, slanting is what an oblique face is anyway, and for serif
	 * it is the difference between emphasis being visible and not.
	 *
	 * If the upright face is missing the slot is left NULL, and the italic
	 * branch in fb_fill_scalar() falls back to the upright slot, i.e. to the
	 * old behaviour. */
	fb_faces[FB_FACE_SERIF_ITALIC] =
			fb_new_oblique_face(fb_faces[FB_FACE_SERIF]);
	fb_faces[FB_FACE_SERIF_ITALIC_BOLD] =
			fb_new_oblique_face(fb_faces[FB_FACE_SERIF_BOLD]);
	fb_faces[FB_FACE_MONOSPACE_ITALIC] =
			fb_new_oblique_face(fb_faces[FB_FACE_MONOSPACE]);
	fb_faces[FB_FACE_MONOSPACE_ITALIC_BOLD] =
			fb_new_oblique_face(fb_faces[FB_FACE_MONOSPACE_BOLD]);

	/* Cursive and fantasy.
	 *
	 * Neither ships a file, and both used to collapse to a single slot
	 * holding the upright sans face -- so <b> and <em> inside them did
	 * nothing at all, which is worse than the serif and monospace gaps
	 * because there the weight at least worked.
	 *
	 * Both now get the full four, built by fb_font_init_alias_family():
	 * with no file of their own they alias the four sans slots outright,
	 * which have real bold and italic files, and with a file present they
	 * use it, look for a matching _bold.ttf beside it and slant for the
	 * italic slots. */
	fb_font_init_alias_family(nsoption_charp(fb_face_cursive),
				  "cursive.ttf", "cursive_bold.ttf",
				  NETSURF_FB_FONT_CURSIVE,
				  FB_FACE_CURSIVE);

	fb_font_init_alias_family(nsoption_charp(fb_face_fantasy),
				  "fantasy.ttf", "fantasy_bold.ttf",
				  NETSURF_FB_FONT_FANTASY,
				  FB_FACE_FANTASY);

	/* Emoji fallback face (res/fonts/emoji.ttf). Optional: if absent, emoji and
	 * other glyphs the text fonts lack simply keep showing the .notdef box
	 * as before. Used by fb_getglyph() when the selected face has no glyph
	 * for a codepoint. */
	fb_faces[FB_FACE_EMOJI] = fb_new_face(NULL, "emoji.ttf", "Emoji");


        /* set the default render mode */
        if (nsoption_bool(fb_font_monochrome) == false &&
            nsoption_bool(fb_font_subpixel) == true) {
                /* Subpixel (ClearType-style) rendering. Each glyph is
                 * rasterised three times at one-third pixel offsets, giving one
                 * coverage byte per colour channel, and framebuffer_plot_text()
                 * hands the result to nsfb_plot_glyph_lcd().
                 *
                 * This FreeType is built without
                 * FT_CONFIG_OPTION_SUBPIXEL_RENDERING, so the smooth renderer
                 * uses its Harmony path: no LCD filter is involved, and
                 * FT_Library_SetLcdFilter() would return
                 * FT_Err_Unimplemented_Feature -- the knob that does apply is
                 * the subpixel geometry below.
                 *
                 * Harmony defaults to an RGB-striped panel, placing the first
                 * of the three coverage bytes a third of a pixel to the LEFT.
                 * The blitter always treats those bytes as red, green, blue, so
                 * a BGR panel is handled by mirroring the offsets rather than by
                 * swapping bytes at draw time. */
                ft_load_type = FT_LOAD_TARGET_LCD;

                if (nsoption_bool(fb_font_subpixel_bgr) == true) {
                        FT_Vector sub[3];

                        sub[0].x = 21;  /* 21/64 == 1/3 pixel */
                        sub[0].y = 0;
                        sub[1].x = 0;
                        sub[1].y = 0;
                        sub[2].x = -21;
                        sub[2].y = 0;

                        FT_Library_SetLcdGeometry(library, sub);
                }
        } else if (nsoption_bool(fb_font_monochrome) == true) {
                /* 1-bit output, no antialiasing. TARGET_MONO goes with it so the
                 * auto-hinter grid-fits stems onto whole pixels: without it the
                 * hinter aims for the greyscale target and the 1-bit threshold
                 * then eats stems that landed on half-covered pixels, which
                 * shows up as thin strokes dropping out at body-text sizes. */
                ft_load_type = FT_LOAD_MONOCHROME | FT_LOAD_TARGET_MONO;
        } else {
                ft_load_type = 0;
        }
        
        return true;
}

/* exported interface documented in framebuffer/font.h */
/** Free the downloaded @font-face table; defined with the rest of it below. */
static void fb_webfont_finalise(void);

bool fb_font_finalise(void)
{
	int i, j;

        /* Before the manager goes: after FTC_Manager_Done() the FTC_FaceIDs
         * mean nothing, and the bytes behind them would be left behind. */
        fb_webfont_finalise();

        FTC_Manager_Done(ft_cmanager);
        FT_Done_FreeType(library);

	for (i = 0; i < FB_FACE_COUNT; i++) {
		if (fb_faces[i] == NULL)
			continue;

		/* Unset any faces that duplicate this one */
		for (j = i + 1; j < FB_FACE_COUNT; j++) {
			if (fb_faces[i] == fb_faces[j])
				fb_faces[j] = NULL;
		}

		free(fb_faces[i]->fontfile);
		free(fb_faces[i]);

		fb_faces[i] = NULL;
	}

        return true;
}

/* CSS italic and oblique both land on a slanted face here; the port has no
 * separate true-italic and obliqued-roman to choose between. */
static bool fb_style_is_italic(const plot_font_style_t *fstyle)
{
        return (fstyle->flags & (FONTF_ITALIC | FONTF_OBLIQUE)) != 0;
}


/*
 * Downloaded @font-face faces.
 * ---------------------------
 * content/handlers/html/webfont.c fetches what a page's @font-face rules
 * point at and calls fb_font_add_webfont() with the file. Everything below
 * that call is the same machinery the bundled faces use: an fb_faceid_t, the
 * FTC cache manager keyed on its pointer, the same glyph cache, the same
 * blitters. The only difference is where the bytes came from.
 *
 * The table is global rather than per document, because the only thing the
 * drawing side is given is a plot_font_style_t, which names families and
 * knows nothing about which page it belongs to. Two documents asking for
 * "Inter" therefore share one entry -- which is what makes a reload, a second
 * tab on the same site, or a same-site navigation cost nothing -- and the
 * documents hold references, so the face and its bytes go when the last one
 * does. Two DIFFERENT sites' idea of "Inter" would collide; the loser gets a
 * typeface of the right name and the wrong design, which is the mildest
 * failure available here and has never been visible in testing.
 *
 * Several entries may share one (family, weight, italic) key on purpose: that
 * is a subsetted family (Google Fonts splits a face into latin / cyrillic /
 * greek slices that differ only in unicode-range, which the CSS engine does
 * not read). fb_resolve_glyph() walks the siblings for a character the first
 * slice lacks, which puts Cyrillic text in the author's typeface rather than
 * in a bundled fallback.
 */

/** Faces held at once, across every document. Each is an open FT_Face and its
 * file kept resident, so this is a memory ceiling as much as a count. */
#define FB_WEBFONT_MAX 32

/** Per-weight instances kept for one variable face. Four covers the body,
 * heading, and one or two display weights a design actually uses. */
#define FB_WEBFONT_INSTANCES 4

/** One GSUB ligature the cmap can spell: its component string and the
 * codepoint the cmap gives the ligature glyph. */
struct fb_liga_ent {
        char *name;
        uint32_t ucs4;
};

struct fb_webfont_s {
        char *family;           /**< lowercased ASCII, NULL for a free slot */
        int weight_min;
        int weight_max;
        int italic;
        long len;               /**< file size, part of the identity */
        unsigned int refs;      /**< documents holding this face */
        uintptr_t id;           /**< handle given back to the core */
        fb_faceid_t *face;      /**< the file's default instance; owns data */
        /* A variable face -- one whose @font-face declared a weight RANGE --
         * is one file that contains every weight in it, and FreeType hands
         * back its default instance unless told otherwise. These are that
         * file re-opened with the 'wght' axis set, built on demand as the
         * page asks for weights, so that <b> in a variable web font is bold
         * rather than the same regular the body text got. */
        fb_faceid_t *inst[FB_WEBFONT_INSTANCES];
        int inst_weight[FB_WEBFONT_INSTANCES];
        signed char inst_oblique[FB_WEBFONT_INSTANCES];
        unsigned int n_inst;
        /* Whether the file really carries a 'wght' axis, and where that axis
         * sits by default. Both read once, from the face the registration
         * opened: instancing a static file is pure waste (one more FT_Face
         * per weight for identical glyphs), and instancing a variable one at
         * the weight it already stands at is the same waste. */
        int variable;
        int def_weight;
        /* GSUB 'liga' ligatures whose glyphs the cmap also names: for an icon
         * face (Material Symbols) that is the name -> Private Use Area map
         * that turns the text "cloud_off" into one icon glyph. Built lazily
         * by fb_webfont_build_liga() on the first candidate string. */
        struct fb_liga_ent *liga;       /**< sorted by name */
        int n_liga;
        signed char liga_state;         /**< 0 unbuilt, 1 built, -1 none */
};

static struct fb_webfont_s fb_webfonts[FB_WEBFONT_MAX];
static unsigned int fb_webfont_used;    /**< high water mark of slots */
static uintptr_t fb_webfont_next_id = 1;


/** ASCII lowercase copy of \a s, or NULL. Family names are matched
 * case-insensitively, as CSS requires, and folding once at registration keeps
 * the per-glyph path to a plain byte compare. */
static char *fb_webfont_fold(const char *s)
{
        char *out;
        size_t i;

        if (s == NULL)
                return NULL;

        out = strdup(s);
        if (out == NULL)
                return NULL;

        for (i = 0; out[i] != 0; i++) {
                if (out[i] >= 'A' && out[i] <= 'Z')
                        out[i] += 'a' - 'A';
        }

        return out;
}


/** Is \a name (as CSS spells it) this entry's family? */
static bool fb_webfont_is_family(const struct fb_webfont_s *wf,
                const char *name, size_t len)
{
        size_t i;

        if (wf->family == NULL)
                return false;

        for (i = 0; i < len; i++) {
                char ch = name[i];

                if (ch >= 'A' && ch <= 'Z')
                        ch += 'a' - 'A';
                if (wf->family[i] == 0 || wf->family[i] != ch)
                        return false;
        }

        return wf->family[len] == 0;
}


/**
 * How badly this face misses \a weight; lower is better.
 *
 * The CSS font-matching rules, which are asymmetric: 400 tries 500 before
 * anything lighter, 500 tries 400, and outside that pair the search runs
 * towards the asked-for weight's own side first. The same arithmetic as
 * webfont.c's, and it has to stay the same -- that side decides what to
 * download, this side decides what to draw, and a disagreement means a face
 * fetched and never used.
 */
static int fb_webfont_weight_distance(const struct fb_webfont_s *wf,
                int weight)
{
        int lo = wf->weight_min;
        int hi = wf->weight_max;
        bool heavier;

        if (weight >= lo && weight <= hi)
                return 0;

        heavier = weight < lo;

        if (weight < 400)
                return heavier ? 1000 + (lo - weight) : (weight - hi);

        if (weight > 500)
                return heavier ? (lo - weight) : 1000 + (weight - hi);

        if (weight == 400 && lo <= 500 && hi >= 500)
                return 1;
        if (weight == 500 && lo <= 400 && hi >= 400)
                return 1;

        return heavier ? 1000 + (lo - weight) : 2000 + (weight - hi);
}


/** The table entry a face belongs to, or NULL if it is a bundled one. */
static struct fb_webfont_s *fb_webfont_of(const fb_faceid_t *face)
{
        unsigned int i, j;

        for (i = 0; i < fb_webfont_used; i++) {
                struct fb_webfont_s *wf = &fb_webfonts[i];

                if (wf->family == NULL)
                        continue;

                if (wf->face == face)
                        return wf;

                for (j = 0; j < wf->n_inst; j++) {
                        if (wf->inst[j] == face)
                                return wf;
                }
        }

        return NULL;
}


/**
 * The face to draw \a wf with at \a weight, slanted if \a oblique.
 *
 * Two things can make the file's own default instance the wrong face:
 *
 *  - a VARIABLE font stands at its `wght` default (Regular, for Roboto) until
 *    the axis is moved, and
 *  - a family that ships no italic file has to be sheared to answer an italic
 *    request, the way fb_new_oblique_face() does for the bundled faces.
 *
 * Both are properties of the FT_Face, not of a glyph, so each combination
 * needs its own fb_faceid_t -- which is also what keeps FTC's glyph cache from
 * mixing them. They are built on demand and kept in the slot's small table.
 */
static fb_faceid_t *fb_webfont_instance(struct fb_webfont_s *wf, int weight,
                int oblique)
{
        fb_faceid_t *newf;
        FT_Face aface;
        unsigned int i;
        int best = -1;

        if (wf->variable == 0) {
                weight = 0;             /* static file: no axis to move */
        } else if (wf->weight_min >= wf->weight_max) {
                /* One DECLARED weight -- but the file behind it is still
                 * variable, and FreeType hands back its default instance, so
                 * the axis has to be moved to the weight the @font-face
                 * claims to be.
                 *
                 * This is not a corner case: `fonts.googleapis.com/css2?
                 * family=Roboto:wght@300;400;500;700;900` answers with one
                 * @font-face per weight per unicode-range, every one of them
                 * pointing at the SAME variable woff2 -- the log shows six
                 * `WEBFONT loaded Roboto w=NNN-NNN 20556 bytes` lines for one
                 * file. Returning the base face here rendered all six at 400,
                 * so every heading, <b> and 700/900 logo on a Google Fonts
                 * page came out regular weight. sport.rbc.ua's whole right
                 * rail -- "РЕЙТИНГ БУКМЕКЕРІВ", "GGBET", the GG.BET wordmark
                 * -- was flat text next to Chrome's bold. */
                weight = wf->weight_min;
        } else {
                if (weight < wf->weight_min)
                        weight = wf->weight_min;
                if (weight > wf->weight_max)
                        weight = wf->weight_max;
        }

        if (weight == wf->def_weight)
                weight = 0;             /* the axis is already there */

        if (weight == 0 && oblique == 0)
                return wf->face;

        for (i = 0; i < wf->n_inst; i++) {
                if (wf->inst_weight[i] == weight &&
                    wf->inst_oblique[i] == (signed char) oblique)
                        return wf->inst[i];

                if (wf->inst_oblique[i] != (signed char) oblique)
                        continue;

                if (best < 0 ||
                    abs(wf->inst_weight[i] - weight) <
                    abs(wf->inst_weight[best] - weight))
                        best = (int) i;
        }

        if (wf->n_inst >= FB_WEBFONT_INSTANCES)
                return best >= 0 ? wf->inst[best] : wf->face;

        newf = calloc(1, sizeof(fb_faceid_t));
        if (newf == NULL)
                return wf->face;

        newf->has_kern = -1;
        newf->has_colr = -1;
        newf->data = wf->face->data;    /* shared; the base face owns it */
        newf->datalen = wf->face->datalen;
        newf->owns_data = 0;
        newf->var_weight = weight;
        newf->oblique = oblique;

        if (FTC_Manager_LookupFace(ft_cmanager, (FTC_FaceID) newf,
                                   &aface) != 0) {
                free(newf);
                return wf->face;
        }

        wf->inst[wf->n_inst] = newf;
        wf->inst_weight[wf->n_inst] = weight;
        wf->inst_oblique[wf->n_inst] = (signed char) oblique;
        wf->n_inst++;

        return newf;
}


/**
 * The downloaded face \a fstyle asks for, or NULL.
 *
 * The font-family list is walked in order and the FIRST family with any
 * downloaded face wins, which is what the cascade means by a font list: the
 * names after it are fallbacks for a family that is not there, and a family
 * whose file has arrived is there.
 */
static struct fb_webfont_s *fb_webfont_lookup(const plot_font_style_t *fstyle)
{
        unsigned int i, f;
        bool italic;

        if (fb_webfont_used == 0 || fstyle->families == NULL)
                return NULL;

        italic = fb_style_is_italic(fstyle);

        for (f = 0; fstyle->families[f] != NULL; f++) {
                lwc_string *name = fstyle->families[f];
                const char *data = lwc_string_data(name);
                size_t len = lwc_string_length(name);
                struct fb_webfont_s *best = NULL;
                int best_score = 0;

                for (i = 0; i < fb_webfont_used; i++) {
                        struct fb_webfont_s *wf = &fb_webfonts[i];
                        int score;

                        if (fb_webfont_is_family(wf, data, len) == false)
                                continue;

                        /* A real italic beats an upright one of any weight;
                         * an upright one still beats falling back to a
                         * bundled face, because the author's typeface upright
                         * is closer to the design than someone else's. */
                        score = fb_webfont_weight_distance(wf, fstyle->weight) +
                                        ((wf->italic != 0) != italic ?
                                                10000 : 0);

                        if (best == NULL || score < best_score) {
                                best = wf;
                                best_score = score;
                        }
                }

                if (best != NULL)
                        return best;
        }

        return NULL;
}


/*
 * Icon-font ligatures.
 * --------------------
 * Material Symbols (and Material Icons before it) draws nothing for the PUA
 * codepoint route most icon fonts take: the page writes the icon's NAME --
 * <span class="material-symbols-outlined">cloud_off</span> -- and the font's
 * GSUB 'liga' feature substitutes the letter run for the icon glyph. This
 * port shapes text per codepoint and has no substitution pass, so every
 * button on deepstatemap.live's sidebar rendered as the raw word.
 *
 * A full shaping pass is not needed for that idiom: the element's whole text
 * IS one ligature name. So the GSUB is walked once per face for its 'liga'
 * ligatures, each component glyph is spelled back into a character through
 * the cmap (built in reverse), and what remains is a name -> codepoint table.
 * The measuring and drawing entry points then treat a string that matches a
 * name, whole, as the single codepoint -- which the per-codepoint machinery
 * (advance cache, glyph cache, COLR) already knows how to handle, because
 * Material fonts also map their icons in the Private Use Area.
 *
 * A text face with ordinary f-i ligatures builds a tiny or empty table: its
 * ligature glyphs have no cmap entry of their own, so they cannot be spelled
 * and are skipped.
 */

static uint16_t fb_rd16(const unsigned char *p)
{
        return (uint16_t) ((p[0] << 8) | p[1]);
}

static int fb_liga_ent_cmp(const void *a, const void *b)
{
        return strcmp(((const struct fb_liga_ent *) a)->name,
                      ((const struct fb_liga_ent *) b)->name);
}

#define FB_LIGA_NAME_MAX 47
#define FB_LIGA_MAX      8192

/* Append NAME -> UCS4, growing the array. */
static void fb_liga_add(struct fb_webfont_s *wf, int *cap,
                const char *name, uint32_t ucs4)
{
        if (wf->n_liga >= FB_LIGA_MAX)
                return;
        if (wf->n_liga == *cap) {
                int ncap = *cap ? *cap * 2 : 256;
                struct fb_liga_ent *ne = realloc(wf->liga,
                                ncap * sizeof(*ne));
                if (ne == NULL)
                        return;
                wf->liga = ne;
                *cap = ncap;
        }
        wf->liga[wf->n_liga].name = strdup(name);
        if (wf->liga[wf->n_liga].name == NULL)
                return;
        wf->liga[wf->n_liga].ucs4 = ucs4;
        wf->n_liga++;
}

/* One LigatureSubst (GSUB lookup type 4) subtable at T[OFF..LEN). G2C maps
 * glyph -> lowest cmap codepoint, NG entries. */
static void fb_liga_subtable(struct fb_webfont_s *wf, int *cap,
                const unsigned char *t, size_t len, size_t off,
                const uint32_t *g2c, long ng)
{
        size_t cov, nsets, i;
        uint16_t *first = NULL;
        size_t nfirst = 0;

        if (off + 6 > len || fb_rd16(t + off) != 1)
                return;
        cov = off + fb_rd16(t + off + 2);
        nsets = fb_rd16(t + off + 4);
        if (off + 6 + nsets * 2 > len || cov + 4 > len)
                return;

        /* Coverage: the FIRST glyph of each ligature set, by set index. */
        if (fb_rd16(t + cov) == 1) {
                nfirst = fb_rd16(t + cov + 2);
                if (cov + 4 + nfirst * 2 > len)
                        return;
                first = malloc(nfirst * sizeof(*first));
                if (first == NULL)
                        return;
                for (i = 0; i < nfirst; i++)
                        first[i] = fb_rd16(t + cov + 4 + i * 2);
        } else if (fb_rd16(t + cov) == 2) {
                size_t nrange = fb_rd16(t + cov + 2), r;

                if (cov + 4 + nrange * 6 > len)
                        return;
                for (r = 0; r < nrange; r++)
                        nfirst += fb_rd16(t + cov + 4 + r * 6 + 2) -
                                  fb_rd16(t + cov + 4 + r * 6) + 1;
                if (nfirst > 65536)
                        return;
                first = malloc(nfirst * sizeof(*first));
                if (first == NULL)
                        return;
                i = 0;
                for (r = 0; r < nrange; r++) {
                        uint16_t g0 = fb_rd16(t + cov + 4 + r * 6);
                        uint16_t g1 = fb_rd16(t + cov + 4 + r * 6 + 2);
                        uint16_t g;

                        for (g = g0; i < nfirst; g++) {
                                first[i++] = g;
                                if (g == g1)
                                        break;
                        }
                }
        } else {
                return;
        }

        if (nsets > nfirst)
                nsets = nfirst;

        for (i = 0; i < nsets; i++) {
                size_t set = off + fb_rd16(t + off + 6 + i * 2);
                size_t nlig, l;
                uint32_t c0;

                if (first[i] >= ng || (c0 = g2c[first[i]]) == 0 ||
                    c0 < 0x20 || c0 > 0x7e)
                        continue;
                if (set + 2 > len)
                        continue;
                nlig = fb_rd16(t + set);
                if (set + 2 + nlig * 2 > len)
                        continue;

                for (l = 0; l < nlig; l++) {
                        size_t lig = set + fb_rd16(t + set + 2 + l * 2);
                        size_t ncomp, k;
                        uint32_t ligc;
                        uint16_t ligglyph;
                        char name[FB_LIGA_NAME_MAX + 1];
                        size_t nlen = 0;

                        if (lig + 4 > len)
                                continue;
                        ligglyph = fb_rd16(t + lig);
                        ncomp = fb_rd16(t + lig + 2);
                        if (ncomp < 1 || ncomp > FB_LIGA_NAME_MAX ||
                            lig + 4 + (ncomp - 1) * 2 > len)
                                continue;
                        if (ligglyph >= ng || (ligc = g2c[ligglyph]) == 0)
                                continue;
                        /* A TEXT font's fi/fl/ffi ligatures carry the
                         * Unicode presentation forms (U+FB00..FB4F) in
                         * their cmap. Matching those turned a measured
                         * "fi" prefix into one glyph while the drawn line
                         * used two, and the caret landed off by the
                         * difference. Icon fonts map to the PUA. */
                        if (ligc >= 0xFB00 && ligc <= 0xFB4F)
                                continue;

                        name[nlen++] = (char) c0;
                        for (k = 0; k + 1 < ncomp; k++) {
                                uint16_t g = fb_rd16(t + lig + 4 + k * 2);
                                uint32_t c;

                                if (g >= ng || (c = g2c[g]) == 0 ||
                                    c < 0x20 || c > 0x7e)
                                        break;
                                name[nlen++] = (char) c;
                        }
                        if (k + 1 < ncomp)
                                continue;       /* an unspellable component */
                        name[nlen] = 0;

                        /* Material's cmap maps 'A' and 'a' to the SAME
                         * glyph, and the lowest-codepoint reverse map then
                         * spells every name in capitals -- while the page
                         * writes "cloud_off". Fold to what is matched. */
                        for (k = 0; k < nlen; k++) {
                                if (name[k] >= 'A' && name[k] <= 'Z')
                                        name[k] += 'a' - 'A';
                        }

                        fb_liga_add(wf, cap, name, ligc);
                }
        }

        free(first);
}

/* Walk the face's GSUB for 'liga' ligatures and build wf->liga. */
static void fb_webfont_build_liga(struct fb_webfont_s *wf)
{
        FT_Face face;
        FT_ULong len = 0;
        unsigned char *t = NULL;
        uint32_t *g2c = NULL;
        long ng;
        int cap = 0;
        size_t fl, ll, nfeat, f;
        FT_ULong charcode;
        FT_UInt gindex;

        wf->liga_state = -1;

        if (FTC_Manager_LookupFace(ft_cmanager, (FTC_FaceID) wf->face,
                                   &face) != 0)
                return;
        if (FT_Load_Sfnt_Table(face, TTAG_GSUB, 0, NULL, &len) != 0 ||
            len < 10 || len > 4 * 1024 * 1024)
                return;
        t = malloc(len);
        if (t == NULL)
                return;
        if (FT_Load_Sfnt_Table(face, TTAG_GSUB, 0, t, &len) != 0)
                goto out;

        /* cmap in reverse: glyph -> lowest codepoint that names it. Lowest
         * keeps the ASCII letters for components; an icon glyph only ever has
         * its PUA point. */
        ng = face->num_glyphs;
        if (ng <= 0 || ng > 65536)
                goto out;
        g2c = calloc((size_t) ng, sizeof(*g2c));
        if (g2c == NULL)
                goto out;
        charcode = FT_Get_First_Char(face, &gindex);
        while (gindex != 0) {
                if ((long) gindex < ng &&
                    (g2c[gindex] == 0 || charcode < g2c[gindex]))
                        g2c[gindex] = (uint32_t) charcode;
                charcode = FT_Get_Next_Char(face, charcode, &gindex);
        }

        fl = fb_rd16(t + 6);    /* FeatureList */
        ll = fb_rd16(t + 8);    /* LookupList */
        if (fl + 2 > len || ll + 2 > len)
                goto out;
        nfeat = fb_rd16(t + fl);
        if (fl + 2 + nfeat * 6 > len)
                goto out;

        for (f = 0; f < nfeat; f++) {
                const unsigned char *rec = t + fl + 2 + f * 6;
                size_t ft_off, nlk, i, nlookups;

                /* Material Symbols files their names under 'rlig' (required
                 * ligatures -- so environments that let users disable 'liga'
                 * still draw icons); Material Icons and others use 'liga'. */
                if (memcmp(rec, "liga", 4) != 0 &&
                    memcmp(rec, "rlig", 4) != 0)
                        continue;
                ft_off = fl + fb_rd16(rec + 4);
                if (ft_off + 4 > len)
                        continue;
                nlk = fb_rd16(t + ft_off + 2);
                if (ft_off + 4 + nlk * 2 > len)
                        continue;
                nlookups = fb_rd16(t + ll);

                for (i = 0; i < nlk; i++) {
                        size_t idx = fb_rd16(t + ft_off + 4 + i * 2);
                        size_t lo, nsub, s;
                        uint16_t type;

                        if (idx >= nlookups ||
                            ll + 2 + idx * 2 + 2 > len)
                                continue;
                        lo = ll + fb_rd16(t + ll + 2 + idx * 2);
                        if (lo + 6 > len)
                                continue;
                        type = fb_rd16(t + lo);
                        nsub = fb_rd16(t + lo + 4);
                        if (lo + 6 + nsub * 2 > len)
                                continue;

                        for (s = 0; s < nsub; s++) {
                                size_t sub = lo + fb_rd16(t + lo + 6 + s * 2);
                                uint16_t st = type;

                                /* Extension lookup: one indirection. */
                                if (st == 7) {
                                        uint32_t ext;

                                        if (sub + 8 > len ||
                                            fb_rd16(t + sub) != 1)
                                                continue;
                                        st = fb_rd16(t + sub + 2);
                                        ext = ((uint32_t) fb_rd16(t + sub + 4)
                                                        << 16) |
                                              fb_rd16(t + sub + 6);
                                        if (ext > len)
                                                continue;
                                        sub += ext;
                                }
                                if (st != 4 || sub >= len)
                                        continue;
                                fb_liga_subtable(wf, &cap, t, len, sub,
                                                 g2c, ng);
                        }
                }
        }

        if (wf->n_liga > 0) {
                qsort(wf->liga, wf->n_liga, sizeof(*wf->liga),
                      fb_liga_ent_cmp);
                wf->liga_state = 1;
                NSLOG(netsurf, INFO, "webfont %s: %d spellable ligatures",
                      wf->family, wf->n_liga);
        }

out:
        free(g2c);
        free(t);
}

static void fb_metric_cache_flush(void);	/* defined with the caches */

static void fb_liga_free(struct fb_webfont_s *wf)
{
        int i;

        for (i = 0; i < wf->n_liga; i++)
                free(wf->liga[i].name);
        free(wf->liga);
        wf->liga = NULL;
        wf->n_liga = 0;
        wf->liga_state = 0;
}

/* exported interface documented in kolibrios/font_freetype.h */
uint32_t fb_liga_match(const plot_font_style_t *fstyle,
                const char *string, size_t length)
{
        struct fb_webfont_s *wf;
        char key[FB_LIGA_NAME_MAX + 1];
        size_t i;
        int lo, hi;

        if (length < 2 || length > FB_LIGA_NAME_MAX)
                return 0;
        for (i = 0; i < length; i++) {
                char ch = string[i];

                if ((ch < 'a' || ch > 'z') && (ch < '0' || ch > '9') &&
                    ch != '_')
                        return 0;
        }

        wf = fb_webfont_lookup(fstyle);
        if (wf == NULL)
                return 0;
        if (wf->liga_state == 0)
                fb_webfont_build_liga(wf);
        if (wf->liga_state < 0 || wf->n_liga == 0)
                return 0;

        memcpy(key, string, length);
        key[length] = 0;

        lo = 0;
        hi = wf->n_liga - 1;
        while (lo <= hi) {
                int mid = (lo + hi) / 2;
                int c = strcmp(wf->liga[mid].name, key);

                if (c == 0)
                        return wf->liga[mid].ucs4;
                if (c < 0)
                        lo = mid + 1;
                else
                        hi = mid - 1;
        }

        return 0;
}


/* exported interface documented in kolibrios/font.h */
nserror fb_font_add_webfont(const char *family, int weight_min,
                int weight_max, bool italic, const uint8_t *data, size_t len,
                uintptr_t *id)
{
        struct fb_webfont_s *slot = NULL;
        char *folded;
        fb_faceid_t *newf;
        FT_Face aface;
        unsigned int i;

        if (family == NULL || data == NULL || len == 0 || id == NULL)
                return NSERROR_BAD_PARAMETER;

        folded = fb_webfont_fold(family);
        if (folded == NULL)
                return NSERROR_NOMEM;

        /* Already held? Identity is the four descriptors plus the file size:
         * the same face fetched again -- a reload, another tab, a second
         * document on the same site -- is byte for byte the same download. */
        for (i = 0; i < fb_webfont_used; i++) {
                struct fb_webfont_s *wf = &fb_webfonts[i];

                if (wf->family != NULL && wf->len == (long) len &&
                    wf->weight_min == weight_min &&
                    wf->weight_max == weight_max &&
                    (wf->italic != 0) == italic &&
                    strcmp(wf->family, folded) == 0) {
                        free(folded);
                        wf->refs++;
                        *id = wf->id;
                        return NSERROR_OK;
                }
        }

        for (i = 0; i < FB_WEBFONT_MAX; i++) {
                if (fb_webfonts[i].family == NULL) {
                        slot = &fb_webfonts[i];
                        break;
                }
        }

        if (slot == NULL) {
                /* Full. Refusing is the right answer rather than evicting:
                 * an entry in here is being drawn with by some live document,
                 * and taking it away would swap that page's typeface out
                 * mid-read. The caller falls back to a bundled face. */
                free(folded);
                return NSERROR_NOSPACE;
        }

        newf = calloc(1, sizeof(fb_faceid_t));
        if (newf == NULL) {
                free(folded);
                return NSERROR_NOMEM;
        }

        newf->has_kern = -1;
        newf->has_colr = -1;
        newf->datalen = (long) len;
        newf->owns_data = 1;
        newf->data = malloc(len);
        if (newf->data == NULL) {
                free(newf);
                free(folded);
                return NSERROR_NOMEM;
        }
        memcpy(newf->data, data, len);

        /* Open it now rather than on first use: a file that FreeType cannot
         * read -- an EOT behind a lying format() hint, a truncated download,
         * a WOFF2 on a build without brotli -- has to be reported to the
         * caller while it still has other src candidates to try. */
        if (FTC_Manager_LookupFace(ft_cmanager, (FTC_FaceID) newf,
                                   &aface) != 0) {
                free(newf->data);
                free(newf);
                free(folded);
                return NSERROR_INVALID;
        }

        slot->family = folded;
        slot->weight_min = weight_min;
        slot->weight_max = weight_max;
        /* Does the file carry a 'wght' axis, and where does it rest? Asked
         * here, off the face the check above just opened, so the drawing path
         * never pays for it. FT_Get_MM_Var also answers for a named-instance
         * (non-variable) multiple-master face, hence the flag test first. */
        slot->variable = 0;
        slot->def_weight = 0;
        if ((aface->face_flags & FT_FACE_FLAG_MULTIPLE_MASTERS) != 0) {
                FT_MM_Var *mm = NULL;

                if (FT_Get_MM_Var(aface, &mm) == 0 && mm != NULL) {
                        FT_UInt ax;

                        for (ax = 0; ax < mm->num_axis; ax++) {
                                if (mm->axis[ax].tag != 0x77676874) /* wght */
                                        continue;
                                slot->variable = 1;
                                slot->def_weight =
                                        (int) (mm->axis[ax].def >> 16);
                                break;
                        }
                        FT_Done_MM_Var(library, mm);
                }
        }
        slot->italic = italic ? 1 : 0;
        slot->len = (long) len;
        slot->refs = 1;
        slot->id = fb_webfont_next_id++;
        slot->face = newf;

        /* Text measured before this face arrived (a Google Fonts cyrillic
         * slice landing after the latin one) was cached against the
         * fallback's advances under the primary face's key; it is
         * re-measured against the real glyphs now. */
        fb_metric_cache_flush();

        /* Build the one instance a single-weight variable face needs now,
         * while nothing is mid-lookup. fb_resolve_glyph() reaches for a
         * sibling face in the middle of resolving a glyph, and letting it
         * create an FT_Face there puts an FTC call inside an FTC operation --
         * the same hazard fb_glyph_kern() had. A weight RANGE still instances
         * lazily: which weights a page asks for is not known here, and that
         * path predates this. */
        if (slot->variable != 0 && slot->weight_min >= slot->weight_max)
                (void) fb_webfont_instance(slot, slot->weight_min, 0);

        if ((unsigned int) (slot - fb_webfonts) >= fb_webfont_used)
                fb_webfont_used = (unsigned int) (slot - fb_webfonts) + 1;

        *id = slot->id;

        return NSERROR_OK;
}


/** Drop every downloaded face, whoever is holding it. Shutdown only. */
static void fb_webfont_finalise(void)
{
        unsigned int i, j;

        for (i = 0; i < fb_webfont_used; i++) {
                struct fb_webfont_s *wf = &fb_webfonts[i];

                if (wf->family == NULL)
                        continue;

                for (j = 0; j < wf->n_inst; j++) {
                        if (wf->inst[j]->owns_data)
                                free(wf->inst[j]->data);
                        free(wf->inst[j]);
                }

                if (wf->face->owns_data)
                        free(wf->face->data);
                free(wf->face);
                free(wf->family);
                fb_liga_free(wf);
                memset(wf, 0, sizeof(*wf));
        }

        fb_webfont_used = 0;
        fb_metric_cache_flush();
}


/* exported interface documented in kolibrios/font.h */
void fb_font_drop_webfont(uintptr_t id)
{
        unsigned int i, j;

        for (i = 0; i < fb_webfont_used; i++) {
                struct fb_webfont_s *wf = &fb_webfonts[i];

                if (wf->family == NULL || wf->id != id)
                        continue;

                if (--wf->refs > 0)
                        return;

                /* The cache manager holds glyph bitmaps, advances and an
                 * open FT_Face against each of these FTC_FaceIDs. They have
                 * to go before the ids do, or a later face allocated at the
                 * same address inherits another font's cached glyphs. */
                for (j = 0; j < wf->n_inst; j++) {
                        FTC_Manager_RemoveFaceID(ft_cmanager,
                                                 (FTC_FaceID) wf->inst[j]);
                        if (wf->inst[j]->owns_data)
                                free(wf->inst[j]->data);
                        free(wf->inst[j]);
                }

                FTC_Manager_RemoveFaceID(ft_cmanager,
                                         (FTC_FaceID) wf->face);

                /* And our own advance/kerning caches, keyed on the face
                 * pointer: the next calloc readily returns this address for
                 * a different font, which then measured with this one's
                 * advances. */
                fb_metric_cache_flush();

                if (wf->face->owns_data)
                        free(wf->face->data);
                free(wf->face);
                free(wf->family);
                fb_liga_free(wf);
                memset(wf, 0, sizeof(*wf));

                /* Trim the high water mark so the per-glyph scan stays short
                 * on a page that loaded fonts and then navigated away. */
                while (fb_webfont_used > 0 &&
                       fb_webfonts[fb_webfont_used - 1].family == NULL) {
                        fb_webfont_used--;
                }

                return;
        }
}


/**
 * Pick the style slot of a family, degrading to what the family actually has.
 *
 * All five families are laid out as regular, bold, italic, italic-bold from
 * their \a base slot, so the choice is one offset. What the caller cannot know
 * is which of those slots are filled: a family with no italic file and no
 * slanted twin leaves them NULL, and a request for italic bold has to walk
 * back. Drop the italic first and keep the weight -- an unemphasised bold reads
 * closer to the author's intent than an emphasised regular does.
 */
static int fb_style_slot(const plot_font_style_t *fstyle, enum fb_face_e base)
{
        bool bold = fstyle->weight >= BOLD_WEIGHT;
        bool italic = fb_style_is_italic(fstyle);
        int slot;

        if (italic)
                slot = bold ? FB_STYLE_ITALIC_BOLD : FB_STYLE_ITALIC;
        else
                slot = bold ? FB_STYLE_BOLD : 0;

        if (fb_faces[base + slot] != NULL)
                return base + slot;

        if (slot == FB_STYLE_ITALIC_BOLD) {
                if (fb_faces[base + FB_STYLE_BOLD] != NULL)
                        return base + FB_STYLE_BOLD;
                if (fb_faces[base + FB_STYLE_ITALIC] != NULL)
                        return base + FB_STYLE_ITALIC;
        }

        /* The regular slot is always filled: sans is mandatory, and every other
         * family aliases it when its own file is missing. */
        return base;
}

/**
 * fill freetype scalar
 */
static void fb_fill_scalar(const plot_font_style_t *fstyle, FTC_Scaler srec)
{
        int selected_face = FB_FACE_DEFAULT;
        struct fb_webfont_s *wf;

        /* A downloaded @font-face for one of the families this style names
         * comes first: it is the typeface the author chose, and the generic
         * below is only the bucket the cascade put that name in when nothing
         * had been downloaded for it. Everything after this point -- sizing,
         * hinting, the glyph cache, the fallback walk in fb_resolve_glyph()
         * -- treats it as any other face. */
        wf = fb_webfont_lookup(fstyle);
        if (wf != NULL) {
                /* A family whose @font-face set carries no italic file still
                 * has to answer an italic request: shear it, as the bundled
                 * families are sheared. Google Fonts' `wght@...` URLs ship
                 * upright faces only unless the page also asks for `ital`,
                 * so `font-style: italic` on such a page drew upright text --
                 * sport.rbc.ua's GG.BET wordmark (`font-style:italic;
                 * font-weight:900`) came out as plain regular text. */
                int oblique = (wf->italic == 0 &&
                                fb_style_is_italic(fstyle)) ? 1 : 0;

                srec->face_id = (FTC_FaceID)
                                fb_webfont_instance(wf, fstyle->weight,
                                                    oblique);
                goto sized;
        }

	switch (fstyle->family) {
                                
	case PLOT_FONT_FAMILY_SERIF:
                selected_face = fb_style_slot(fstyle, FB_FACE_SERIF);
		break;

	case PLOT_FONT_FAMILY_MONOSPACE:
                selected_face = fb_style_slot(fstyle, FB_FACE_MONOSPACE);
		break;

	case PLOT_FONT_FAMILY_CURSIVE:
                selected_face = fb_style_slot(fstyle, FB_FACE_CURSIVE);
		break;

	case PLOT_FONT_FAMILY_FANTASY:
                selected_face = fb_style_slot(fstyle, FB_FACE_FANTASY);
		break;

	case PLOT_FONT_FAMILY_SANS_SERIF:
	default:
                selected_face = fb_style_slot(fstyle, FB_FACE_SANS_SERIF);
	}

        srec->face_id = (FTC_FaceID)fb_faces[selected_face];

sized:

	/* Whatever comes out of the cascade ends up here as a 26.6 size that
	 * FreeType will size a glyph bitmap from, so an absurd one is not a
	 * cosmetic problem: the cache manager tries to grow an array to match
	 * and dies inside ft_mem_realloc() with a nonsense count, a page fault
	 * a long way from whatever produced the size. Clamp it and say so, so
	 * the bad value is visible in the log instead.
	 *
	 * The ceiling is deliberately generous -- 1000pt is far past any real
	 * heading -- because this is a corruption tripwire, not a policy. */
	if (fstyle->size <= 0 || fstyle->size > 1000 * PLOT_STYLE_SCALE) {
		static int reported;

		/* `font-size: 0` is legal CSS and pages use it to collapse
		 * text they still want in the DOM. Callers short-circuit it
		 * before they get here (see fb_zero_size()), so reaching this
		 * point with 0 is a real fault -- but a page that does it
		 * often would otherwise fill the log with it, so only a value
		 * that cannot have come from the cascade is worth reporting. */
		if (reported < 8 && fstyle->size != 0) {
			NSLOG(netsurf, WARNING,
			      "FONTSIZE out of range: %d (scale %d), clamping",
			      fstyle->size, (int) PLOT_STYLE_SCALE);
			reported++;
		}

		srec->width = srec->height = 16 * 64;
	} else {
		srec->width = srec->height =
				(fstyle->size * 64) / PLOT_STYLE_SCALE;
	}

	srec->pixel = 0;

	srec->x_res = srec->y_res = browser_get_dpi();
}

/**
 * Draw \a ucs4 from the bundled icon face, if it has it.
 *
 * Returns the glyph index and points \a srec at the icon face, or 0 if the face
 * is absent or does not cover the codepoint.
 *
 * res/fonts/icons.ttf is Font Awesome 6 Free Solid with the Brands glyphs merged in
 * (tools/merge-icon-fonts.py): 2478 codepoints in one face. The two sets barely
 * overlap and solid wins where they do, so the merge loses nothing -- and the
 * Regular and v4-compatibility files that ship alongside them upstream are not
 * bundled at all, because every codepoint they carry is already covered here.
 * Regular is the outline cut of icons solid already has, and with no
 * font-family matching in this port there is no way to ask for it; the v4 shim
 * holds Font Awesome 4 codes that were reassigned in 5 and 6, and preferring
 * today's meaning is the right call for a browser reading today's web.
 *
 * The face is loaded on the first Private Use Area miss rather than in
 * fb_font_init(), because fb_new_face() opens the file to validate it and this
 * is 600 KB off a slow FAT16 disk that most pages never need: no PUA codepoint
 * on the page, no read.
 */
static FT_UInt fb_icon_glyph(uint32_t ucs4, FTC_Scaler srec)
{
	static bool loaded = false;
	fb_faceid_t *ffc;
	FT_UInt fidx;

	if (!loaded) {
		loaded = true;
		fb_faces[FB_FACE_ICONS] = fb_new_face(NULL, "icons.ttf",
						      "Icons");
	}

	ffc = fb_faces[FB_FACE_ICONS];
	if (ffc == NULL)
		return 0;

	fidx = FTC_CMapCache_Lookup(ft_cmap_cache, (FTC_FaceID)ffc,
				    ffc->cidx, ucs4);
	if (fidx != 0)
		srec->face_id = (FTC_FaceID)ffc;

	return fidx;
}

/* Icon webfonts place their glyphs in the Private Use Area and are delivered
 * as @font-face downloads, which we do not support: sites render
 * <i class="icon-..."></i> buttons as empty boxes (e.g. the phpbb post
 * toolbar). Font Awesome is handled by bundling it (fb_icon_glyph() above),
 * so this table is what is left when that misses: an install with the icon
 * files removed, and the other icon sets, which lay their own glyphs out in
 * the same range. The codepoints below are Font Awesome's, so for those other
 * sets it is a guess either way -- as it was before the bundle. Substitute a
 * visually close Unicode symbol and let the regular text / emoji fallback
 * faces draw something meaningful instead of a box. */
static uint32_t fb_pua_icon_subst(uint32_t ucs4)
{
	switch (ucs4) {
	case 0xf002: return 0x1F50D; /* search */
	case 0xf004: return 0x2764;  /* heart */
	case 0xf005: return 0x2605;  /* star */
	case 0xf006: return 0x2606;  /* star-o */
	case 0xf007: return 0x1F464; /* user */
	case 0xf00c: return 0x2713;  /* check */
	case 0xf00d: return 0x2715;  /* times */
	case 0xf013: return 0x2699;  /* cog */
	case 0xf014:
	case 0xf1f8: return 0x1F5D1; /* trash */
	case 0xf015: return 0x1F3E0; /* home */
	case 0xf017: return 0x1F551; /* clock */
	case 0xf019: return 0x2B07;  /* download */
	case 0xf023: return 0x1F512; /* lock */
	case 0xf02f: return 0x1F5A8; /* print */
	case 0xf040:
	case 0xf044:
	case 0xf303: return 0x270E;  /* pencil / edit */
	case 0xf053: return 0x2039;  /* chevron-left */
	case 0xf054: return 0x203A;  /* chevron-right */
	case 0xf055: return 0x2295;  /* plus-circle */
	case 0xf057: return 0x2297;  /* times-circle */
	case 0xf059:
	case 0xf128: return 0x003F;  /* question */
	case 0xf05a: return 0x2139;  /* info */
	case 0xf060: return 0x2190;  /* arrow-left */
	case 0xf061: return 0x2192;  /* arrow-right */
	case 0xf062: return 0x2191;  /* arrow-up */
	case 0xf063: return 0x2193;  /* arrow-down */
	case 0xf064:
	case 0xf112: return 0x21A9;  /* reply */
	case 0xf071: return 0x26A0;  /* warning */
	case 0xf073: return 0x1F4C5; /* calendar */
	case 0xf075:
	case 0xf086:
	case 0xf0e5:
	case 0xf27a: return 0x1F4AC; /* comment(s) */
	case 0xf077: return 0x2303;  /* chevron-up */
	case 0xf078: return 0x2304;  /* chevron-down */
	case 0xf07b: return 0x1F4C1; /* folder */
	case 0xf084: return 0x1F511; /* key */
	case 0xf087:
	case 0xf164: return 0x1F44D; /* thumbs-up */
	case 0xf088:
	case 0xf165: return 0x1F44E; /* thumbs-down */
	case 0xf095: return 0x260E;  /* phone */
	case 0xf09c: return 0x1F513; /* unlock */
	case 0xf0ad: return 0x1F527; /* wrench */
	case 0xf0c1: return 0x1F517; /* link */
	case 0xf0c5: return 0x1F4CB; /* copy */
	case 0xf0c9: return 0x2630;  /* bars / menu */
	case 0xf0e0: return 0x2709;  /* envelope */
	case 0xf0e2: return 0x21BA;  /* undo */
	case 0xf0eb: return 0x1F4A1; /* lightbulb */
	case 0xf0f3: return 0x1F514; /* bell */
	case 0xf10d: return 0x201C;  /* quote-left */
	case 0xf10e: return 0x201D;  /* quote-right */
	case 0xf118: return 0x1F642; /* smile */
	case 0xf12a: return 0x0021;  /* exclamation */
	default: return 0;
	}
}

/* A real (non-PUA) symbol that no face in the bundle draws. These are the
 * codepoints sites reach for when they want a UI glyph without shipping an
 * icon font -- a copy button as U+29C9, a menu button as U+2630 -- and the
 * system font that renders them on a desktop (Segoe UI Symbol, Symbola) is
 * not something we have. Map each to the nearest thing the bundle does carry:
 * a slightly different drawing beats a tofu box.
 *
 * Every target here must be a codepoint this table does not itself rewrite --
 * fb_resolve_glyph() retries exactly once.
 */
static uint32_t fb_symbol_subst(uint32_t ucs4)
{
	switch (ucs4) {
	case 0x29C9:	/* TWO JOINED SQUARES -- the usual "copy" glyph */
	case 0x1F5D0:	/* PAGES */
		return 0x2750;	/* UPPER RIGHT DROP-SHADOWED WHITE SQUARE */
	case 0x29C8:	/* SQUARED SQUARE */
		return 0x25A3;	/* WHITE SQUARE WITH BLACK SMALL SQUARE */
	case 0x1F5C9:	/* NOTE PAGE */
		return 0x25A1;	/* WHITE SQUARE */
	case 0x2630:	/* TRIGRAM FOR HEAVEN -- the hamburger menu, and what
			 * fb_pua_icon_subst() turns Font Awesome's bars into */
	case 0x2637:	/* TRIGRAM FOR EARTH */
		return 0x2261;	/* IDENTICAL TO */
	case 0x2B21:	/* WHITE HEXAGON */
		return 0x25EF;	/* LARGE CIRCLE */
	}
	return 0;
}

/* exported interface documented in font_freetype.h */
uint32_t fb_next_ucs4(const char *string, size_t length, size_t *offset)
{
        size_t off = *offset;
        uint32_t ucs4 = utf8_to_ucs4(string + off, length - off);
        size_t nxt = utf8_next(string, length, off);

        /* A variation selector belongs to the character in front of it: it is
         * drawn as part of it, never as a glyph of its own, and no line may be
         * broken between the two. U+FE0F asks for the emoji drawing, U+FE0E
         * for the text drawing (which is what the face lookup does anyway).
         * A skin-tone modifier or a ZWJ sequence is not handled here -- those
         * need real shaping, and each part still draws as itself. */
        while (nxt < length) {
                uint32_t vs = utf8_to_ucs4(string + nxt, length - nxt);

                if (vs == 0xFE0F) {
                        ucs4 |= FB_UCS4_EMOJI;
                } else if (vs != 0xFE0E) {
                        break;
                }

                nxt = utf8_next(string, length, nxt);
        }

        *offset = nxt;
        return ucs4;
}

static FT_Glyph fb_getglyph_uncached(const plot_font_style_t *fstyle,
                uint32_t ucs4);

/* exported interface documented in framebuffer/freetype_font.h */
FT_Glyph fb_getglyph(const plot_font_style_t *fstyle, uint32_t ucs4)
{
        uint64_t _t0 = nsk_prof_begin();
        FT_Glyph _g = fb_getglyph_uncached(fstyle, ucs4);
        nsk_prof_end(NSK_PROF_GLYPH, _t0);
        return _g;
}

/**
 * Hinting load flags for the face a glyph actually came from.
 *
 * Per-face rather than global: fb_font_init() marks the faces whose own
 * bytecode is worth running, everything else gets the auto-hinter. The face is
 * read off the scaler after fb_resolve_glyph() has run, so a glyph borrowed
 * from another face through the fallback walk is hinted the way that face
 * wants, not the way the requested one does.
 */
static FT_Int32 fb_hint_flags(FTC_FaceID face_id)
{
        const fb_faceid_t *fb_face = (const fb_faceid_t *)face_id;

        if (fb_face != NULL && fb_face->use_bytecode != 0)
                return 0;       /* let the TrueType interpreter run */

        return FT_LOAD_FORCE_AUTOHINT;
}

/**
 * Resolve \a ucs4 to the face and glyph index that will draw it.
 *
 * Fills \a srec (including the face the fallback walk settled on) and returns
 * the glyph index, 0 if no loaded face has the character. Shared between the
 * rasterising path below and the colour-layer path, which must agree on the
 * face or a COLR base glyph would be looked up in the wrong font.
 */
static FT_UInt fb_resolve_glyph(const plot_font_style_t *fstyle, uint32_t ucs4,
                FTC_Scaler srec)
{
        FT_UInt glyph_index;
        fb_faceid_t *fb_face;
        bool want_emoji = (ucs4 & FB_UCS4_EMOJI) != 0;

        ucs4 &= ~FB_UCS4_EMOJI;

        fb_fill_scalar(fstyle, srec);

        /* U+FE0F asked for the emoji presentation, so the emoji face gets
         * first refusal even when the text face has the character. The two
         * drawings are not interchangeable: a theme toggle written "☀️"
         * is a sun in every other browser, and the monospace face's U+2600 --
         * which the fallback walk below would never even look past -- is a
         * small line-art asterisk. */
        if (want_emoji) {
                fb_faceid_t *ffc = fb_faces[FB_FACE_EMOJI];

                if (ffc != NULL) {
                        FT_UInt fidx = FTC_CMapCache_Lookup(ft_cmap_cache,
                                        (FTC_FaceID)ffc, ffc->cidx, ucs4);
                        if (fidx != 0) {
                                srec->face_id = (FTC_FaceID)ffc;
                                return fidx;
                        }
                }
        }

        fb_face = (fb_faceid_t *)srec->face_id;

        glyph_index = FTC_CMapCache_Lookup(ft_cmap_cache, srec->face_id,
			fb_face->cidx, ucs4);

        /* A subsetted family: several downloaded faces share one family,
         * weight and style and differ only in which characters they carry
         * (unicode-range, which the CSS engine does not read). The one picked
         * above is whichever came first, so a character it lacks is looked
         * for in its siblings before anything else -- that is what puts the
         * Cyrillic on a Google Fonts page in the author's typeface rather
         * than in a bundled fallback. */
        if (glyph_index == 0 && fb_webfont_used > 0) {
                struct fb_webfont_s *own = fb_webfont_of(fb_face);
                unsigned int i;

                for (i = 0; own != NULL && i < fb_webfont_used; i++) {
                        struct fb_webfont_s *sib = &fb_webfonts[i];
                        FT_UInt fidx;

                        if (sib->family == NULL || sib == own)
                                continue;

                        if (sib->weight_min != own->weight_min ||
                            sib->weight_max != own->weight_max ||
                            sib->italic != own->italic ||
                            strcmp(sib->family, own->family) != 0)
                                continue;

                        {
                                fb_faceid_t *sf = fb_webfont_instance(sib,
                                                fstyle->weight,
                                                fb_face->oblique);

                                fidx = FTC_CMapCache_Lookup(ft_cmap_cache,
                                                (FTC_FaceID) sf,
                                                sf->cidx, ucs4);
                                if (fidx != 0) {
                                        srec->face_id = (FTC_FaceID) sf;
                                        return fidx;
                                }
                        }
                }
        }

        /* Icon-font codepoint with no glyph in our text faces. Try the
         * bundled Font Awesome faces first -- for the icon font the web
         * overwhelmingly uses, that draws the icon the author asked for
         * rather than an approximation of it.
         *
         * Failing that (Bootstrap Icons, Material Icons and the rest lay
         * their own glyphs out in the same range), substitute a regular
         * Unicode symbol and retry the primary face; the emoji fallback
         * below then picks it up when the text face lacks it. */
        if (glyph_index == 0 && ucs4 >= 0xE000 && ucs4 <= 0xF8FF) {
                uint32_t sub;

                glyph_index = fb_icon_glyph(ucs4, srec);
                if (glyph_index != 0)
                        return glyph_index;

                sub = fb_pua_icon_subst(ucs4);
                if (sub != 0) {
                        ucs4 = sub;
                        glyph_index = FTC_CMapCache_Lookup(ft_cmap_cache,
                                        srec->face_id, fb_face->cidx, ucs4);
                }
        }

        /* Fallback: the selected text face has no glyph for this codepoint
         * (index 0 == .notdef, i.e. the "tofu" box). Walk a chain of other
         * loaded faces and take the first that has one.
         *
         * The emoji face comes first so pictographic codepoints keep landing on
         * the emoji font as before. The text faces after it are the safety net
         * for faces with thinner coverage than the rest of the bundle: the bold
         * sans face is FreeSansBold, which is a much better weight match for
         * sans.ttf (FreeSans) than DejaVu Sans Bold was, but carries ~3600 fewer
         * codepoints -- no box drawing, no geometric shapes (arrow/bullet
         * triangles used by table sort headers and list markers), no U+20BD
         * ruble, no check marks. Borrowing those from a face that does have them
         * renders them in a slightly different design, which is invisible next
         * to the alternative of a tofu box. */
        if (glyph_index == 0) {
                static const enum fb_face_e fallback[] = {
                        FB_FACE_EMOJI,
                        FB_FACE_SANS_SERIF,
                        FB_FACE_SERIF,
                        FB_FACE_MONOSPACE,
                };
                size_t i;

                for (i = 0; i < NOF_ELEMENTS(fallback); i++) {
                        fb_faceid_t *ffc = fb_faces[fallback[i]];
                        FT_UInt fidx;

                        if (ffc == NULL ||
                            (fb_faceid_t *)srec->face_id == ffc)
                                continue;

                        /* Never take a Latin-1 character from the emoji
                         * face. Twemoji carries the KEYCAP BASES -- '#',
                         * '*' and '0'-'9' -- plus (C) and (R), because a
                         * keycap is that character followed by U+FE0F
                         * U+20E3, and it draws them as keycap components:
                         * at text size the bare glyph shows nothing.
                         *
                         * So a font that lacks digits lost them entirely
                         * rather than falling back: the emoji face comes
                         * first in this chain, claimed every digit, and
                         * drew none of them, while the letters beside them
                         * fell through to FreeSans and looked fine.
                         * weather.com is the case that found it -- "Feels
                         * Like 79" rendered as "Feels Like", "10 Day" as
                         * "Day", "As of 4:55 AM" as "As of : AM".
                         *
                         * Nothing below U+0100 is a pictograph on its own,
                         * so the whole block is safer taken from a text
                         * face. */
                        if (ucs4 < 0x100 && fallback[i] == FB_FACE_EMOJI)
                                continue;

                        fidx = FTC_CMapCache_Lookup(ft_cmap_cache,
                                        (FTC_FaceID)ffc, ffc->cidx, ucs4);
                        if (fidx != 0) {
                                srec->face_id = (FTC_FaceID)ffc;
                                glyph_index = fidx;
                                break;
                        }
                }
        }

        /* Nothing in the bundle draws it. Before giving up and painting a
         * tofu box, look for a substitute that is in the bundle and means the
         * same thing to a reader -- see fb_symbol_subst(). One round only:
         * every target below is a codepoint the substitution table itself
         * does not rewrite, so this recursion is depth 1. */
        if (glyph_index == 0) {
                uint32_t sub = fb_symbol_subst(ucs4);

                if (sub != 0)
                        return fb_resolve_glyph(fstyle, sub, srec);
        }

        return glyph_index;
}

static FT_Glyph fb_getglyph_uncached(const plot_font_style_t *fstyle,
                uint32_t ucs4)
{
        FT_UInt glyph_index;
        FTC_ScalerRec srec;
        FT_Glyph glyph;
        FT_Error error;

        /* glyph_index 0 is looked up anyway: rendering the face's .notdef box
         * for a character nothing covers is the historical behaviour. */
        glyph_index = fb_resolve_glyph(fstyle, ucs4, &srec);

        /* Hinting is chosen per face -- see fb_hint_flags() and the note in
         * fb_font_init(). Every face in the current bundle wants the
         * auto-hinter; the hook exists for a face that would not.
         *
         * This is a cache miss by definition: FTC_ImageCache_LookupScaler
         * returns the stored bitmap on a hit and no hinter runs at all, so the
         * cost of either hinter is paid once per (face, size, glyph). */
        error = FTC_ImageCache_LookupScaler(ft_image_cache,
                                            &srec,
                                            FT_LOAD_RENDER |
                                            fb_hint_flags(srec.face_id) |
                                            ft_load_type,
                                            glyph_index,
                                            &glyph, 
                                            NULL);
	if (error != 0)
		return NULL;

        return glyph;
}


/*
 * Colour emoji, COLRv0.
 *
 * The emoji face (res/fonts/emoji.ttf, Twemoji Mozilla) stores each emoji as a stack
 * of ordinary outline glyphs -- nine per emoji on average -- plus a COLR table
 * mapping the base glyph to its layer list and a CPAL palette of fills. That
 * shape is what makes colour cheap here: every layer goes through the exact
 * same FTC_ImageCache rasterisation as any text glyph (subpixel and monochrome
 * modes included), and the existing glyph8/glyph_lcd blitters draw it with the
 * layer's palette colour where they would normally use the text foreground.
 * No BGRA blitter, no PNG decoding, no bitmap-strike scaling -- the CBDT
 * flavour of colour emoji would have needed all three.
 *
 * The base glyph itself has an empty outline (its bitmap renders blank) but
 * carries the advance, so the measuring side -- fb_font_width() and the
 * advance cache -- needs no changes and no COLR awareness at all.
 *
 * fb_colr_begin() resolves the codepoint with the same fb_resolve_glyph() the
 * plain path uses, so the two cannot disagree about which face serves a
 * character; it returns false for anything that does not land on a colour face
 * (checked once per face and cached, like has_kern), and the caller then takes
 * the ordinary single-glyph path.
 *
 * CPAL alpha is honoured only as fully-transparent-or-not: a translucent layer
 * would need the coverage bytes scaled before blending, and Twemoji's palette
 * is opaque throughout, so the general case is not worth the per-pixel cost.
 */

/* exported interface documented in framebuffer/font_freetype.h */
bool fb_colr_begin(const plot_font_style_t *fstyle, uint32_t ucs4,
                struct fb_colr_state *st)
{
        FT_UInt gid;
        fb_faceid_t *fbf;
        FT_Face face;
        FT_UInt lgid, cidx;
        FT_Palette_Data pd;

        gid = fb_resolve_glyph(fstyle, ucs4, &st->srec);
        if (gid == 0)
                return false;

        fbf = (fb_faceid_t *)st->srec.face_id;
        if (fbf->has_colr == 0)
                return false;   /* known plain face: the common case, no work */

        if (FTC_Manager_LookupFace(ft_cmanager, st->srec.face_id, &face) != 0)
                return false;

        if (fbf->has_colr < 0)
                fbf->has_colr = FT_HAS_COLOR(face) ? 1 : 0;
        if (fbf->has_colr == 0)
                return false;

        st->iter.p = NULL;
        if (!FT_Get_Color_Glyph_Layer(face, gid, &lgid, &cidx, &st->iter))
                return false;   /* colour face, but no layers for this glyph */

        /* The palette array is owned by the face and stays valid for the
         * face's lifetime; the cache manager keeps our faces resident. */
        st->palette = NULL;
        st->n_palette = 0;
        if (FT_Palette_Data_Get(face, &pd) == 0 &&
            FT_Palette_Select(face, 0, &st->palette) == 0)
                st->n_palette = pd.num_palette_entries;

        st->face = face;
        st->base_gid = gid;
        st->pending_gid = lgid;
        st->pending_cidx = cidx;
        st->have_pending = true;
        st->foreground = fstyle->foreground;

        return true;
}

/* exported interface documented in framebuffer/font_freetype.h */
bool fb_colr_next(struct fb_colr_state *st, FT_Glyph *glyph, uint32_t *colour)
{
        FT_UInt lgid, cidx;
        uint32_t c;

        for (;;) {
                if (st->have_pending) {
                        lgid = st->pending_gid;
                        cidx = st->pending_cidx;
                        st->have_pending = false;
                } else if (!FT_Get_Color_Glyph_Layer((FT_Face)st->face,
                                st->base_gid, &lgid, &cidx, &st->iter)) {
                        return false;
                }

                if (cidx == 0xFFFF) {
                        /* Special index: this layer takes the text colour, so
                         * e.g. keycap digits follow the surrounding text. */
                        c = st->foreground & 0xFFFFFF;
                } else if (st->palette != NULL && cidx < st->n_palette) {
                        FT_Color pc = st->palette[cidx];

                        if (pc.alpha == 0)
                                continue;       /* fully transparent layer */
                        /* Both FT_Color and nsfb colours are plain channel
                         * bytes; red lives in bits 0-7 on the nsfb side. */
                        c = (uint32_t)pc.red |
                            ((uint32_t)pc.green << 8) |
                            ((uint32_t)pc.blue << 16);
                } else {
                        c = st->foreground & 0xFFFFFF;
                }

                if (FTC_ImageCache_LookupScaler(ft_image_cache,
                                                &st->srec,
                                                FT_LOAD_RENDER |
                                                fb_hint_flags(st->srec.face_id) |
                                                ft_load_type,
                                                lgid,
                                                glyph,
                                                NULL) != 0)
                        continue;       /* skip a broken layer, keep the rest */

                *colour = c;
                return true;
        }
}


/*
 * Advance-width cache.
 *
 * Layout asks for text metrics far more often than it asks for pixels: every
 * line break, every shrink-to-fit table column and every reflow walks whole
 * runs of text through width()/split(). Each character used to go through
 * fb_getglyph(), i.e. an FTC scaler hash plus a cmap lookup plus an image-cache
 * lookup that RASTERISES the glyph (FT_LOAD_RENDER, plus hinting) purely so
 * its advance could be read back. Worse, the image cache is size-capped, so a
 * page mixing several faces and sizes evicts and re-renders the same glyphs
 * over and over.
 *
 * An advance is 4 bytes and never changes for a (face, size, codepoint), so
 * cache exactly that. Direct-mapped: a hash collision costs one FreeType
 * lookup, which is what the old code paid every time anyway.
 */
#define FB_ADV_CACHE_BITS 11
#define FB_ADV_CACHE_SIZE (1 << FB_ADV_CACHE_BITS)

struct fb_adv_ent {
        uint32_t ucs4;          /* codepoint + 1; 0 marks an empty slot */
        uint32_t face;          /* FTC_FaceID, as an integer */
        uint32_t size;          /* srec.width, 26.6 fixed point */
        int32_t adv;            /* advance in pixels, or -1 for "no glyph" */
};

static struct fb_adv_ent fb_adv_cache[FB_ADV_CACHE_SIZE];

/* Kerning pairs, cached the same way and invalidated alongside the advances.
 * See fb_glyph_kern() below for why the zeroes are worth caching too. */
#define FB_KERN_CACHE_BITS 11
#define FB_KERN_CACHE_SIZE (1 << FB_KERN_CACHE_BITS)

struct fb_kern_ent {
        uint32_t left;          /* codepoint + 1; 0 marks an empty slot */
        uint32_t right;
        uint32_t face;
        uint32_t size;
        int32_t kern;           /* pixels, may be negative */
};

static struct fb_kern_ent fb_kern_cache[FB_KERN_CACHE_SIZE];

/* browser_get_dpi() feeds the scaler resolution, so a DPI change invalidates
 * every cached advance. It changes at most on an option edit, so a compare per
 * lookup is cheaper than plumbing an invalidation callback. */
static int fb_adv_cache_dpi = -1;

/**
 * Does this style ask for text of no size at all?
 *
 * `font-size: 0` is a real declaration, not corruption: pages use it to make
 * text occupy nothing while leaving it in the DOM for accessibility, and to
 * kill the inter-word space between inline-blocks. FreeType cannot be asked
 * for a zero-sized face, so fb_fill_scalar() substitutes 16pt -- which meant
 * measurement came back at 16pt while the zero line-height gave the box no
 * height. Every caller therefore has to answer zero itself, before the
 * scaler is built.
 *
 * bing.com's scope bar is the case that found it. Its responsive pass adds
 * `.resp_hide_text{font-size:0!important}` to the scopes that do not fit, and
 * re-measures to decide whether the rest can come back. Hidden "Videos" still
 * measured 64px wide, so the bar never got narrower, the pass kept hiding
 * more, and Videos/Maps/News plus the Rewards button stayed collapsed.
 */
static inline bool fb_zero_size(const plot_font_style_t *fstyle)
{
        return fstyle == NULL || fstyle->size <= 0;
}

/* exported interface documented in font_freetype.h */
int fb_glyph_advance(const plot_font_style_t *fstyle, uint32_t ucs4)
{
        FTC_ScalerRec srec;
        struct fb_adv_ent *ent;
        FT_Glyph glyph;
        uint32_t face, size;
        unsigned hash;
        int dpi = browser_get_dpi();

        if (fb_zero_size(fstyle))
                return 0;

        if (dpi != fb_adv_cache_dpi) {
                memset(fb_adv_cache, 0, sizeof(fb_adv_cache));
                memset(fb_kern_cache, 0, sizeof(fb_kern_cache));
                fb_adv_cache_dpi = dpi;
        }

        fb_fill_scalar(fstyle, &srec);
        face = (uint32_t)(uintptr_t) srec.face_id;
        size = (uint32_t) srec.width;

        hash = (ucs4 * 2654435761u) ^ (face * 2246822519u) ^ (size * 40503u);
        ent = &fb_adv_cache[(hash >> 3) & (FB_ADV_CACHE_SIZE - 1)];

        if (ent->ucs4 == ucs4 + 1 && ent->face == face && ent->size == size)
                return ent->adv;

        glyph = fb_getglyph(fstyle, ucs4);

        /* Not cached: glyph 0 (.notdef) always renders, so a NULL here is
         * the cache manager failing (out of memory, a face that would not
         * reopen) -- transient, and remembered as -1 it skipped that
         * letter in every string of that face and size for the rest of
         * the session. */
        if (glyph == NULL)
                return -1;

        ent->ucs4 = ucs4 + 1;
        ent->face = face;
        ent->size = size;
        ent->adv = (int32_t) (glyph->advance.x >> 16);

        return ent->adv;
}

/* Documented at the caches above: every advance and kerning entry keyed on
 * a face that is being added or dropped is stale from here. */
static void fb_metric_cache_flush(void)
{
        memset(fb_adv_cache, 0, sizeof(fb_adv_cache));
        memset(fb_kern_cache, 0, sizeof(fb_kern_cache));
}


/*
 * Pair kerning.
 *
 * The bundle's proportional faces all carry a version 0, format 0, horizontal
 * `kern' table -- 464 pairs in FreeSans up to 1921 in its bold oblique -- which
 * is exactly what FreeType's sfnt driver reads. Nothing was using it, so pairs
 * like AV, To and ry sat at their nominal advances.
 *
 * Two things make this safe to bolt onto the existing advance path:
 *
 *   - FTC_Manager_LookupSize() activates the size on the face (it ends in
 *     FT_Activate_Size), so FT_Get_Kerning with FT_KERNING_DEFAULT returns a
 *     value already scaled to the current ppem and grid-fitted to whole pixels.
 *     That matters because advances here are whole pixels too
 *     (glyph->advance.x >> 16); mixing fractional kerning into integer advances
 *     would drift.
 *
 *   - Both codepoints are looked up in the PRIMARY face only. When the glyph
 *     fallback chain pulls a character out of another face there is no kerning
 *     relationship to speak of, and asking the primary face about a glyph index
 *     it does not own would return a value for the wrong pair.
 *
 * Kerning has to be applied identically in width(), position(), split() and in
 * the plotter, or measured text stops matching drawn text and lines drift out of
 * their boxes.
 */
/**
 * Kerning adjustment in pixels to insert between \a left and \a right.
 *
 * Zero when either glyph is absent from the primary face, when the face has no
 * kern table, or when the pair simply is not kerned -- which is the common case,
 * hence the cache: it keeps the zeroes as well as the hits.
 */
int fb_glyph_kern(const plot_font_style_t *fstyle,
                uint32_t left, uint32_t right)
{
        FTC_ScalerRec srec;
        struct fb_kern_ent *ent;
        fb_faceid_t *fb_face;
        FT_Face face;
        FT_Size size_unused;
        FT_Vector delta;
        FT_UInt lidx, ridx;
        uint32_t faceid, size;
        unsigned hash;

        /* Presentation is not a kerning input, and the pair is looked up by
         * codepoint. */
        left &= ~FB_UCS4_EMOJI;
        right &= ~FB_UCS4_EMOJI;

        if (left == 0)
                return 0;       /* first character of the run */

        if (fb_zero_size(fstyle))
                return 0;

        fb_fill_scalar(fstyle, &srec);
        fb_face = (fb_faceid_t *)srec.face_id;
        if (fb_face == NULL)
                return 0;

        faceid = (uint32_t)(uintptr_t) srec.face_id;
        size = (uint32_t) srec.width;

        hash = (left * 2654435761u) ^ (right * 2246822519u) ^
               (faceid * 40503u) ^ (size * 668265263u);
        ent = &fb_kern_cache[(hash >> 3) & (FB_KERN_CACHE_SIZE - 1)];

        if (ent->left == left + 1 && ent->right == right + 1 &&
            ent->face == faceid && ent->size == size)
                return ent->kern;

        delta.x = 0;

        /* FTC owns the FT_Face it hands back and may close it on ANY later
         * cache call -- the two cmap lookups and the size lookup below are all
         * cache calls. Holding the face across them was a use-after-flush that
         * only bit once the face cache was full, and it bit where it is
         * hardest to see: the garbage kerning went into fb_kern_cache and
         * stayed there, so a line measured too narrow, never broke, and the
         * text ran out of its column. Take the face LAST, with nothing between
         * it and FT_Get_Kerning(). */
        if (fb_face->has_kern != 0) {
                lidx = FTC_CMapCache_Lookup(ft_cmap_cache, srec.face_id,
                                fb_face->cidx, left);
                ridx = FTC_CMapCache_Lookup(ft_cmap_cache, srec.face_id,
                                fb_face->cidx, right);

                if (lidx != 0 && ridx != 0 &&
                    FTC_Manager_LookupSize(ft_cmanager, &srec,
                                           &size_unused) == 0 &&
                    FTC_Manager_LookupFace(ft_cmanager, srec.face_id,
                                           &face) == 0) {
                        if (fb_face->has_kern < 0)
                                fb_face->has_kern =
                                        FT_HAS_KERNING(face) ? 1 : 0;

                        if (fb_face->has_kern != 1 ||
                            FT_Get_Kerning(face, lidx, ridx,
                                           FT_KERNING_DEFAULT, &delta) != 0)
                                delta.x = 0;
                }
        }

        ent->left = left + 1;
        ent->right = right + 1;
        ent->face = faceid;
        ent->size = size;
        /* FT_KERNING_DEFAULT is grid-fitted, so this is a whole number of
         * pixels already; round rather than truncate so a font that returns an
         * unfitted value cannot systematically bias one direction. */
        ent->kern = (int32_t) ((delta.x + (delta.x >= 0 ? 32 : -32)) / 64);

        return ent->kern;
}


/* exported interface documented in framebuffer/freetype_font.h */
nserror
fb_font_width(const plot_font_style_t *fstyle,
                         const char *string, size_t length,
                         int *width)
{
        uint64_t t0 = nsk_prof_begin();
        uint32_t ucs4;
        uint32_t prev = 0;
        size_t nxtchr = 0;
        int adv;

        *width = 0;
        if (fb_zero_size(fstyle)) {
                nsk_prof_end(NSK_PROF_FONT_WIDTH, t0);
                return NSERROR_OK;
        }
        /* A whole-string icon ligature measures as its one glyph. */
        ucs4 = fb_liga_match(fstyle, string, length);
        if (ucs4 != 0) {
                adv = fb_glyph_advance(fstyle, ucs4);
                *width = adv > 0 ? adv : 0;
                nsk_prof_end(NSK_PROF_FONT_WIDTH, t0);
                return NSERROR_OK;
        }
        while (nxtchr < length) {
                ucs4 = fb_next_ucs4(string, length, &nxtchr);

                adv = fb_glyph_advance(fstyle, ucs4);
                if (adv < 0)
                        continue;

                *width += fb_glyph_kern(fstyle, prev, ucs4) + adv +
                                plot_font_spacing(fstyle, ucs4);
                prev = ucs4;
        }
        nsk_prof_end(NSK_PROF_FONT_WIDTH, t0);
	return NSERROR_OK;
}


/* exported interface documented in framebuffer/freetype_font.h */
nserror
fb_font_position(const plot_font_style_t *fstyle,
		const char *string, size_t length,
		int x, size_t *char_offset, int *actual_x)
{
        uint64_t t0 = nsk_prof_begin();
        uint32_t ucs4;
        uint32_t prev = 0;
        size_t nxtchr = 0;
        size_t last_nxt = 0;    /* offset past the glyph *actual_x ends at */
        int adv;
        int prev_x = 0;

        *actual_x = 0;
        if (fb_zero_size(fstyle)) {
                *char_offset = length;
                nsk_prof_end(NSK_PROF_FONT_POS, t0);
                return NSERROR_OK;
        }
        /* A whole-string icon ligature is one caret-indivisible glyph: the
         * answer is its near or far edge, in ORIGINAL string offsets. */
        ucs4 = fb_liga_match(fstyle, string, length);
        if (ucs4 != 0) {
                adv = fb_glyph_advance(fstyle, ucs4);
                if (adv < 0)
                        adv = 0;
                if (x < adv / 2) {
                        *char_offset = 0;
                        *actual_x = 0;
                } else {
                        *char_offset = length;
                        *actual_x = adv;
                }
                nsk_prof_end(NSK_PROF_FONT_POS, t0);
                return NSERROR_OK;
        }
        while (nxtchr < length) {
                size_t nxt = nxtchr;

                ucs4 = fb_next_ucs4(string, length, &nxt);

                adv = fb_glyph_advance(fstyle, ucs4);
                if (adv < 0) {
                        /* must still advance or this loops forever */
                        nxtchr = nxt;
                        continue;
                }

                *actual_x += fb_glyph_kern(fstyle, prev, ucs4) + adv +
                                plot_font_spacing(fstyle, ucs4);
                last_nxt = nxt;
                if (*actual_x > x)
                        break;

                prev = ucs4;
                prev_x = *actual_x;
                nxtchr = nxt;
        }

        /* choose nearest of previous and last x. The loop leaves nxtchr at
         * the LEFT edge of the glyph that overshot and *actual_x at its
         * right edge; whichever edge is chosen, the offset must be that
         * edge's -- it used to stay at the left one while actual_x snapped
         * right, and the caret was drawn after a letter that typing then
         * inserted before. */
        if (abs(*actual_x - x) > abs(prev_x - x))
                *actual_x = prev_x;
        else if (nxtchr < length)
                nxtchr = last_nxt;

        *char_offset = nxtchr;
        nsk_prof_end(NSK_PROF_FONT_POS, t0);
	return NSERROR_OK;
}


/**
 * Find where to split a string to make it fit a width.
 *
 * \param  fstyle       style for this text
 * \param  string       UTF-8 string to measure
 * \param  length       length of string, in bytes
 * \param  x            width available
 * \param  char_offset  updated to offset in string of actual_x, [1..length]
 * \param  actual_x     updated to x coordinate of character closest to x
 * \return  true on success, false on error and error reported
 *
 * On exit, char_offset indicates first character after split point.
 *
 * Note: char_offset of 0 should never be returned.
 *
 *   Returns:
 *     char_offset giving split point closest to x, where actual_x <= x
 *   else
 *     char_offset giving split point closest to x, where actual_x > x
 *
 * Returning char_offset == length means no split possible
 */
static nserror
fb_font_split(const plot_font_style_t *fstyle,
		const char *string, size_t length,
		int x, size_t *char_offset, int *actual_x)
{
        uint64_t t0 = nsk_prof_begin();
        uint32_t ucs4;
        uint32_t prev = 0;
        size_t nxtchr = 0;
        int last_space_x = 0;
        int last_space_idx = 0;
        int adv;

        *actual_x = 0;
        if (fb_zero_size(fstyle)) {
                *char_offset = length;
                nsk_prof_end(NSK_PROF_FONT_SPLIT, t0);
                return NSERROR_OK;
        }
        /* A whole-string icon ligature never splits: an offset inside the
         * name would strand half of it as text on the next line. */
        ucs4 = fb_liga_match(fstyle, string, length);
        if (ucs4 != 0) {
                adv = fb_glyph_advance(fstyle, ucs4);
                *actual_x = adv > 0 ? adv : 0;
                *char_offset = length;
                nsk_prof_end(NSK_PROF_FONT_SPLIT, t0);
                return NSERROR_OK;
        }
        while (nxtchr < length) {
                size_t nxt = nxtchr;

                ucs4 = fb_next_ucs4(string, length, &nxt);

                adv = fb_glyph_advance(fstyle, ucs4);
                if (adv < 0) {
                        /* must still advance or this loops forever */
                        nxtchr = nxt;
                        continue;
                }

                if (ucs4 == 0x20) {
                        /* the space itself is the cut: layout drops it */
                        last_space_x = *actual_x;
                        last_space_idx = nxtchr;
                } else if (nsu_break_between(prev, ucs4)) {
                        /* a hyphen or slash ends a piece too. The cut is
                         * BEFORE this character, so the punctuation stays at
                         * the end of the line -- layout_text_box_split() only
                         * swallows the character at the split point when it
                         * is a space. Without this, anything spaceless was one
                         * unbreakable token: a long URL was drawn as a single
                         * line out of its box, and (through the minimum
                         * content width, which shares these rules) widened
                         * the page past the window. */
                        last_space_x = *actual_x;
                        last_space_idx = nxtchr;
                }

                *actual_x += fb_glyph_kern(fstyle, prev, ucs4) + adv +
                                plot_font_spacing(fstyle, ucs4);
                prev = ucs4;
                if (*actual_x > x && last_space_idx != 0) {
                        /* string has exceeded available width and we've
                         * found a break opportunity; return it */
                        *actual_x = last_space_x;
                        *char_offset = last_space_idx;
                        nsk_prof_end(NSK_PROF_FONT_SPLIT, t0);
                        return NSERROR_OK;
                }

                nxtchr = nxt;
        }

        *char_offset = nxtchr;

        nsk_prof_end(NSK_PROF_FONT_SPLIT, t0);
	return NSERROR_OK;
}

/**
 * Ascent and descent of the face \a fstyle selects, in pixels.
 *
 * The scaler's own metrics are used rather than the face's design units so
 * that the numbers already carry the size and DPI the text will be drawn at.
 */
static nserror
fb_font_metrics(const plot_font_style_t *fstyle, int *ascent, int *descent)
{
        FTC_ScalerRec srec;
        FT_Size size;
        FT_Error error;

        if (fb_zero_size(fstyle)) {
                *ascent = 0;
                *descent = 0;
                return NSERROR_OK;
        }

        fb_fill_scalar(fstyle, &srec);

        error = FTC_Manager_LookupSize(ft_cmanager, &srec, &size);
        if (error != 0)
                return NSERROR_UNKNOWN;

        /* 26.6 fixed point, and descender is negative going down. */
        *ascent = (int) (size->metrics.ascender >> 6);
        *descent = (int) (-size->metrics.descender >> 6);

        if (*ascent <= 0)
                return NSERROR_UNKNOWN;
        if (*descent < 0)
                *descent = 0;

        return NSERROR_OK;
}

static struct gui_layout_table layout_table = {
	.width = fb_font_width,
	.position = fb_font_position,
	.split = fb_font_split,
	.metrics = fb_font_metrics,
	.add_font = fb_font_add_webfont,
	.drop_font = fb_font_drop_webfont,
};

struct gui_layout_table *framebuffer_layout_table = &layout_table;


struct gui_utf8_table *framebuffer_utf8_table = NULL;

/*
 * Local Variables:
 * c-basic-offset:8
 * End:
 */
