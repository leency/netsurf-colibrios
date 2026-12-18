/*
 * ColibriOS gettimeofday() with sub-second resolution.
 *
 * newlib's gettimeofday() here is backed by syscall 3 (get system time),
 * which is a BCD hh:mm:ss with WHOLE-SECOND resolution -- tv_usec always
 * comes back 0. Everything above it inherits that: Date.now() in JS ticks
 * once a second (so any in-page FPS/profiling code reads 0 or a multiple of
 * 1000), NetSurf's log timestamps are useless for timing, and the scheduler
 * had to grow its own private clock (frontends/kolibrios/schedule.c) just to
 * keep sub-second callbacks working.
 *
 * We link our objects before libc.a, so defining gettimeofday() here
 * overrides newlib's for the whole binary, QuickJS included.
 *
 * Resolution comes from syscall 26/10, the kernel's nanosecond counter (see
 * nsk_fine_ms below); the wall clock (syscalls 3 + 29) supplies true time to
 * the whole second. The two are combined by the clock discipline above
 * nsk_clock_raw() below: the fine counter carries the sub-second detail, and
 * its drift against the RTC is slewed away rather than stepped, so the
 * result is monotonic AND free of the jumps a step would put in the middle
 * of anyone's interval. The RTC is re-read at most once a second, so the
 * common case is a single int 0x40.
 *
 * Absolute accuracy is within ~1 s of the RTC (its own resolution); deltas
 * are exact to the millisecond, modulo the slew.
 */

#include <sys/time.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <nsutils/time.h>

#include "utils/errors.h"
#include "utils/time.h"
#include "kolibrios/kolibri_cpu.h"
#include "kolibrios/kolibri_debug.h"
#include "kolibrios/kolibri_prof.h"
#include "kolibrios/kolibri_time.h"

/* Seconds the RTC runs AHEAD of UTC (its timezone offset), learned from the
 * first HTTP Date header -- see kolibri_time.h. 0 until calibrated. */
static long nsk_rtc_ahead;
static int  nsk_rtc_calibrated;


/* eax = 0x00SSMMHH, each field BCD */
static unsigned kos_raw_time(void)
{
	unsigned t;
	__asm__ __volatile__ ("int $0x40" : "=a"(t) : "a"(3));
	return t;
}

/* eax = 0x00DDMMYY, each field BCD */
static unsigned kos_raw_date(void)
{
	unsigned d;
	__asm__ __volatile__ ("int $0x40" : "=a"(d) : "a"(29));
	return d;
}

static int bcd2(unsigned v)
{
	return (int)(((v >> 4) & 0x0f) * 10 + (v & 0x0f));
}

/* Days from 1970-01-01 to y-m-d (proleptic Gregorian). Howard Hinnant's
 * days_from_civil: era arithmetic, no loops, no tables. */
static long days_from_civil(int y, int m, int d)
{
	long era, yoe, doy, doe;

	y -= (m <= 2);
	era = (y >= 0 ? y : y - 399) / 400;
	yoe = y - era * 400;			/* [0, 399] */
	doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;	/* [0, 365] */
	doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;		/* [0, 146096] */

	return era * 146097 + doe - 719468;
}

/* Seconds since the epoch from the RTC. ColibriOS gives a two-digit year;
 * map it the usual way (00..69 -> 21st century, 70..99 -> 20th). */
static long kos_wall_seconds(void)
{
	unsigned t, d, d2;

	/* Time and date are two syscalls; read across midnight they do not
	 * belong to the same instant (old time, new date = a day ahead),
	 * which the caller took for the clock having been set forward and
	 * stepped to. Read the date on both sides and retry on a change. */
	do {
		d = kos_raw_date();
		t = kos_raw_time();
		d2 = kos_raw_date();
	} while (d != d2);
	int hh = bcd2(t & 0xff);
	int mm = bcd2((t >> 8) & 0xff);
	int ss = bcd2((t >> 16) & 0xff);
	int yy = bcd2(d & 0xff);
	int mo = bcd2((d >> 8) & 0xff);
	int dd = bcd2((d >> 16) & 0xff);
	int year = (yy < 70) ? 2000 + yy : 1900 + yy;

	if (mo < 1) mo = 1;
	if (mo > 12) mo = 12;
	if (dd < 1) dd = 1;

	return days_from_civil(year, mo, dd) * 86400L +
	       hh * 3600L + mm * 60L + ss;
}

/* ---- clock discipline ---------------------------------------------------
 *
 * Neither source is a clock on its own. The fine source (nsk_fine_ms) counts
 * from boot and knows nothing of the epoch; syscalls 3+29 (the RTC) keep
 * true time, to the whole second and no finer.
 *
 * The fine source USED to be syscall 26/9, which counts TIMER INTERRUPTS --
 * so every tick the machine failed to deliver was a hundredth of a second
 * that never happened. Under QEMU with the host busy that loss reaches tens
 * of percent (measured: 17 ticks per 27 real seconds with four VMs up; 29%
 * across the 2026-09-04 site sweep). It is 26/10 now, which does not depend
 * on the interrupt; the discipline below stayed, because the RTC is still
 * the only thing that knows what time it is. What changed is that the debt
 * it has to slew away is now the RTC's own error rather than the host's
 * scheduling. See nsk_fine_ms.
 *
 * This used to take the ticks as the clock and, whenever the RTC had run
 * more than a second ahead, snap the base forward to match. Both halves of
 * that are wrong: the condition cannot fire until the error is two whole
 * seconds, and the correction is then applied in one move -- so the clock
 * LURCHED forward by >= 2s, no matter how slowly the drift accumulated.
 * Every interval measured across such a lurch swallows two seconds: JS
 * timers look like they fired seconds late, Date.now() jumps, rAF stutters,
 * and the scheduler runs everything those two seconds contained in one
 * pass. At the drift rate above that is a lurch every five seconds, which
 * is a page with a 100ms interval visibly freezing -- and it is why timers
 * armed in an XHR callback (late enough for a lurch to land inside their
 * window) looked broken while the ones armed during parse, all of which
 * fire in the first fraction of a second, looked fine.
 *
 * So: keep the fine counter as the fine-grained source, but SLEW instead of
 * stepping. The gap against the RTC is carried as a debt and paid off out
 * of the time that passes, capped at a fraction of it, so the clock runs a
 * little fast (or a little slow) until it agrees again and never jumps.
 * (When the fine source was the tick counter, that cap was what kept real
 * time at all -- the clock settled at ~1.6 ticks' worth per hundredth and
 * simply tracked the RTC. It no longer has to.)
 *
 * The RTC names the second we are IN, so the best estimate of the true time
 * is its middle; aiming there rather than at an edge keeps the correction
 * continuous instead of bouncing between the ends of a one-second window.
 */

/* Units of correction allowed per unit of elapsed fine time, x100. Up to
 * twice the source rate while catching up (any drift losing less than half
 * the source converges), half rate while giving time back. */
#define NSK_CLK_SLEW_UP		100
#define NSK_CLK_SLEW_DOWN	50

/* Below this the difference is the RTC's own resolution, not error. */
#define NSK_CLK_DEADBAND_MS	50

/* Beyond this the RTC did not drift, it was SET (or read across a rollover):
 * take it in one move rather than slewing for the rest of the session.
 * Forward only -- callers time intervals against this clock, so it is never
 * stepped backwards, only slewed. */
#define NSK_CLK_STEP_MS		30000	/* 30 s */

/* What the discipline above has had to do, for the profiler line. A source
 * that keeps time needs no correction at all; anything else is the machine
 * losing timer interrupts, and knowing the rate is the difference between
 * "the browser is slow" and "the host is not delivering ticks". */
static unsigned long nsk_clk_slew_ms;	/* total forward correction, ms */
static unsigned nsk_clk_first_cs;	/* TICK counter at the first call */
static long nsk_clk_first_sec;		/* our clock then, whole seconds */
static int nsk_clk_first_ms;		/* ...and its millisecond part */

/* exported interface documented in kolibrios/kolibri_time.h */
uint64_t nsk_mono_ns(void)
{
	return nsk_prof_now();	/* fn 26.10; the inline copy the profiler uses */
}


/* exported interface documented in kolibrios/kolibri_time.h */
uint64_t nsk_hires_ns(void)
{
	/* How long one calibration window lasts. Long enough that the ratio
	 * is measured over hundreds of coarse ticks (so its own quantisation
	 * is a fraction of a percent), short enough that a TSC drifting
	 * against the kernel counter is caught within a second. */
	static const uint64_t CAL_NS = 1000000000ull;

	/* One tread of the coarse clock where there is no HPET: the 100 Hz
	 * tick. The TSC is allowed to fill in the INSIDE of the tread the
	 * coarse clock is standing on, and nothing beyond it.
	 *
	 * Until 2026-09-09 it was allowed to run ahead: each calibration
	 * window started from whichever clock was further along, on the
	 * theory that a rate measured against 26.10 could only be a little
	 * off. On Leency's 2009 QEMU the TSC is a counter that stops while
	 * the guest sits in hlt and races while it executes, so its rate is
	 * not a number at all -- the kernel's own reading was 17 MHz one boot
	 * and 32 MHz the next, a busy second measured 4x that, and the
	 * factor-of-four sanity check below then kept the boot value for
	 * good. Every window the TSC out-ran the anchor was kept, none was
	 * given back, and performance.now() ran 4x real time during a
	 * WebSocket ping exchange and 65x during a React re-render:
	 * 1750 s of page time across a socket that lived 26.9 s.
	 *
	 * speedtest.net times its download stage with performance.now()
	 * (elapsedTime(stage.startTime) against messageTimeoutMillis =
	 * 10 s): the four /hello requests were aborted from the first
	 * maintenance tick, before the fetcher had even resolved their
	 * hosts, and the page said "A socket error occurred during the
	 * download test". */
	static const uint64_t TREAD_NS = 10000000ull;

	/* A coarse clock that moves by less than this between two reads is
	 * fine already (a HPET), and the TSC has nothing to add to it. */
	static const uint64_t FINE_NS = 1000000ull;

	static int mode;		/* 0 undecided, 1 = TSC, 2 = coarse */
	static uint64_t hz;		/* measured TSC rate */
	static uint64_t pending_hz;	/* a rate rejected once, see below */
	static uint64_t anchor_tsc;	/* TSC at the last coarse step */
	static uint64_t anchor_ns;	/* what we reported then */
	static uint64_t anchor_coarse;	/* the coarse reading anchored on */
	static uint64_t cal_tsc;	/* ...and the coarse pair, for the */
	static uint64_t cal_ns;		/*    next rate measurement */
	static uint64_t last_ns;	/* last value handed out */
	static unsigned capped;		/* reads the tread cap has trimmed */
	static int log_budget = 8;

	uint64_t tsc, coarse, out;

	if (mode == 2)
		return nsk_mono_ns();

	tsc = nsk_rdtsc();
	coarse = nsk_mono_ns();

	if (mode == 0) {
		/* fn 18.5 is the kernel's own measurement of the core clock.
		 * It is only a starting rate: the loop below replaces it with
		 * one measured against 26.10 as soon as a window has passed,
		 * and a machine where rdtsc does not move at all never gets
		 * that far -- it is caught here. */
		uint64_t t2 = nsk_rdtsc();
		int i;

		/* A coarse clock that already resolves below a millisecond
		 * is the HPET. Interpolating it would only add error. */
		for (i = 0; i < 64; i++) {
			uint64_t c2 = nsk_mono_ns();

			if (c2 != coarse) {
				if (c2 - coarse < FINE_NS) {
					mode = 2;
					return c2;
				}
				coarse = c2;
				break;
			}
		}

		if (t2 <= tsc || nsk_cpu_hz == 0) {
			mode = 2;
			return coarse;
		}

		mode = 1;
		hz = nsk_cpu_hz;
		anchor_tsc = cal_tsc = tsc;
		anchor_ns = cal_ns = coarse;
		anchor_coarse = coarse;
		last_ns = coarse;

		return coarse;
	}

	/* A backwards TSC is a different core with its own counter, or a
	 * hypervisor that reset one. Nothing here can repair that. */
	if (tsc < anchor_tsc) {
		mode = 2;
		return coarse > last_ns ? coarse : last_ns;
	}

	/* The coarse clock stepped: that IS the time, so start the next
	 * tread from it. Whatever the TSC had interpolated inside the tread
	 * that just ended is over, ahead or behind. */
	if (coarse != anchor_coarse) {
		anchor_coarse = coarse;
		anchor_ns = coarse;
		anchor_tsc = tsc;
	}

	out = anchor_ns + (uint64_t)
		(((double) (tsc - anchor_tsc) * 1e9) / (double) hz);

	/* Re-measure the rate once a window has passed. */
	if (coarse - cal_ns >= CAL_NS) {
		uint64_t dt = tsc - cal_tsc;
		uint64_t dn = coarse - cal_ns;

		if (dt > 0 && dn > 0) {
			uint64_t measured = (uint64_t)
				(((double) dt * 1e9) / (double) dn);
			uint64_t was = hz;

			/* A rate within a factor of four of what we had is a
			 * drift; take it. One outside that is a reading, not
			 * a clock -- unless the next window says the same
			 * thing (within 2x), in which case the boot value was
			 * the reading and this is the clock. That is how the
			 * 2009 QEMU's 32 MHz becomes the rate the TSC really
			 * runs at while the guest is executing. */
			if (measured > hz / 4 && measured < hz * 4) {
				hz = measured;
			} else if (pending_hz != 0 &&
				   measured > pending_hz / 2 &&
				   measured < pending_hz * 2) {
				hz = measured;
				pending_hz = 0;
			} else {
				pending_hz = measured;
			}

			if (hz != was && log_budget > 0) {
				extern void nsk_log(const char *);
				char b[96];

				log_budget--;
				snprintf(b, sizeof(b),
					 "CLOCKTSC khz=%lu->%lu capped=%u\n",
					 (unsigned long) (was / 1000),
					 (unsigned long) (hz / 1000), capped);
				nsk_log(b);
			}
		}

		cal_ns = coarse;
		cal_tsc = tsc;
	}

	/* Inside the tread only: the true time is somewhere in
	 * [coarse, coarse + tread), and a TSC that has run past the end of
	 * it is wrong, not early. */
	if (out > coarse + TREAD_NS) {
		out = coarse + TREAD_NS;
		capped++;
	}

	/* Never behind the clock everything else in the browser reads, and
	 * never backwards: callers only ever take differences. */
	if (out < coarse)
		out = coarse;
	if (out < last_ns)
		out = last_ns;

	last_ns = out;

	return out;
}

/*
 * Monotonic milliseconds since boot: the FINE half of the clock above.
 *
 * This used to be syscall 26/9 outright, and 26/9 counts TIMER INTERRUPTS.
 * Every interrupt the machine fails to deliver is a hundredth of a second
 * the clock never sees, and the discipline below then has to buy it back
 * from the RTC. On the 2026-09-04 sweep that reached 29% -- "timer ticks
 * are 71% of real time, slewed +46140ms" on the longest runs -- so:
 *
 *   - Date.now() and the SCHEDULER (frontends/kolibrios/schedule.c reads
 *     nsk_clock_raw) ran ~40% slow between RTC corrections, then caught up
 *     in bursts. Every setTimeout on the guest inherited that.
 *   - performance.now() did NOT: quickjs.c's js__now_ms already reads
 *     sysfn 26.10 (NSK_MONOTONIC_NS). So the two clocks a page can see
 *     disagreed with each other by hundreds of milliseconds at a time,
 *     which no page is written to survive.
 *
 * 26.10 is the kernel's nanosecond counter -- the HPET where there is one,
 * and it is not driven by the timer interrupt. Where there is no HPET the
 * kernel's get_clock_ns() falls back to timer_ticks*10000000, i.e. exactly
 * 26/9 again, so this is never worse than what it replaces.
 *
 * Trust is decided once, by the same signature the profiler uses
 * (kolibri_prof.c): the tick fallback returns exact multiples of 10 ms, and
 * an unimplemented subfunction returns nothing at all. Either way we drop to
 * counting ticks here, which is the old behaviour.
 *
 * The probe reads until it sees a value that is NOT such a multiple rather
 * than judging on one sample: a real HPET reading lands on a 10 ms boundary
 * about once in 160 at the 62us step measured here, and deciding from a
 * single unlucky sample would downgrade a whole process run for no reason.
 * With an HPET this exits within one step (microseconds); without one it
 * spins the bound out exactly once per process and is never entered again.
 */
static uint64_t nsk_fine_ms(void)
{
	static int mode;		/* 0 undecided, 1 = 26.10, 2 = ticks */
	static unsigned tick_last;	/* tick counter at the last call */
	static uint64_t tick_ms;	/* accumulated, wrap-safe */

	if (mode == 0) {
		unsigned guard;

		mode = 2;
		for (guard = 0; guard < 20000u; guard++) {
			uint64_t ns = nsk_mono_ns();

			if (ns != 0 && (ns % 10000000ull) != 0) {
				mode = 1;
				break;
			}
		}
		if (mode == 2) {
			tick_last = nsk_ticks_cs();
			tick_ms = 0;
		}
	}

	if (mode == 1)
		return nsk_mono_ns() / 1000000ull;

	/* Accumulated rather than scaled in place: the tick counter is 32-bit
	 * and wraps, and the difference is what survives that. */
	{
		unsigned cs = nsk_ticks_cs();

		tick_ms += (uint64_t)(unsigned)(cs - tick_last) * 10u;
		tick_last = cs;
		return tick_ms;
	}
}

void nsk_clock_raw(struct timeval *tp)
{
	static int have_base = 0;
	static long our_sec;		/* our clock: whole seconds */
	static int our_ms;		/* our clock: milliseconds, 0..999 */
	static uint64_t last_fine;	/* fine clock when we last advanced */
	static uint64_t checked_fine;	/* fine clock at the last RTC read */
	static long debt_ms;		/* correction still owed, signed */

	uint64_t fine = nsk_fine_ms();
	uint64_t elapsed;

	if (!have_base) {
		our_sec = kos_wall_seconds();
		our_ms = 500;
		last_fine = fine;
		checked_fine = fine;
		debt_ms = 0;
		nsk_clk_first_cs = nsk_ticks_cs();
		nsk_clk_first_sec = our_sec;
		nsk_clk_first_ms = our_ms;
		have_base = 1;
	}

	/* Both sources are monotonic by construction, but this clock is the
	 * one the scheduler compares due times against: a backward step here
	 * would park every pending callback, so absorb it rather than let
	 * the unsigned difference wrap into a jump of weeks. */
	if (fine < last_fine) {
		last_fine = fine;
		checked_fine = fine;
	}

	/* Advance by the time that has passed, plus (or minus) as much of the
	 * outstanding correction as that time entitles us to. */
	elapsed = fine - last_fine;
	if (elapsed != 0) {
		long add = (long)elapsed;

		if (debt_ms > 0) {
			long pay = (long)elapsed * NSK_CLK_SLEW_UP / 100;

			if (pay > debt_ms)
				pay = debt_ms;
			add += pay;
			debt_ms -= pay;
			nsk_clk_slew_ms += (unsigned long)pay;
		} else if (debt_ms < 0) {
			long give = (long)elapsed * NSK_CLK_SLEW_DOWN / 100;

			if (give > -debt_ms)
				give = -debt_ms;
			add -= give;
			debt_ms += give;
		}

		last_fine = fine;
		our_ms += (int)(add % 1000);
		our_sec += add / 1000;
		if (our_ms >= 1000) {
			our_ms -= 1000;
			our_sec++;
		}
	}

	/* Re-read the RTC at most once a second and re-measure the
	 * difference. The debt is replaced, not accumulated: whatever is
	 * still owed is part of what this measures. */
	if (fine - checked_fine >= 1000) {
		long wall = kos_wall_seconds();
		long behind;

		checked_fine = fine;

		/* Aim for the middle of the second the RTC names. Guard the
		 * multiply: anything this far out is not a difference we can
		 * express in milliseconds. */
		if (wall - our_sec > 86400L || our_sec - wall > 86400L) {
			our_sec = wall;
			our_ms = 500;
			debt_ms = 0;
		} else {
			behind = (wall - our_sec) * 1000 + 500 - our_ms;

			if (behind > NSK_CLK_STEP_MS) {
				/* The clock was set forward. */
				our_sec = wall;
				our_ms = 500;
				debt_ms = 0;
			} else if (behind > NSK_CLK_DEADBAND_MS ||
				   behind < -NSK_CLK_DEADBAND_MS) {
				debt_ms = behind;
			} else {
				debt_ms = 0;
			}
		}
	}

	if (tp != NULL) {
		tp->tv_sec = (time_t)our_sec;
		tp->tv_usec = (suseconds_t)(our_ms * 1000);
	}
}

/* exported interface documented in kolibrios/kolibri_time.h */
void nsk_clock_drift(unsigned *tick_pct, unsigned long *slew_ms)
{
	struct timeval tv;
	long ours_ms;
	unsigned ticks;

	nsk_clock_raw(&tv);
	ours_ms = ((long)tv.tv_sec - nsk_clk_first_sec) * 1000 +
		  (long)(tv.tv_usec / 1000) - nsk_clk_first_ms;
	ticks = nsk_ticks_cs() - nsk_clk_first_cs;

	/* Deliberately still the TICK counter, even though the clock no
	 * longer runs on it: this number is a statement about the machine
	 * (how many timer interrupts the host is delivering), and it stays
	 * worth printing. What changes is that it no longer drags the clock
	 * with it -- so a low tick_pct beside a slew near zero is the
	 * healthy reading now, and a big slew means the RTC and 26.10
	 * genuinely disagree. */
	if (tick_pct != NULL) {
		*tick_pct = (ours_ms > 0) ?
			(unsigned)((unsigned long long)ticks * 1000 /
				   (unsigned long)ours_ms) :
			100;
	}
	if (slew_ms != NULL) {
		*slew_ms = nsk_clk_slew_ms;
	}
}

/* Wall clock = raw clock minus the learned timezone offset. newlib's time()
 * is built on _gettimeofday_r -> this, so cookies, the cache, Date.now()
 * (QuickJS js__gettimeofday_us) and date parsing all follow. */
int gettimeofday(struct timeval *tp, void *tzp)
{
	(void)tzp;
	if (tp != NULL) {
		nsk_clock_raw(tp);
		tp->tv_sec -= nsk_rtc_ahead;
	}
	return 0;
}

/* libnsutils' nsu_getmonotonic_ms() on this port is its "dodgy
 * gettimeofday() fallback" with a never-go-backwards clamp: after the wall
 * clock steps back it would return the SAME value for hours, freezing every
 * reformat throttle and fetch timeout built on it. Shadow it with the raw
 * clock (this object links ahead of libnsutils.a, and time.o there exports
 * nothing else). */
nsuerror nsu_getmonotonic_ms(uint64_t *current_out)
{
	struct timeval tv;

	nsk_clock_raw(&tv);
	*current_out = (uint64_t)tv.tv_sec * 1000 + (uint64_t)tv.tv_usec / 1000;
	return NSUERROR_OK;
}

/* newlib's getenv() walks this; the port starts with no environment at all
 * (memory: '~' never resolved because getenv("HOME") is NULL). We install a
 * one-entry environment carrying TZ so that tzset() -- which localtime()
 * re-runs on every call -- finds the zone we derived. */
extern char **environ;
static char *nsk_env[2];
static char  nsk_tz[32];

void nsk_clock_note_server_date(const char *date_value)
{
	time_t server;
	struct timeval tv;
	long delta, rounded, err, ah, am;
	char b[160];

	if (nsk_rtc_calibrated || date_value == NULL)
		return;
	if (nsc_strntimet(date_value, strlen(date_value), &server) !=
	    NSERROR_OK)
		return;

	nsk_clock_raw(&tv);
	delta = (long)tv.tv_sec - (long)server;	/* RTC ahead of UTC by this */

	/* Snap to the quarter-hour grid. A raw delta far from the grid is
	 * not a timezone, it is a wrong clock somewhere -- ignore it and let
	 * a later response try. */
	rounded = (delta >= 0 ? delta + 450 : delta - 450) / 900 * 900;
	err = delta - rounded;
	if (err > 120 || err < -120 || rounded > 14 * 3600 ||
	    rounded < -12 * 3600)
		return;

	nsk_rtc_calibrated = 1;
	nsk_rtc_ahead = rounded;

	/* POSIX TZ: the sign is "west of UTC", the reverse of the offset. */
	ah = (rounded < 0 ? -rounded : rounded) / 3600;
	am = ((rounded < 0 ? -rounded : rounded) % 3600) / 60;
	snprintf(nsk_tz, sizeof(nsk_tz), "TZ=LOC%c%ld:%02ld",
		 rounded >= 0 ? '-' : '+', ah, am);
	/* The port does start with an environment after all (the CLOCK line
	 * said "TZ left alone" on 2026-08-22), so prepend rather than replace:
	 * getenv() returns the first match. */
	{
		char **old = environ;
		size_t n = 0, k;
		char **env;

		if (old != NULL)
			while (old[n] != NULL)
				n++;
		env = malloc((n + 2) * sizeof(*env));
		if (env != NULL) {
			env[0] = nsk_tz;
			for (k = 0; k < n; k++)
				env[k + 1] = old[k];
			env[n + 1] = NULL;
			environ = env;
			nsk_env[0] = nsk_tz;	/* marker for the log line */
			tzset();
		}
	}

	snprintf(b, sizeof(b),
		 "CLOCK rtc is %+lds from UTC (raw %+lds) -> utc offset %c%ld:%02ld, %s; server [%.40s]\n",
		 rounded, delta, rounded >= 0 ? '+' : '-', ah, am,
		 nsk_env[0] != NULL ? "TZ set" : "TZ left alone", date_value);
	nsk_log(b);
}
