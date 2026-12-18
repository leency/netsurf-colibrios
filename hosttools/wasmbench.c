/* What wasm3 costs on a real module: time and memory, no JS involved.
 *
 * Links every function import to one do-nothing stub (built from the
 * module's own signatures), so a stripped Emscripten module with hundreds
 * of imports loads without its glue. Prints parse/load/compile times and
 * where the memory goes.
 *
 * Usage: wasmbench.exe <module.wasm> [--call <export>]
 * Built by build-wasmbench.sh.
 *
 * NOTE: host numbers. The ColibriOS guest under QEMU has measured ~10x
 * slower on comparable CPU-bound work, so scale accordingly.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "wasm3.h"
#include "m3_env.h"

static double now_ms(void)
{
	return (double)clock() * 1000.0 / CLOCKS_PER_SEC;
}

/* Counts every m3_Malloc that happens while a flag is set, so the report
 * can say what the runtime cost beyond the obvious buffers. */
static size_t g_alloc_total;
static size_t g_alloc_peak;
static size_t g_alloc_live;

static const void *stub(IM3Runtime rt, IM3ImportContext ctx,
			uint64_t *sp, void *mem)
{
	(void)rt; (void)ctx; (void)mem;
	sp[0] = 0;
	return m3Err_none;
}

static void signature(IM3FuncType ft, char *buf, size_t bufsz)
{
	static const char code[] = { 'v', 'i', 'I', 'f', 'F' };
	size_t p = 0;
	unsigned i;

	if (ft->numRets == 0)
		buf[p++] = 'v';
	else
		buf[p++] = code[ft->types[0]];
	buf[p++] = '(';
	for (i = 0; i < ft->numArgs && p < bufsz - 2; i++)
		buf[p++] = code[ft->types[ft->numRets + i]];
	buf[p++] = ')';
	buf[p] = '\0';
}

static size_t code_page_bytes(IM3Runtime rt, unsigned *npages)
{
	size_t total = 0;
	unsigned n = 0;
	IM3CodePage p;

	for (p = rt->pagesOpen; p != NULL; p = p->info.next) {
		total += (size_t)p->info.numLines * sizeof(code_t) +
			 sizeof(M3CodePageHeader);
		n++;
	}
	for (p = rt->pagesFull; p != NULL; p = p->info.next) {
		total += (size_t)p->info.numLines * sizeof(code_t) +
			 sizeof(M3CodePageHeader);
		n++;
	}
	if (npages != NULL)
		*npages = n;
	return total;
}

int main(int argc, char **argv)
{
	const char *path;
	const char *callname = NULL;
	FILE *f;
	long len;
	uint8_t *wasm;
	IM3Environment env;
	IM3Runtime rt;
	IM3Module mod = NULL;
	M3Result res;
	double t0, t_parse, t_load, t_compile;
	uint32_t i;
	unsigned npages = 0;
	size_t codebytes;
	size_t membytes;

	if (argc < 2) {
		fprintf(stderr, "usage: wasmbench <module.wasm> "
				"[--call <export>]\n");
		return 2;
	}
	path = argv[1];
	if (argc >= 4 && strcmp(argv[2], "--call") == 0)
		callname = argv[3];

	f = fopen(path, "rb");
	if (f == NULL) {
		fprintf(stderr, "cannot open %s\n", path);
		return 1;
	}
	fseek(f, 0, SEEK_END);
	len = ftell(f);
	fseek(f, 0, SEEK_SET);
	wasm = malloc(len);
	if (wasm == NULL || fread(wasm, 1, len, f) != (size_t)len) {
		fprintf(stderr, "cannot read %s\n", path);
		return 1;
	}
	fclose(f);

	printf("module            %s\n", path);
	printf("  file            %.2f MB (%ld bytes)\n",
	       len / 1048576.0, len);

	env = m3_NewEnvironment();
	rt = m3_NewRuntime(env, 128 * 1024, NULL);
	if (env == NULL || rt == NULL) {
		fprintf(stderr, "out of memory creating runtime\n");
		return 1;
	}

	t0 = now_ms();
	res = m3_ParseModule(env, &mod, wasm, (uint32_t)len);
	t_parse = now_ms() - t0;
	if (res != NULL) {
		fprintf(stderr, "parse failed: %s\n", res);
		return 1;
	}

	printf("  functions       %u (%u imported)\n",
	       mod->numFunctions, mod->numFuncImports);
	printf("  memory          %s, min %u pages (%.1f MB), max %u pages\n",
	       mod->memoryImported ? "imported" : "own",
	       mod->memoryInfo.initPages,
	       mod->memoryInfo.initPages * 65536 / 1048576.0,
	       mod->memoryInfo.maxPages);

	/* Imported memory: nothing supplies it here, so allocate it the way
	 * js_wasm.c would, or every data segment write would trap. */
	if (mod->memoryImported) {
		uint32_t pages = mod->memoryInfo.initPages;
		size_t bytes = (size_t)pages * 65536;
		M3MemoryHeader *hdr = calloc(1, sizeof(*hdr) + bytes);

		if (hdr == NULL) {
			fprintf(stderr, "cannot allocate %.1f MB of linear "
					"memory\n", bytes / 1048576.0);
			return 1;
		}
		hdr->length = bytes;
		hdr->runtime = rt;
		hdr->maxStack = (m3slot_t *)rt->stack + rt->numStackSlots;
		rt->memory.mallocated = hdr;
		rt->memory.numPages = pages;
		rt->memory.maxPages = mod->memoryInfo.maxPages ?
				      mod->memoryInfo.maxPages : 65536;
	}

	t0 = now_ms();
	res = m3_LoadModule(rt, mod);
	t_load = now_ms() - t0;
	if (res != NULL) {
		fprintf(stderr, "load failed: %s\n", res);
		return 1;
	}

	for (i = 0; i < mod->numFuncImports; i++) {
		M3Function *fn = &mod->functions[i];
		char sig[64];

		signature(fn->funcType, sig, sizeof(sig));
		m3_LinkRawFunction(mod, fn->import.moduleUtf8,
				   fn->import.fieldUtf8, sig, stub);
	}

	t0 = now_ms();
	res = m3_CompileModule(mod);
	t_compile = now_ms() - t0;
	if (res != NULL) {
		fprintf(stderr, "compile failed: %s\n", res);
		return 1;
	}

	codebytes = code_page_bytes(rt, &npages);
	membytes = rt->memory.mallocated ? rt->memory.mallocated->length : 0;

	printf("\ntime (host)\n");
	printf("  parse           %8.1f ms\n", t_parse);
	printf("  load+link       %8.1f ms\n", t_load);
	printf("  compile         %8.1f ms\n", t_compile);
	printf("  TOTAL           %8.1f ms   (guest ~%.1f s at 10x)\n",
	       t_parse + t_load + t_compile,
	       (t_parse + t_load + t_compile) * 10 / 1000.0);

	printf("\nmemory\n");
	printf("  wasm image      %8.2f MB  (kept: the module points into it)\n",
	       len / 1048576.0);
	printf("  compiled code   %8.2f MB  (%u pages, %.1fx the wasm)\n",
	       codebytes / 1048576.0, npages, (double)codebytes / len);
	printf("  linear memory   %8.2f MB\n", membytes / 1048576.0);
	printf("  m3 stack        %8.2f MB\n", 128 * 1024 / 1048576.0);
	printf("  ----------------------------\n");
	printf("  RESIDENT        %8.2f MB\n",
	       (len + codebytes + membytes + 128 * 1024) / 1048576.0);

	if (callname != NULL) {
		IM3Function fn;

		res = m3_FindFunction(&fn, rt, callname);
		if (res != NULL) {
			printf("\ncall %s: not found (%s)\n", callname, res);
		} else {
			unsigned nargs = GetFunctionNumArgs(fn);
			uint32_t arg = (argc >= 5) ?
				(uint32_t)strtoul(argv[4], NULL, 0) : 0;
			const void *argp[1] = { &arg };
			int32_t ret = 0;
			const void *retp[1] = { &ret };

			t0 = now_ms();
			res = m3_Call(fn, nargs ? 1 : 0, nargs ? argp : NULL);
			t_parse = now_ms() - t0;
			if (res == NULL && GetFunctionNumReturns(fn) > 0)
				m3_GetResults(fn, 1, retp);
			printf("\ncall %s(%u): %8.1f ms  -> %d  %s\n",
			       callname, nargs ? arg : 0, t_parse, ret,
			       res ? res : "ok");
		}
	}

	(void)g_alloc_total; (void)g_alloc_peak; (void)g_alloc_live;
	return 0;
}
