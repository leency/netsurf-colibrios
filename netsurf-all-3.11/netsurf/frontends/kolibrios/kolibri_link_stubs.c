#include <errno.h>
#include <string.h>

/*
 * Link stubs for the ColibriOS NetSurf port.
 *
 * The port links the final executable with raw kos32-ld + app.lds (not the
 * gcc driver), so the couple of startup symbols normally supplied by
 * crt1/crtbegin are missing. Provide harmless definitions here.
 */

/* Empty process environment. newlib's getenv_r()/getenv() walk `environ`
   until they hit a NULL entry; an empty vector means "no variables set". */
static char *nsk_empty_environ[1] = { 0 };
char **environ = nsk_empty_environ;

/* Zero-length .eh_frame terminator. libgcc's __main() calls
   __register_frame_info(__EH_FRAME_BEGIN__, ...); NetSurf is built without
   C++ exceptions, so an all-zero (empty) frame list is all that is needed. */
char __EH_FRAME_BEGIN__[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };

/* dllimport thunk for newlib's ctype table, so the binary needs no libc.dll.
 *
 * ctype.h declares `extern __IMPORT char *__ctype_ptr__`, and __IMPORT is
 * dllimport unless STATIC_LIBC is defined (see newlib.h). Code compiled
 * without that define -- here, the prebuilt libparserutils, whose
 * charset/aliases.c calls tolower() -- therefore reads the table indirectly,
 * through a pointer-to-the-variable named __imp____ctype_ptr__. Only the
 * import library libc.dll.a defines that symbol, and linking it turned the
 * whole executable into a consumer of /sys/lib/libc.obj: it also pulled
 * printf, puts, putchar, pow, modf, atof and __srget_r out of libc.dll even
 * though libapp.a defines all of them statically.
 *
 * Defining the thunk ourselves points those indirect reads straight at the
 * static table, so no import library is needed. This also keeps working if a
 * component lib is ever rebuilt without STATIC_LIBC. (C name _imp__... maps
 * to the COFF symbol __imp__..., since the compiler prepends an underscore.)
 */
extern char *__ctype_ptr__;
char **_imp____ctype_ptr__ = &__ctype_ptr__;

/* POSIX strerror_r, which this newlib declares but libapp.a does not define.
 *
 * <string.h> renames strerror_r to __xpg_strerror_r whenever the POSIX
 * (int-returning) variant is asked for, and ffmpeg's libavutil/error.c asks
 * for it -- so the browser's link failed on a symbol no source file here
 * mentions. newlib's own strerror() is the GNU flavour, returning a pointer
 * to a static string, which is everything the POSIX one needs.
 */
int __xpg_strerror_r(int errnum, char *buf, size_t buflen);

int __xpg_strerror_r(int errnum, char *buf, size_t buflen)
{
	const char *msg = strerror(errnum);
	size_t len;

	if (buf == NULL || buflen == 0) {
		return ERANGE;
	}

	len = strlen(msg);
	if (len >= buflen) {
		len = buflen - 1;
		memcpy(buf, msg, len);
		buf[len] = 0;
		return ERANGE;
	}

	memcpy(buf, msg, len + 1);

	return 0;
}
