#include <windows.h>
static HANDLE samp_main; static volatile int samp_stop;
static unsigned samp_eip[400000]; static int samp_n;
static DWORD WINAPI samp_thread(LPVOID a)
{
	(void) a;
	while (!samp_stop && samp_n < 400000) {
		CONTEXT c; c.ContextFlags = CONTEXT_CONTROL;
		Sleep(1);
		SuspendThread(samp_main);
		if (GetThreadContext(samp_main, &c)) samp_eip[samp_n++] = c.Eip;
		ResumeThread(samp_main);
	}
	return 0;
}
static void samp_start(void)
{
	DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(),
		&samp_main, 0, FALSE, DUPLICATE_SAME_ACCESS);
	timeBeginPeriod(1);
	CreateThread(NULL, 0, samp_thread, NULL, 0, NULL);
}
static void samp_dump(const char *path)
{
	FILE *f = fopen(path, "w"); int i;
	samp_stop = 1; Sleep(5);
	for (i = 0; i < samp_n; i++) {
		HMODULE m = NULL; char name[MAX_PATH] = "?"; char *p;
		unsigned off;
		GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
			GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
			(LPCSTR)(uintptr_t) samp_eip[i], &m);
		if (m) GetModuleFileNameA(m, name, sizeof name);
		p = strrchr(name, '\\');
		off = samp_eip[i] - (unsigned)(uintptr_t) m;
		if (m == GetModuleHandle(NULL)) off += 0x400000;
		fprintf(f, "%08x %s\n", off, p ? p + 1 : name);
	}
	fclose(f);
}
