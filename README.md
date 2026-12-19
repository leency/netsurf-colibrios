# NetSurf for ColibriOS

A web browser for [ColibriOS](https://colibrios.org), a small 32-bit x86 operating system written in assembly.
It started as a port of [NetSurf 3.11](https://www.netsurf-browser.org) and grew into a heavily extended engine:
modern JavaScript, CSS Grid, web fonts, video, WebAssembly, HTTP/2 and TLS 1.3 — on an OS that boots from a floppy image.

![NetSurf on ColibriOS showing the Wikipedia article about NetSurf](docs/screenshot.png)

*The browser running in ColibriOS under QEMU (software emulation, no hardware virtualisation).*

## How it was built

The whole port was written with [Claude Code](https://claude.com/claude-code) between July and December 2026.
I set the goals, chose the sites and tests to chase, reviewed the results and tested the builds;
Claude wrote the code, the host test harnesses and the tooling that drives the browser inside a VM.

The history is short on purpose:

1. `79b5938` — the untouched `netsurf-all-3.11.tar.gz` from netsurf-browser.org;
2. `d97195c` — the port.

So `git diff 79b5938 d97195c -- netsurf-all-3.11` is exactly what was changed in NetSurf and its libraries:
402 upstream files modified, 811 added, and the other platform frontends removed.
The ColibriOS frontend alone is about 37,000 lines of C.

## Test results

Measured on 14 December 2026 inside ColibriOS, with default settings:

| Test | Result |
|---|---|
| [Acid3](http://acid3.acidtests.org) | 97 / 100 |
| [html5test.com](https://html5test.com) | 451 / 555 |
| [css3test.com](https://css3test.com) | 58% (3470 of 6419 tests) |

<img src="docs/acid3.png" width="420" alt="Acid3 at 97/100">

Acid3 stood at 42/100 when that work began in August.

The same run goes over 173 popular sites and saves a full-page render of each one. A few of them:

![Apple, Stack Overflow, Reddit, Steam, Google Maps and the Vue.js examples rendered by the browser](docs/sites.jpg)

## Compared to upstream NetSurf 3.11

| | NetSurf 3.11 | This port |
|---|---|---|
| JavaScript engine | Duktape (ES5.1) | QuickJS-ng (current ECMAScript), bindings written directly on QuickJS |
| JS language features | ES5.1 only | ES modules, promises, async/await, workers on threads, WebAssembly (wasm3) |
| DOM and web APIs | partial DOM, basic canvas, no XHR | XHR, WebSocket, MutationObserver, shadow DOM, History API, localStorage, IndexedDB, postMessage, `crypto.subtle.digest`, a much fuller canvas 2D |
| Layout | block, inline, tables, basic flexbox | extended flexbox, CSS Grid, sticky and fixed boxes, box alignment |
| CSS | CSS 2.1 and a little of CSS 3 | custom properties, `calc()`, `@layer`, nesting, `:has()`, Selectors 4, gradients, masks, counters, logical properties, transitions and animations |
| Fonts | system fonts only | FreeType, web fonts (`@font-face`), icon fonts, emoji |
| Images | PNG, JPEG, GIF, BMP, WebP, SVG Tiny | plus AVIF (dav1d), Lottie (rlottie), SVG shapes, gradients, clipping and masks (plutovg) |
| Media | none | `<video>` and `<audio>` through FFmpeg, WebAudio |
| Network | libcurl | own fetcher: HTTP/2 (nghttp2), Brotli, TLS 1.3 (mbedTLS), async DNS |
| Other | | ad and tracker blocking, two-process split, built-in profiler, JS memory limit |

Sites that render because of this include Reddit, Google Maps, Stack Overflow, Steam and speedtest.net;
the Monaco editor (the editor of VS Code) can be typed in.

## Where it stands

The browsers people use run on three engines: Blink, WebKit and Gecko.
Two independent engines are being built to join them, Servo and Ladybird's LibWeb.
All five are far ahead of this one.

Below that tier are the small engines: NetSurf, Dillo, litehtml, Links and others.
Judged by the sites it loads, this fork is, as far as I know, the most capable open-source engine in that group.
That is a judgement and not a measured rank: it has not been run against web-platform-tests.

What it does not have:

- WebGL and service workers;
- a JIT: QuickJS is an interpreter, so script-heavy sites take tens of seconds;
- full CSS coverage, as the css3test number shows;
- every site: some still render wrong or refuse the browser by its user agent.

## Layout of the repository

| Path | Contents |
|---|---|
| `netsurf-all-3.11/` | NetSurf and its libraries (libcss, libdom, hubbub, ...) with the changes |
| `netsurf-all-3.11/netsurf/frontends/kolibrios/` | the ColibriOS frontend |
| `quickjs-ng/`, `wasm3/`, `nghttp2-src/`, `brotli-src/`, `libwebp/`, `rlottie-src/` | third-party sources |
| `tests/` | 330 HTML fixtures, most of them self-checking |
| `hosttools/` | harnesses that run parts of the engine on the host |
| `tools/` | scripts that drive the browser in QEMU and collect the results ([README](tools/README-sweep.md)) |
| `build-*.sh`, `ci-build.sh` | build scripts for the kos32 GCC toolchain |

## Licence

NetSurf is licensed under the GPL version 2; the changes are under the same licence.
The third-party libraries keep their own licences.
