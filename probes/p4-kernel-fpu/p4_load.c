/*
 * Copyright 2026, the renku-gpu authors.
 * Distributed under the terms of the MIT License.
 *
 * P4's test program. Modes:
 *
 *   p4_load selftest
 *       Runs the workload under the defaults twice, and once under each
 *       non-default control value alone. Passes if the default runs match and
 *       each non-default one changes a result (else the test can't see a leak).
 *   p4_load entry
 *       Sets a non-default (all masked) MXCSR and x87 control word, and asks
 *       the add-on what it sees on entry, before fpu_begin.
 *   p4_load hostile <seconds> <unmask 0|1> <sleep_us>
 *       Sets a non-default MXCSR and x87 control word (with invalid and divide
 *       by zero unmasked if asked), then calls P4_OP_COMPUTE over and over.
 *       After each call: the results must equal the defaults' results, and the
 *       MXCSR, x87 control word and x87 status must be what they were.
 *   p4_load spin <seconds>
 *       One thread per CPU runs the workload under the defaults and checks
 *       each result.
 *   p4_load kthreads <threads> <milliseconds> <sleep_us>
 *       Asks the add-on to run the workload in kernel threads, checking
 *       against this program's results.
 *
 * Each mode prints one "result: PASS" or "result: FAIL" line.
 */

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <OS.h>

#include "p4_fpu.h"

#define DEVICE_PATH "/dev/" P4_DEVICE_NAME

/* --- control values (no arithmetic: safe with exceptions unmasked) --- */

static inline uint32_t
get_mxcsr(void)
{
	uint32_t v;
	__asm__ volatile("stmxcsr %0" : "=m" (v) : : "memory");
	return v;
}

static inline void
set_mxcsr(uint32_t v)
{
	__asm__ volatile("ldmxcsr %0" : : "m" (v) : "memory");
}

static inline uint16_t
get_fcw(void)
{
	uint16_t v;
	__asm__ volatile("fnstcw %0" : "=m" (v) : : "memory");
	return v;
}

static inline uint16_t
get_fsw(void)
{
	uint16_t v;
	__asm__ volatile("fnstsw %0" : "=m" (v) : : "memory");
	return v;
}

static inline void
set_fcw(uint16_t v)
{
	/* Clear the flags first, so that unmasking cannot raise a pending one. */
	__asm__ volatile("fnclex" : : : "memory");
	__asm__ volatile("fldcw %0" : : "m" (v) : "memory");
}

static void
set_defaults(void)
{
	set_fcw(P4_FCW_DEFAULT);
	set_mxcsr(P4_MXCSR_DEFAULT);
}

static uint32_t
fnv1a(const void* data, size_t size)
{
	const uint8_t* p = (const uint8_t*)data;
	uint32_t h = 0x811c9dc5u;
	for (size_t i = 0; i < size; i++) {
		h ^= p[i];
		h *= 0x01000193u;
	}
	return h;
}

static int
first_difference(const struct p4_results* a, const struct p4_results* b)
{
	for (int i = 0; i < P4_NDOUBLE; i++) {
		if (a->d[i] != b->d[i])
			return i;
	}
	for (int i = 0; i < P4_NLONG; i++) {
		if (a->ld[i][0] != b->ld[i][0] || a->ld[i][1] != b->ld[i][1])
			return P4_NDOUBLE + i;
	}
	return -1;
}

static int
count_differences(const struct p4_results* a, const struct p4_results* b)
{
	int n = 0;
	for (int i = 0; i < P4_NDOUBLE; i++)
		n += a->d[i] != b->d[i];
	for (int i = 0; i < P4_NLONG; i++)
		n += a->ld[i][0] != b->ld[i][0] || a->ld[i][1] != b->ld[i][1];
	return n;
}

static void
reference(struct p4_results* out)
{
	set_defaults();
	memset(out, 0, sizeof(*out));
	p4_workload(p4_inputs, out);
	set_defaults();
}

static int
open_device(void)
{
	int fd = open(DEVICE_PATH, O_RDWR);
	if (fd < 0)
		fprintf(stderr, "p4_load: open %s: %s\n", DEVICE_PATH, strerror(errno));
	return fd;
}

/* --- selftest ---------------------------------------------------------- */

static int
mode_selftest(void)
{
	struct p4_results ref, again, other;
	int ok = 1;

	reference(&ref);
	reference(&again);
	printf("defaults: fnv1a 0x%08" PRIx32 ", repeat %s\n",
		fnv1a(&ref, sizeof(ref)),
		memcmp(&ref, &again, sizeof(ref)) == 0 ? "same" : "DIFFERENT");
	if (memcmp(&ref, &again, sizeof(ref)) != 0)
		ok = 0;

	static const struct {
		const char* name;
		uint32_t mxcsr;
		uint16_t fcw;
	} modes[] = {
		{ "MXCSR round toward zero", P4_MXCSR_DEFAULT | P4_MXCSR_RC_ZERO, P4_FCW_DEFAULT },
		{ "MXCSR flush-to-zero", P4_MXCSR_DEFAULT | P4_MXCSR_FTZ, P4_FCW_DEFAULT },
		{ "MXCSR denormals-are-zero", P4_MXCSR_DEFAULT | P4_MXCSR_DAZ, P4_FCW_DEFAULT },
		{ "x87 round toward zero", P4_MXCSR_DEFAULT, P4_FCW_DEFAULT | P4_FCW_RC_ZERO },
		{ "x87 24-bit precision", P4_MXCSR_DEFAULT, P4_FCW_DEFAULT & ~P4_FCW_PC_MASK },
	};
	for (size_t m = 0; m < sizeof(modes) / sizeof(modes[0]); m++) {
		memset(&other, 0, sizeof(other));
		set_fcw(modes[m].fcw);
		set_mxcsr(modes[m].mxcsr);
		uint32_t readMxcsr = get_mxcsr() & 0xffc0;
		uint16_t readFcw = get_fcw();
		p4_workload(p4_inputs, &other);
		set_defaults();
		int n = count_differences(&ref, &other);
		int took = readMxcsr == (modes[m].mxcsr & 0xffc0) && readFcw == modes[m].fcw;
		printf("%-28s MXCSR 0x%04" PRIx32 " CW 0x%04x %s: %d result(s) differ\n",
			modes[m].name, readMxcsr, (unsigned)readFcw,
			took ? "(set)" : "(NOT SET)", n);
		if (n == 0 || !took)
			ok = 0;
	}
	printf("result: %s\n", ok ? "PASS" : "FAIL");
	return ok ? 0 : 1;
}

/* --- entry ------------------------------------------------------------- */

static int
mode_entry(void)
{
	int fd = open_device();
	if (fd < 0)
		return 2;

	const uint32_t mxcsr = P4_MXCSR_DEFAULT | P4_MXCSR_RC_ZERO | P4_MXCSR_FTZ;
	const uint16_t fcw = (P4_FCW_DEFAULT & ~P4_FCW_PC_MASK) | P4_FCW_RC_ZERO;
	struct p4_entry_state state;
	memset(&state, 0, sizeof(state));
	state.version = P4_ABI_VERSION;

	set_fcw(fcw);
	set_mxcsr(mxcsr);
	int r = ioctl(fd, P4_OP_ENTRY_STATE, &state, sizeof(state));
	int err = errno;
	set_defaults();
	close(fd);

	if (r != 0) {
		fprintf(stderr, "p4_load: ioctl: %s\n", strerror(err));
		return 2;
	}
	printf("program set: MXCSR 0x%04" PRIx32 ", x87 CW 0x%04x\n", mxcsr, (unsigned)fcw);
	printf("add-on saw:  MXCSR 0x%04" PRIx32 ", x87 CW 0x%04x\n", state.mxcsr,
		(unsigned)state.fcw);
	int same = (state.mxcsr & 0xffc0) == mxcsr && state.fcw == fcw;
	printf("the kernel runs with the caller's values: %s\n", same ? "yes" : "no");
	/* This mode records what the kernel does; it has no pass condition. */
	printf("result: %s\n", "RECORDED");
	return 0;
}

/* --- hostile ----------------------------------------------------------- */

static int
mode_hostile(double seconds, int unmask, uint32_t sleepUs)
{
	struct p4_results ref;
	reference(&ref);

	int fd = open_device();
	if (fd < 0)
		return 2;

	struct p4_compute* compute = calloc(1, sizeof(*compute));
	if (compute == NULL)
		return 2;

	uint32_t mxcsr = P4_MXCSR_DEFAULT | P4_MXCSR_RC_ZERO | P4_MXCSR_FTZ | P4_MXCSR_DAZ;
	uint16_t fcw = (P4_FCW_DEFAULT & ~P4_FCW_PC_MASK) | P4_FCW_RC_ZERO;
	if (unmask) {
		mxcsr &= ~P4_MXCSR_UNMASK;
		fcw &= ~P4_FCW_UNMASK;
	}

	uint64_t calls = 0, errors = 0, mismatches = 0, stateErrors = 0;
	int firstBad = -1;
	uint32_t badMxcsr = 0;
	uint16_t badFcw = 0, badFsw = 0;
	bigtime_t end = system_time() + (bigtime_t)(seconds * 1e6);
		/* computed before the non-default values are set */

	set_fcw(fcw);
	set_mxcsr(mxcsr);
	/* From here to set_defaults: no floating-point arithmetic. */
	while (system_time() < end) {
		compute->version = P4_ABI_VERSION;
		compute->sleep_us = sleepUs;
		uint32_t m0 = get_mxcsr();
		uint16_t c0 = get_fcw();
		uint16_t s0 = get_fsw();
		int r = ioctl(fd, P4_OP_COMPUTE, compute, sizeof(*compute));
		uint32_t m1 = get_mxcsr();
		uint16_t c1 = get_fcw();
		uint16_t s1 = get_fsw();
		calls++;
		if (r != 0) {
			errors++;
			continue;
		}
		if (m1 != m0 || c1 != c0 || (s1 & 0xff) != (s0 & 0xff)) {
			if (stateErrors == 0) {
				badMxcsr = m1;
				badFcw = c1;
				badFsw = s1;
			}
			stateErrors++;
		}
		int d = first_difference(&ref, &compute->results);
		if (d >= 0) {
			if (mismatches == 0)
				firstBad = d;
			mismatches++;
		}
	}
	uint32_t finalMxcsr = get_mxcsr();
	uint16_t finalFcw = get_fcw();
	set_defaults();
	close(fd);
	free(compute);

	printf("hostile: MXCSR 0x%04" PRIx32 ", x87 CW 0x%04x, unmasked %s, sleep %" PRIu32
		" us\n", mxcsr, (unsigned)fcw, unmask ? "invalid+zero-divide" : "none", sleepUs);
	printf("calls %" PRIu64 ", ioctl errors %" PRIu64 ", result mismatches %" PRIu64
		", state errors %" PRIu64 "\n", calls, errors, mismatches, stateErrors);
	printf("state at the end: MXCSR 0x%04" PRIx32 ", x87 CW 0x%04x\n", finalMxcsr,
		(unsigned)finalFcw);
	if (mismatches != 0)
		printf("first mismatch at result %d\n", firstBad);
	if (stateErrors != 0)
		printf("first bad state: MXCSR 0x%04" PRIx32 ", CW 0x%04x, SW 0x%04x\n",
			badMxcsr, (unsigned)badFcw, (unsigned)badFsw);
	int ok = calls > 0 && errors == 0 && mismatches == 0 && stateErrors == 0
		&& finalMxcsr == mxcsr && finalFcw == fcw;
	printf("result: %s\n", ok ? "PASS" : "FAIL");
	return ok ? 0 : 1;
}

/* --- spin -------------------------------------------------------------- */

struct spin_arg {
	const struct p4_results* ref;
	bigtime_t end;
	uint64_t iterations;
	uint64_t mismatches;
};

static void*
spin_main(void* data)
{
	struct spin_arg* a = (struct spin_arg*)data;
	struct p4_results r;
	set_defaults();
	while (system_time() < a->end) {
		p4_workload(p4_inputs, &r);
		if (memcmp(&r, a->ref, sizeof(r)) != 0)
			a->mismatches++;
		a->iterations++;
	}
	return NULL;
}

static int
mode_spin(double seconds)
{
	system_info info;
	if (get_system_info(&info) != B_OK)
		return 2;
	uint32_t n = info.cpu_count;
	if (n < 1 || n > 256)
		n = 1;

	struct p4_results ref;
	reference(&ref);

	pthread_t* threads = calloc(n, sizeof(*threads));
	struct spin_arg* args = calloc(n, sizeof(*args));
	if (threads == NULL || args == NULL)
		return 2;
	bigtime_t end = system_time() + (bigtime_t)(seconds * 1e6);
	for (uint32_t i = 0; i < n; i++) {
		args[i].ref = &ref;
		args[i].end = end;
		pthread_create(&threads[i], NULL, spin_main, &args[i]);
	}
	uint64_t it = 0, mm = 0;
	for (uint32_t i = 0; i < n; i++) {
		pthread_join(threads[i], NULL);
		it += args[i].iterations;
		mm += args[i].mismatches;
	}
	printf("spin: %" PRIu32 " threads, iterations %" PRIu64 ", mismatches %" PRIu64 "\n",
		n, it, mm);
	int ok = it > 0 && mm == 0;
	printf("result: %s\n", ok ? "PASS" : "FAIL");
	free(threads);
	free(args);
	return ok ? 0 : 1;
}

/* --- kthreads ---------------------------------------------------------- */

static int
mode_kthreads(uint32_t threads, uint32_t ms, uint32_t sleepUs)
{
	struct p4_kthreads* k = calloc(1, sizeof(*k));
	if (k == NULL)
		return 2;
	reference(&k->expected);
	k->version = P4_ABI_VERSION;
	k->threads = threads;
	k->duration_ms = ms;
	k->sleep_us = sleepUs;

	int fd = open_device();
	if (fd < 0)
		return 2;
	int r = ioctl(fd, P4_OP_RUN_KTHREADS, k, sizeof(*k));
	int err = errno;
	close(fd);
	if (r != 0) {
		fprintf(stderr, "p4_load: ioctl: %s\n", strerror(err));
		printf("result: FAIL\n");
		return 1;
	}
	printf("kthreads: %" PRIu32 " threads, %" PRIu32 " ms, sleep %" PRIu32
		" us: iterations %" PRIu64 ", mismatches %" PRIu64 ", state errors %" PRIu64
		", sleeps inside %" PRIu64 "\n", threads, ms, sleepUs, k->iterations,
		k->mismatches, k->state_errors, k->sleeps_inside);
	int ok = k->iterations > 0 && k->mismatches == 0 && k->state_errors == 0
		&& (sleepUs == 0 || k->sleeps_inside > 0);
	printf("result: %s\n", ok ? "PASS" : "FAIL");
	free(k);
	return ok ? 0 : 1;
}

/* --- main -------------------------------------------------------------- */

static void
usage(void)
{
	fprintf(stderr,
		"usage: p4_load selftest\n"
		"       p4_load entry\n"
		"       p4_load hostile <seconds> <unmask 0|1> <sleep_us>\n"
		"       p4_load spin <seconds>\n"
		"       p4_load kthreads <threads> <milliseconds> <sleep_us>\n");
}

int
main(int argc, char** argv)
{
	set_defaults();
	if (argc == 2 && strcmp(argv[1], "selftest") == 0)
		return mode_selftest();
	if (argc == 2 && strcmp(argv[1], "entry") == 0)
		return mode_entry();
	if (argc == 5 && strcmp(argv[1], "hostile") == 0) {
		return mode_hostile(atof(argv[2]), atoi(argv[3]) != 0,
			(uint32_t)strtoul(argv[4], NULL, 10));
	}
	if (argc == 3 && strcmp(argv[1], "spin") == 0)
		return mode_spin(atof(argv[2]));
	if (argc == 5 && strcmp(argv[1], "kthreads") == 0) {
		return mode_kthreads((uint32_t)strtoul(argv[2], NULL, 10),
			(uint32_t)strtoul(argv[3], NULL, 10),
			(uint32_t)strtoul(argv[4], NULL, 10));
	}
	usage();
	return 2;
}
