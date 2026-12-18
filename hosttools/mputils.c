/* Host stand-ins for what utils/utils.c references but the encoder never uses.
 *
 * The harness compiles the REAL utils/utils.c -- filename_leafname() and
 * mime_type_from_filename() live there and are part of what is under test, so
 * a copy here could drift from them silently -- which means the handful of
 * symbols the rest of that file mentions have to resolve at link time.
 */

#include <stddef.h>

const char *messages_get(const char *key)
{
	return key;
}

/* utils.c's directory walk (filename_flatten and friends). tcc's libc has no
 * dirent, and nothing the encoder does goes near a directory. */
void *opendir(const char *name)
{
	(void)name;
	return NULL;
}

void *readdir(void *dir)
{
	(void)dir;
	return NULL;
}

int closedir(void *dir)
{
	(void)dir;
	return 0;
}
