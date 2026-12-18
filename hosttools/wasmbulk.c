/*
 * Host harness for wasm3's bulk-memory support.
 *
 * The module below is the one google maps compiles as a feature probe before
 * it will load its vector renderer (mapcore.wasm). Stock wasm3 0.5.0 rejects
 * it with "restricted opcode": its data-section parser is MVP-shaped and
 * reads the segment's leading field as a memory index, so a PASSIVE segment
 * (flags == 1) sends it off parsing the segment's own bytes as an offset
 * expression. Section 12 (DataCount) is unparsed and memory.init / data.drop
 * are reserved opcodes.
 *
 * Running the probe here rather than on the device keeps the test honest
 * while the rest of the tree is being edited by someone else, and it takes a
 * second instead of a VM boot.
 *
 * Build/run: hosttools/build-wasmbulk.sh
 */

#include <stdio.h>
#include <string.h>

#include "wasm3.h"
#include "m3_env.h"

/* The 76-byte probe, verbatim off the wire.
 *
 *   type      () -> ()
 *   memory    1 page, exported as "mem"
 *   DataCount 1
 *   code      i32.const 0 / i32.extend8_s / i32.const 0 / i32.const 1 /
 *             memory.init 0 0 / end
 *   data      1 segment, flags=1 (passive), 1 byte: 'x'
 */
static const unsigned char probe_wasm[] = {
	0x00,0x61,0x73,0x6d, 0x01,0x00,0x00,0x00,
	0x01,0x04,0x01,0x60,0x00,0x00,
	0x03,0x02,0x01,0x00,
	0x05,0x03,0x01,0x00,0x01,
	0x07,0x07,0x01,0x03,0x6d,0x65,0x6d,0x02,0x00,
	0x0c,0x01,0x01,
	0x0a,0x0f,0x01,0x0d,0x00,0x41,0x00,0xc0,0x41,0x00,0x41,0x01,
	0xfc,0x08,0x00,0x00,0x0b,
	0x0b,0x04,0x01,0x01,0x01,0x78,
	0x00,0x10,0x04,0x6e,0x61,0x6d,0x65,0x02,0x03,0x01,0x00,0x00,
	0x09,0x04,0x01,0x00,0x01,0x64
};

/* A second module that actually PROVES the copy happens, which the probe
 * does not: the probe writes segment byte 'x' to address 0 and returns
 * nothing, so a memory.init compiled to a no-op would pass it just as well.
 * This one drops the segment afterwards and reads the byte back.
 *
 *   (memory 1) (export "mem" (memory 0)) (export "run" (func 0))
 *   (data passive "Q")
 *   (func (result i32)
 *     i32.const 7  i32.const 0  i32.const 1  memory.init 0 0
 *     data.drop 0
 *     i32.const 7  i32.load8_u)
 */
static const unsigned char copy_wasm[] = {
	0x00,0x61,0x73,0x6d, 0x01,0x00,0x00,0x00,
	/* type: () -> i32 */
	0x01,0x05,0x01,0x60,0x00,0x01,0x7f,
	/* func: 1 func of type 0 */
	0x03,0x02,0x01,0x00,
	/* memory: 1 page */
	0x05,0x03,0x01,0x00,0x01,
	/* export: "mem" memory 0, "run" func 0 */
	0x07,0x0d,0x02, 0x03,0x6d,0x65,0x6d,0x02,0x00,
	                0x03,0x72,0x75,0x6e,0x00,0x00,
	/* DataCount 1 */
	0x0c,0x01,0x01,
	/* code: section 22 bytes, one body of 20 (1 local-decl + 19 of code) */
	0x0a,0x16,0x01, 0x14,0x00,
		0x41,0x07, 0x41,0x00, 0x41,0x01, 0xfc,0x08,0x00,0x00,
		0xfc,0x09,0x00,
		0x41,0x07, 0x2d,0x00,0x00,
		0x0b,
	/* data: 1 passive segment, 1 byte 'Q' */
	0x0b,0x04,0x01,0x01,0x01,0x51
};

/* The MVP form, to prove the parser change did not break the case every
 * existing module uses: one ACTIVE segment (flags 0) with an offset
 * expression, copied at instantiation.
 *
 *   (memory 1) (export "mem" (memory 0)) (export "run" (func 0))
 *   (data (i32.const 3) "A")
 *   (func (result i32) i32.const 3 i32.load8_u)
 */
static const unsigned char mvp_wasm[] = {
	0x00,0x61,0x73,0x6d, 0x01,0x00,0x00,0x00,
	0x01,0x05,0x01,0x60,0x00,0x01,0x7f,
	0x03,0x02,0x01,0x00,
	0x05,0x03,0x01,0x00,0x01,
	0x07,0x0d,0x02, 0x03,0x6d,0x65,0x6d,0x02,0x00,
	                0x03,0x72,0x75,0x6e,0x00,0x00,
	/* code: section 9, body 7 (1 local-decl + 6) */
	0x0a,0x09,0x01, 0x07,0x00,
		0x41,0x03, 0x2d,0x00,0x00,
		0x0b,
	/* data: 1 active segment at i32.const 3, 1 byte 'A' */
	0x0b,0x07,0x01, 0x00, 0x41,0x03,0x0b, 0x01,0x41
};

static int run_one(const char *what, const unsigned char *wasm, size_t len,
		   int call_run, int expect)
{
	IM3Environment env;
	IM3Runtime rt;
	IM3Module mod;
	M3Result res;

	env = m3_NewEnvironment();
	if (env == NULL) {
		printf("%-10s FAIL no environment\n", what);
		return 1;
	}
	rt = m3_NewRuntime(env, 64 * 1024, NULL);
	if (rt == NULL) {
		printf("%-10s FAIL no runtime\n", what);
		return 1;
	}

	res = m3_ParseModule(env, &mod, wasm, (uint32_t)len);
	if (res != NULL) {
		printf("%-10s FAIL parse: %s\n", what, res);
		return 1;
	}
	res = m3_LoadModule(rt, mod);
	if (res != NULL) {
		printf("%-10s FAIL load: %s\n", what, res);
		return 1;
	}

	if (call_run) {
		IM3Function f;
		int32_t got = -1;

		res = m3_FindFunction(&f, rt, "run");
		if (res != NULL) {
			printf("%-10s FAIL find: %s\n", what, res);
			return 1;
		}
		res = m3_CallV(f);
		if (res != NULL) {
			printf("%-10s FAIL call: %s\n", what, res);
			return 1;
		}
		res = m3_GetResultsV(f, &got);
		if (res != NULL) {
			printf("%-10s FAIL results: %s\n", what, res);
			return 1;
		}
		if (got != expect) {
			printf("%-10s FAIL read back %d, expected %d\n",
			       what, (int)got, expect);
			return 1;
		}
		printf("%-10s ok  (read back 0x%02x)\n", what, (unsigned)got);
	} else {
		printf("%-10s ok  (parsed and compiled)\n", what);
	}

	m3_FreeRuntime(rt);
	m3_FreeEnvironment(env);
	return 0;
}

int main(void)
{
	int bad = 0;

	bad |= run_one("mvp", mvp_wasm, sizeof(mvp_wasm), 1, 'A');
	bad |= run_one("probe", probe_wasm, sizeof(probe_wasm), 0, 0);
	bad |= run_one("copy", copy_wasm, sizeof(copy_wasm), 1, 'Q');

	printf("%s\n", bad ? "FAILED" : "all good");
	return bad;
}
