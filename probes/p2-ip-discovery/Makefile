# P2: build on RenkuOS with the makefile engine (package makefile_engine).
# The engine adds no kernel code-generation flags for x86_64 drivers, so the
# ones the kernel's own add-ons get are set here
# (build/jam/ArchitectureRules:360-365, :449-455; KernelRules SetupKernel).
# -mgeneral-regs-only is stricter than the kernel: the probe uses no
# floating point or SIMD at all.

NAME = p2_ip_discovery
TYPE = DRIVER
SRCS = p2_ip_discovery.c
DRIVER_PATH = misc

OPTIMIZE := FULL
WARNINGS := ALL
COMPILER_FLAGS = -ffreestanding -finline -fno-semantic-interposition \
	-fno-tree-vectorize -mno-red-zone -fno-omit-frame-pointer \
	-mgeneral-regs-only -Werror
LINKER_FLAGS = -Xlinker -Bsymbolic-functions -Xlinker --hash-style=sysv

DEVEL_DIRECTORY := \
	$(shell findpaths -r "makefile_engine" B_FIND_PATH_DEVELOP_DIRECTORY)
include $(DEVEL_DIRECTORY)/etc/makefile-engine
