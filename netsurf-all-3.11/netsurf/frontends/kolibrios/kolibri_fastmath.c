/*
 * x87 libm replacements for the ColibriOS port.
 *
 * The toolchain's libapp.a carries fdlibm: software polynomials doing every
 * step in emulated double arithmetic. Under QEMU's TCG each of those FP ops
 * is a softfloat helper call, so one sin() costs ~1 microsecond -- and a
 * canvas page doing per-pixel plasma (76800 pixels x 8 transcendentals)
 * spends most of its frame inside libm. The x87 transcendental instructions
 * are single guest ops that QEMU implements with the HOST's libm, so fsin
 * costs about as much as one softfloat add. On real hardware the x87
 * instructions are also faster than fdlibm, just less dramatically.
 *
 * Being object files in the frontend, these definitions win over the
 * libapp.a archive members at link time; nothing else changes. The inline
 * asm follows glibc's i386 fpu inlines (balanced stack: every input either
 * popped by the instruction or listed as an output).
 *
 * Precision: x87 80-bit intermediates, results within a couple of ulp of
 * correctly-rounded -- same class as fdlibm itself. fsin/fcos/fptan only
 * accept |x| < 2^63; larger args (meaningless for a browser) are reduced
 * with fprem first, so the C2 path never returns the argument unchanged.
 */

#include <math.h>

/* newlib's math.h defines log2 as a macro (log(x)/M_LN2); we define the
 * real function. */
#undef log2
#undef log2f

#define NSK_C2 0x0400 /* FPU status word: reduction incomplete / arg too big */

static const double nsk_two_pi = 6.28318530717958647692528676655900577;

/* x mod y via fprem (exact; loops only for huge quotients) */
static double nsk_fprem(double x, double y)
{
	double r = x, yy;
	unsigned short sw;

	do {
		__asm__ ("fprem\n\tfnstsw %%ax"
			 : "=t" (r), "=u" (yy), "=a" (sw)
			 : "0" (r), "1" (y)
			 : "cc");
	} while (sw & NSK_C2);
	return r;
}

double fmod(double x, double y)
{
	return nsk_fprem(x, y);
}

float fmodf(float x, float y)
{
	return (float)nsk_fprem((double)x, (double)y);
}

double sin(double x)
{
	double r;
	unsigned short sw;

	__asm__ ("fsin\n\tfnstsw %%ax"
		 : "=t" (r), "=a" (sw) : "0" (x) : "cc");
	if (sw & NSK_C2) {
		r = nsk_fprem(x, nsk_two_pi);
		__asm__ ("fsin" : "=t" (r) : "0" (r));
	}
	return r;
}

double cos(double x)
{
	double r;
	unsigned short sw;

	__asm__ ("fcos\n\tfnstsw %%ax"
		 : "=t" (r), "=a" (sw) : "0" (x) : "cc");
	if (sw & NSK_C2) {
		r = nsk_fprem(x, nsk_two_pi);
		__asm__ ("fcos" : "=t" (r) : "0" (r));
	}
	return r;
}

double tan(double x)
{
	double r, one;
	unsigned short sw;

	/* fptan pushes 1.0 on top of the result */
	__asm__ ("fptan\n\tfnstsw %%ax"
		 : "=t" (one), "=u" (r), "=a" (sw) : "0" (x) : "cc");
	if (sw & NSK_C2) {
		r = nsk_fprem(x, nsk_two_pi);
		__asm__ ("fptan" : "=t" (one), "=u" (r) : "0" (r));
	}
	(void)one;
	return r;
}

double atan2(double y, double x)
{
	double r;

	/* fpatan: st0 = atan(st1/st0), pops */
	__asm__ ("fpatan" : "=t" (r) : "0" (x), "u" (y) : "st(1)");
	return r;
}

double atan(double x)
{
	return atan2(x, 1.0);
}

double asin(double x)
{
	/* asin(x) = atan2(x, sqrt(1-x^2)); x87 gives NaN outside [-1,1]
	 * via the sqrt of a negative. */
	double c;

	__asm__ ("fsqrt" : "=t" (c) : "0" (1.0 - x * x));
	return atan2(x, c);
}

double acos(double x)
{
	double c;

	__asm__ ("fsqrt" : "=t" (c) : "0" (1.0 - x * x));
	return atan2(c, x);
}

double sqrt(double x)
{
	double r;

	__asm__ ("fsqrt" : "=t" (r) : "0" (x));
	return r;
}

float sqrtf(float x)
{
	double r;

	__asm__ ("fsqrt" : "=t" (r) : "0" ((double)x));
	return (float)r;
}

double hypot(double x, double y)
{
	/* The squares are formed in x87 extended precision (range 1e4932):
	 * as a double operand they overflowed for |x| above ~1e154 and
	 * flushed to zero below ~1e-154, so Math.hypot(1e200, 1e200) was
	 * Infinity. C99 also wants hypot(inf, NaN) == inf. */
	long double lx = x, ly = y, r;

	if (x == __builtin_inf() || x == -__builtin_inf() ||
	    y == __builtin_inf() || y == -__builtin_inf())
		return __builtin_inf();
	__asm__ ("fsqrt" : "=t" (r) : "0" (lx * lx + ly * ly));
	return (double) r;
}

/* y * log2(x) with the 80-bit internal precision of fyl2x */
static double nsk_yl2x(double x, double y)
{
	double r;

	__asm__ ("fyl2x" : "=t" (r) : "0" (x), "u" (y) : "st(1)");
	return r;
}

/* 2^x: split into integer + fraction (nearest, so |frac| <= 0.5 fits
 * f2xm1's domain), then scale. Overflow/underflow saturate in fscale. */
static double nsk_exp2(double x)
{
	double r, n, nn;

	if (x != x) /* NaN: frndint would just pass it, but be explicit */
		return x;
	/* Beyond the double exponent range the split below would compute
	 * inf-inf = NaN; saturate instead (covers +-Inf too). */
	if (x > 4096.0)
		return __builtin_inf();
	if (x < -4096.0)
		return 0.0;
	__asm__ ("frndint" : "=t" (n) : "0" (x));
	__asm__ ("f2xm1" : "=t" (r) : "0" (x - n));
	r += 1.0;
	__asm__ ("fscale" : "=t" (r), "=u" (nn) : "0" (r), "1" (n));
	(void)nn;
	return r;
}

double exp(double x)
{
	/* log2(e) * x, then 2^ */
	static const double log2e = 1.44269504088896340735992468100189214;

	return nsk_exp2(x * log2e);
}

double log(double x)
{
	static const double ln2 = 0.69314718055994530941723212145817657;

	return nsk_yl2x(x, ln2);
}

double log2(double x)
{
	return nsk_yl2x(x, 1.0);
}

double log10(double x)
{
	static const double log10_2 = 0.30102999566398119521373889472449303;

	return nsk_yl2x(x, log10_2);
}

/* Is y an odd integer? (parity of huge integers via fprem is exact) */
static int nsk_is_odd_int(double y)
{
	double ai;

	__asm__ ("frndint" : "=t" (ai) : "0" (y));
	if (ai != y)
		return 0;
	return nsk_fprem(y, 2.0) != 0.0;
}

double pow(double x, double y)
{
	if (y == 0.0)
		return 1.0; /* including pow(NaN, 0) per spec */
	if (x != x || y != y)
		return x + y;
	if (y == 1.0)
		return x;
	if (y == 2.0)
		return x * x;
	if (x == __builtin_inf())
		return (y > 0.0) ? x : 0.0;
	if (y == __builtin_inf() || y == -__builtin_inf()) {
		double ax = (x < 0.0) ? -x : x;

		if (ax == 1.0)
			return 1.0;
		return ((ax > 1.0) == (y > 0.0)) ? __builtin_inf() : 0.0;
	}
	if (x == -__builtin_inf()) {
		double r = (y > 0.0) ? __builtin_inf() : 0.0;

		return nsk_is_odd_int(y) ? -r : r;
	}
	if (x == 0.0) {
		/* 0^negative = Inf, 0^positive = 0; the sign of the zero
		 * carries through for an odd integer exponent
		 * (pow(-0, -1) is -Infinity, pow(-0, 3) is -0). */
		double r = (y < 0.0) ? __builtin_inf() : 0.0;

		return (__builtin_signbit(x) && nsk_is_odd_int(y)) ? -r : r;
	}
	/* A small integer exponent by repeated squaring, in extended
	 * precision: exact wherever the result is representable, which the
	 * 2^(y*log2 x) route below is not -- log2(x) is rounded before the
	 * multiply, and pow(10, 3) came out 1000.0000000000001 on the guest.
	 * 10000 / that is 9.999999999999998, and Intl's scientific notation
	 * printed "10E3" for 1e4, which made olx.ua decide it needed a
	 * polyfill. Covers the negative base too, sign by parity. */
	{
		double ai;

		__asm__ ("frndint" : "=t" (ai) : "0" (y));
		if (ai == y && y >= -64.0 && y <= 64.0) {
			long double b = x, r = 1.0L;
			int n = (int) ((y < 0.0) ? -y : y);

			while (n > 0) {
				if (n & 1)
					r *= b;
				b *= b;
				n >>= 1;
			}
			return (double) ((y < 0.0) ? 1.0L / r : r);
		}
	}
	if (x < 0.0) {
		/* Negative base is defined only for integer y; the sign
		 * follows the exponent's parity. */
		double ai, r;

		__asm__ ("frndint" : "=t" (ai) : "0" (y));
		if (ai != y)
			return __builtin_nan("");
		r = nsk_exp2(y * log2(-x));
		if (nsk_fprem(y, 2.0) != 0.0)
			r = -r;
		return r;
	}
	if (y == 0.5)
		return sqrt(x); /* exact, and common in page code */
	return nsk_exp2(y * log2(x));
}

/* floor/ceil: frndint rounds to nearest (the boot-time mode; nothing in the
 * browser changes it), one compare corrects the direction. Cheaper than
 * fdlibm's bit-twiddling and than swapping the control word per call. */
double floor(double x)
{
	double r;

	__asm__ ("frndint" : "=t" (r) : "0" (x));
	if (r > x)
		r -= 1.0;
	return r;
}

double ceil(double x)
{
	double r;

	__asm__ ("frndint" : "=t" (r) : "0" (x));
	if (r < x)
		r += 1.0;
	return r;
}

/* Float wrappers: double-path precision is more than floats need, and it
 * also retires the known-unreliable fdlibm fmodf/sinf single-precision
 * kernels (libsvgtiny's fmodf gotcha). */
float sinf(float x)   { return (float)sin((double)x); }
float cosf(float x)   { return (float)cos((double)x); }
float tanf(float x)   { return (float)tan((double)x); }
float atan2f(float y, float x) { return (float)atan2((double)y, (double)x); }
float atanf(float x)  { return (float)atan((double)x); }
float asinf(float x)  { return (float)asin((double)x); }
float acosf(float x)  { return (float)acos((double)x); }
float expf(float x)   { return (float)exp((double)x); }
float logf(float x)   { return (float)log((double)x); }
float powf(float x, float y) { return (float)pow((double)x, (double)y); }
float floorf(float x) { return (float)floor((double)x); }
float ceilf(float x)  { return (float)ceil((double)x); }
