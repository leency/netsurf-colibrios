#ifndef NETSURF_KOLIBRIOS_THREAD_H
#define NETSURF_KOLIBRIOS_THREAD_H

/* Set up libc for a thread started with _ksys_create_thread(): its thread id
 * (fs:8, what the malloc lock tells owners apart by) and its own struct
 * _reent (fs:16). First thing in the thread. See kolibri_thread.c. */
void nsk_thread_init(void *stack_low, void *stack_high);

/* Give the struct _reent back. Last thing before the thread exits. */
void nsk_thread_fini(void);

#endif
