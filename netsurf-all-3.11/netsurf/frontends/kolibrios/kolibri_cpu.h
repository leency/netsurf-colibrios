#ifndef KOLIBRI_CPU_H
#define KOLIBRI_CPU_H

/* Set once by nsk_cpu_detect(), read by the hot paths to choose between a
 * generic implementation and an SSE2 one. See kolibri_cpu.c for why this is
 * a runtime decision and not a build flag. */
extern int nsk_cpu_has_sse2;

/* Core clock in Hz as reported by the kernel, or 0 if it could not be
 * determined. Used to decide whether an optional quality/cost trade-off is
 * worth paying for; treat 0 as "assume a fast machine", since refusing to do
 * the work on an unknown CPU would penalise every machine the syscall does
 * not answer for. */
extern unsigned int nsk_cpu_hz;

void nsk_cpu_detect(void);

#endif /* KOLIBRI_CPU_H */
