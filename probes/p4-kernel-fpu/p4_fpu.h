/*
 * Copyright 2026, the renku-gpu authors.
 * Distributed under the terms of the MIT License.
 *
 * P4: floating point in a RenkuOS kernel add-on, under load. Shared by the
 * test add-on (p4_fpu.c) and the test program (p4_load.c).
 * See README.md and docs/design/M0-shared-core.md section 7.
 */
#ifndef P4_FPU_H
#define P4_FPU_H

#include <stdint.h>

/* The device the add-on publishes, under /dev. */
#define P4_DEVICE_NAME "misc/p4_fpu"

/* Bumped when a structure below changes. */
#define P4_ABI_VERSION 1

/* Control ops start after Be's (headers/os/drivers/Drivers.h:123). */
#define P4_OP_BASE			10000
#define P4_OP_ENTRY_STATE	(P4_OP_BASE + 1)
#define P4_OP_COMPUTE		(P4_OP_BASE + 2)
#define P4_OP_RUN_KTHREADS	(P4_OP_BASE + 3)

/* Limits the add-on enforces on values a program passes in. */
#define P4_MAX_SLEEP_US		10000		/* a sleep inside the bracket */
#define P4_MAX_KTHREADS		16
#define P4_MAX_DURATION_MS	600000

/*
 * Default control values: MXCSR 0x1f80 and x87 control word 0x37f
 * (renkuos-source headers/posix/arch/x86_64/fpu.h:212-215;
 * linux-7.3 arch/x86/include/asm/fpu/types.h:72).
 */
#define P4_MXCSR_DEFAULT	0x1f80u
#define P4_FCW_DEFAULT		0x037fu

/*
 * Non-default control values used by the test. Bit positions: the x87
 * exception masks are bits 0-5 and rounding bits 10-11
 * (renkuos-source headers/posix/arch/x86_64/fenv.h:49-64); MXCSR has the
 * same rounding field shifted by 3 and the masks shifted by 7 (:71-72).
 * NOT IN A REFERENCE CLONE: MXCSR flush-to-zero (bit 15) and
 * denormals-are-zero (bit 6), and the x87 precision field (bits 8-9).
 * p4_load's "selftest" checks on the CPU that each of these changes the
 * workload's results.
 */
#define P4_MXCSR_RC_ZERO	0x6000u		/* round toward zero */
#define P4_MXCSR_FTZ		0x8000u
#define P4_MXCSR_DAZ		0x0040u
#define P4_MXCSR_UNMASK		0x0280u		/* invalid (bit 7), divide by zero (bit 9) */
#define P4_FCW_RC_ZERO		0x0c00u
#define P4_FCW_PC_MASK		0x0300u		/* 00 = 24-bit precision */
#define P4_FCW_UNMASK		0x0005u		/* invalid (bit 0), divide by zero (bit 2) */

#define P4_NDOUBLE	64
#define P4_NLONG	8
#define P4_NINPUTS	16

/* Results as bit patterns. A long double fills the first 10 bytes of its pair. */
struct p4_results {
	uint64_t	d[P4_NDOUBLE];
	uint64_t	ld[P4_NLONG][2];
};

/* P4_OP_ENTRY_STATE: the control values the add-on sees on entry, untouched. */
struct p4_entry_state {
	uint32_t	version;		/* in: P4_ABI_VERSION */
	uint32_t	mxcsr;			/* out */
	uint16_t	fcw;			/* out */
	uint16_t	pad;
	uint32_t	pad2;
};

/* P4_OP_COMPUTE: run the workload once between fpu_begin and fpu_end. */
struct p4_compute {
	uint32_t	version;		/* in */
	uint32_t	sleep_us;		/* in: sleep this long inside the bracket */
	struct p4_results results;	/* out */
};

/* P4_OP_RUN_KTHREADS: run the workload in kernel threads, and wait for them. */
struct p4_kthreads {
	uint32_t	version;		/* in */
	uint32_t	threads;		/* in: 1..P4_MAX_KTHREADS */
	uint32_t	duration_ms;	/* in: 1..P4_MAX_DURATION_MS */
	uint32_t	sleep_us;		/* in: 0..P4_MAX_SLEEP_US */
	struct p4_results expected;	/* in: computed by the program under defaults */
	uint64_t	iterations;		/* out */
	uint64_t	mismatches;		/* out: results that differed from expected */
	uint64_t	state_errors;	/* out: control values not restored */
	uint64_t	sleeps_inside;	/* out: sleeps taken inside the bracket */
};

#ifdef __cplusplus
extern "C" {
#endif

/* The input table (p4_inputs.c), kept in its own file so the compiler cannot
 * fold the workload into constants. */
extern const uint64_t p4_inputs[P4_NINPUTS];

/* The workload (p4_workload.c): the only code here built with floating point. */
void p4_workload(const uint64_t* inputs, struct p4_results* out);

#ifdef __cplusplus
}
#endif

#endif /* P4_FPU_H */
