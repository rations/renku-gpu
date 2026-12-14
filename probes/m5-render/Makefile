# Copyright 2026, rations.
# Distributed under the terms of the MIT License.
# SPDX-License-Identifier: MIT
#
# Built on RenkuOS, with the Vulkan headers and loader packages and
# glslangValidator (docs/SETUP.md).

CFLAGS ?= -O2 -g
CFLAGS += -std=c11 -Wall -Wextra -Werror

m5_render: m5_render.c m5_vert.h m5_frag.h
	$(CC) $(CFLAGS) -o $@ m5_render.c -lvulkan

m5_vert.h: m5.vert
	glslangValidator -V --vn m5_vert -o $@ $<

m5_frag.h: m5.frag
	glslangValidator -V --vn m5_frag -o $@ $<

clean:
	rm -f m5_render m5_vert.h m5_frag.h

.PHONY: clean
