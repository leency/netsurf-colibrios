/* Host-side stand-ins for ColibriOS frontend symbols that duk_compat.c (and
 * the vendored quickjs) reference. The harnesses build those files against
 * quickjs alone, so everything the frontend would provide has to be faked
 * here -- one shared file, added to each harness's compile line, so the next
 * frontend symbol that grows into duk_compat.c breaks the build with a clear
 * undefined reference instead of silently leaving a stale .exe "passing".
 *
 * nsk_log goes to stderr rather than nowhere: a harness failure is exactly
 * when those lines are worth seeing.
 *
 * nsk_wasm_install is a no-op: the wasm3 binding lives in js_wasm.c, which
 * the harnesses do not build, and no harness exercises WebAssembly. Pages
 * under test just see no WebAssembly global, same as a build without wasm3.
 */

#include <stdint.h>
#include <stdio.h>

#include "quickjs.h"

void nsk_log(const char *s)
{
	fputs(s, stderr);
}

void nsk_wasm_install(JSContext *ctx)
{
	(void) ctx;
}

/* duk_compat's interrupt hook drains the network between JS slices on the
 * device; host harnesses have no fetch machinery to drain. */
void nsk_net_drain_maybe(void)
{
}

/* The LONGNET/LONGRUN excursions out of the interrupt hook pump the network
 * and repaint on the device; a harness has neither, so they are never due. */
int nsk_longnet_due(uint64_t now_ns)
{
	(void) now_ns;
	return 0;
}

int nsk_longrun_due(uint64_t now_ns)
{
	(void) now_ns;
	return 0;
}

void nsk_longnet_act(uint64_t now_ns)
{
	(void) now_ns;
}

void nsk_longrun_act(uint64_t now_ns)
{
	(void) now_ns;
}

/* dukky.c owns the script watchdog; with no browser behind the harness
 * there is no deadline to hold or release. */
void dukky_timeout_hold(void *udata, uint64_t hold[2])
{
	(void) udata;
	hold[0] = hold[1] = 0;
}

void dukky_timeout_release(void *udata, const uint64_t hold[2])
{
	(void) udata; (void) hold;
}

/* dom_event.c's DOM-mutation counter; nothing reads it off-device. */
unsigned int nsk_dom_mut_seq;

void nsk_log_stack(const char *tag, int depth)
{
	(void) depth;
	fprintf(stderr, "[stack %s]\n", tag ? tag : "");
}

void nsk_log_flush(void)
{
	fflush(stderr);
}
