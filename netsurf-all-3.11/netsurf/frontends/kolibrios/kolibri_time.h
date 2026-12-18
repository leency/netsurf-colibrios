/*
 * ColibriOS wall clock: UTC calibration from HTTP Date headers.
 *
 * The kernel RTC holds whatever the host/BIOS put there -- under QEMU with
 * `-rtc base=localtime` (run-netsurf311.bat) that is LOCAL time, and
 * ColibriOS has no timezone concept, so gettimeofday()/time() read it as
 * UTC and run hours ahead of the real epoch. Every absolute timestamp in
 * the browser inherits the error: cookie Expires (a 30-minute `__cf_bm` is
 * "expired" on arrival and never sent back), cache freshness, Date.now()
 * in page scripts, JWT exp checks.
 *
 * There is no local source of the offset, but every HTTP response carries
 * the server's UTC in `Date:`. The first one we see calibrates: the
 * difference RTC - server, rounded to the nearest quarter hour (all real
 * zones are multiples of 15 min; network latency is seconds), becomes a
 * constant subtracted from the RTC-derived clock, and the matching POSIX
 * TZ is installed so localtime() still renders the wall-clock time the
 * user sees on the taskbar.
 */

#ifndef KOLIBRI_TIME_H
#define KOLIBRI_TIME_H

#include <stdint.h>
#include <sys/time.h>

/**
 * The RAW clock: RTC epoch + sysfn 26.10, never adjusted, never steps back.
 * For measuring intervals and scheduling (the scheduler, nsu_getmonotonic_ms).
 * gettimeofday()/time() are the WALL clock: the same source minus the
 * calibrated timezone offset -- they step back once, when the offset is
 * learned, and anything that compares two of their readings across that
 * moment sees a jump of hours. Interval code must use this one.
 *
 * Resolves milliseconds. The fine source used to be the 1/100 s TICK
 * counter (sysfn 26.9), which counts timer interrupts and therefore loses
 * every one the machine fails to deliver; it now reads 26.10 (below), which
 * does not, and degrades to the tick counter only where 26.10 IS the tick
 * counter. See the block comment in kolibri_time.c.
 */
void nsk_clock_raw(struct timeval *tp);

/**
 * Monotonic nanoseconds since boot, from kernel sysfn 26.10.
 *
 * 26.10 is the HPET where the machine has one -- tens of MICROseconds under
 * QEMU -- and falls back to timer_ticks*10000000 (the 100 Hz tick, in
 * nanosecond clothing) where it does not. It is also what the RAW clock
 * above is built on now; this is the unrounded form, for callers that need
 * finer than a millisecond.
 *
 * Exists as an out-of-line function because QuickJS needs it for
 * performance.now(), and a page that paces itself from that clock cannot
 * work on 10 ms treads: it is told "no time passed" thousands of times and
 * then "10 ms passed" at once. copy.sh/v86 answers such a step with a burst
 * of timer interrupts and spends its life entering and leaving them.
 */
uint64_t nsk_mono_ns(void);

/** Centiseconds since boot (fn 26.9), the watchdogs' and timers' clock. Every
 * file that wanted it used to carry its own copy of the syscall. */
static inline uint32_t nsk_ticks_cs(void)
{
	uint32_t t;

	__asm__ __volatile__ ("int $0x40" : "=a"(t) : "a"(26), "b"(9));
	return t;
}

/** The CPU's timestamp counter: the only sub-millisecond counter a ring-3
 * ColibriOS process can read. Its rate is unknown; see below. */
static inline uint64_t nsk_rdtsc(void)
{
	uint32_t lo, hi;

	__asm__ __volatile__ ("rdtsc" : "=a"(lo), "=d"(hi));
	return ((uint64_t) hi << 32) | lo;
}

/**
 * Monotonic nanoseconds with SUB-MILLISECOND resolution, off the TSC.
 *
 * The promise sysfn 26.10 makes is not the one it keeps here. Where there
 * is no HPET the kernel's get_clock_ns() returns timer_ticks*10000000, so
 * the counter advances in 10 ms steps wearing nanosecond units -- measured
 * on this port's own QEMU as `CLOCKRES steps=12 min_step=10000us`. The probe
 * that prints that line lives in js__now_ms() in quickjs.c and is compiled
 * out unless QuickJS is built with -DNSK_CLOCK_PROBE -- it costs twelve
 * treads of spinning inside the first performance.now() a page makes, so it
 * is a measurement to take deliberately, not to leave in.
 *
 * Anything that measures a short interval then reads zero: browserscore.dev times
 * each of its 673 feature probes with performance.now() and sums the
 * differences, and every one of them came out as 0, so the page reported
 * "in 0 ms" for a run that takes tens of milliseconds.
 *
 * rdtsc is the only fine counter a ring-3 ColibriOS process has. Its rate
 * is not knowable in advance (the kernel's fn 18.5 says 21 MHz on the 2009
 * QEMU, and a virtual TSC is not obliged to agree with it), so it is
 * measured against 26.10 as the process runs and re-measured about once a
 * second. The reading is monotonic by construction, is never allowed to
 * fall behind 26.10, and is never allowed PAST the 10 ms tread 26.10 is
 * standing on: the TSC interpolates inside a tick, it does not keep time
 * across ticks (on the 2009 QEMU it stops in hlt and races while the guest
 * executes, and a clock built on it ran 65x real time). A machine whose
 * TSC does not advance, or steps backwards, drops back to 26.10 for good;
 * so does one whose 26.10 is already fine (a HPET).
 *
 * \return nanoseconds since some fixed point, monotonically non-decreasing
 */
uint64_t nsk_hires_ns(void);

/**
 * How well the 1/100s tick counter has kept time this run.
 *
 * \param tick_pct  ticks counted as a percentage of the seconds that
 *                  actually elapsed -- 100 on a machine delivering every
 *                  timer interrupt, lower when it is dropping them
 * \param slew_ms   total correction the clock discipline has had to apply
 */
void nsk_clock_drift(unsigned *tick_pct, unsigned long *slew_ms);

/**
 * Note a server's `Date:` header value (RFC 7231 IMF-fixdate, day name
 * included). Calibrates the clock once; later calls are no-ops.
 * Safe to call with NULL or garbage.
 */
void nsk_clock_note_server_date(const char *date_value);

#endif
