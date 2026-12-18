/* Sampling profiler shim for parseprof: a second thread suspends the worker
 * ~1000 times a second and records EIP. mingw's gprof runtime records nothing
 * on this setup (0 samples in gmon.out), so sample by hand.
 *
 * Samples land in a preallocated array, NOT a file: the sampler must not
 * touch the CRT heap while the worker is suspended -- a suspended worker can
 * hold the heap lock, and fprintf's first call mallocs the stdio buffer,
 * deadlocking both threads (this happened; the run hung until killed).
 *
 * Output: sampprof.txt, one hex EIP per line; resolve against `nm -n`.
 */
#include <windows.h>
#include <stdio.h>

extern int real_main(int argc, char **argv);

static HANDLE worker;
static volatile LONG done;
#define MAX_SAMPLES (1 << 22)
static unsigned long samples[MAX_SAMPLES];
static volatile LONG nsamples;

static DWORD WINAPI sampler(LPVOID arg)
{
	CONTEXT ctx;

	(void) arg;
	while (!done && nsamples < MAX_SAMPLES) {
		Sleep(1);
		if (SuspendThread(worker) == (DWORD) -1)
			continue;
		memset(&ctx, 0, sizeof(ctx));
		ctx.ContextFlags = CONTEXT_CONTROL;
		if (GetThreadContext(worker, &ctx))
			samples[nsamples++] = (unsigned long) ctx.Eip;
		ResumeThread(worker);
	}
	return 0;
}

struct args { int argc; char **argv; int rc; };

static DWORD WINAPI work(LPVOID p)
{
	struct args *a = p;

	a->rc = real_main(a->argc, a->argv);
	return 0;
}

int main(int argc, char **argv)
{
	struct args a = { argc, argv, 0 };
	HANDLE t, s;

	t = CreateThread(NULL, 0, work, &a, CREATE_SUSPENDED, NULL);
	DuplicateHandle(GetCurrentProcess(), t, GetCurrentProcess(), &worker,
			THREAD_ALL_ACCESS, FALSE, 0);
	s = CreateThread(NULL, 0, sampler, NULL, 0, NULL);
	ResumeThread(t);
	WaitForSingleObject(t, INFINITE);
	InterlockedExchange(&done, 1);
	WaitForSingleObject(s, INFINITE);
	{
		FILE *out = fopen("sampprof.txt", "w");
		LONG i;

		/* ASLR: EIPs are runtime addresses; nm prints link-time ones.
		 * First line carries the module base so the resolver can
		 * subtract the slide. */
		fprintf(out, "BASE %08lx\n",
			(unsigned long) GetModuleHandle(NULL));
		for (i = 0; i < nsamples; i++)
			fprintf(out, "%08lx\n", samples[i]);
		fclose(out);
	}
	return a.rc;
}
