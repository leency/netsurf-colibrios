/* Parse + compile a .wasm on the host and say exactly why it failed.
 *
 * The browser log only ever carries wasm3's error CONSTANT ("unknown
 * opcode", "LEB encoded value overflow"), which does not say which opcode
 * or where -- and a 1.4 MB module from a real site is not something to
 * bisect by hand on the device.  wasm3 does record a detailed message in
 * runtime->error; this prints it.
 *
 * Every function import is linked to a stub first, because Compile_Call
 * fails with "function import missing" before it ever reaches the opcode
 * that actually broke.
 *
 * Usage: wasmscan.exe <module.wasm>
 * Built by build-wasmscan.sh with mingw-w64 gcc.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "wasm3.h"
#include "m3_env.h"
#include "m3_compile.h"

#define STACK_BYTES (256 * 1024)

static const void *stub_call(IM3Runtime rt, IM3ImportContext ctx,
			     uint64_t *sp, void *mem)
{
	(void)rt; (void)ctx; (void)sp; (void)mem;
	return m3Err_none;
}

/* "i(If)" style signature, the shape m3_LinkRawFunctionEx wants. */
static void signature_of(IM3FuncType ft, char *buf, size_t bufsz)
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

static void report(IM3Runtime rt, const char *stage, M3Result res)
{
	M3ErrorInfo info;

	if (res == NULL) {
		printf("%-8s ok\n", stage);
		return;
	}
	printf("%-8s FAIL: %s\n", stage, res);
	m3_GetErrorInfo(rt, &info);
	if (info.message != NULL && *info.message != '\0')
		printf("         detail: %s\n", info.message);
	if (info.file != NULL)
		printf("         raised at %s:%u\n", info.file, info.line);
}

int main(int argc, char **argv)
{
	IM3Environment env;
	IM3Runtime rt;
	IM3Module mod = NULL;
	M3Result res;
	uint8_t *bytes;
	long len;
	FILE *f;
	uint32_t i;

	if (argc < 2) {
		fprintf(stderr, "usage: wasmscan <module.wasm>\n");
		return 2;
	}
	f = fopen(argv[1], "rb");
	if (f == NULL) {
		fprintf(stderr, "wasmscan: cannot open %s\n", argv[1]);
		return 1;
	}
	fseek(f, 0, SEEK_END);
	len = ftell(f);
	fseek(f, 0, SEEK_SET);
	bytes = malloc(len ? (size_t)len : 1);
	if (bytes == NULL || fread(bytes, 1, (size_t)len, f) != (size_t)len) {
		fprintf(stderr, "wasmscan: cannot read %s\n", argv[1]);
		return 1;
	}
	fclose(f);
	printf("%s: %ld bytes\n", argv[1], len);

	env = m3_NewEnvironment();
	rt = m3_NewRuntime(env, STACK_BYTES, NULL);
	if (env == NULL || rt == NULL) {
		fprintf(stderr, "wasmscan: out of memory\n");
		return 1;
	}

	res = m3_ParseModule(env, &mod, bytes, (uint32_t)len);
	report(rt, "parse", res);
	if (res != NULL)
		return 1;

	printf("         funcs=%u (imports=%u) globals=%u elemsegs=%u\n",
	       mod->numFunctions, mod->numFuncImports, mod->numGlobals,
	       mod->numElementSegments);
	printf("         memory: %s (init=%u max=%u)  table: %s\n",
	       mod->memoryImported ? "imported" : "own",
	       mod->memoryInfo.initPages, mod->memoryInfo.maxPages,
	       mod->tableImported ? "imported" : "own");

	res = m3_LoadModule(rt, mod);
	report(rt, "load", res);
	if (res != NULL)
		return 1;

	/* Stub every function import, or the first call to one masks the
	 * error we are actually hunting. */
	for (i = 0; i < mod->numFuncImports; i++) {
		M3Function *fn = &mod->functions[i];
		char sig[128];

		signature_of(fn->funcType, sig, sizeof(sig));
		m3_LinkRawFunctionEx(mod, fn->import.moduleUtf8,
				     fn->import.fieldUtf8, sig,
				     stub_call, NULL);
	}
	printf("         stubbed %u function imports\n", mod->numFuncImports);

	/* m3_CompileModule's own loop, but one function at a time so the
	 * first failure can be named -- "LEB encoded value overflow" out of
	 * a 1.9 MB module is otherwise unplaceable. */
	for (i = 0; i < mod->numFunctions; i++) {
		IM3Function fn = &mod->functions[i];

		if (fn->wasm == NULL || fn->compiled)
			continue;
		res = CompileFunction(fn);
		if (res == NULL)
			continue;

		printf("compile  FAIL in function #%u (%s)\n", i,
		       m3_GetFunctionName(fn) ? m3_GetFunctionName(fn) : "-");
		printf("         body at +0x%lx, %ld bytes\n",
		       (unsigned long)(fn->wasm - bytes),
		       (long)(fn->wasmEnd - fn->wasm));
		report(rt, "compile", res);
		{
			const uint8_t *p = fn->wasm;
			long n = fn->wasmEnd - fn->wasm;
			long k;

			if (n > 48)
				n = 48;
			printf("         body head:");
			for (k = 0; k < n; k++)
				printf(" %02x", p[k]);
			printf("\n");
		}
		return 1;
	}
	report(rt, "compile", NULL);

	/* The interpreter checks _sp + maxStackSlots against the runtime
	 * stack on every call, so the fattest single frame is a hard floor
	 * on how big that stack has to be -- before any recursion. */
	{
		uint32_t worst = 0, worstIdx = 0, total = 0;

		for (i = 0; i < mod->numFunctions; i++) {
			uint32_t sl = mod->functions[i].maxStackSlots;

			total += sl;
			if (sl > worst) { worst = sl; worstIdx = i; }
		}
		printf("         fattest frame: #%u needs %u slots (%u bytes)\n",
		       worstIdx, worst, worst * 8);
		printf("         mean frame: %u slots (%u bytes)\n",
		       mod->numFunctions ? total / mod->numFunctions : 0,
		       mod->numFunctions ? (total / mod->numFunctions) * 8 : 0);
	}
	return 0;
}
