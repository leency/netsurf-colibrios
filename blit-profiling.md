# Blit profiling log (F12 zone profiler)

Running notes on where `blit to window (f65)` time goes, and on the
`BLIT_BATCH_MAX` A/B. Kept out of the source because it is a log of runs, not a
conclusion; the settled parts live in the comments in
`netsurf-all-3.11/libnsfb/src/surface/kolibri.c`.

## Runs

| | A | B | C | D | E |
|---|---|---|---|---|---|
| scenario | habr, network | habr, network | local fixture, scroll | network | network |
| `BLIT_BATCH_MAX` | 6 | 16 | 16 | 6 | 16 |
| px accounting | **buggy** | **buggy** | correct | correct | correct |
| counters reset | **no** | yes | yes | yes | yes |
| frames | 286 | 227 | 44 | 414 | 367 |
| boxes | 708 | 498 | 128 | 817 | 779 |
| capped | 90 (31%) | 3 | 0 | 29 (7%) | 3 |
| packed / wide | — | — | 44 / 84 | 410 / 407 | 387 / 392 |
| px | 124797K | 77837K | 27282K | 127298K | 122144K |
| px/frame | 446826 | 351127 | 634947 | 314864 | 340807 |
| avg pushed rect | — | — | 682x411 | 521x306 | 529x307 |
| `blit to window` kcyc | 31461743 | 34244514 | 6285622 | 58185017 | 57921935 |
| blit share | 24% | 26% | 88% | 24% | 24% |
| text share | 0.76% | 0.66% | 2.3% | ~0.8% | 0.72% |

A vs B was meant to be the A/B and is not: the two sessions differed far more
than the setting (TLS handshakes 32 vs 221, idle 1.8G vs 86M kcyc), and both
measured px with the bug below. C vs D differ in both the setting and the
scenario, and D was taken after the fixture's content had changed overnight.

**D vs E is the valid one.** Same site, 128 vs 126 fetches, `schedule` within
0.4%, page raster within 4%, JS within 5% -- the workloads line up.

## Verdict on BLIT_BATCH_MAX: a wash

Going 6 -> 16 removes the overflow (capped 29 -> 3) and cuts pushed area 4%, but
blit time moves 0.45%, which is noise. Pixels per box are identical (155.8K vs
156.8K) and the packed/wide split barely shifts (410/407 vs 387/392) -- the area
is carried by wide blits, which the slot count does not touch. It governs only
the area lost to merging distant boxes, and there is not much of that.

16 is kept because it costs nothing and keeps the pushed area honest, but it is
not an optimisation and should not be recorded as one.

## The px accounting bug (fixed after B)

`kolibri_safe_blit_box()` promotes a box at least `BLIT_NARROW_NUM/DEN` of the
window wide to `kolibri_safe_blit_rows()`, which pushes the **full window
width**. The counter recorded the requested box area, so every promoted box was
under-reported by up to a third -- and 6 slots merge more, producing wider boxes,
so the bias was strongest exactly where it made 16 slots look good. Runs A and B
are unusable for area comparisons. Accounting now happens at the three `f65`
call sites, where the real rectangle is known.

## What is actually established

- **The expensive blits are the wide ones.** Promoted to full window width and
  pushed without packing. `BLIT_BATCH_MAX` has no effect on them.
- **Scrolling inherently pushes the viewport.** `copy()` in
  `libnsfb/src/plot/generic.c` ends in `surface_rtns->update(dstbox)`, so
  `fb_pan()`'s in-buffer scroll pushes a near-full-viewport box, and the newly
  exposed strip is pushed separately. Two near-full-width blits per scrolled
  frame; f65 has no window-scroll primitive, so the shifted pixels genuinely have
  to be resent.
- **The narrow/packed path is doing its job.** In C the packed blits average
  about 29px wide -- the throbber and toolbar icons, which is the case the
  threshold was introduced for.
- **16 slots removes batch overflow** (capped 90 -> 3 -> 0) but has not been
  shown to save time. Note capped is workload-dependent: 31% of frames in A, 7%
  in D, same 6 slots.
- **Text is never the cost.** 0.66-2.3% across all four runs, subpixel rendering
  included.

## Caveat that may invalidate all of it

Run C works out at ~225 cycles per pushed pixel. A memcpy is on the order of one.
Under QEMU with `-vga std` the framebuffer is emulated in software and MMIO is
extremely slow, so the blit share is probably an emulation artifact and would
collapse on real hardware. **Measure on metal before optimising this.**

## If it is worth optimising

- Merge *adjacent* boxes (union area within ~10% of the sum) while still
  refusing to merge distant ones. That would collapse the scroll pair -- copy
  destination plus exposed strip -- into one blit per frame.
- Coalesce scroll frames if the wheel produces more events than the window can
  be repainted for.
- Instrumentation gap: width/height sums are kept for all paths together, so
  area cannot be split between packed and wide. Add per-path sums if that split
  is needed.
