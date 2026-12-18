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

/**
 * \file
 * Option available on all platforms
 *
 * Non-platform specific options can be added by editing this file 
 *
 * Platform specific options should be added in the platform options.h.
 *
 * This header is specificaly intented to be included multiple times
 *   with different macro definitions so there is no guard
 */

#ifndef NETSURF_DESKTOP_OPTIONS_H_
#define NETSURF_DESKTOP_OPTIONS_H_

#include "netsurf/types.h"

/* defines for system colour table */
#define NSOPTION_SYS_COLOUR_START NSOPTION_sys_colour_ActiveBorder
#define NSOPTION_SYS_COLOUR_END NSOPTION_sys_colour_WindowText

#endif

/** An HTTP proxy should be used. */
NSOPTION_BOOL(http_proxy, false) 

/** Hostname of proxy. */
NSOPTION_STRING(http_proxy_host, NULL) 

/** Proxy port. */
NSOPTION_INTEGER(http_proxy_port, 8080) 

/** Proxy authentication method. */
NSOPTION_INTEGER(http_proxy_auth, OPTION_HTTP_PROXY_AUTH_NONE) 

/** Proxy authentication user name */
NSOPTION_STRING(http_proxy_auth_user, NULL)

/** Proxy authentication password */
NSOPTION_STRING(http_proxy_auth_pass, NULL)

/** Proxy omission list */
NSOPTION_STRING(http_proxy_noproxy, "localhost")

/** Default treeview font size (unit: 0.1pt) */
NSOPTION_INTEGER(treeview_font_size, 110)

/** Default font size (unit: 0.1pt) */
/* 120 = 12pt = 16px, so 1rem == 16px like every desktop browser. The old 128
 * (12.8pt/~17px) inflated every rem-based media query -- e.g. BBC's footer /
 * card `@media (min-width: 63rem)` needed ~1075px instead of 1008px, so desktop
 * layouts never triggered at a normal window width. */
NSOPTION_INTEGER(font_size, 120)

/** Minimum font size. */
NSOPTION_INTEGER(font_min_size, 85)

/** Default sans serif font */
NSOPTION_STRING(font_sans, NULL)
/** Default serif font */
NSOPTION_STRING(font_serif, NULL)

/** Default monospace font */
NSOPTION_STRING(font_mono, NULL)

/** Default cursive font */
NSOPTION_STRING(font_cursive, NULL)

/** Default fantasy font */
NSOPTION_STRING(font_fantasy, NULL)

/** Accept-Language header. */
NSOPTION_STRING(accept_language, NULL)

/**
 * Who the browser says it is: the User-Agent header, and what
 * navigator.userAgent reports.
 *
 * Either one of the preset names user_agent_string() knows -- "firefox",
 * "chrome", "android", "netsurf", "kolibrios" -- or a literal UA string, used
 * exactly as written. NULL means the built-in default.
 *
 * The honest "NetSurf/3.11" is not the default: search engines and CDNs answer
 * it with a scraper wall or a captcha rather than HTML. See useragent.c.
 */
NSOPTION_STRING(user_agent, NULL)

/** Accept-Charset header. */
NSOPTION_STRING(accept_charset, NULL)

/** Preferred maximum size of memory cache / bytes. */
NSOPTION_INTEGER(memory_cache_size, 12 * 1024 * 1024)

/** Preferred location of disc cache, or NULL for system provided location */
NSOPTION_STRING(disc_cache_path, NULL)

/** Preferred expiry size of disc cache / bytes. */
NSOPTION_UINT(disc_cache_size, 1024 * 1024 * 1024)

/** Preferred expiry age of disc cache / days. */
NSOPTION_INTEGER(disc_cache_age, 28)

/** Whether to block advertisements */
NSOPTION_BOOL(block_advertisements, false)

/** Disable website tracking, see	                
 * http://www.w3.org/Submission/2011/SUBM-web-tracking-protection-20110224/#dnt-uas */
NSOPTION_BOOL(do_not_track, false)

/** Whether to send the referer HTTP header */
NSOPTION_BOOL(send_referer, true)

/** Whether to fetch foreground images */
NSOPTION_BOOL(foreground_images, true)

/** Whether to fetch background images */
NSOPTION_BOOL(background_images, true)

/** Whether to animate images */
NSOPTION_BOOL(animate_images, true)

/** Whether a <video> starts playing as soon as it is decoded.
 *
 * Not the HTML `autoplay` attribute -- this is the port's own switch over the
 * whole feature. Decoding is the most expensive thing this browser does per
 * second of wall clock, so a page with a video in it should not be able to
 * take the machine over without being asked. On, because with no audio and no
 * play control in the UI yet, off would mean no video ever plays. */
NSOPTION_BOOL(video_autoplay, true)

/** Whether to fetch and decode <video> at all.
 *
 * The element still lays out and still shows its poster; only the media is
 * left alone. The escape hatch for a page whose video is not worth the
 * megabytes on a slow link. */
NSOPTION_BOOL(enable_video, false)

/** Whether an image that needs revalidating may be shown from the cache
 * straight away, with the revalidation running in the background
 * (RFC 5861 stale-while-revalidate). Images only: a picture that is one load
 * out of date is cosmetic, where a stale script or stylesheet is not. */
NSOPTION_BOOL(image_stale_while_revalidate, true)

/** Whether to execute javascript */
NSOPTION_BOOL(enable_js, true)

/** Whether to allow Author level CSS. */
NSOPTION_BOOL(author_level_css, true)

/** Maximum time (in seconds) to wait for a script to run.
 *
 * 120 rather than upstream's 10: this is the ColibriOS guest, where a
 * minified bundle takes an order of magnitude longer to parse and run than
 * on the desktop the original figure was chosen on. Until 2026-09-09 the
 * value was passed to js_newheap() and dropped there, so the guard was a
 * constant in the JS interrupt handler and this line said nothing; 120 is
 * that constant, so the default is unchanged. */
NSOPTION_INTEGER(script_timeout, 120)

/** How many days to retain URL data for */
NSOPTION_INTEGER(expire_url, 28)

/** Default font family */
NSOPTION_INTEGER(font_default, PLOT_FONT_FAMILY_SANS_SERIF)

/** ca-bundle location */
NSOPTION_STRING(ca_bundle, NULL)

/** ca-path location */
NSOPTION_STRING(ca_path, NULL)

/** Cookie file location */
NSOPTION_STRING(cookie_file, NULL)

/** Cookie jar location */
NSOPTION_STRING(cookie_jar, NULL)

/** Home page location */
NSOPTION_STRING(homepage_url, NULL)

/** search web from url bar */
NSOPTION_BOOL(search_url_bar, false)

/** default web search provider */
NSOPTION_INTEGER(search_provider, 0)

/** URL completion in url bar */
NSOPTION_BOOL(url_suggestion, true)

/** default x position of new windows */
NSOPTION_INTEGER(window_x, 0)

/** default y position of new windows */
NSOPTION_INTEGER(window_y, 0)

/** default width of new windows */
NSOPTION_INTEGER(window_width, 0)

/** default height of new windows */
NSOPTION_INTEGER(window_height, 0)

/** default size of status bar vs. h scroll bar */
NSOPTION_INTEGER(toolbar_status_size, 6667)

/** default window scale */
NSOPTION_INTEGER(scale, 100)

/* Whether to reflow web pages while objects are fetching */
NSOPTION_BOOL(incremental_reflow, true)

/* Minimum time (in cs) between HTML reflows while objects are fetching */
NSOPTION_UINT(min_reflow_period, DEFAULT_REFLOW_PERIOD)

/* use core selection menu */
NSOPTION_BOOL(core_select_menu, false)

/* display decoded international domain names */
NSOPTION_BOOL(display_decoded_idn, false)

/******** Fetcher options ********/

/** Maximum simultaneous active fetchers */
NSOPTION_INTEGER(max_fetchers, 24)

/** Maximum simultaneous active fetchers per host.
 * (<=option_max_fetchers else it makes no sense) Note that rfc2616
 * section 8.1.4 says that there should be no more than two keepalive
 * connections per host. None of the main browsers follow this as it
 * slows page fetches down considerably.  See
 * https://bugzilla.mozilla.org/show_bug.cgi?id=423377#c4
 */
NSOPTION_INTEGER(max_fetchers_per_host, 5)

/** Maximum number of inactive fetchers cached.  The total number of
 * handles netsurf will therefore have open is this plus
 * option_max_fetchers.
 */
NSOPTION_INTEGER(max_cached_fetch_handles, 6)

/** Number of times to retry timed-out fetches before giving up. */
NSOPTION_UINT(max_retried_fetches, 1)

/** Number of seconds to allow for a DNS-resolution+connect() before timing out
 * the cURL socket.
 */
NSOPTION_UINT(curl_fetch_timeout, 30)

/** Suppress debug output from cURL. */
NSOPTION_BOOL(suppress_curl_debug, true)

/** Whether to allow target="_blank" */
NSOPTION_BOOL(target_blank, true)

/** Whether second mouse button opens in new tab */
NSOPTION_BOOL(button_2_tab, true)

/******** PDF / Print options ********/

/** top margin of exported page */
NSOPTION_INTEGER(margin_top, DEFAULT_MARGIN_TOP_MM)

/** bottom margin of exported page */
NSOPTION_INTEGER(margin_bottom, DEFAULT_MARGIN_BOTTOM_MM)

/** left margin of exported page */
NSOPTION_INTEGER(margin_left, DEFAULT_MARGIN_LEFT_MM)

/** right margin of exported page */
NSOPTION_INTEGER(margin_right, DEFAULT_MARGIN_RIGHT_MM)

/** scale of exported content */
NSOPTION_INTEGER(export_scale, DEFAULT_EXPORT_SCALE * 100)

/** suppressing images in printed content */
NSOPTION_BOOL(suppress_images, false)

/** turning off all backgrounds for printed content */
NSOPTION_BOOL(remove_backgrounds, false)

/** turning on content loosening for printed content */
NSOPTION_BOOL(enable_loosening, true)

/** whether to prefer dark mode (light on dark) */
NSOPTION_BOOL(prefer_dark_mode, false)

/**
 * Fast mode: trade fidelity for speed on a slow machine.
 *
 * A live override, not a preset -- it does not touch the options it shadows,
 * so turning it off gives the user's own settings back untouched, and the
 * settings file never records a value the user did not choose. Read through
 * the nsoption_fast_* macros in nsoption.h; every read site of an option in
 * the bundle has to go through one of them or the mode is half applied.
 *
 * What it forces, and why each one is in the bundle rather than any other:
 *   enable_svg        off  vector rasterising is the most expensive image path
 *                          here -- two illustrations were 34% of a brave.com load
 *   enable_avif       off  an AV1 intra frame decoded in C, the dearest decode
 *   enable_video      off  the dearest thing here per second of wall clock,
 *                          and unlike an image it never stops paying; the
 *                          element keeps its poster, so the page still reads
 *   animate_images    off  a GIF is a redraw timer that never stops
 *   img_smoothing     off  a per-pixel filter over every scaled image
 *   background_images off  fetches and paints that carry no content
 *   enable_hover      off  a re-selection, sometimes a re-box, per pointer move
 *   enable_border_radius off  a rounded box is painted as one band per row of
 *                          its corner arcs, and every box with a background
 *                          pays a four-property probe to find out whether it
 *                          is one
 *   incremental_reflow off  one layout when the load finishes rather than one
 *                          per object that arrives
 *   enable_webfonts   off  a download per weight the page uses, and a reflow
 *                          when each one lands: a face changes the width of
 *                          every string on the page, so the arrival cannot be
 *                          repainted, it has to be laid out again
 *
 * Two more effects have no option of their own to shadow, because there is no
 * setting for them to begin with:
 *
 *   gradients   painted as one flat fill in the colour that covers most of
 *               the box (nsk_gradient_flat()), instead of a colour LUT and a
 *               strip plot per row
 *   translucent fills   rounded to opaque or to nothing at the frontend
 *               (framebuffer_plot_rectangle), which is what picks libnsfb's
 *               unrolled store over its per-pixel blend loop
 *   box-shadow  not painted at all, outer and inset alike: one shadow is up
 *               to HTML_SHADOW_STEPS bands of four rectangles, per box, per
 *               repaint
 *
 * Image alpha is left alone: a PNG's alpha channel is mostly the shape of the
 * thing, and flattening it would put black corners on every logo without
 * saving the per-pixel work, which is in the bitmap plotter either way.
 *
 * min_reflow_period is deliberately left alone even though it looks like it
 * belongs here: it only rate-limits the incremental reflows, which this mode
 * has already switched off, so raising it would be a knob that reads as part
 * of the bundle and does nothing.
 *
 * Deliberately NOT in it: JavaScript, which is the single largest cost on a
 * modern page but also the difference between a page and a blank screen --
 * enable_js is its own setting with its own toolbar button. Nor the font
 * RENDERING switches -- fb_font_monochrome, fb_font_subpixel: the profiler
 * has never found text rasterising at the top, and they would need a restart,
 * which would make half of this mode take effect and half not.
 *
 * enable_webfonts is a different matter and is in the bundle, because what it
 * costs is not rasterising. It is a fetch the page did not need to be
 * readable, followed by a full re-layout when the fetch lands -- and a page
 * that pulls four weights of a family pays that four times, spread out over
 * the load, each one re-measuring every string in the document.
 */
NSOPTION_BOOL(fast_mode, false)

/**
 * Whether `:hover` (and the restyle a change of it drives) is live.
 *
 * Off by default. The pointer moves constantly, and every move over a page
 * whose sheets use :hover costs a re-selection of the elements whose state
 * changed -- cheap when the rule only repaints, a debounced re-box when it
 * moves anything. Until that has been measured on real pages on real
 * hardware, the port keeps the old behaviour, where node_is_hover() simply
 * answers false and nothing restyles on a mouse move.
 */
NSOPTION_BOOL(enable_hover, false)

/**
 * Paint `border-radius`: round the corners of backgrounds and background
 * gradients.
 *
 * Off by default. The plotters clip to a rectangle, so a rounded box has to
 * be painted as a stack of horizontal bands -- one per row of each corner arc
 * -- instead of one rectangle fill, and a page of cards pays that per card
 * per repaint. Worse, the cost is not confined to the boxes that are actually
 * round: deciding whether a box is round at all means reading four properties
 * and resolving eight lengths, for every box with a background, on every
 * repaint. So the switch is read before that probe (see the border-radius
 * commentary in html/redraw.c) and off is genuinely free.
 *
 * It covers three paints, all of which go through the same probe: the
 * background colour and its gradient, the frame, and the corners of a box
 * whose `overflow` clips its children. Not `box-shadow`, which is a
 * rectangle either way.
 *
 * The arcs are antialiased: each corner is handed to the frontend's path
 * plotter, which rasterises through plutovg at 256 levels of coverage and
 * composites the result over the framebuffer. Only the corners are -- the
 * straight parts stay rectangle fills, which libnsfb does with a run store
 * -- so the whole rounded paint is FEWER plotter calls than the horizontal
 * bands it replaced, not more. Two cases have no single fill to hand over
 * and keep the banded staircase: a gradient background, which is painted
 * strip by strip and has no paint server here, and a frame whose four sides
 * differ in colour, which would need each corner cut along its diagonal.
 *
 * The overflow clip is the one part that is an approximation rather than a
 * rendering. The plotters clip to a rectangle and the subtree is painted
 * once, so the corners are cut afterwards by repainting them in the flat
 * backdrop colour the redraw carries down -- exact over the flat page or card
 * the idiom is used on, an average over a gradient, and declined outright
 * over a background image, where a wrong-coloured wedge would be worse than
 * the square corner it set out to fix.
 *
 * The four corner longhands parse and cascade either way; this only decides
 * whether the painter honours them. With it off a rounded button is drawn as
 * a square one, which is how every build before this one drew it.
 *
 * In the fast_mode bundle: the per-box probe is per-repaint work of exactly
 * the kind that mode exists to drop.
 */
NSOPTION_BOOL(enable_border_radius, false)

/**
 * Lay the document out on demand while it is still parsing.
 *
 * NetSurf converts the DOM to boxes once, after the parse and after every
 * script has been fetched -- on airbnb.com that is 34 s of JavaScript during
 * which every offsetWidth/offsetHeight/getBoundingClientRect answers 0,
 * because there is no box tree to answer from (9126 such reads on one load).
 * A real browser lays out on demand, and the difference is not cosmetic: the
 * ordinary React idiom
 *
 *     useEffect(() => { const h = ref.current.offsetHeight;
 *                       if (h > shown) setShown(h) })
 *
 * latches the zero into state and never measures again.
 *
 * With this on, the FIRST geometry read that finds no box -- on a document
 * whose body already has content, and not from under the tokeniser -- builds
 * the selection context and the box tree there and then and lays them out.
 * It happens once; the rest of the parse is picked up by the re-box machinery
 * that the first layout enables, and html_finish_conversion() still does the
 * real conversion when the parse ends.
 *
 * The cost is that conversion, paid early and then paid again at the end. A
 * page that never measures pays nothing.
 */
NSOPTION_BOOL(provisional_layout, true)

/* Opportunistic h2 drain: pull waiting bytes off the network from inside
 * long-running callbacks (script execution, conversion), so downloads keep
 * flowing while the main loop is busy. Delivery still happens on the normal
 * fetcher poll. Off is the escape hatch, not a mode anyone should want. */
NSOPTION_BOOL(net_drain, true)

/* Removal splice: when a removed element's box can be unlinked in place --
 * no positional/sibling selector fallout, no :empty flip, no :has() in the
 * sheets -- do that instead of reconverting its parent. Off is the escape
 * hatch, not a mode anyone should want. */
NSOPTION_BOOL(removal_splice, true)

/******** System colours ********/
NSOPTION_COLOUR(sys_colour_ActiveBorder, 0x00d3d3d3)
NSOPTION_COLOUR(sys_colour_ActiveCaption, 0x00f1f1f1)
NSOPTION_COLOUR(sys_colour_AppWorkspace, 0x00f1f1f1)
NSOPTION_COLOUR(sys_colour_Background, 0x006e6e6e)
NSOPTION_COLOUR(sys_colour_ButtonFace, 0x00f9f9f9)
NSOPTION_COLOUR(sys_colour_ButtonHighlight, 0x00ffffff)
NSOPTION_COLOUR(sys_colour_ButtonShadow, 0x00aeaeae)
NSOPTION_COLOUR(sys_colour_ButtonText, 0x004c4c4c)
NSOPTION_COLOUR(sys_colour_CaptionText, 0x004c4c4c)
NSOPTION_COLOUR(sys_colour_GrayText, 0x00505050)
NSOPTION_COLOUR(sys_colour_Highlight, 0x00c00800)
NSOPTION_COLOUR(sys_colour_HighlightText, 0x00ffffff)
NSOPTION_COLOUR(sys_colour_InactiveBorder, 0x00f1f1f1)
NSOPTION_COLOUR(sys_colour_InactiveCaption, 0x00e6e6e6)
NSOPTION_COLOUR(sys_colour_InactiveCaptionText, 0x00a6a6a6)
NSOPTION_COLOUR(sys_colour_InfoBackground, 0x008fdfef)
NSOPTION_COLOUR(sys_colour_InfoText, 0x00000000)
NSOPTION_COLOUR(sys_colour_Menu, 0x00f1f1f1)
NSOPTION_COLOUR(sys_colour_MenuText, 0x004e4e4e)
NSOPTION_COLOUR(sys_colour_Scrollbar, 0x00cccccc)
NSOPTION_COLOUR(sys_colour_ThreeDDarkShadow, 0x00aeaeae)
NSOPTION_COLOUR(sys_colour_ThreeDFace, 0x00f9f9f9)
NSOPTION_COLOUR(sys_colour_ThreeDHighlight, 0x00ffffff)
NSOPTION_COLOUR(sys_colour_ThreeDLightShadow, 0x00ffffff)
NSOPTION_COLOUR(sys_colour_ThreeDShadow, 0x00d5d5d5)
NSOPTION_COLOUR(sys_colour_Window, 0x00f1f1f1)
NSOPTION_COLOUR(sys_colour_WindowFrame, 0x004e4e4e)
NSOPTION_COLOUR(sys_colour_WindowText, 0x00000000)

/** Filter for non-verbose logging */
NSOPTION_STRING(log_filter, NETSURF_BUILTIN_LOG_FILTER)
/** Filter for verbose logging */
NSOPTION_STRING(verbose_filter, NETSURF_BUILTIN_VERBOSE_FILTER)
