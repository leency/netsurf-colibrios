/* The one libc function dav1d expects that ColibriOS does not have.
 *
 * sysconf() is reached only from dav1d_num_logical_processors() (src/cpu.c),
 * and only when Dav1dSettings.n_threads is left at 0 to mean "decide for me".
 * Nothing here does: avif.c pins maxThreads to 1, because the pthreads under
 * this build are the no-op shim build-dav1d.sh writes. The call is still
 * referenced, so it still has to link -- and answering 1 is both true and the
 * answer that keeps dav1d single-threaded if a future caller does ask.
 *
 * newlib declares it in <unistd.h> and defines _SC_NPROCESSORS_ONLN, which is
 * how dav1d's #ifdef finds it; the symbol simply is not in the C library.
 *
 * Note what is NOT here: an aligned allocator. dav1d takes its memalign()
 * branch (build-dav1d.sh leaves HAVE_POSIX_MEMALIGN unset, since newlib
 * declares posix_memalign without providing it) and ColibriOS' libapp.a does
 * carry a real dlmalloc memalign(), so the alignment dav1d asks for is
 * genuinely delivered and free() takes the result back. That memalign() runs
 * inside the allocator, below the link-time --wrap in
 * frontends/kolibrios/kolibri_alloc.c, so its blocks carry no heap-guard
 * header -- which is the case __wrap_free() already handles by passing an
 * unrecognised pointer straight through.
 */

#include <unistd.h>
#include <errno.h>

long sysconf(int name)
{
	switch (name) {
	case _SC_NPROCESSORS_ONLN:
		return 1;
	default:
		errno = EINVAL;
		return -1;
	}
}
