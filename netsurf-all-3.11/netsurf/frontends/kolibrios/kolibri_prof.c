/*
 * Zone profiler for the ColibriOS frontend, in kernel nanoseconds (26.10).
 *
 * See kolibrios/kolibri_prof.h for why this exists and what the zones mean.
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

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <libcss/select.h>

#include "kolibrios/kolibri_debug.h"
#include "kolibrios/kolibri_prof.h"
#include "kolibrios/kolibri_time.h"

int nsk_prof_enabled = 0;
int nsk_prof_have_tsc = 0;

uint64_t nsk_prof_cycles[NSK_PROF_COUNT];
uint32_t nsk_prof_calls[NSK_PROF_COUNT];
int nsk_prof_depth[NSK_PROF_COUNT];

/* Per-zone allocation totals; the running totals live in kolibri_alloc.c. */
struct nsk_alloc_counters nsk_alloc_zone[NSK_PROF_COUNT];

/* ------------------------------------------------------------------ *
 * Trustworthiness of a dump.
 *
 * Every clock reachable from here -- the kernel's ns counter (26.10, which is
 * the HPET when there is one) and the TSC alike -- is WALL time. Under
 * emulation none of them stops when the host deschedules the VM, so a busy
 * host inflates whichever zone happened to be open and the split reads as a
 * browser bug. That is exactly how git.kolibrios.org came to show "CSS 9.1s"
 * for a page whose CSS costs 0.4s.
 *
 * Three numbers in the dump header say whether to believe the rest of it:
 *
 *   res=   smallest interval the clock resolves, measured. Under QEMU the
 *          HPET path steps in tens of microseconds, so zones entered many
 *          times for a microsecond each (glyph lookup) are quantised -- the
 *          sum stays honest, an individual reading does not. Without a HPET
 *          at all, get_clock_ns (kernel core/apic.inc) returns
 *          timer_ticks*10000000: 10ms steps dressed up as nanoseconds.
 *   work=  wall time for a fixed lump of arithmetic, averaged over the load.
 *          Its real use turned out NOT to be spotting a busy host: measured
 *          2026-08-05 against eight host CPU burners, it moved the wrong way
 *          as often as the right one (48us idle vs 39us loaded), because a
 *          sub-millisecond probe is dominated by where it lands, not by
 *          contention. What it does say for certain is whether the guest
 *          clock is DETERMINISTIC: under -icount every sample comes back
 *          identical (960us, n=15, on a deliberately loaded host), and that
 *          is the state in which the zone numbers below are worth comparing
 *          between runs at all. Without -icount the same fixture moved a
 *          zone by 29% run to run.
 *   cpu=   this thread's share of guest CPU over the last second, from the
 *          kernel's own accounting. Blind to host stalls by construction (a
 *          slot stays current across one) and so far it has read 7% in every
 *          run measured, idle host and loaded alike -- kept because it costs
 *          one syscall and would move on a real machine with a busy
 *          background thread, but do not read anything into it yet.
 * ------------------------------------------------------------------ */

/* Measured granularity of nsk_prof_now(), nanoseconds. */
static uint32_t nsk_clock_res_ns;

/* True when get_clock_ns took its .old_tics branch. Detected by signature
 * rather than by magnitude: that branch returns timer_ticks*10000000, so the
 * value is an exact multiple of 10ms, which no HPET reading will be twice
 * running. A threshold on the resolution would be guesswork -- the HPET here
 * already steps in tens of microseconds, not the tens of nanoseconds its
 * period suggests. */
static int nsk_clock_coarse;

/* ns for NSK_SPEED_OPS of fixed work: at startup, and over the load being
 * reported. Sampled on a timer rather than at the load's two ends -- two
 * spot readings of a thirteen-second window turned out to be pure noise (a
 * deliberately loaded host measured FASTER than an idle one), which is what
 * an average over the whole load fixes. */
#define NSK_SPEED_OPS 20000u
#define NSK_SPEED_EVERY_NS 500000000ull
static uint32_t nsk_speed_base;
static uint32_t nsk_speed_worst;
static uint64_t nsk_speed_sum;
static uint32_t nsk_speed_n;
static uint64_t nsk_speed_last;		/* clock at the last sample */

static uint32_t nsk_speed_sample(void)
{
	volatile uint32_t sink = 0;
	uint64_t t0;
	uint32_t i;

	/* On the 10ms clock the probe's own runtime is unmeasurable. */
	if (nsk_clock_coarse)
		return 0;

	t0 = nsk_prof_now();
	for (i = 0; i < NSK_SPEED_OPS; i++)
		sink += i;
	return (uint32_t) (nsk_prof_now() - t0);
}

/* Read the clock until it moves; the step is the smallest interval this
 * profiler can resolve at all. Bounded because on the 10ms fallback path this
 * spins for a whole tick. */
static void nsk_clock_probe(void)
{
	uint64_t a = nsk_prof_now(), b;
	unsigned int guard = 0;

	do {
		b = nsk_prof_now();
	} while (b == a && ++guard < 200000u);

	nsk_clock_res_ns = (b > a) ? (uint32_t) (b - a) : 0;
	nsk_clock_coarse = (a % 10000000ull) == 0 && (b % 10000000ull) == 0;
}

/* Take a sample into this load's average and worst. */
static void nsk_speed_note(void)
{
	uint32_t s = nsk_speed_sample();

	if (s == 0)
		return;
	if (s > nsk_speed_worst)
		nsk_speed_worst = s;
	nsk_speed_sum += s;
	nsk_speed_n++;
}

/*
 * Share of the guest's CPU this thread got over the last second, from the
 * kernel's own accounting (sysfn 9, process_information.cpu_usage: raw TSC
 * ticks charged to a slot while it was current, reset by updatecputimes once
 * a second). Normalised against the sum over all slots rather than against a
 * clock rate -- the reported CPU frequency is nonsense under emulation, and
 * the sum needs no calibration.
 *
 * This is the OTHER kind of starvation: it catches a guest-side thread eating
 * the CPU, and unlike speed= it cannot see a host stall at all (a slot stays
 * "current" across one, and the TSC delta charged to it includes the stall).
 * Read the two together.
 */
static unsigned int nsk_cpu_share_pct(void)
{
	uint8_t buf[1024];
	unsigned int slots, i;
	uint32_t mine = 0;
	uint64_t all = 0;

	__asm__ __volatile__ ("int $0x40"
			      : "=a"(slots)
			      : "a"(9), "b"(buf), "c"(-1)
			      : "memory");
	memcpy(&mine, buf, sizeof(mine));

	if (slots == 0 || slots > 255)
		return 0;

	for (i = 1; i <= slots; i++) {
		unsigned int ret;
		uint32_t used;
		uint16_t state;

		__asm__ __volatile__ ("int $0x40"
				      : "=a"(ret)
				      : "a"(9), "b"(buf), "c"(i)
				      : "memory");
		/* +50: slot_state; 9 is TSTATE_FREE (kernel const.inc) */
		memcpy(&state, buf + 50, sizeof(state));
		if (state == 9)
			continue;
		memcpy(&used, buf, sizeof(used));
		all += used;
	}

	return (all != 0) ? (unsigned int) ((mine * 100ull) / all) : 0;
}

/* ------------------------------------------------------------------ *
 * Per-load phase accounting. See the header for the model.
 * ------------------------------------------------------------------ */

int nsk_load_running = 0;
int nsk_load_cur = NSK_LOAD_NET;
unsigned int nsk_loop_turns = 0;
unsigned int nsk_loop_wait_ms = 0;
unsigned int nsk_loop_redraw_forced = 0;
unsigned int nsk_loop_sched_ms = 0;
unsigned int nsk_loop_evt_ms = 0;
unsigned int nsk_loop_draw_ms = 0;
uint64_t nsk_load_cycles[NSK_LOAD_COUNT];

static uint64_t nsk_load_mark;		/* clock at the last phase switch */
static uint64_t nsk_load_start_ns;	/* clock when the load began */
static uint64_t nsk_load_total_ns;	/* wall time of the last finished load */
static uint64_t nsk_load_last[NSK_LOAD_COUNT];	/* ... and its breakdown */
static int nsk_load_have;		/* nsk_load_last is meaningful */

static const char *const load_name[NSK_LOAD_COUNT] = {
	"Download", "HTML", "CSS", "Layout", "Images", "JS", "Draw"
};

/* Wire bytes the fetcher had taken when the load started, and how many it took
 * during the last finished one. The counter is what came off the socket, so a
 * page served entirely from cache honestly reads as nothing downloaded. */
static unsigned long long nsk_load_rx_start;
static unsigned long long nsk_load_rx_last;

/* Defined in content/fetchers/https_kolibri.c (plain HTTP goes through the
 * same accounting). */
extern void nsk_tls_recv_counters(unsigned int *calls, unsigned int *empty,
				  unsigned long long *bytes);

/* Cranks of the fetch machinery; defined in content/fetch.c. */
extern unsigned int nsk_fetch_poll_calls;
extern unsigned int nsk_fetch_poll_fires;
extern unsigned int nsk_fetch_arm_calls;
extern unsigned int nsk_fetch_arm_skips;

/* Scheduler behaviour; defined in kolibrios/schedule.c. */
extern unsigned int nsk_sched_passes;
extern unsigned int nsk_sched_fired;
extern unsigned int nsk_sched_capped;
extern unsigned int nsk_sched_timecap;
extern unsigned int nsk_sched_overdue;
extern unsigned int nsk_sched_ret0;
extern unsigned int nsk_sched_empty;
extern unsigned int nsk_sched_nodes;
extern unsigned int nsk_sched_examined;
extern void nsk_sched_top_reset(void);
extern void nsk_sched_top_dump(void);
extern void nsk_sched_queue_dump(void);

/* JS timer / event-listener cost tables; defined in Window.bnd (generated)
 * and quickjs/qjs_events.c. */
extern void nsk_jstimer_reset(void);
extern void nsk_jstimer_dump(void);
extern void nsk_jsevent_reset(void);
extern void nsk_jsevent_dump(void);

/* Flat JS sampling profiler; defined in javascript/quickjs/qjs_prof.c. */
extern void nsk_jsprof_reset(void);
extern void nsk_jsprof_dump(void);

/* Dirty-note bookkeeping cost; defined in html/dom_event.c. */
extern unsigned long long nsk_incnote_ns;
extern unsigned int nsk_incnote_calls;
extern unsigned int nsk_inc_dropped_detached;
extern unsigned long long nsk_fetch_hop_ms;
extern unsigned int nsk_fetch_hop_n;

/* Opportunistic h2 drain; defined in content/fetchers/https_kolibri.c. */
extern void nsk_net_drain_counters(unsigned int *calls,
				   unsigned long long *bytes);
static unsigned int nsk_load_drain_start;
static unsigned long long nsk_load_drainb_start;

/* Fetcher CPU buckets (ns); defined in content/fetchers/https_kolibri.c.
 * 7 = NSK_NETCPU_COUNT there; sized by hand because the enum lives in a
 * header this file has no other reason to pull in. */
#define NSK_LOAD_NETCPU_N 10
extern void nsk_netcpu_counters(unsigned long long out[], unsigned int *hs_n);
static unsigned long long nsk_load_netcpu_start[NSK_LOAD_NETCPU_N];
static unsigned int nsk_load_netcpu_hsn_start;

/* Trace-writing wall time (kolibri_debug.c), same since-load treatment. */
extern unsigned long long nsk_log_ns;
static unsigned long long nsk_load_logns_start;

/* Same three counters at the start of the load, so the summary can report the
 * load's own share rather than the process total. */
static unsigned int nsk_load_rxcalls_start;
static unsigned int nsk_load_rxempty_start;
static unsigned int nsk_load_polls_start;
static unsigned int nsk_load_turns_start;
static unsigned int nsk_load_wait_start;
static unsigned int nsk_load_fires_start;
static unsigned int nsk_load_schedfired_start;
static unsigned int nsk_load_capped_start;
static unsigned int nsk_load_timecap_start;
static unsigned int nsk_load_overdue_start;
static unsigned int nsk_load_redraw_start;
static unsigned int nsk_load_arm_start;
static unsigned int nsk_load_armskip_start;
static unsigned int nsk_load_pass_start;
static unsigned int nsk_load_ret0_start;
static unsigned int nsk_load_empty_start;
static unsigned int nsk_load_nodes_start;
static unsigned int nsk_load_examined_start;
static unsigned long long nsk_load_hopms_start;
static unsigned int nsk_load_hopn_start;
static unsigned int nsk_load_schedms_start;
static unsigned int nsk_load_evtms_start;
static unsigned int nsk_load_drawms_start;

/* One subtraction, guarded against the counter having been reset under us. */
static unsigned int since(unsigned int now, unsigned int start)
{
	return (now >= start) ? now - start : now;
}

static unsigned long long nsk_load_rx_now(void)
{
	unsigned int calls = 0, empty = 0;
	unsigned long long bytes = 0;

	nsk_tls_recv_counters(&calls, &empty, &bytes);
	return bytes;
}

/*
 * Why a load spent its wall time in NSK_LOAD_NET.
 *
 * That phase is the residual: everything not charged to HTML, CSS, layout,
 * images, JS or drawing lands there, so a 224-second bbc.com reads as
 * "Download 192s" whether the bytes were trickling in or the browser was
 * sitting idle. These four numbers separate the two.
 *
 *   turns   turns of the main event loop, and the mean wait schedule_run()
 *           asked for on each. Both near 100/s and 10ms = the loop is doing
 *           what it should; a low turn count with a large mean wait = nothing
 *           had a timer due and we slept through the transfer.
 *   polls   times the fetchers were cranked. Divided by the load's wall time
 *           this is the poll RATE, which is the thing SCHEDULE_TIME is meant
 *           to hold at ~100/s. Far below the turn rate means the arming is
 *           losing; equal to it means the loop is the ceiling.
 *   recv    calls into the socket read, and how many came back empty. Mostly
 *           empty with a long load = we are asking and nothing is there, i.e.
 *           the wire is slow. Few calls for many bytes = we are not asking
 *           often enough, i.e. we are the bottleneck.
 *   B/poll  bytes per crank. The per-poll read budget is 64 x 4096 = 256K,
 *           so anything far below that is not the budget biting.
 */
static unsigned int cyc_to_ds(uint64_t ns);

static void nsk_load_net_report(uint64_t wall_ns, unsigned long long rx)
{
	unsigned int calls = 0, empty = 0;
	unsigned long long bytes = 0;
	unsigned int polls, fires, turns, wait, ds;
	unsigned int sfired, capped, timecap, overdue, rdrw, arm, armskip;
	char b[400];

	nsk_tls_recv_counters(&calls, &empty, &bytes);

	calls = since(calls, nsk_load_rxcalls_start);
	empty = since(empty, nsk_load_rxempty_start);
	polls = since(nsk_fetch_poll_calls, nsk_load_polls_start);
	fires = since(nsk_fetch_poll_fires, nsk_load_fires_start);
	turns = since(nsk_loop_turns, nsk_load_turns_start);
	wait = since(nsk_loop_wait_ms, nsk_load_wait_start);
	sfired = since(nsk_sched_fired, nsk_load_schedfired_start);
	capped = since(nsk_sched_capped, nsk_load_capped_start);
	timecap = since(nsk_sched_timecap, nsk_load_timecap_start);
	overdue = since(nsk_sched_overdue, nsk_load_overdue_start);
	rdrw = since(nsk_loop_redraw_forced, nsk_load_redraw_start);
	arm = since(nsk_fetch_arm_calls, nsk_load_arm_start);
	armskip = since(nsk_fetch_arm_skips, nsk_load_armskip_start);

	ds = cyc_to_ds(wall_ns);
	if (ds == 0)
		ds = 1;			/* the rates below divide by it */

	{
		unsigned int drains = 0;
		unsigned long long drainb = 0;

		nsk_net_drain_counters(&drains, &drainb);
		drains = since(drains, nsk_load_drain_start);
		drainb = (drainb >= nsk_load_drainb_start) ?
			drainb - nsk_load_drainb_start : drainb;

		snprintf(b, sizeof b,
			 "NETIDLE wall=%u.%us turns=%u (%u/s) wait=%ums/turn "
			 "sched=%u capped=%u timecap=%u overdue=%u rdrw=%u "
			 "arm=%u skip=%u fires=%u polls=%u (%u/s) recv=%u empty=%u "
			 "rx=%lluK %lluB/poll drain=%u/%lluK\n",
			 ds / 10u, ds % 10u,
			 turns, (turns * 10u) / ds,
			 turns ? (wait / turns) : 0u,
			 sfired, capped, timecap, overdue, rdrw,
			 arm, armskip,
			 fires, polls, (polls * 10u) / ds,
			 calls, empty, rx / 1024ull,
			 polls ? (rx / polls) : 0ull,
			 drains, drainb / 1024ull);
	}
	nsk_log(b);

	/* Where the poll's own CPU went. poll is the whole pass; hs/rd/h2/gz/em
	 * nest inside it, so poll minus their sum is the state machine and the
	 * watchdogs. em includes everything the core did during the delivery
	 * call, which the phase timers may claim too -- the line splits
	 * fetcher_poll's SCHEDTOP total, it does not add up to Download. */
	{
		unsigned long long ncpu[NSK_LOAD_NETCPU_N];
		unsigned int hsn;
		unsigned int v[NSK_LOAD_NETCPU_N];
		int i;

		nsk_netcpu_counters(ncpu, &hsn);
		hsn = since(hsn, nsk_load_netcpu_hsn_start);
		for (i = 0; i < NSK_LOAD_NETCPU_N; i++) {
			unsigned long long d =
				(ncpu[i] >= nsk_load_netcpu_start[i]) ?
				ncpu[i] - nsk_load_netcpu_start[i] : ncpu[i];
			v[i] = cyc_to_ds(d);
		}

		unsigned int logds = cyc_to_ds(
			(nsk_log_ns >= nsk_load_logns_start) ?
			nsk_log_ns - nsk_load_logns_start : nsk_log_ns);

		snprintf(b, sizeof b,
			 "NETCPU poll=%u.%us hs=%u.%us (n=%u) rd=%u.%us "
			 "h2=%u.%us gz=%u.%us em=%u.%us "
			 "(hdr=%u.%us data=%u.%us fin=%u.%us) drain=%u.%us "
			 "log=%u.%us\n",
			 v[0] / 10u, v[0] % 10u,
			 v[1] / 10u, v[1] % 10u, hsn,
			 v[2] / 10u, v[2] % 10u,
			 v[3] / 10u, v[3] % 10u,
			 v[4] / 10u, v[4] % 10u,
			 v[5] / 10u, v[5] % 10u,
			 v[7] / 10u, v[7] % 10u,
			 v[8] / 10u, v[8] % 10u,
			 v[9] / 10u, v[9] % 10u,
			 v[6] / 10u, v[6] % 10u,
			 logds / 10u, logds % 10u);
		nsk_log(b);
	}

	/* Second line: the scheduler pass itself. Kept separate so neither
	 * runs out of buffer, and because this one answers a different
	 * question -- not "how often were we cranked" but "why not". */
	{
		unsigned int passes = since(nsk_sched_passes, nsk_load_pass_start);
		unsigned int ret0 = since(nsk_sched_ret0, nsk_load_ret0_start);
		unsigned int mt = since(nsk_sched_empty, nsk_load_empty_start);
		unsigned int nodes = since(nsk_sched_nodes, nsk_load_nodes_start);
		unsigned int seen = since(nsk_sched_examined,
					  nsk_load_examined_start);
		unsigned int hopn = since(nsk_fetch_hop_n, nsk_load_hopn_start);
		unsigned long long hopms = (nsk_fetch_hop_ms >= nsk_load_hopms_start) ?
			nsk_fetch_hop_ms - nsk_load_hopms_start : nsk_fetch_hop_ms;

		unsigned int schms = since(nsk_loop_sched_ms,
					   nsk_load_schedms_start);
		unsigned int evtms = since(nsk_loop_evt_ms, nsk_load_evtms_start);
		unsigned int drwms = since(nsk_loop_draw_ms,
					   nsk_load_drawms_start);

		snprintf(b, sizeof b,
			 "NETSCHED passes=%u ret0=%u empty=%u fired=%u "
			 "nodes=%u/pass seen=%u/pass hop=%llums (n=%u) "
			 "turn: sched=%ums evt=%ums draw=%ums\n",
			 passes, ret0, mt, sfired,
			 passes ? (nodes / passes) : 0u,
			 passes ? (seen / passes) : 0u,
			 hopn ? (hopms / hopn) : 0ull, hopn,
			 schms, evtms, drwms);
		nsk_log(b);
	}

	{
		char b2[80];

		snprintf(b2, sizeof b2,
			 "INCNOTE calls=%u ms=%u detached=%u\n",
			 nsk_incnote_calls,
			 (unsigned int) (nsk_incnote_ns / 1000000ull),
			 nsk_inc_dropped_detached);
		nsk_log(b2);
		nsk_incnote_calls = 0;
		nsk_inc_dropped_detached = 0;
		nsk_incnote_ns = 0;
	}

	/* The per-callback cost tables the two lines above cannot provide:
	 * SCHEDTOP names (by pointer) where the scheduler's time went,
	 * JSTIMER splits the timer dispatcher's share by JS function name,
	 * JSEVENT splits the listener dispatches by event type. */
	nsk_sched_top_dump();
	nsk_jstimer_dump();
	nsk_jsevent_dump();
	nsk_jsprof_dump();
	/* SELCB splits one css_select_style() into the callbacks libcss makes
	 * back into the port's handler -- the half the host harness cannot
	 * see, because it drives libcss with a synthetic tree. */
	{
		extern void nsk_selcb_dump(void);
		extern void nsk_selcb_reset(void);
		extern void nsk_selmiss_dump(void);

		nsk_selcb_dump();
		nsk_selcb_reset();
		nsk_selmiss_dump();
	}
}

/* exported interface documented in kolibrios/kolibri_prof.h */
void nsk_kb_str(unsigned long long b, char *buf, size_t len)
{
	snprintf(buf, len, "%llu", b / 1024ull);
}

/* exported interface documented in kolibrios/kolibri_prof.h */
void nsk_size_str(unsigned long long b, char *buf, size_t len)
{
	char kb[24];

	if (b < 1024ull) {
		snprintf(buf, len, "%u B", (unsigned int)b);
		return;
	}

	nsk_kb_str(b, kb, sizeof(kb));
	snprintf(buf, len, "%s KB", kb);
}

/* exported interface documented in kolibrios/kolibri_prof.h */
void nsk_load_switch(int p)
{
	uint64_t now = nsk_prof_now();

	nsk_load_cycles[nsk_load_cur] += now - nsk_load_mark;
	nsk_load_cur = p;

	/* Every half second, and only from here: phase switches are frequent
	 * enough to be a decent timer and are already paying for a clock read.
	 * The probe's own ~60us is charged to no phase (mark is re-read after
	 * it), so the phases undershoot the load's wall time by a couple of
	 * milliseconds -- cheaper than polluting whichever phase it lands in. */
	if (now - nsk_speed_last > NSK_SPEED_EVERY_NS) {
		nsk_speed_last = now;
		nsk_speed_note();
		now = nsk_prof_now();
	}

	nsk_load_mark = now;
}

/* exported interface documented in kolibrios/kolibri_prof.h */
void nsk_load_begin(void)
{
	memset(nsk_load_cycles, 0, sizeof(nsk_load_cycles));
	nsk_load_cur = NSK_LOAD_NET;
	nsk_speed_worst = 0;
	nsk_speed_sum = 0;
	nsk_speed_n = 0;
	nsk_speed_note();
	/* One call fills all three starting points: bytes for the "(5379 Kb)"
	 * in the summary, calls/empty for NETIDLE. */
	nsk_tls_recv_counters(&nsk_load_rxcalls_start,
			      &nsk_load_rxempty_start, &nsk_load_rx_start);
	nsk_net_drain_counters(&nsk_load_drain_start, &nsk_load_drainb_start);
	nsk_netcpu_counters(nsk_load_netcpu_start, &nsk_load_netcpu_hsn_start);
	nsk_load_logns_start = nsk_log_ns;
	nsk_load_polls_start = nsk_fetch_poll_calls;
	nsk_sched_top_reset();
	nsk_jstimer_reset();
	nsk_jsevent_reset();
	nsk_jsprof_reset();
	nsk_load_turns_start = nsk_loop_turns;
	nsk_load_wait_start = nsk_loop_wait_ms;
	nsk_load_fires_start = nsk_fetch_poll_fires;
	nsk_load_schedfired_start = nsk_sched_fired;
	nsk_load_capped_start = nsk_sched_capped;
	nsk_load_timecap_start = nsk_sched_timecap;
	nsk_load_overdue_start = nsk_sched_overdue;
	nsk_load_redraw_start = nsk_loop_redraw_forced;
	nsk_load_arm_start = nsk_fetch_arm_calls;
	nsk_load_armskip_start = nsk_fetch_arm_skips;
	nsk_load_pass_start = nsk_sched_passes;
	nsk_load_ret0_start = nsk_sched_ret0;
	nsk_load_empty_start = nsk_sched_empty;
	nsk_load_nodes_start = nsk_sched_nodes;
	nsk_load_examined_start = nsk_sched_examined;
	nsk_load_hopms_start = nsk_fetch_hop_ms;
	nsk_load_hopn_start = nsk_fetch_hop_n;
	nsk_load_schedms_start = nsk_loop_sched_ms;
	nsk_load_evtms_start = nsk_loop_evt_ms;
	nsk_load_drawms_start = nsk_loop_draw_ms;
	nsk_load_mark = nsk_prof_now();
	nsk_speed_last = nsk_load_mark;
	nsk_load_start_ns = nsk_load_mark;
	nsk_load_running = 1;
}

/* exported interface documented in kolibrios/kolibri_prof.h */
void nsk_load_end(void)
{
	uint64_t now;

	if (!nsk_load_running)
		return;

	now = nsk_prof_now();
	nsk_load_cycles[nsk_load_cur] += now - nsk_load_mark;
	nsk_load_running = 0;

	/* The F12 dump resets the recv counters, so a load straddling it would
	 * otherwise subtract a larger start value than the counter now holds. */
	{
		unsigned long long rx = nsk_load_rx_now();

		nsk_load_rx_last = (rx >= nsk_load_rx_start) ?
			rx - nsk_load_rx_start : rx;
	}

	nsk_load_total_ns = now - nsk_load_start_ns;
	memcpy(nsk_load_last, nsk_load_cycles, sizeof(nsk_load_last));
	nsk_load_have = 1;

	/* Printed next to the "Done ...s" line, and about the same load. */
	nsk_load_net_report(nsk_load_total_ns, nsk_load_rx_last);

	/* Sampled after the timing is closed, so the probe's own runtime is
	 * charged to nothing. Two samples an entire load apart is thin cover,
	 * but a host that is busy enough to matter is busy for seconds. */
	nsk_speed_note();
}

/* Nanoseconds to tenths of a second; the phases already ARE wall time, so no
 * proportion-scaling against a second clock is needed any more. */
static unsigned int cyc_to_ds(uint64_t ns)
{
	return (unsigned int) (ns / 100000000ull);
}

/* exported interface documented in kolibrios/kolibri_prof.h */
unsigned int nsk_load_total_ds(void)
{
	return nsk_load_have ? cyc_to_ds(nsk_load_total_ns) : 0;
}

/* exported interface documented in kolibrios/kolibri_prof.h */
bool nsk_load_summary(char *buf, size_t len)
{
	size_t used = 0;
	int i;

	if (!nsk_load_have || len == 0)
		return false;

	buf[0] = '\0';

	for (i = 0; i < NSK_LOAD_COUNT; i++) {
		unsigned int ds = cyc_to_ds(nsk_load_last[i]);
		int n;

		/* Below a tenth of a second a phase would read "0.0s", which
		 * is noise: the interesting phases are the slow ones. */
		if (ds == 0)
			continue;

		/* How much of the load actually came off the wire rides with
		 * the download time -- "Download 12s (1234 Kb)" -- since that
		 * is the phase the bytes were spent in. A slow load that
		 * downloaded nothing is a different problem from one that
		 * pulled 3 MB. */
		if (i == NSK_LOAD_NET && nsk_load_rx_last > 0) {
			char kb[24];

			nsk_kb_str(nsk_load_rx_last, kb, sizeof(kb));
			n = snprintf(buf + used, len - used,
				     "%s%s %us (%s Kb)",
				     used > 0 ? ", " : "", load_name[i],
				     (ds + 5u) / 10u, kb);
		} else {
			n = snprintf(buf + used, len - used, "%s%s %u.%us",
				     used > 0 ? ", " : "", load_name[i],
				     ds / 10u, ds % 10u);
		}
		if (n < 0 || (size_t) n >= len - used)
			break;
		used += n;
	}

	/* Close the sentence: the status line reads as prose, not a list. */
	if (used > 0 && buf[used - 1] != '.' && used + 1 < len) {
		buf[used++] = '.';
		buf[used] = '\0';
	}

	return used > 0;
}


/* Indented to show nesting; see the zone comments in the header. */
static const char *const zone_name[NSK_PROF_COUNT] = {
	"schedule (total)",
	"  html parse",
	"    dom event: node inserted",
	"      ins: target+tag",
	"      ins: tag switch",
	"        ins: <img> fetch",
	"        ins: <link>",
	"        ins: <style>",
	"        ins: <script>",
	"        ins: base/meta/title",
	"      ins: trace line",
	"      ins: parent + cache note",
	"      ins: schedule re-box",
	"      ins: js hooks",
	"        ins: js new-element",
	"        ins: js ce filter",
	"        ins: js connected",
	"    dom event: inserted into doc",
	"    dom event: subtree modified",
	"    dom event: attr modified",
	"      style cache invalidate",
	"  debug log write (batched)",
	"  layout/reflow",
	"  [why] object sized",
	"  [why] limiter deferred, ran",
	"  [why] object done (incremental)",
	"  [why] object done (auto-sized)",
	"  [why] all objects arrived",
	"  [why] DOM mutation",
	"  [why] window resize",
	"  [why] child object (SVG)",
	"  [why] held by limiter (n only)",
	"  [why] held: in conversion (n only)",
	"  re-box (DOM mutation)",
	"    css select (per element)",
	"      sel: state init",
	"      sel: share check",
	"      sel: match+cascade",
	"      sel: custom env",
	"      sel: var pending",
	"      sel: prop fixup",
	"      sel: style intern",
	"      sel: node data",
	"      sel: compose",
	"    minmax (intrinsic w)",
	"    inline lines",
	"    table",
	"    flex",
	"      flex items (descendants)",
	"      flex outermost (n only)",
	"      flex stretch relayout",
	"      flex stretch skipped",
	"      flex relayout base",
	"      flex relayout clamp",
	"      flex relayout main",
	"      flex items seen",
	"      flex memo hit",
	"      flex stray repaired (n only)",
	"      flex stray laid out (n only)",
	"    grid",
	"      grid memo hit",
	"    absolute",
	"  content convert (decode)",
	"    png decode",
	"    jpeg decode",
	"    webp decode",
	"    avif decode",
	"    gif frame decode",
	"    css convert (compile)",
	"    css parse",
	"    css rewrite (text)",
	"    css rebuild parse",
	"    [by type] html",
	"    [by type] css",
	"    [by type] image",
	"    [by type] js",
	"    [by type] other",
	"    parse finish (held-back HTML)",
	"    begin conversion (rest)",
	"  javascript",
	"  fetch poll (net/TLS)",
	"    tls handshake",
	"    tls read (recv+decrypt)",
	"      tls read empty (WANT_READ)",
	"    http/2 frames",
	"    gzip inflate",
	"event wait (idle)",
	"redraw (total)",
	"  page raster",
	"    plot text",
	"    plot bitmap",
	"      bitmap scale",
	"    plot fill",
	"    plot line",
	"    plot clip",
	"    plot path (vector)",
	"    borders (incl. plots)",
	"    boxes visited (n only)",
	"    box self (excl. children/text)",
	"    text boxes (incl. plots)",
	"  blit to window (f65)",
	"font width",
	"font split",
	"font position",
	"  glyph lookup"
};

/*
 * Blit accounting kept by libnsfb (src/surface/kolibri.c). Weak, so a libnsfb
 * built without it still links; file scope rather than block scope so the reset
 * below and the dump can share one declaration.
 */
extern unsigned int kolibri_blit_frames __attribute__((weak));
extern unsigned int kolibri_blit_boxes __attribute__((weak));
extern unsigned int kolibri_blit_capped __attribute__((weak));
extern unsigned int kolibri_blit_packed __attribute__((weak));
extern unsigned int kolibri_blit_wide __attribute__((weak));
extern unsigned long long kolibri_blit_pixels __attribute__((weak));
extern unsigned long long kolibri_blit_w_sum __attribute__((weak));
extern unsigned long long kolibri_blit_h_sum __attribute__((weak));

/* Zeroed together with the zone counters: left running, these accumulate from
 * process start while the zones restart at "PROF on", and the two sets stop
 * describing the same window -- which showed up as a box count larger than the
 * blit zone's call count. */
static void nsk_blit_counters_reset(void)
{
	if (&kolibri_blit_boxes == NULL)
		return;

	kolibri_blit_frames = 0;
	kolibri_blit_boxes = 0;
	kolibri_blit_capped = 0;
	kolibri_blit_packed = 0;
	kolibri_blit_wide = 0;
	kolibri_blit_pixels = 0;
	kolibri_blit_w_sum = 0;
	kolibri_blit_h_sum = 0;
}

void nsk_prof_init(void)
{
	memset(nsk_prof_cycles, 0, sizeof(nsk_prof_cycles));
	memset(nsk_prof_calls, 0, sizeof(nsk_prof_calls));
	memset(nsk_alloc_zone, 0, sizeof(nsk_alloc_zone));
	memset(&nsk_alloc, 0, sizeof(nsk_alloc));
	nsk_blit_counters_reset();

	/* The clock is the kernel's ns counter (26.10), present on every
	 * kernel this port runs on; nothing to probe. */
	nsk_prof_have_tsc = 1;

	nsk_clock_probe();
	nsk_speed_base = nsk_speed_sample();
}


/*
 * Out-of-line entry points for the f65 blit, which lives in libnsfb
 * (src/surface/kolibri.c) and cannot see the inline helpers or the zone enum.
 * Declared weak there, so libnsfb still links into anything without a
 * profiler.
 */
uint64_t nsk_prof_blit_begin(void)
{
	return nsk_prof_begin();
}

void nsk_prof_blit_end(uint64_t t0)
{
	nsk_prof_end(NSK_PROF_BLIT, t0);
}


/* Guest-wide "top" for the dump: which SLOTS held the CPU during the
 * kernel's last one-second window (fn 9 +0, same counter as
 * nsk_cpu_share_pct). The zones above can only say what the MAIN thread
 * did; a stuttering pointer beside an idle main thread is either another
 * guest thread (ours -- the sampler -- or a foreign process) or the
 * emulator itself, and this tells the two apart: OS/IDLE at ~100% means
 * the guest is asleep and the host is the one out of breath.
 * 2026-09-02: brave.com, JS off, main thread waiting 52s of 52s, timer
 * ticks at 72% of real time, and the host-side QEMU thread at 70% of a core
 * -- nothing in the dump could say WHO. */
extern unsigned long long kolibri_wait_cyc __attribute__((weak));
extern unsigned kolibri_wait_n10 __attribute__((weak));
extern unsigned kolibri_wait_n23 __attribute__((weak));

static void nsk_guest_top(void)
{
	uint8_t buf[1024];
	unsigned int slots, i, shown = 0;
	uint64_t all = 0, printed = 0;
	char b[128];

	/* Our own rdtsc split since the previous dump: total wall cycles vs
	 * cycles spent inside fn 10/23. What is left is what the main thread
	 * actually ran. Same clock as the kernel's per-slot charge below, so
	 * the two are directly comparable. */
	if (&kolibri_wait_cyc != NULL) {
		static unsigned long long last_tsc, last_wait;
		static unsigned last_n10, last_n23;
		unsigned long long now, dt, dw;

		now = nsk_rdtsc();
		dt = now - last_tsc;
		dw = kolibri_wait_cyc - last_wait;
		if (last_tsc != 0) {
			snprintf(b, sizeof(b),
				 "  main: %luMcyc since last dump, waited %luMcyc "
				 "(%u%%) in fn10=%u fn23=%u, ran %luMcyc\n",
				 (unsigned long) (dt / 1000000u),
				 (unsigned long) (dw / 1000000u),
				 (unsigned) (dt ? (dw * 100ull) / dt : 0),
				 kolibri_wait_n10 - last_n10,
				 kolibri_wait_n23 - last_n23,
				 (unsigned long) ((dt - dw) / 1000000u));
			nsk_log(b);
		}
		last_tsc = now;
		last_wait = kolibri_wait_cyc;
		last_n10 = kolibri_wait_n10;
		last_n23 = kolibri_wait_n23;
	}

	__asm__ __volatile__ ("int $0x40"
			      : "=a"(slots)
			      : "a"(9), "b"(buf), "c"(-1)
			      : "memory");
	if (slots == 0 || slots > 255)
		return;

	/* fn 9 fills 1 KiB through ebx, so the asm MUST clobber memory: without
	 * it the compiler reused the buffer's first contents, and this pass
	 * summed our own slot sixteen times over (2026-09-02: the shown slots
	 * came to 13% of the total). */
	for (i = 1; i <= slots; i++) {
		unsigned int ret;
		uint32_t used;
		uint16_t state;

		__asm__ __volatile__ ("int $0x40"
				      : "=a"(ret)
				      : "a"(9), "b"(buf), "c"(i)
				      : "memory");
		memcpy(&state, buf + 50, sizeof(state));
		if (state == 9)
			continue;
		memcpy(&used, buf, sizeof(used));
		all += used;
	}
	if (all == 0)
		return;

	/* The counter is rdtsc cycles charged per slot over the kernel's last
	 * one-second window (sched.inc update_counters/updatecputimes), so the
	 * raw figure is printed beside the share: the first dump summed to
	 * 61%, and a share with no total is a share of nothing. */
	snprintf(b, sizeof(b), "  top sum=%luMcyc slots=%u\n",
		 (unsigned long) (all / 1000000u), slots);
	nsk_log(b);

	for (i = 1; i <= slots && shown < 12; i++) {
		unsigned int ret, pct;
		uint32_t used, pid;
		uint16_t state;
		char name[12];

		__asm__ __volatile__ ("int $0x40"
				      : "=a"(ret)
				      : "a"(9), "b"(buf), "c"(i)
				      : "memory");
		memcpy(&state, buf + 50, sizeof(state));
		if (state == 9)
			continue;
		memcpy(&used, buf, sizeof(used));
		if (used == 0)
			continue;
		pct = (unsigned int) ((used * 100ull) / all);
		printed += used;
		memcpy(&pid, buf + 30, sizeof(pid));
		memcpy(name, buf + 10, 11);
		name[11] = 0;
		snprintf(b, sizeof(b),
			 "  top slot=%u pid=%u %-11s cpu=%u%% %luMcyc state=%u\n",
			 i, (unsigned) pid, name, pct,
			 (unsigned long) (used / 1000000u), (unsigned) state);
		nsk_log(b);
		shown++;
	}
	/* Shown vs summed: equal now that fn 9 is read correctly; kept so a
	 * regression of that kind names itself. */
	snprintf(b, sizeof(b), "  top printed=%luMcyc of %luMcyc\n",
		 (unsigned long) (printed / 1000000u),
		 (unsigned long) (all / 1000000u));
	nsk_log(b);
}

/* exported interface documented in kolibrios/kolibri_prof.h */
/* Self-armed zone profile; see the declaration in kolibri_prof.h. */
int nsk_prof_auto = 0;
static uint64_t nsk_prof_auto_cyc0[NSK_PROF_COUNT];
static uint32_t nsk_prof_auto_calls0[NSK_PROF_COUNT];
static uint64_t nsk_prof_auto_t0;

void nsk_prof_auto_arm(void)
{
	if (nsk_prof_auto)
		return;
	memcpy(nsk_prof_auto_cyc0, nsk_prof_cycles, sizeof(nsk_prof_auto_cyc0));
	memcpy(nsk_prof_auto_calls0, nsk_prof_calls,
	       sizeof(nsk_prof_auto_calls0));
	nsk_prof_auto_t0 = nsk_prof_now();
	nsk_prof_auto = 1;
}

void nsk_prof_auto_dump(void (*emit)(const char *line))
{
	uint64_t total;
	char b[128];
	int printed = 0, k;

	if (!nsk_prof_auto)
		return;
	nsk_prof_auto = 0;
	total = nsk_prof_now() - nsk_prof_auto_t0;

	snprintf(b, sizeof(b), "ZONEAUTO window=%ums (zones with >= 5ms)\n",
		 (unsigned) (total / 1000000u));
	emit(b);

	/* Top 16 by delta, selection without sorting. */
	for (k = 0; k < 16; k++) {
		uint64_t best = 0;
		int bi = -1, i;

		for (i = 0; i < NSK_PROF_COUNT; i++) {
			uint64_t d = nsk_prof_cycles[i] - nsk_prof_auto_cyc0[i];

			if (d > best) {
				best = d;
				bi = i;
			}
		}
		if (bi < 0 || best < 5000000ull)
			break;
		snprintf(b, sizeof(b), "ZONEAUTO %-18s n=%u ms=%u\n",
			 zone_name[bi] != NULL ? zone_name[bi] : "?",
			 (unsigned) (nsk_prof_calls[bi] -
				     nsk_prof_auto_calls0[bi]),
			 (unsigned) (best / 1000000u));
		emit(b);
		/* consume so the next pick differs */
		nsk_prof_auto_cyc0[bi] = nsk_prof_cycles[bi];
		printed++;
	}
	if (printed == 0)
		emit("ZONEAUTO (no zone reached 5ms)\n");
}

/* exported interface documented in kolibrios/kolibri_prof.h */
void nsk_prof_dump(const char *tag)
{
	uint64_t grand = 0;
	char b[256];
	int i;

	/* The JS tables ride along with the zone dump, which is what makes
	 * the POST-LOAD window measurable at all: they are otherwise reset
	 * and printed per page load, and a page like bbc.com does most of
	 * its JS after the load is over (six 10-14s React waves with no
	 * `Done` line to hang a dump on). "F12, wait, F12" now profiles any
	 * window; "discard" arms it by resetting the same tables. */
	if (tag != NULL && strcmp(tag, "discard") == 0) {
		nsk_sched_top_reset();
		nsk_jstimer_reset();
		nsk_jsevent_reset();
		nsk_jsprof_reset();
	} else {
		nsk_sched_top_dump();
		nsk_sched_queue_dump();
		nsk_jstimer_dump();
		nsk_jsevent_dump();
		nsk_jsprof_dump();
	}

	for (i = 0; i < NSK_PROF_COUNT; i++) {
		if (i == NSK_PROF_SCHEDULE || i == NSK_PROF_REDRAW ||
		    i == NSK_PROF_FONT_WIDTH || i == NSK_PROF_FONT_SPLIT ||
		    i == NSK_PROF_FONT_POS)
			grand += nsk_prof_cycles[i];
	}
	if (grand == 0)
		grand = 1;

	/* Health of the measurement itself, before any of the numbers it
	 * produced -- see the block comment above nsk_clock_res_ns. Both
	 * caveats are spelled out in words so they survive a grep and cannot
	 * be read past. */
	{
		uint32_t worst = nsk_speed_worst ? nsk_speed_worst
						 : nsk_speed_sample();
		unsigned int pct = (nsk_speed_base != 0 && worst != 0)
			? (unsigned int) ((nsk_speed_base * 100ull) / worst)
			: 0;

		/* Sub-microsecond under -icount, tens of microseconds without
		 * it, so print whichever unit keeps a digit. */
		if (nsk_clock_res_ns >= 1000u)
			snprintf(b, sizeof(b),
				 "PROF [%s] clock=ns(26.10) res=%uus\n",
				 tag != NULL ? tag : "?",
				 (unsigned) (nsk_clock_res_ns / 1000u));
		else
			snprintf(b, sizeof(b),
				 "PROF [%s] clock=ns(26.10) res=%uns\n",
				 tag != NULL ? tag : "?",
				 (unsigned) nsk_clock_res_ns);
		nsk_log(b);

		if (nsk_clock_coarse) {
			nsk_log("  WARNING no HPET: clock steps 10ms, "
				"zones shorter than that read zero\n");
		}

		{
			unsigned tick_pct = 100;
			unsigned long slew_ms = 0;

			nsk_clock_drift(&tick_pct, &slew_ms);
			if (tick_pct < 98 || slew_ms > 1000) {
				snprintf(b, sizeof(b),
					 "  clock: timer ticks are %u%% of "
					 "real time, slewed +%lums so far\n",
					 tick_pct, slew_ms);
				nsk_log(b);
			}
		}

		nsk_guest_top();

		if (worst != 0) {
			uint32_t avg = nsk_speed_n
				? (uint32_t) (nsk_speed_sum / nsk_speed_n)
				: worst;

			/* Ratio is off the AVERAGE, which is the number that
			 * describes the load; worst is kept beside it because
			 * one long stall is invisible in a mean. */
			pct = (nsk_speed_base != 0 && avg != 0)
				? (unsigned int) ((nsk_speed_base * 100ull) / avg)
				: 0;

			snprintf(b, sizeof(b),
				 "  work=%uus avg (worst %uus, n=%u) vs %uus "
				 "idle = %u%% | cpu=%u%% of guest (last 1s)\n",
				 (unsigned) (avg / 1000u),
				 (unsigned) (worst / 1000u),
				 (unsigned) nsk_speed_n,
				 (unsigned) (nsk_speed_base / 1000u), pct,
				 nsk_cpu_share_pct());
			nsk_log(b);
		}
	}

	/* The blit zone's call count is boxes, not frames: a frame pushes one
	 * box per repainted widget (libnsfb src/surface/kolibri.c), so it
	 * naturally runs several times ahead of the page-raster count. These
	 * separate the two, and report the pixel total -- f65 is priced per
	 * pixel, so that is the number the 38% actually tracks. Weak, so a
	 * libnsfb without the counters still links. */
	{
		if (&kolibri_blit_boxes != NULL) {
			unsigned int fr = kolibri_blit_frames;
			unsigned int pk = kolibri_blit_packed;
			unsigned int wd = kolibri_blit_wide;
			unsigned int n = pk + wd;
			unsigned long long px = kolibri_blit_pixels;

			snprintf(b, sizeof(b),
				 "  blit frames=%u boxes=%u capped=%u "
				 "packed=%u wide=%u\n",
				 fr, kolibri_blit_boxes, kolibri_blit_capped,
				 pk, wd);
			nsk_log(b);

			/* px is what f65 actually received, so a promoted box
			 * counts its full window width here, not the area the
			 * widget asked for. avg w x h says whether the blits are
			 * narrow-and-tall, which is what makes the packing path
			 * expensive per pixel. */
			snprintf(b, sizeof(b),
				 "  blit px=%luK %lupx/frame avg=%lux%lu\n",
				 (unsigned long)(px / 1024u),
				 (unsigned long)(fr ? px / fr : 0),
				 (unsigned long)(n ? kolibri_blit_w_sum / n : 0),
				 (unsigned long)(n ? kolibri_blit_h_sum / n : 0));
			nsk_log(b);
		}
	}

	/* Decode cycles alone cannot tell a slow decoder from a cache that
	 * keeps throwing bitmaps away and decoding them again. */
	{
		extern void nsk_image_cache_counters(int *hit, int *miss,
				int *extra, unsigned int *bytes);
		int hit = 0, miss = 0, extra = 0;
		unsigned int bytes = 0;

		nsk_image_cache_counters(&hit, &miss, &extra, &bytes);
		snprintf(b, sizeof(b),
			 "  imagecache hit=%d miss=%d re-decoded=%d live=%uK\n",
			 hit, miss, extra, bytes / 1024u);
		nsk_log(b);
	}

	/* `plot path` is SVG shape drawing and nothing else (one caller:
	 * svg_plot_shapes), so every one of those milliseconds is a diagram
	 * being rasterised, and `fill` says how many rasterisations produced
	 * them. The two discard counters are there to answer the question
	 * that cost a session: whether the misses come from re-parsing a
	 * shared content at a new size, or from its single raster slot
	 * holding the wrong one. On brave.com, measured 2026-08-08, both are
	 * zero and six fills account for the lot -- it is two large
	 * illustrations rasterised once each, not a cache going backwards. */
	{
		extern unsigned int nsk_svg_stat_fill;
		extern unsigned int nsk_svg_stat_discard_reparse;
		extern unsigned int nsk_svg_stat_discard_size;
		extern unsigned int nsk_svg_stat_direct;

		snprintf(b, sizeof(b),
			 "  svgraster fill=%u discard(reparse)=%u "
			 "discard(size)=%u uncached=%u\n",
			 nsk_svg_stat_fill, nsk_svg_stat_discard_reparse,
			 nsk_svg_stat_discard_size, nsk_svg_stat_direct);
		nsk_log(b);

		nsk_svg_stat_fill = 0;
		nsk_svg_stat_discard_reparse = 0;
		nsk_svg_stat_discard_size = 0;
		nsk_svg_stat_direct = 0;
	}

	/* Style sharing: hits, misses, and why each candidate was turned away.
	 * The `sel: match+cascade` n above says how many selections paid the
	 * cascade; this says what stopped the sibling's style being reused. */
	{
		extern unsigned int css_share_stat[];
		extern char css_share_taint_name[][24];
		extern unsigned int css_share_taint_used;
		static const char *const names[] = {
			"shared", "selected", "node-id", "inline-style",
			"cand-nodata", "cand-nostyle", "scope", "hints-flag",
			"pseudo", "attr-opaque", "attr-absent", "attr-probe",
			"taint", "cand-id", "class-n", "class-mismatch",
			"hints-hash",
			"taint:pseudo", "taint:sibling", "taint:inline" };
		size_t k, at = 0;
		unsigned int total = 0;

		for (k = 0; k < sizeof(names) / sizeof(names[0]); k++)
			total += css_share_stat[k];
		if (total != 0) {
			at = (size_t) snprintf(b, sizeof(b), "  share");
			for (k = 0; k < sizeof(names) / sizeof(names[0]) &&
				    at < sizeof(b) - 24; k++) {
				if (css_share_stat[k] == 0)
					continue;
				at += (size_t) snprintf(b + at, sizeof(b) - at,
						" %s=%u", names[k],
						css_share_stat[k]);
			}
			snprintf(b + at, sizeof(b) - at, "\n");
			nsk_log(b);
		}
		for (k = 0; k < sizeof(names) / sizeof(names[0]); k++)
			css_share_stat[k] = 0;

		/* The names behind taint:pseudo, so the offending rule can be
		 * grepped for instead of guessed at. */
		if (css_share_taint_used != 0) {
			at = (size_t) snprintf(b, sizeof(b), "  share taint by");
			for (k = 0; k < css_share_taint_used &&
				    at < sizeof(b) - 32; k++) {
				at += (size_t) snprintf(b + at, sizeof(b) - at,
						" :%s", css_share_taint_name[k]);
			}
			snprintf(b + at, sizeof(b) - at, "\n");
			nsk_log(b);
			css_share_taint_used = 0;
		}
	}

	/* Why those selections happened at all, and what each one cost.
	 *
	 * Both censuses were dumped (and reset) only on the Done path, so
	 * they described the LOAD and nothing else -- while the expensive
	 * re-boxes are the ones a scroll or a click buys afterwards. On
	 * reddit.com the load reached Done having selected 6288 elements and
	 * the interaction that followed selected another ~30000, in re-boxes
	 * costing 3-21 s each; one of them re-selected 6068 elements with
	 * `inval=0/0`, i.e. with nothing invalidated at all. Whether that is
	 * `none` (no entry was ever made), `gen` (the cache was retired),
	 * `parent`/`root` (the entry is there but its inherited style is a
	 * different object) picks the fix, and the Done-path line cannot say.
	 *
	 * Dumped here after the same reset, so this pair covers exactly the
	 * window since the last dump: F12 twice around an interaction reads
	 * that interaction and nothing else. */
	{
		extern void nsk_selcb_dump(void);
		extern void nsk_selcb_reset(void);
		extern void nsk_selmiss_dump(void);

		nsk_selcb_dump();
		nsk_selcb_reset();
		nsk_selmiss_dump();
	}

	/* The occlusion test's own cost. `visits` is a rectangle comparison
	 * each: it is quadratic in how many boxes a knockout session holds, so
	 * a page of many small fills can make it dwarf the plotting it exists
	 * to save. Read visits against the fill count above. */
	{
		extern unsigned int nsk_knockout_visits;
		extern unsigned int nsk_knockout_flushes;

		if (nsk_knockout_visits != 0 || nsk_knockout_flushes != 0) {
			snprintf(b, sizeof(b),
				 "  knockout visits=%u early flushes=%u\n",
				 nsk_knockout_visits, nsk_knockout_flushes);
			nsk_log(b);
		}
		nsk_knockout_visits = 0;
		nsk_knockout_flushes = 0;
	}

	/* What every attribute write cost. A script toggling a class on table
	 * cells every tick is fast or slow entirely according to whether these
	 * land on `paint` (one box repainted) or `rebox` (one rebuilt), and a
	 * budgeted log line could never say -- a table build spends the budget
	 * before the first tick. */
	{
		extern void nsk_attr_stats_get(unsigned int out[8]);
		extern void nsk_attr_stats_reset(void);
		unsigned int a[8];

		nsk_attr_stats_get(a);
		if (a[0] + a[1] + a[2] + a[3] + a[4] + a[7] != 0) {
			snprintf(b, sizeof(b),
				 "  attr writes fresh=%u wide=%u noop=%u "
				 "paint=%u rebox=%u (nobox=%u layout=%u) "
				 "class-inert=%u\n",
				 a[0], a[1], a[2], a[3], a[4], a[5], a[6],
				 a[7]);
			nsk_log(b);
		}
		nsk_attr_stats_reset();
	}

	/* Text-only mutations applied without a re-box: `ok` patched a box in
	 * place, `same` found the box already showing the text (the second
	 * note of one change), `width` refused because the new text measures
	 * differently -- those take the full path. */
	{
		extern unsigned int nsk_textpatch_ok, nsk_textpatch_same,
			nsk_textpatch_width;

		if (nsk_textpatch_ok + nsk_textpatch_same +
		    nsk_textpatch_width != 0) {
			snprintf(b, sizeof(b),
				 "  textpatch ok=%u same=%u width-differs=%u\n",
				 nsk_textpatch_ok, nsk_textpatch_same,
				 nsk_textpatch_width);
			nsk_log(b);
		}
		nsk_textpatch_ok = nsk_textpatch_same = nsk_textpatch_width = 0;
	}

	/* Wall clock, which the cycle counters cannot show: a page load is
	 * mostly waiting on the network, and these say what it waits FOR.
	 * Summed over fetches that overlap, so they exceed the elapsed time --
	 * read them against each other, not against the clock. */
	{
		extern void nsk_fetch_timing_counters(unsigned int *n,
				unsigned int *pooled, unsigned long *connect,
				unsigned long *tls, unsigned long *wait,
				unsigned long *body);
		extern void nsk_fetch_timing_reset(void);
		unsigned int n = 0, pooled = 0;
		unsigned long conn = 0, tls = 0, wait = 0, body = 0;

		nsk_fetch_timing_counters(&n, &pooled, &conn, &tls, &wait,
					  &body);
		if (n != 0) {
			snprintf(b, sizeof(b),
				 "  fetches=%u pooled=%u | dns+tcp=%lums "
				 "tls=%lums server-wait=%lums body=%lums\n",
				 n, pooled, conn * 10u, tls * 10u,
				 wait * 10u, body * 10u);
			nsk_log(b);
		}
		nsk_fetch_timing_reset();
	}

	/* Kernel entries for recv, and how many found nothing. The read loop
	 * in https_step breaks on WANT_READ, so one empty recv per live
	 * connection per poll is the floor; anything far above that is the
	 * poll running ahead of the data. */
	{
		extern void nsk_tls_recv_reset(void);	/* counters: see above */
		unsigned int calls = 0, empty = 0;
		unsigned long long bytes = 0;

		nsk_tls_recv_counters(&calls, &empty, &bytes);
		if (calls != 0) {
			snprintf(b, sizeof(b),
				 "  tls recv syscalls=%u empty=%u (%u%%) "
				 "bytes=%luK %lu/productive-call\n",
				 calls, empty,
				 (unsigned int)((empty * 100ull) / calls),
				 (unsigned long)(bytes / 1024ull),
				 (unsigned long)((calls > empty)
					? bytes / (calls - empty) : 0));
			nsk_log(b);
		}
		nsk_tls_recv_reset();
	}

	/* Which URLs those bytes were, and what was pulled more than once. */
	{
		extern void nsk_fetch_traffic_dump(void);
		extern void nsk_fetch_traffic_reset(void);

		nsk_fetch_traffic_dump();
		nsk_fetch_traffic_reset();
	}

	for (i = 0; i < NSK_PROF_COUNT; i++) {
		uint64_t c = nsk_prof_cycles[i];
		unsigned ms = (unsigned) (c / 1000000u);
		unsigned pct;

		if (nsk_prof_calls[i] == 0)
			continue;

		/* Percentages are of the non-idle total, so the event-wait zone
		 * is reported but does not dilute the rest. */
		pct = (i == NSK_PROF_EVENT) ? 0 :
				(unsigned) ((c * 100u) / grand);

		snprintf(b, sizeof(b),
			 "  %-30s %6u.%01u ms %3u%%  n=%u\n",
			 zone_name[i], ms,
			 (unsigned) (c / 100000u % 10u), pct,
			 (unsigned) nsk_prof_calls[i]);
		nsk_log(b);

		/* Allocations charged to this zone, for the zones that ask.
		 * per-call is the number that matters: ColibriOS pays a page
		 * per block, so ten small mallocs per element are ten page
		 * operations per element. */
		if (nsk_alloc_zone[i].calls != 0) {
			uint32_t n = nsk_prof_calls[i] ? nsk_prof_calls[i] : 1;

			snprintf(b, sizeof(b),
				 "  %-30s alloc=%lu free=%lu %lu/call "
				 "%luK asked %luK paged\n",
				 "", (unsigned long) nsk_alloc_zone[i].calls,
				 (unsigned long) nsk_alloc_zone[i].frees,
				 (unsigned long) (nsk_alloc_zone[i].calls / n),
				 (unsigned long) (nsk_alloc_zone[i].bytes / 1024u),
				 (unsigned long) (nsk_alloc_zone[i].pages * 4u));
			nsk_log(b);
		}
	}

	/* Whole-run total, so a zone's share of the allocator is visible as
	 * well as its absolute count. */
	if (nsk_alloc.calls != 0) {
		snprintf(b, sizeof(b),
			 "  alloc total=%lu free=%lu %luK asked %luK paged\n",
			 (unsigned long) nsk_alloc.calls,
			 (unsigned long) nsk_alloc.frees,
			 (unsigned long) (nsk_alloc.bytes / 1024u),
			 (unsigned long) (nsk_alloc.pages * 4u));
		nsk_log(b);
	}

	memset(nsk_prof_cycles, 0, sizeof(nsk_prof_cycles));
	memset(nsk_prof_calls, 0, sizeof(nsk_prof_calls));
	memset(nsk_alloc_zone, 0, sizeof(nsk_alloc_zone));
	memset(&nsk_alloc, 0, sizeof(nsk_alloc));
	nsk_blit_counters_reset();

	/* The dump is read by copying the image out from under a live QEMU;
	 * make sure it is actually on disk rather than in the log buffer. */
	nsk_log_flush();
}

/* ------------------------------------------------------------------ *
 * libcss css_select_style() phase hooks (see kolibri_prof.h).
 * ------------------------------------------------------------------ */

uint64_t nsk_css_prof_now(void)
{
	return (nsk_prof_enabled | nsk_prof_auto) ? nsk_prof_now() : 0;
}

/* The same clock, NOT gated on the profiler, as an out-of-line symbol for
 * core code that wants to time one specific thing whether or not F12 has been
 * pressed -- nsk_prof_now() itself is a static inline in the header and so
 * cannot be linked against from outside the frontend. */
uint64_t nsk_clock_now(void)
{
	return nsk_prof_now();
}

void nsk_css_prof_note(int phase, uint64_t t0)
{
	/* Order-coupled to enum css_select_prof_phase in libcss select.h. */
	static const enum nsk_prof_zone map[] = {
		NSK_PROF_SEL_INIT,
		NSK_PROF_SEL_SHARE,
		NSK_PROF_SEL_MATCH,
		NSK_PROF_SEL_CUSTOM,
		NSK_PROF_SEL_PENDING,
		NSK_PROF_SEL_FIXUP,
		NSK_PROF_SEL_INTERN,
		NSK_PROF_SEL_FINISH,
	};

	if (phase >= 0 && (size_t) phase < sizeof(map) / sizeof(map[0]))
		nsk_prof_end(map[phase], t0);
}
