/*
 * ColibriOS port: libc symbols that the current newlib declares but does NOT
 * actually provide in libc.dll.a, plus iconv name forwarding.
 *
 *  - realpath: newlib ships the header but no implementation. ColibriOS paths
 *    have no symlinks/./..-resolution to speak of, so a passthrough is fine.
 *  - iconv_open/iconv/iconv_close: the toolchain libiconv.a exports the GNU
 *    "libiconv_*" names, but netsurf core AND our libparserutils.a were compiled
 *    against a plain <iconv.h> and reference "iconv_*". Forward the plain names
 *    onto the prefixed ones.
 */

#include <stdlib.h>
#include <string.h>
#include <iconv.h>   /* newlib: iconv_t + plain iconv_* prototypes */

char *realpath(const char *path, char *resolved_path)
{
	if (path == NULL)
		return NULL;
	if (resolved_path == NULL)
		return strdup(path);      /* POSIX.1-2008 NULL form */
	strcpy(resolved_path, path);
	return resolved_path;
}

/* GNU libiconv entry points actually present in libiconv.a. */
extern iconv_t libiconv_open(const char *tocode, const char *fromcode);
extern size_t  libiconv(iconv_t cd, char **inbuf, size_t *inbytesleft,
			char **outbuf, size_t *outbytesleft);
extern int     libiconv_close(iconv_t cd);

iconv_t iconv_open(const char *tocode, const char *fromcode)
{
	return libiconv_open(tocode, fromcode);
}

size_t iconv(iconv_t cd, char **inbuf, size_t *inbytesleft,
	     char **outbuf, size_t *outbytesleft)
{
	return libiconv(cd, inbuf, inbytesleft, outbuf, outbytesleft);
}

int iconv_close(iconv_t cd)
{
	return libiconv_close(cd);
}
