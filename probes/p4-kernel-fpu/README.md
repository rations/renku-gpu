# P4: floating point in a kernel add-on, under load

The test the [M0 note](../../docs/design/M0-shared-core.md) §7 sets out. A test add-on runs
floating-point code between `fpu_begin` and `fpu_end`, and checks two things while the machine
is loaded:

- the results are bit for bit the same as in user space under the default control values;
- the caller gets back its own MXCSR, x87 control word and x87 flags.

This is a probe, not part of a driver.

## Files

| File | What it is |
| --- | --- |
| `p4_fpu.c` | The add-on. It publishes `/dev/misc/p4_fpu`, and holds `fpu_begin`/`fpu_end`. It is built with `-mgeneral-regs-only`, so its own code uses no floating-point or vector register. |
| `p4_workload.c` | The only floating-point code. It does sums, products, quotients and square roots in double precision, plus a few in x87 long double. The add-on and the program both build it, with the same flags. |
| `p4_inputs.c` | The inputs, as bit patterns. They are in their own file so the compiler can't fold the workload into constants. |
| `p4_load.c` | The test program. |
| `p4_fpu.h` | The ioctls and structures that the add-on and the program share. |
| `run-p4.sh` | One run on the test machine. |

## The add-on's ioctls

Every structure is copied in only when it is exactly the expected size, and only after its
whole range is checked to be in user space. Every count, duration and sleep is checked against
a fixed limit.

- **`P4_OP_ENTRY_STATE`** returns the MXCSR and x87 control word the add-on finds on entry.
- **`P4_OP_COMPUTE`** runs the workload once inside the bracket. It may sleep inside the
  bracket, for at most 10 ms.
- **`P4_OP_RUN_KTHREADS`** runs 1 to 16 kernel threads for at most 600 s.
  - Each thread sets non-default control values, with every exception masked, then runs the
    workload in the bracket and checks its control values afterwards.
  - It sleeps both inside and outside the bracket.
  - The call returns only when every thread has ended.
  - Only one such call can run at a time.

## The program's modes

| Mode | What it does |
| --- | --- |
| `selftest` | Checks that the workload gives the same results twice under the defaults. Then checks that each non-default value alone changes at least one result: rounding toward zero (SSE, then x87), flush-to-zero, denormals-are-zero, and 24-bit x87 precision. If one didn't, the test couldn't see that value leak. |
| `entry` | Sets non-default values and records what the add-on sees on entry. |
| `hostile <s> <unmask> <sleep_us>` | Sets non-default values, optionally unmasking the invalid and divide-by-zero exceptions, then calls `P4_OP_COMPUTE` in a loop. It checks the results and its own state after every call. |
| `spin <s>` | Runs one thread per CPU, each running the workload under the defaults and checking it. |
| `kthreads <n> <ms> <sleep_us>` | Starts `P4_OP_RUN_KTHREADS` with this program's results as the reference. |

## It passes if

- the selftest passes;
- every load mode prints `result: PASS`, with no result mismatches and no state errors;
- the machine stays up.

The M0 note asks for three runs. P4 never does floating-point arithmetic outside the bracket.

## Build (on RenkuOS)

Run `make`. The add-on is `objects/p4_fpu` and the program is `objects/p4_load`. The Makefile
says why it doesn't use the makefile engine.

After building, check that:

- `p4_fpu` is ELF `DYN`;
- it imports only kernel symbols;
- its x87 and SSE instructions are all in `p4_workload`, apart from the control instructions
  (`stmxcsr`, `ldmxcsr`, `fnstenv`, `fldenv`, `fninit`, `fnstcw`, `fnstsw`, `fldcw`,
  `fnclex`) in the bracket and the state checks.

## Run (on the test machine, as root)

1. Install it as a non-packaged driver, as AGENTS.md §6 requires:
   ```sh
   D=/boot/home/config/non-packaged/add-ons/kernel/drivers
   cp p4_fpu $D/bin/ && mkdir -p $D/dev/misc && ln -s ../../bin/p4_fpu $D/dev/misc/p4_fpu
   ls /dev/misc/p4_fpu && chmod 600 /dev/misc/p4_fpu
   ```
   devfs creates nodes with mode 0644
   (`src/system/kernel/device_manager/devfs.cpp:786` at hrev60072+1745). The `chmod`
   narrows that. On a stock install everything runs as root, so the add-on's own checks on
   its input are what count.
2. Run `run-p4.sh <path to p4_load> <seconds> 0 <dir>`. With `1` in place of `0`, the hostile
   programs also unmask invalid and divide-by-zero. Then a leak would panic the kernel, rather
   than give a wrong result.
   Every CPU thread is busy for the whole phase. The script refuses more than 120 s; pause
   between phases. The 2026-12-04 run used 120 s phases, seven blocks in about 14 minutes.
3. Read the lines starting `p4_fpu:` in the syslog.
4. Remove both files from `$D`. With no device open, the add-on is unloaded.
