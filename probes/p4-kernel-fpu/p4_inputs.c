/*
 * Copyright 2026, the renku-gpu authors.
 * Distributed under the terms of the MIT License.
 *
 * P4's inputs, as IEEE 754 double bit patterns. Integers only: this file is
 * built without floating point. Chosen so that rounding mode, flush-to-zero,
 * denormals-are-zero and x87 precision each change some result, and so that
 * the workload raises invalid and divide-by-zero (masked under the defaults).
 */
#include "p4_fpu.h"

const uint64_t p4_inputs[P4_NINPUTS] = {
	0x3ff0000000000000ull,	/*  0: 1.0 */
	0x3fd5555555555555ull,	/*  1: 1/3 */
	0x400921fb54442d18ull,	/*  2: pi */
	0xc00a000000000000ull,	/*  3: -3.25 */
	0x0008000000000000ull,	/*  4: a denormal */
	0x0000000000000001ull,	/*  5: the smallest denormal */
	0x0010000000000000ull,	/*  6: the smallest normal */
	0x7fefffffffffffffull,	/*  7: the largest finite */
	0x3e80000000000000ull,	/*  8: 2^-23 */
	0x4197d78400000000ull,	/*  9: 1e8 */
	0x3fb999999999999aull,	/* 10: 0.1 */
	0x0000000000000000ull,	/* 11: +0 */
	0x8000000000000000ull,	/* 12: -0 */
	0x3ff0000000000001ull,	/* 13: 1 + 1 ulp */
	0x4024000000000000ull,	/* 14: 10 */
	0x0003ffffffffffffull,	/* 15: a denormal */
};
