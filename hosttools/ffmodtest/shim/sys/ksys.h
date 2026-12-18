/* Host stand-in for the three ColibriOS calls kolibri_pedll.c makes. */
#ifndef SHIM_KSYS_H
#define SHIM_KSYS_H

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>

typedef struct {
	void *data;
	size_t size;
} ksys_ufile_t;

static inline void *_ksys_alloc(size_t n)
{
	/* Executable: the image's .text runs from here. */
	return VirtualAlloc(NULL, n, MEM_COMMIT | MEM_RESERVE,
			PAGE_EXECUTE_READWRITE);
}

static inline int _ksys_free(void *p)
{
	return VirtualFree(p, 0, MEM_RELEASE) ? 1 : 0;
}

static inline ksys_ufile_t _ksys_load_file(const char *path)
{
	ksys_ufile_t uf = { NULL, 0 };
	FILE *f = fopen(path, "rb");
	long n;

	if (f == NULL)
		return uf;
	fseek(f, 0, SEEK_END);
	n = ftell(f);
	fseek(f, 0, SEEK_SET);
	uf.data = _ksys_alloc(n);
	if (uf.data != NULL && fread(uf.data, 1, n, f) == (size_t) n) {
		uf.size = n;
	} else if (uf.data != NULL) {
		_ksys_free(uf.data);
		uf.data = NULL;
	}
	fclose(f);
	return uf;
}

#endif
