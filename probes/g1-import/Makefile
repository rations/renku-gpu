# Copyright 2026, rations.
# Distributed under the terms of the MIT License.
# SPDX-License-Identifier: MIT
#
# Built on RenkuOS, with the Vulkan headers and loader packages (docs/SETUP.md).

CFLAGS ?= -O2 -g
CFLAGS += -std=c11 -Wall -Wextra -Werror

g1_import: g1_import.c
	$(CC) $(CFLAGS) -o $@ g1_import.c -lvulkan

clean:
	rm -f g1_import

.PHONY: clean
