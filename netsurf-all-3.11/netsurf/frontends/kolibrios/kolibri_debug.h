#ifndef KOLIBRI_DEBUG_H
#define KOLIBRI_DEBUG_H

#include <stddef.h>
#include <stdint.h>

/* Write a printf() like function (variable argument list) for 
   writing to debug board */

void debug_board_write_byte(const char ch);
void debug_board_write_str(const char* str);        /* gated by debug_board_enabled */
void debug_board_force_str(const char* str);        /* always writes (rare events) */

/* Persistent on-disk log (buffered; flush policy in kolibri_debug.c). */
void nsk_log_open(const char *path);
void nsk_log(const char *str);
void nsk_log_hot(const char *str);       /* gated by nsk_log_hot_enabled */
void nsk_log_flush(void);                /* flush now, if anything is buffered */
void nsk_log_maybe_flush(void);          /* rate-limited; event loop calls it */
void nsk_log_set_enabled(int on);        /* master switch; opens the file lazily */
extern int nsk_log_hot_enabled;
extern int nsk_log_enabled;              /* master switch for all log output */
extern int nsk_log_unbuffered;           /* 1 = old flush-per-line behaviour */

/* Non-fatal image-address stack scan under a tag (assert-style ASSTK dump);
 * board=1 mirrors it to the debug board. */
void nsk_log_stack(const char *tag, int board);

/* Memory as the kernel sees it: fn 9 (+26) is the address space this process
 * has RESERVED -- lazily committed, so it runs ahead of the pages actually
 * taken -- and fn 18.16 is the free physical RAM left for everyone;
 * fn 18.17 is all of it. */
unsigned int nsk_used_ram_kb(void);
unsigned int nsk_free_ram_kb(void);
unsigned int nsk_total_ram_kb(void);

/* Point libdom's ref/unref sanity hook at the logger above. */
void nsk_install_refcnt_tripwire(void);

/* Take CPU exceptions (sysfn 68.24) long enough to log the faulting
 * EIP, a stack scan and whatever the log still had buffered, then let
 * the kernel terminate us the way it always did. Per thread: call it
 * from the one whose crashes matter, which is the main thread. */
void nsk_install_crash_handler(void);

/* Live stack bounds. NOT the linker script's ___stacktop -- __crt_start takes
 * the real stack from the kernel heap and records it in fs:[8]/fs:[0xc]. See
 * the comment block in kolibri_debug.c. */
uintptr_t nsk_stack_base(void);
uintptr_t nsk_stack_top(void);

void nsk_exc_trampoline(void);
extern unsigned long long nsk_log_ns;
void nsk_stack_low_note(uintptr_t room);

#endif /* KOLIBRI_DEBUG_H */
