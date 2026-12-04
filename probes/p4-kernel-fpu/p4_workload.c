/*
 * Copyright 2026, the renku-gpu authors.
 * Distributed under the terms of the MIT License.
 *
 * P4's workload: sums, products, quotients and square roots in double
 * precision (SSE2), and a few in x87 long double. The same file is built into
 * the kernel add-on and the test program, with the same floating-point flags,
 * so the results must match bit for bit under the same control values.
 *
 * In the add-on this is the only code built with floating point, and it is
 * only called between fpu_begin and fpu_end.
 *
 * Built with -fno-math-errno so that sqrt is the sqrtsd/fsqrt instruction,
 * not a call into a C library, and -ffp-contract=off so that no multiply and
 * add is fused.
 */
#include "p4_fpu.h"

static double
as_double(uint64_t bits)
{
	double d;
	__builtin_memcpy(&d, &bits, sizeof(d));
	return d;
}

static uint64_t
as_bits(double d)
{
	uint64_t bits;
	__builtin_memcpy(&bits, &d, sizeof(bits));
	return bits;
}

void
p4_workload(const uint64_t* inputs, struct p4_results* out)
{
	double in[P4_NINPUTS];
	for (int i = 0; i < P4_NINPUTS; i++)
		in[i] = as_double(inputs[i]);

	for (int i = 0; i < P4_NINPUTS; i++) {
		double a = in[i];
		double b = in[(i + 5) & (P4_NINPUTS - 1)];
		double c = in[(i + 11) & (P4_NINPUTS - 1)];

		out->d[i] = as_bits(a + c);
		out->d[P4_NINPUTS + i] = as_bits(a * b);
			/* products of small numbers give denormals: flush-to-zero */
		out->d[2 * P4_NINPUTS + i] = as_bits(a / c);
			/* c is +0 or -0 for i = 0, 1: divide by zero */
		out->d[3 * P4_NINPUTS + i] = as_bits(__builtin_sqrt(a));
			/* a = -3.25 for i = 3: invalid */
	}

	for (int i = 0; i < P4_NLONG; i++) {
		long double a = in[i + 8];
		long double b = in[(i + 1) & 7];
		long double c = in[(i + 2) & 7];
		long double x;

		if (i == 3) {
			/* in[11] is +0: divide by zero in the x87 unit */
			x = (long double)in[2] / a;
		} else {
			x = a / 3.0L + __builtin_sqrtl(__builtin_fabsl(b)) * c;
		}

		__builtin_memset(out->ld[i], 0, sizeof(out->ld[i]));
		__builtin_memcpy(out->ld[i], &x, 10);
	}
}
