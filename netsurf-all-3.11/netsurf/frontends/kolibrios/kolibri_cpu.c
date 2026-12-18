/*
 * Runtime CPU feature detection.
 *
 * ColibriOS runs on everything from a Pentium up, so nothing here may be
 * assumed at build time: the binary has to keep working on a CPU without SSE.
 * Hot leaf functions therefore come in two flavours -- a generic one and one
 * compiled with __attribute__((target("sse2"))) -- and pick between them once,
 * on the flag this module publishes.
 *
 * Using XMM from userspace is only safe because the kernel preserves it across
 * task switches: with XSAVE it does xsave/xrstor on every switch
 * (core/sched.inc), and without it falls back to lazy CR0.TS switching with an
 * #NM handler doing fxsave/fxrstor (core/fpu.inc). CR4.OSFXSR and
 * CR4.OSXMMEXPT are set by the kernel's init_sse.
 *
 * SSE2 is the bar, not SSE: the pixel work wants the integer instructions
 * (movdqu/pmullw/packuswb), which SSE1 does not have. A CPU with SSE1 only
 * (Pentium III, Athlon XP) takes the generic path.
 */

#include <stdint.h>

#include "kolibrios/kolibri_cpu.h"

int nsk_cpu_has_sse2 = 0;
unsigned int nsk_cpu_hz = 0;

/* Kernel function 18.5: core clock rate, in Hz. There is no CPUID leaf that
 * gives a usable frequency on the old hardware ColibriOS targets, so the
 * kernel's own measurement is the only source. */
static unsigned int kos_cpu_clock_hz(void)
{
	unsigned int hz;

	__asm__ __volatile__ ("int $0x40"
			      : "=a"(hz)
			      : "a"(18), "b"(5));

	return hz;
}

/* CPUID leaf 1, EDX bit 26 */
#define CPUID1_EDX_SSE2  (1u << 26)

/* EFLAGS.ID (bit 21) is writable exactly when CPUID exists. A 486 without it
 * would fault on the instruction, so the check has to come first. */
static int cpu_has_cpuid(void)
{
	uint32_t before, after;

	__asm__ __volatile__ (
		"pushfl\n\t"
		"pushfl\n\t"
		"popl %0\n\t"
		"movl %0, %1\n\t"
		"xorl $0x200000, %0\n\t"
		"pushl %0\n\t"
		"popfl\n\t"
		"pushfl\n\t"
		"popl %0\n\t"
		"popfl"
		: "=&r"(after), "=&r"(before)
		:
		: "cc");

	return ((after ^ before) & 0x200000u) != 0;
}

void nsk_cpu_detect(void)
{
	uint32_t eax, ebx, ecx, edx;

	nsk_cpu_has_sse2 = 0;
	nsk_cpu_hz = kos_cpu_clock_hz();

	if (!cpu_has_cpuid())
		return;

	/* Does leaf 1 exist at all? */
	__asm__ __volatile__ ("cpuid"
			      : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx)
			      : "a"(0));
	if (eax < 1)
		return;

	__asm__ __volatile__ ("cpuid"
			      : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx)
			      : "a"(1));

	/* The CPUID bit says the silicon has SSE2; it does not say the OS
	 * enabled it. On ColibriOS the kernel always does (init_fpu runs
	 * init_sse whenever CAPS_SSE is set), and there is no portable way to
	 * read CR4 from ring 3, so the bit is taken at face value. */
	if (edx & CPUID1_EDX_SSE2)
		nsk_cpu_has_sse2 = 1;
}
