# P4: floating point in a kernel add-on, under load. Build on RenkuOS.
#
# A plain Makefile, not the makefile engine, because one file (the workload)
# is built with floating point and the others must not be: the engine applies
# one set of flags to every source. The kernel flags and the link line are the
# ones the engine gives a TYPE=DRIVER build on hrev60072+1745 (seen with P2's
# build), plus -mno-red-zone and the rest that P2's Makefile adds.

CC = cc

# The kernel's own code generation flags, as in P2.
KFLAGS = -D_KERNEL_MODE=1 -O3 -Wall -Wno-multichar -Werror \
	-ffreestanding -finline -fno-semantic-interposition -fno-tree-vectorize \
	-mno-red-zone -fno-omit-frame-pointer
# Everything in the add-on except the workload: no FP or vector registers.
KNOFP = -mgeneral-regs-only
# The workload, in both the add-on and the program: sqrt as an instruction,
# no fused multiply-add. The same in both, so results compare bit for bit.
FPFLAGS = -fno-math-errno -ffp-contract=off
UFLAGS = -O3 -Wall -Werror -fno-tree-vectorize

KLINK = -nostdlib /boot/system/develop/lib/_KERNEL_ \
	/boot/system/develop/lib/haiku_version_glue.o -z max-page-size=0x1000 \
	-Xlinker -Bsymbolic-functions -Xlinker --hash-style=sysv

OBJ = objects

all: $(OBJ)/p4_fpu $(OBJ)/p4_load

$(OBJ):
	mkdir -p $(OBJ)

$(OBJ)/k_p4_fpu.o: p4_fpu.c p4_fpu.h | $(OBJ)
	$(CC) -c $< $(KFLAGS) $(KNOFP) -o $@
$(OBJ)/k_p4_inputs.o: p4_inputs.c p4_fpu.h | $(OBJ)
	$(CC) -c $< $(KFLAGS) $(KNOFP) -o $@
$(OBJ)/k_p4_workload.o: p4_workload.c p4_fpu.h | $(OBJ)
	$(CC) -c $< $(KFLAGS) $(FPFLAGS) -o $@

$(OBJ)/p4_fpu: $(OBJ)/k_p4_fpu.o $(OBJ)/k_p4_inputs.o $(OBJ)/k_p4_workload.o
	$(CC) -o $@ $^ $(KLINK)

$(OBJ)/u_p4_load.o: p4_load.c p4_fpu.h | $(OBJ)
	$(CC) -c $< $(UFLAGS) -o $@
$(OBJ)/u_p4_inputs.o: p4_inputs.c p4_fpu.h | $(OBJ)
	$(CC) -c $< $(UFLAGS) -o $@
$(OBJ)/u_p4_workload.o: p4_workload.c p4_fpu.h | $(OBJ)
	$(CC) -c $< $(UFLAGS) $(FPFLAGS) -o $@

$(OBJ)/p4_load: $(OBJ)/u_p4_load.o $(OBJ)/u_p4_inputs.o $(OBJ)/u_p4_workload.o
	$(CC) -o $@ $^

clean:
	rm -rf $(OBJ)

.PHONY: all clean
