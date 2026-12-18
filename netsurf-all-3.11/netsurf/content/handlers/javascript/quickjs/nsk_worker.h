/*
 * Dedicated workers on a thread of their own -- see nsk_worker.c.
 */

#ifndef NETSURF_JAVASCRIPT_NSK_WORKER_H
#define NETSURF_JAVASCRIPT_NSK_WORKER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/**
 * Start a worker thread.
 *
 * \param owner  the page's jsthread; every message the worker sends goes
 *               to it, and nsk_worker_orphan() with it stops the worker
 * \param init   the worker's init record, already serialised with
 *               JS_WriteObject() (copied)
 * \param src    the whole script to evaluate, imports inlined (copied)
 * \return the worker's id, or 0 when no thread could be had -- the caller
 *         then runs the worker the old way, on the page's own thread
 */
int nsk_worker_spawn(void *owner, const uint8_t *init, size_t init_len,
		     const char *src, size_t src_len,
		     const char *url);

/**
 * Queue a message for a worker. Takes a copy of \a buf, which is a
 * JS_WriteObject() serialisation. \a tag is non-zero only on the answer to
 * a request the worker is blocked on (see __nswRequestSync).
 */
bool nsk_worker_post(int id, const uint8_t *buf, size_t len, uint32_t tag);

/** Stop a worker. Nothing it sends afterwards is delivered. */
void nsk_worker_terminate(int id);

/**
 * Deliver what the workers have sent, now. The main-thread poll does this
 * on its own timer; the scheduler's stall path calls it directly so that
 * answers which arrived during a long hold are delivered before the timers
 * that came due in it.
 */
void nsk_worker_poll_now(void);

/** Stop every worker a page started; called as the page closes. */
void nsk_worker_orphan(void *owner);

/**
 * Deliver one message from a worker thread to the page that owns it.
 * Implemented in qjs_window.c, called from the main-thread poll.
 */
void js_worker_deliver(void *owner, int id, const uint8_t *buf, size_t len,
		       uint32_t tag);

#endif
