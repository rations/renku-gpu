/*
 * Copyright 2026, the renku-gpu authors.
 * Distributed under the terms of the MIT License.
 *
 * P4: a test kernel add-on that runs floating-point code between fpu_begin
 * and fpu_end, as the M0 module will (docs/design/M0-shared-core.md section 7),
 * so that its results and the caller's control values can be checked under
 * load. Probe only: not part of any driver.
 *
 * This file is built with -mgeneral-regs-only: none of its own code touches
 * a floating-point or vector register. The arithmetic is in p4_workload.c.
 *
 * Why fpu_begin is needed on RenkuOS x86_64 (M0 note section 7):
 * - a syscall saves no floating-point state on entry, so kernel code runs with
 *   the calling program's MXCSR and x87 control word
 *   (renkuos-source src/system/kernel/arch/x86/64/interrupts.S:384-470);
 * - a context switch keeps each thread's MXCSR and x87 control word
 *   (headers/private/kernel/arch/x86/64/cpu.h:13-40), and an interrupt taken
 *   in kernel mode saves and restores the whole state around its handler
 *   (interrupts.S:222-246), so the state set by fpu_begin survives preemption
 *   and blocking.
 * Linux does the same reset in kernel_fpu_begin_mask
 * (linux-7.3 arch/x86/kernel/fpu/core.c:472-496).
 *
 * fpu_begin saves the whole x87 environment (fnstenv), not only its control
 * word, and fpu_end restores it with fldenv. Loading a control word that
 * unmasks an exception whose flag is already set raises it, as RenkuOS's own
 * context switch notes (cpu.h:35-37); restoring the environment as a whole
 * gives the caller back its control word and its status flags exactly.
 */

#include <Drivers.h>
#include <KernelExport.h>
#include <OS.h>
#include <stdlib.h>
#include <string.h>

#include "p4_fpu.h"

#define LOG(fmt, ...) dprintf("p4_fpu: " fmt "\n", ##__VA_ARGS__)

int32 api_version = B_CUR_DRIVER_API_VERSION;

static const char* sDevices[] = { P4_DEVICE_NAME, NULL };

/* One P4_OP_RUN_KTHREADS at a time. */
static int32 sKthreadsBusy = 0;


/* --- user memory ------------------------------------------------------- */

/*
 * The user address range on x86_64, from the private header
 * renkuos-source headers/private/kernel/arch/x86/arch_kernel.h:50-53, which a
 * makefile-engine build cannot include. IS_USER_ADDRESS and
 * is_user_address_range are headers/private/kernel/kernel.h:36-58. The ioctl
 * syscall passes the program's pointer through unchecked except that it is
 * not a kernel address (src/system/kernel/fs/fd.cpp:954-968).
 */
#define P4_USER_BASE	0x100000ull
#define P4_USER_SIZE	(0x800000000000ull - (0x200000ull + P4_USER_BASE))
#define P4_USER_TOP		(P4_USER_BASE + (P4_USER_SIZE - 1))

static bool
user_range_ok(const void* address, size_t size)
{
	uint64_t start = (uint64_t)(addr_t)address;
	if (size == 0)
		return false;
	if (start + size < start)
		return false;
	uint64_t last = start + size - 1;
	return start >= P4_USER_BASE && start <= P4_USER_TOP
		&& last >= P4_USER_BASE && last <= P4_USER_TOP;
}

static status_t
copy_in(void* to, const void* userFrom, size_t userLength, size_t size)
{
	if (userLength != size)
		return B_BAD_VALUE;
	if (!user_range_ok(userFrom, size))
		return B_BAD_ADDRESS;
	if (user_memcpy(to, userFrom, size) != B_OK)
		return B_BAD_ADDRESS;
	return B_OK;
}

static status_t
copy_out(void* userTo, const void* from, size_t size)
{
	if (!user_range_ok(userTo, size))
		return B_BAD_ADDRESS;
	if (user_memcpy(userTo, from, size) != B_OK)
		return B_BAD_ADDRESS;
	return B_OK;
}


/* --- the bracket ------------------------------------------------------- */

struct fpu_saved {
	uint8_t		x87_env[28];	/* fnstenv, 64-bit mode, 32-bit operand size */
	uint32_t	mxcsr;
};

static inline uint32_t
read_mxcsr(void)
{
	uint32_t value;
	__asm__ volatile("stmxcsr %0" : "=m" (value) : : "memory");
	return value;
}

static inline uint16_t
read_fcw(void)
{
	uint16_t value;
	__asm__ volatile("fnstcw %0" : "=m" (value) : : "memory");
	return value;
}

static inline uint16_t
read_fsw(void)
{
	uint16_t value;
	__asm__ volatile("fnstsw %0" : "=m" (value) : : "memory");
	return value;
}

static inline void
fpu_begin(struct fpu_saved* saved)
{
	const uint32_t defaultMxcsr = P4_MXCSR_DEFAULT;
	__asm__ volatile("fnstenv %0" : "=m" (saved->x87_env) : : "memory");
	__asm__ volatile("stmxcsr %0" : "=m" (saved->mxcsr) : : "memory");
	__asm__ volatile("fninit" : : : "memory");
		/* x87 control word 0x37f, status flags and tags cleared */
	__asm__ volatile("ldmxcsr %0" : : "m" (defaultMxcsr) : "memory");
}

static inline void
fpu_end(const struct fpu_saved* saved)
{
	__asm__ volatile("ldmxcsr %0" : : "m" (saved->mxcsr) : "memory");
	__asm__ volatile("fldenv %0" : : "m" (saved->x87_env) : "memory");
}


/* --- kernel threads ---------------------------------------------------- */

struct kthread_run {
	const struct p4_results* expected;
	bigtime_t	end;
	uint32		sleep_us;
	int32		index;
	uint64_t	iterations;
	uint64_t	mismatches;
	uint64_t	state_errors;
	uint64_t	sleeps_inside;
};

/*
 * Each thread sets a non-default caller state of its own (rounding toward
 * zero, flush-to-zero, denormals-are-zero, x87 24-bit precision and rounding
 * toward zero; every exception still masked), runs the workload in the
 * bracket, and checks that the caller state comes back. It goes back to the
 * defaults before sleeping outside the bracket, so the rest of the kernel
 * never runs with its test state.
 */
static status_t
kthread_main(void* data)
{
	struct kthread_run* run = (struct kthread_run*)data;
	struct p4_results results;
	const uint32_t testMxcsr = P4_MXCSR_DEFAULT | P4_MXCSR_RC_ZERO
		| P4_MXCSR_FTZ | P4_MXCSR_DAZ;
	const uint16_t testFcw = (P4_FCW_DEFAULT & ~P4_FCW_PC_MASK) | P4_FCW_RC_ZERO;
	const uint32_t defaultMxcsr = P4_MXCSR_DEFAULT;
	const uint16_t defaultFcw = P4_FCW_DEFAULT;

	while (system_time() < run->end) {
		struct fpu_saved saved;

		__asm__ volatile("fnclex" : : : "memory");
		__asm__ volatile("fldcw %0" : : "m" (testFcw) : "memory");
		__asm__ volatile("ldmxcsr %0" : : "m" (testMxcsr) : "memory");

		fpu_begin(&saved);
		p4_workload(p4_inputs, &results);
		if (run->sleep_us != 0 && (run->iterations % 4) == (uint64_t)run->index % 4) {
			snooze(run->sleep_us);
			run->sleeps_inside++;
		}
		fpu_end(&saved);

		/* The caller's state, exactly: control fields and flags. Its flags
		 * were clear (ldmxcsr above, fnclex), whatever the workload set. */
		if (read_mxcsr() != testMxcsr || read_fcw() != testFcw
			|| (read_fsw() & 0x00ff) != 0)
			run->state_errors++;

		__asm__ volatile("fnclex" : : : "memory");
		__asm__ volatile("fldcw %0" : : "m" (defaultFcw) : "memory");
		__asm__ volatile("ldmxcsr %0" : : "m" (defaultMxcsr) : "memory");

		if (memcmp(&results, run->expected, sizeof(results)) != 0)
			run->mismatches++;
		run->iterations++;

		if ((run->iterations % 64) == 0)
			snooze(1000);
	}
	return B_OK;
}

static status_t
run_kthreads(struct p4_kthreads* args)
{
	if (args->threads < 1 || args->threads > P4_MAX_KTHREADS
		|| args->duration_ms < 1 || args->duration_ms > P4_MAX_DURATION_MS
		|| args->sleep_us > P4_MAX_SLEEP_US)
		return B_BAD_VALUE;

	if (atomic_test_and_set(&sKthreadsBusy, 1, 0) != 0)
		return B_BUSY;

	struct kthread_run runs[P4_MAX_KTHREADS];
	thread_id ids[P4_MAX_KTHREADS];
	bigtime_t end = system_time() + (bigtime_t)args->duration_ms * 1000;
	uint32 started = 0;
	status_t status = B_OK;

	memset(runs, 0, sizeof(runs));
	for (uint32 i = 0; i < args->threads; i++) {
		runs[i].expected = &args->expected;
		runs[i].end = end;
		runs[i].sleep_us = args->sleep_us;
		runs[i].index = (int32)i;
		ids[i] = spawn_kernel_thread(kthread_main, "p4_fpu worker",
			B_NORMAL_PRIORITY, &runs[i]);
		if (ids[i] < 0) {
			status = ids[i];
			break;
		}
		started++;
	}
	for (uint32 i = 0; i < started; i++)
		resume_thread(ids[i]);
	/* wait_for_thread is not interruptible (src/system/kernel/thread.cpp:3570-3573),
	 * so no thread outlives this call and the add-on cannot be unloaded under one. */
	for (uint32 i = 0; i < started; i++) {
		status_t ret;
		wait_for_thread(ids[i], &ret);
	}

	args->iterations = args->mismatches = args->state_errors = 0;
	args->sleeps_inside = 0;
	for (uint32 i = 0; i < started; i++) {
		args->iterations += runs[i].iterations;
		args->mismatches += runs[i].mismatches;
		args->state_errors += runs[i].state_errors;
		args->sleeps_inside += runs[i].sleeps_inside;
	}

	LOG("kthreads: %" B_PRIu32 " threads, %" B_PRIu32 " ms, sleep %" B_PRIu32
		" us: iterations %" B_PRIu64 ", mismatches %" B_PRIu64
		", state errors %" B_PRIu64 ", sleeps inside %" B_PRIu64,
		started, args->duration_ms, args->sleep_us, args->iterations,
		args->mismatches, args->state_errors, args->sleeps_inside);

	atomic_set(&sKthreadsBusy, 0);
	return status;
}


/* --- device hooks ------------------------------------------------------ */

static status_t
p4_open(const char* name, uint32 flags, void** cookie)
{
	*cookie = NULL;
	return B_OK;
}

static status_t
p4_close(void* cookie)
{
	return B_OK;
}

static status_t
p4_free(void* cookie)
{
	return B_OK;
}

static status_t
p4_read(void* cookie, off_t position, void* data, size_t* numBytes)
{
	*numBytes = 0;
	return B_NOT_ALLOWED;
}

static status_t
p4_write(void* cookie, off_t position, const void* data, size_t* numBytes)
{
	*numBytes = 0;
	return B_NOT_ALLOWED;
}

static status_t
p4_control(void* cookie, uint32 op, void* data, size_t length)
{
	/* Read before anything else: what the caller left in the registers. */
	uint32_t entryMxcsr = read_mxcsr();
	uint16_t entryFcw = read_fcw();
	status_t status;

	switch (op) {
		case P4_OP_ENTRY_STATE:
		{
			struct p4_entry_state state;
			status = copy_in(&state, data, length, sizeof(state));
			if (status != B_OK)
				return status;
			if (state.version != P4_ABI_VERSION)
				return B_BAD_VALUE;
			state.mxcsr = entryMxcsr;
			state.fcw = entryFcw;
			state.pad = 0;
			state.pad2 = 0;
			return copy_out(data, &state, sizeof(state));
		}

		case P4_OP_COMPUTE:
		{
			struct p4_compute compute;
			struct fpu_saved saved;
			status = copy_in(&compute, data, length, sizeof(compute));
			if (status != B_OK)
				return status;
			if (compute.version != P4_ABI_VERSION
				|| compute.sleep_us > P4_MAX_SLEEP_US)
				return B_BAD_VALUE;

			fpu_begin(&saved);
			p4_workload(p4_inputs, &compute.results);
			if (compute.sleep_us != 0)
				snooze(compute.sleep_us);
			fpu_end(&saved);

			return copy_out(data, &compute, sizeof(compute));
		}

		case P4_OP_RUN_KTHREADS:
		{
			/* About 700 bytes; kept off the kernel stack. */
			struct p4_kthreads* args = (struct p4_kthreads*)malloc(sizeof(*args));
			if (args == NULL)
				return B_NO_MEMORY;
			status = copy_in(args, data, length, sizeof(*args));
			if (status == B_OK && args->version != P4_ABI_VERSION)
				status = B_BAD_VALUE;
			if (status == B_OK)
				status = run_kthreads(args);
			if (status == B_OK)
				status = copy_out(data, args, sizeof(*args));
			free(args);
			return status;
		}
	}
	return B_DEV_INVALID_IOCTL;
}

static device_hooks sHooks = {
	p4_open, p4_close, p4_free, p4_control, p4_read, p4_write,
	NULL, NULL, NULL, NULL
};


/* --- driver entry points ----------------------------------------------- */

status_t
init_hardware(void)
{
	return B_OK;
}

status_t
init_driver(void)
{
	LOG("loaded (ABI %d); entry MXCSR 0x%" B_PRIx32 ", x87 CW 0x%x",
		P4_ABI_VERSION, read_mxcsr(), (unsigned)read_fcw());
	return B_OK;
}

void
uninit_driver(void)
{
	LOG("unloaded");
}

const char**
publish_devices(void)
{
	return sDevices;
}

device_hooks*
find_device(const char* name)
{
	if (strcmp(name, P4_DEVICE_NAME) == 0)
		return &sHooks;
	return NULL;
}
